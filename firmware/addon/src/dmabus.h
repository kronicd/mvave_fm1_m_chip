/* The DMA bus path's logic, with no hardware in it: core 1's per-command, per-block work on top of the buffer API
 * (sdemu.h). bus_dma.c runs it on the RP2354 (DMA rings and PIO FIFOs behind a dmabus_hal_t); the host tests run
 * the very same code behind a model of that hardware (tests/compat/emu_wire.c), so the four real SD drivers
 * exercise what the board will run, and tests/timing/ costs it on an emulated Cortex-M33.
 *
 * What it assumes of the hardware (spi_target.pio, epio-tested):
 *   - RX: every byte the host clocks lands in a ring of 32-bit words, in order (0..0xFF). A deselect adds a marker
 *     word (above 0xFF). The ring is d->ring[], d->mask + 1 words; rx_head() counts the words landed since start-up.
 *   - TX: a FIFO the PIO takes one byte from at each byte boundary, or the idle byte (set_idle) if it is empty. A
 *     byte pushed after byte k arrived goes out in byte k + 2. tx_stream() sends d->txw[0..n) (a byte in the top of
 *     each word, as the PIO shifts its OSR left) behind what is queued.
 * The deadlines (the lockstep of sdemu.h): R1 within a few bytes of the command; the data response in the byte after
 * the block's CRC, so decided at its first CRC byte (the CRC16 is worked out as the block arrives); busy (the idle
 * byte 0x00) following it. dmabus_watching() says when core 1 must look at the ring byte by byte; otherwise it may
 * be away for up to ~9 bytes (the drivers' R1 polling) between calls to dmabus_service().
 *
 * Only the rare operations go through the function pointers. The hot path (scanning the ring, a block coming in)
 * reads the ring directly, so it costs no calls.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "sdemu.h"

typedef struct {
    void *ctx;
    uint32_t (*rx_head)(void *ctx);                     /* the running count of words landed (see head_reg below) */
    void (*tx_push)(void *ctx, uint8_t b);              /* one byte, by the CPU (the FIFO is empty or nearly) */
    void (*tx_stream)(void *ctx, unsigned n);           /* DMA: d->txw[0..n), which stays untouched until tx_busy() */
    bool (*tx_busy)(void *ctx);                         /* a tx_stream() still running */
    void (*tx_cut)(void *ctx);                          /* stop it (what is in the FIFO goes out) */
    void (*set_idle)(void *ctx, uint8_t idle);          /* the idle byte: 0xFF, or 0x00 while busy */
} dmabus_hal_t;

/* Bring-up counters, written by core 1 only, read by anyone (the console): what went wrong on the wire, if anything */
typedef struct {
    uint32_t overruns;            /* core 1 fell a whole ring behind: bytes were overwritten unread (it resyncs) */
    uint32_t lag_max;             /* the most ring words ever waiting when core 1 looked: nearing the ring size is bad */
    uint32_t crc_late;            /* a data response sent after its slot had probably gone (the host sees 0xFF) */
    uint32_t tx_full;             /* R1 or a data response written while the TX FIFO was already full: lost */
} dmabus_stats_t;

typedef struct {
    sdemu_t *eng;
    dmabus_hal_t hal;             /* (a copy, in RAM with the rest: core 1 never reads flash) */
    const volatile uint32_t *ring;
    uint32_t mask;                /* ring words - 1 (a power of 2) */
    uint32_t rp;                  /* the next ring entry to look at */
    uint8_t st, ncmd, idle, promised, crc7, streaming;
    uint16_t idle_polls;          /* empty passes since the idle byte was last checked */
    /* Where the RX channel writes now, read directly (no call): head_reg != 0 is a register holding the ring address
     * being written (the DMA's WRITE_ADDR), extended here to a running count; 0: ask hal.rx_head(). */
    const volatile uint32_t *head_reg;
    uint32_t head;                /* the running count, from head_reg */
    uint8_t cmd[6];
    uint16_t bn, crc, rxcrc;      /* a block coming in: bytes so far (0..513), CRC16 so far, the host's CRC16 */
    /* The first CRC byte's answer, ready before it lands (the deadline: one byte time): crc_at is its ring index
     * (+1; 0: no block due), crc_hi the byte that means "good", tok_ok / tok_bad the data response either way */
    uint32_t crc_at;
    uint8_t crc_hi, tok_ok, tok_bad;
    volatile uint32_t *txf;       /* the PIO TX FIFO, written directly for the data response (0: hal.tx_push) */
    const volatile uint32_t *txf_full;   /* with txf: a register whose txf_full_bit is set while the FIFO is full */
    uint32_t txf_full_bit;
    /* The idle byte set directly (0: hal.set_idle): a register that executes a PIO instruction (the state machine's
     * SMx_INSTR) and the two words that set X to 0xFF or 0x00. CMD25's stop token needs busy by the byte after its
     * stuff byte (m-apps polls from there), the same one-byte deadline as a data response: dmabus_poll() does it. */
    volatile uint32_t *xreg;
    uint32_t x_ff, x_00;
    dmabus_stats_t stats;
    uint8_t *dest;
    uint32_t txw[520];            /* the TX stream: a reply, or token + 512 bytes + CRC16 */
} dmabus_t;

void dmabus_init(dmabus_t *d, sdemu_t *e, const dmabus_hal_t *hal, const volatile uint32_t *ring, uint32_t words);
void dmabus_service(dmabus_t *d);              /* everything that has landed in the ring, then the data out */
bool dmabus_watching(const dmabus_t *d);       /* a deadline is near: call dmabus_service() at every byte */

/* CMD25's stop token has been answered (busy is on): the bookkeeping, in dmabus.c */
void dmabus_stop_taken(dmabus_t *d);

/* A block's first CRC byte has been answered: the bookkeeping (dmabus.c calls it too) */
static inline void dmabus_crc_taken(dmabus_t *d, uint8_t b)
{
    d->crc_at = 0;
    d->rxcrc = (uint16_t)(b << 8);
    d->bn = SDEMU_BLOCK + 1u;
    d->rp++;
}

/* Core 1's loop body (bus_dma.c): the one deadline that can't wait for dmabus_service()'s entry, a block's first CRC
 * byte (its data response goes out in the byte after the next), is answered here inline, in a dozen instructions,
 * before the call. Needs head_reg and txf (the board's registers); otherwise it is just dmabus_service(). */
static inline void dmabus_poll(dmabus_t *d)
{
    /* CMD25's stop token, waiting for: if the newest byte is 0xFD, busy goes on now */
    if (d->st == 1 /* S_WTOK */ && d->xreg && d->head_reg && d->idle) {
        uint32_t at = (uint32_t)(uintptr_t)&d->ring[d->rp & d->mask];
        if (*d->head_reg != at && d->ring[d->rp & d->mask] == 0xFDu) {
            *d->xreg = d->x_00;
            dmabus_stop_taken(d);
        }
    }
    uint32_t ca = d->crc_at;
    if (ca && d->txf && d->head_reg) {
        uint32_t idx = ca - 1u;                                  /* the CRC byte's running index */
        uint32_t at = (uint32_t)(uintptr_t)&d->ring[idx & d->mask];
        if (d->rp == idx && *d->head_reg != at) {                /* it has landed (the DMA writes past it) */
            uint8_t b = (uint8_t)d->ring[idx & d->mask];
            *d->txf = (uint32_t)(b == d->crc_hi ? d->tok_ok : d->tok_bad) << 24;
            dmabus_crc_taken(d, b);
            /* (counted after the write, off the deadline: more than a byte past it means the slot had gone) */
            if (*d->head_reg != (uint32_t)(uintptr_t)&d->ring[(idx + 1u) & d->mask])
                d->stats.crc_late++;
        }
    }
    dmabus_service(d);
}

