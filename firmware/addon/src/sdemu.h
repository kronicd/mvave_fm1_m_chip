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

#include "sd_crc.h"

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
static inline uint8_t sdemu_step(sdemu_t *e, uint8_t rx);   /* one byte in, the byte for 2 bytes later out (below) */
uint8_t sdemu_step_slow(sdemu_t *e, uint8_t rx);    /* (the general path behind sdemu_step's fast paths) */
void sdemu_deselect(sdemu_t *e);                    /* the FM-1 selected the LCD: any reply in flight is dropped */
uint8_t sdemu_idle_byte(const sdemu_t *e);          /* what the PIO sends when nothing is queued: 0x00 busy, 0xFF */
/* The byte sdemu_step() just returned didn't go out (core 1 was late: its slot had passed). The engine sends it
 * next time instead, one byte late: harmless for everything the host polls for (R1, data tokens, busy). */
void sdemu_unsend(sdemu_t *e, uint8_t b);

/* --- the buffer API: the same engine, a whole command or block at a time -------------------------------------------
 * For the DMA bus path (todo.md section 2), where core 1 reacts per command and per block, not per byte. Use it
 * INSTEAD of sdemu_step() while a selection lasts (sdemu_deselect() ends one either way); the timing contract above
 * becomes the caller's job: R1 within 1-8 bytes of the command, the data response in the byte after the CRC.
 *   sdemu_command()   a complete 6-byte command frame, its CRC7 checked here. Returns false on an empty slot (no
 *                     answer at all). Otherwise the reply is ready:
 *   sdemu_reply()     pops the reply bytes (R1, then R2/R3/R7's extra bytes, or a data error token) into dst (>= 8).
 *   sdemu_data_out()  a read command's data: token + data + CRC16 into dst, up to max bytes. 0: not ready yet (the
 *                     backend is fetching it: ask again); otherwise the bytes so far. A CMD18 goes on with the next
 *                     block after the previous one was taken whole; CMD12 (sdemu_command) cuts it.
 *   sdemu_write_token()  the host sent t while a write waits for its start token. Returns 0 if no block follows
 *                     (0xFD, CMD25's stop, is handled here; anything else is ignored), else the data response the
 *                     engine can promise now: 0x05, or 0x0D when it has no buffer for the block. The caller queues
 *                     it ahead of the block (the CRC is only known once the block is in); sdemu_write_block()
 *                     then says what really became of it.
 *   sdemu_streaming() / sdemu_wants_block()  a data stream is going out / a write waits for its start token.
 *   sdemu_write_block()  that block's 512 data bytes and its CRC16 as received: returns the data response token
 *                     (0x05, 0x0B, 0x0D), and has handed an accepted block to the backend.
 *   sdemu_busy_now()  the card holds DO low (a write still on its way to the real card).
 */
bool sdemu_command(sdemu_t *e, const uint8_t cmd[6]);
bool sdemu_command_crc(sdemu_t *e, const uint8_t cmd[6], uint8_t crc7);   /* the same, its CRC7 already worked out
                                                                             * (sd_crc7(cmd, 5), unshifted) */
/* A read command's next block whole, for a DMA stream: 1 and *data / *len / *crc (the caller sends 0xFE, the data,
 * the CRC16), 0 while the backend is fetching it, or -token: a data error token goes out instead. *data points
 * into the engine's buffer: copy it out, then call sdemu_data_block_done(), which frees that buffer for the backend
 * (and moves a CMD18 on to its next block). */
int sdemu_data_block(sdemu_t *e, const uint8_t **data, unsigned *len, uint16_t *crc);
void sdemu_data_block_done(sdemu_t *e);
unsigned sdemu_reply(sdemu_t *e, uint8_t *dst);
unsigned sdemu_data_out(sdemu_t *e, uint8_t *dst, unsigned max);
uint8_t sdemu_write_token(sdemu_t *e, uint8_t t);
bool sdemu_streaming(const sdemu_t *e);
bool sdemu_wants_block(const sdemu_t *e);
bool sdemu_crc_on(const sdemu_t *e);               /* CMD59 turned CRC checking on */
uint8_t sdemu_write_block(sdemu_t *e, const uint8_t *data, uint16_t crc);
bool sdemu_busy_now(sdemu_t *e);
/* A block that is not collected first: after sdemu_write_token() accepted a start token, the caller copies the 512
 * bytes straight to sdemu_write_dest() (0: no buffer free, the data is dropped), working the CRC16 out as it goes,
 * and ends the block with sdemu_write_end(): the CRC16 it received and the one it calculated. Returns the data
 * response, as sdemu_write_block() does (which is these three steps with the copy and the CRC done here). */
uint8_t *sdemu_write_dest(sdemu_t *e);
uint8_t sdemu_write_end(sdemu_t *e, uint16_t rx_crc, uint16_t calc_crc);

/* fast paths: the states most bytes arrive in, handled inline in core 1's loop */
enum { SDEMU_F_NONE = 0, SDEMU_F_IDLE, SDEMU_F_BUSY, SDEMU_F_DOUT, SDEMU_F_DIN, SDEMU_F_CRCH, SDEMU_F_CMD };

/* Engine state: here so callers can allocate it; not part of the interface. */
struct sdemu {
    sdemu_shared_t *sh;
    /* input side */
    uint8_t in;               /* IN_* */
    uint8_t fast;             /* SDEMU_F_*: the fast path the next byte may take */
    uint8_t has_resend, resend;   /* a byte that didn't go out (sdemu_unsend): sent first, next time */
    uint8_t cmd[6], ncmd;
    uint8_t crc7;             /* the command's CRC7 so far, left-aligned (crc << 1) */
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

/* --- the fast paths (inline: no call, no register saves, on the bytes that matter most) ---------------------------- */

/* Busy (0x00 on the wire) while the backend still owes us: CMD24 and a stopped CMD25 wait for every write, a CMD25
 * between blocks only for a free buffer, a CMD56 write for its command to have run. (IN_WTOKEN = 2, W_MULTI = 1.) */
static inline bool sdemu_busy(const sdemu_t *e)
{
    const sdemu_shared_t *sh = e->sh;
    if (sh->vwr.state != BUF_FREE)
        return true;
    bool f0 = sh->wr[0].state == BUF_FREE, f1 = sh->wr[1].state == BUF_FREE;
    if (e->wbusy_all)
        return !(f0 && f1);
    if (e->in == 2 && e->wkind == 1)
        return !(f0 || f1);
    return false;
}

static inline uint8_t sdemu_step(sdemu_t *e, uint8_t rx)
{
    switch (e->fast) {
    case SDEMU_F_DOUT:                               /* a data block going out, the host clocking 0xFF */
        if (rx == 0xFF) {
            uint8_t b = *e->dp++;
            if (--e->dleft == 1u)
                e->fast = SDEMU_F_NONE;              /* (the last byte, then the CRC: the general path) */
            return b;
        }
        break;
    case SDEMU_F_DIN:                                /* a written block coming in */
        e->wbuf->data[e->wn] = rx;
        e->wcrc = sd_crc16_byte(e->wcrc, rx);
        if (++e->wn == SDEMU_BLOCK) {
            e->in = 4;                               /* IN_WCRCH */
            e->fast = SDEMU_F_CRCH;
        }
        return 0xFF;
    case SDEMU_F_CRCH: {                             /* the block's first CRC byte: the data response, now (sdemu.h) */
        uint8_t tok = (!e->crc_on || rx == (uint8_t)(e->wcrc >> 8)) ? 0x05u : 0x0Bu;
        e->wtok = tok;
        e->in = 5;                                   /* IN_WCRCL */
        e->fast = SDEMU_F_NONE;
        return tok;
    }
    case SDEMU_F_CMD:                                /* a command's argument bytes */
        e->cmd[e->ncmd++] = rx;
        e->crc7 = sd_crc7_table[e->crc7 ^ rx];
        if (e->ncmd == 5u)
            e->fast = SDEMU_F_NONE;                  /* (its CRC byte: the general path dispatches) */
        return 0xFF;
    case SDEMU_F_IDLE:                               /* nothing going on, the host clocking 0xFF */
        if (rx == 0xFF)
            return 0xFF;
        break;
    case SDEMU_F_BUSY:                               /* a write on its way to the card, the host polling */
        if (rx == 0xFF && sdemu_busy(e))
            return 0x00;
        break;
    default:
        break;
    }
    return sdemu_step_slow(e, rx);
}

