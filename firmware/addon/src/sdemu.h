/* sdemu: an SD card in SPI mode, as seen from the FM-1, one byte at a time.
 *
 * Plain C, no hardware: the bus loop on core 1 (bus.c) calls sdemu_step() for every byte the FM-1 clocks in, and
 * the host tests (tests/) call it from a simulated FM-1 driver.
 *
 * Timing contract (the "lockstep"): the byte sdemu_step() returns for received byte k is the one the FM-1 reads
 * during byte k + 2. The PIO has already taken the byte for k + 1 when byte k's last bit is in, so k + 2 is the
 * earliest a reply can land. Everything here is scheduled with that in mind:
 *   - a command's R1 lands 2 bytes after its CRC byte (the spec allows 1 to 8);
 *   - a write's data response token lands in the byte right after the block's second CRC byte, as every driver
 *     expects. So the token is decided when the FIRST CRC byte comes in: accepted if CRC checking is off, or if that
 *     byte matches the CRC16 computed over the data as it arrived. A corrupt block passes that test only with
 *     probability 1/256; when the second byte then disagrees, the block is not written and the error is counted
 *     (CMD13 reports it).
 * After a deselect the first 2 bytes of the next selection are sdemu_idle_byte() (the PIO's X register), not
 * sdemu_step() output: 0x00 while a write is busy, else 0xFF.
 *
 * The real card is behind core 0 ("the backend"): requests and results pass through sdemu_shared_t, one writer per
 * field (see the state comments). sdemu_step() never waits; while the backend works it answers 0xFF (before a read's
 * data token) or 0x00 (busy after a write).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifndef SDEMU_FENCE
#if defined(__arm__)
#define SDEMU_FENCE() __asm volatile("dmb" ::: "memory")
#else
#include <stdatomic.h>
#define SDEMU_FENCE() atomic_thread_fence(memory_order_seq_cst)
#endif
#endif

/* On the RP2354 everything core 1 calls runs from RAM: a flash (XIP) cache miss would cost more than a byte time */
#ifndef SDEMU_RAM
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico.h"
#define SDEMU_RAM __not_in_flash("sdemu")
#else
#define SDEMU_RAM
#endif
#endif

#define SDEMU_BLOCK 512u

/* A block buffer's state. Who may change it next is in brackets. */
enum {
    BUF_FREE = 0,  /* [engine] unused */
    BUF_REQ,       /* [backend] engine asks: read sector (rd, vrd) */
    BUF_READY,     /* [engine] backend filled data + crc */
    BUF_ERR,       /* [engine] backend failed the read */
    BUF_FULL,      /* [backend] engine received a block: write it (wr) or run it (vwr) */
};

typedef struct {
    volatile uint8_t state;
    uint8_t gen;          /* the engine's request generation: a READY with an old gen is a cancelled prefetch */
    uint16_t crc;         /* CRC16 of data: set by the backend for reads */
    uint32_t sector;      /* sector (rd, wr) or the CMD56 argument (vrd, vwr) */
    uint8_t data[SDEMU_BLOCK] __attribute__((aligned(4)));
} sdemu_buf_t;

enum { CARD_ABSENT = 0, CARD_INIT, CARD_READY };

typedef struct {
    volatile uint8_t card;            /* [backend] CARD_*: cid / csd / scr / sectors are valid once READY */
    uint8_t cid[16], csd[16], scr[8];
    uint16_t cid_crc, csd_crc, scr_crc;
    uint32_t sectors;
    sdemu_buf_t rd[2];                /* reads, two for CMD18's read-ahead */
    sdemu_buf_t wr[2];                /* writes, two so CMD25 can stream */
    sdemu_buf_t vrd;                  /* CMD56 read */
    sdemu_buf_t vwr;                  /* CMD56 write */
    volatile uint32_t write_errors;   /* [backend] blocks the real card refused */
    volatile uint32_t stat_cmds;      /* [engine] */
    volatile uint32_t stat_crc_errors;/* [engine] */
} sdemu_shared_t;

typedef struct sdemu sdemu_t;

void sdemu_init(sdemu_t *e, sdemu_shared_t *sh);   /* also call sd_crc_init() once before */
uint8_t sdemu_step(sdemu_t *e, uint8_t rx);         /* one received byte in, the byte for 2 bytes later out */
void sdemu_deselect(sdemu_t *e);                    /* the FM-1 selected the LCD: any reply in flight is dropped */
uint8_t sdemu_idle_byte(const sdemu_t *e);          /* what the PIO sends when nothing is queued: 0x00 busy, 0xFF */

/* Engine state: here so callers can allocate it; not part of the interface. */
struct sdemu {
    sdemu_shared_t *sh;
    /* input side */
    uint8_t in;               /* IN_* */
    uint8_t cmd[6], ncmd;
    uint16_t wn, wcrc;        /* bytes of the block received, CRC16 so far */
    uint8_t wtok;             /* the data response decided at the first CRC byte */
    uint8_t wkind;            /* W_SINGLE, W_MULTI, W_VENDOR */
    uint32_t waddr;
    sdemu_buf_t *wbuf;
    /* output side */
    uint8_t q[16], qh, qt;    /* response bytes (R1 and friends); a power of 2 */
    uint8_t tok;              /* a data response token due next (0: none) */
    uint8_t out;              /* OUT_* */
    uint8_t dph;              /* the data stream's phase: D_WAIT, D_TOKEN, D_DATA, D_CRCH, D_CRCL */
    uint8_t dkind;            /* K_REG, K_READ, K_MREAD, K_VENDOR */
    const uint8_t *dp;
    uint16_t dleft, dlen, dcrc;
    sdemu_buf_t *dbuf;
    uint32_t mr_next;         /* the next sector CMD18 will need a buffer for */
    uint8_t mr_cur;           /* the rd[] buffer being streamed */
    uint8_t gen;
    /* card state */
    bool idle, app, crc_on;
    bool wbusy_all;           /* busy until every write buffer is free (CMD24, after CMD25's stop token) */
    uint8_t status2;          /* R2's second byte for CMD13: errors since the last CMD13 */
    uint32_t werr_seen;       /* sh->write_errors at the last CMD13 */
    /* fixed blocks */
    uint8_t sw_status[2][64]; /* CMD6 replies: [0] all current functions, [1] high speed refused */
    uint16_t sw_crc[2];
    uint8_t sd_status[64];
    uint16_t sd_status_crc;
};
