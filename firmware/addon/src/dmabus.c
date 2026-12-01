/* See dmabus.h. Runs on core 1, from RAM (SDEMU_RAM); calls nothing in flash.
 *
 * Shape, for speed: dmabus_service() is the per-byte loop and handles the common bytes itself (the idle scan, a
 * command's bytes, a block's data and its first CRC byte); everything rare (dispatch, a write's start token, a
 * deselect, a block's end, the data out) is an out-of-line function. So the loop saves few registers and the rare
 * work pays for its own. */
#include "dmabus.h"

#include <string.h>

#include "sd_crc.h"

enum { S_CMD = 0, S_WTOK, S_WBLK };

#define TOK_ACCEPT 0x05u
#define TOK_CRC 0x0Bu
#define IDLE_RECHECK 32u   /* empty passes between checks of the busy state (it only ENDS behind our back) */

#define COLD __attribute__((noinline))

/* The idle byte follows the card's busy state; the PIO takes it when nothing is queued. Busy can only start from
 * something core 1 did (a write's block, CMD25's stop, a CMD56 write), each of which calls this with force; it can
 * end behind our back (core 0 finishes the write), which the rechecks pick up. */
static SDEMU_RAM void set_x(dmabus_t *d, uint8_t v)
{
    if (d->xreg)
        *d->xreg = v ? d->x_ff : d->x_00;
    else
        d->hal.set_idle(d->hal.ctx, v);
}

static SDEMU_RAM COLD void idle_sync(dmabus_t *d, bool force)
{
    uint8_t v = sdemu_busy_now(d->eng) ? 0x00u : 0xFFu;
    d->idle_polls = 0;
    if (v != d->idle || force) {
        d->idle = v;
        set_x(d, v);
    }
}

static SDEMU_RAM void next_state(dmabus_t *d)
{
    d->st = sdemu_wants_block(d->eng) ? S_WTOK : S_CMD;
    d->streaming = sdemu_streaming(d->eng);
}

static SDEMU_RAM void push_byte(dmabus_t *d, uint8_t b)   /* straight into the TX FIFO (it is empty or nearly) */
{
    if (d->txf) {
        if (d->txf_full && (*d->txf_full & d->txf_full_bit))
            d->stats.tx_full++;                      /* (it would be dropped: count it, after the deadline's work) */
        *d->txf = (uint32_t)b << 24;
    } else {
        d->hal.tx_push(d->hal.ctx, b);
    }
}

static SDEMU_RAM COLD void command(dmabus_t *d)
{
    if (sdemu_command_crc(d->eng, d->cmd, (uint8_t)(d->crc7 >> 1))) {
        uint8_t r[8];
        unsigned n = sdemu_reply(d->eng, r);
        if (n) {
            push_byte(d, r[0]);                      /* R1 first and at once: it carries the deadline */
            for (unsigned i = 1; i < n; i++)         /* the rest (R2/R3/R7) behind it, by DMA */
                d->txw[i - 1] = (uint32_t)r[i] << 24;
            if (n > 1)
                d->hal.tx_stream(d->hal.ctx, n - 1);
        }
    }
    next_state(d);
    idle_sync(d, true);
}

/* The data going out: the next block, once the backend has it and the last stream is out. Not while a command is
 * coming in (CMD12 cuts the stream: sdemu_command() does it when the command is whole). */
static SDEMU_RAM COLD void pump(dmabus_t *d)
{
    if (d->ncmd || d->hal.tx_busy(d->hal.ctx))
        return;
    const uint8_t *p;
    unsigned n;
    uint16_t crc;
    int r = sdemu_data_block(d->eng, &p, &n, &crc);
    if (r < 0) {                                     /* a data error token instead of the block */
        d->txw[0] = (uint32_t)(uint8_t)-r << 24;
        d->hal.tx_stream(d->hal.ctx, 1);
    } else if (r > 0) {
        uint32_t *w = d->txw;
        *w++ = 0xFEu << 24;
        for (unsigned i = 0; i < n; i++)
            *w++ = (uint32_t)p[i] << 24;
        *w++ = (uint32_t)(crc >> 8) << 24;
        *w++ = (uint32_t)crc << 24;
        sdemu_data_block_done(d->eng);               /* copied out: its buffer is the backend's again */
        d->hal.tx_stream(d->hal.ctx, n + 3);
    }
    d->streaming = sdemu_streaming(d->eng);
}

static SDEMU_RAM COLD void deselected(dmabus_t *d)    /* the marker: the LCD took the bus */
{
    d->hal.tx_cut(d->hal.ctx);
    sdemu_deselect(d->eng);
    d->ncmd = 0;
    next_state(d);
    idle_sync(d, true);
}

static SDEMU_RAM COLD void cmd_start(dmabus_t *d)    /* a command's first byte: cut a data stream at once (CMD12) */
{
    if (d->streaming && d->hal.tx_busy(d->hal.ctx))
        d->hal.tx_cut(d->hal.ctx);
}

/* A byte while a write waits for its start token. Returns false if the byte is to be looked at again as a command. */
static SDEMU_RAM COLD bool wtoken(dmabus_t *d, uint8_t b)
{
    if ((b & 0xC0u) == 0x40u) {                      /* the host gave up on the write: a command (sdemu_command */
        d->st = S_CMD;                               /* drops the half write) */
        return false;
    }
    if (b != 0xFE && b != 0xFC && b != 0xFD)
        return true;
    if (b == 0xFD && d->idle) {                      /* CMD25's stop: busy follows at once (m-apps polls for it */
        d->idle = 0x00;                              /* from the byte after the stuff byte), so set it first, think */
        set_x(d, 0x00);                              /* after; if the writes are already on the card, the recheck */
    }                                                /* lifts it. (dmabus_poll() usually got here first) */
    d->promised = sdemu_write_token(d->eng, b);
    if (d->promised) {
        d->dest = sdemu_write_dest(d->eng);
        d->bn = 0;
        d->crc = 0;
        d->st = S_WBLK;
    } else {
        next_state(d);                               /* (0xFD: CMD25 over: busy until it's all on the card; the */
    }                                                /* end-of-pass recheck sees when it isn't) */
    return true;
}

/* The data response is decided by one compare: "good" is the first CRC byte equal to the CRC16's high byte (or CRC
 * checking off, or the block already refused: then either byte gives the same token). */
static SDEMU_RAM COLD void arm_crc(dmabus_t *d, uint32_t rp, uint16_t crc)
{
    uint8_t p = d->promised;
    d->crc_hi = (uint8_t)(crc >> 8);
    d->tok_ok = p;
    d->tok_bad = (p == TOK_ACCEPT && sdemu_crc_on(d->eng)) ? TOK_CRC : p;
    d->crc_at = rp + 1u;                             /* (+1: 0 is "none") */
}

static SDEMU_RAM COLD void crc_byte(dmabus_t *d, uint8_t b) { dmabus_crc_taken(d, b); }   /* (dmabus.h) */

static SDEMU_RAM COLD void block_end(dmabus_t *d, uint8_t b)   /* the second CRC byte: the block is in */
{
    d->rxcrc |= b;
    sdemu_write_end(d->eng, d->rxcrc, d->crc);
    next_state(d);
    idle_sync(d, true);                              /* busy (0x00) from the byte after the response */
}

static SDEMU_RAM uint32_t head_now(dmabus_t *d)
{
    const volatile uint32_t *hr = d->head_reg;
    if (!hr)
        return d->hal.rx_head(d->hal.ctx);
    uint32_t pos = (*hr - (uint32_t)(uintptr_t)d->ring) >> 2;   /* where in the ring the DMA writes next */
    d->head += (pos - d->head) & d->mask;
    return d->head;
}

/* What's waiting, checked once a pass, off the deadlines. The write address only says where the DMA is within the
 * ring, so a lag of a whole ring or more can't be seen as such: the most a look can show is mask words. So a lag of
 * more than three quarters of the ring is treated as an overrun already (core 1 only falls that far behind if
 * something stalled it for most of a millisecond): the bytes may have been overwritten, so skip to the head and
 * start over at the next command, as a deselect would. */
static SDEMU_RAM COLD void overrun(dmabus_t *d, uint32_t head)
{
    d->stats.overruns++;
    d->rp = head;
    d->hal.tx_cut(d->hal.ctx);
    sdemu_deselect(d->eng);
    d->ncmd = 0;
    d->crc_at = 0;
    next_state(d);
    idle_sync(d, true);
}

static SDEMU_RAM void lag_note(dmabus_t *d, uint32_t lag)   /* the worst lag seen: bookkeeping, after the work */
{
    if (lag > d->stats.lag_max)
        d->stats.lag_max = lag;
}

SDEMU_RAM void dmabus_service(dmabus_t *d)
{
    uint32_t head = head_now(d);
    uint32_t rp = d->rp;
    /* A block's first CRC byte that dmabus_poll() didn't take (no head_reg, or it landed with others) */
    uint32_t ca = d->crc_at;
    if (ca && rp + 1u == ca && rp != head) {
        uint8_t b = (uint8_t)d->ring[rp & d->mask];
        push_byte(d, b == d->crc_hi ? d->tok_ok : d->tok_bad);
        if (head - rp > 1u)
            d->stats.crc_late++;                     /* (the next byte was already in: its slot had probably gone) */
        d->rp = rp;
        crc_byte(d, b);                              /* (advances d->rp past it) */
        rp = d->rp;
    }
    if (rp == head) {                                /* nothing new (or only the CRC byte above) */
        d->rp = rp;
        if (d->streaming)
            pump(d);
        else if (!d->idle || ++d->idle_polls >= IDLE_RECHECK)
            idle_sync(d, false);
        return;
    }
    /* An overrun must be caught before the bytes are read: past it they're overwritten, and read as commands they'd be
     * dispatched (a stale CMD24 starts a write). One subtract and compare here; the rest is cold. */
    uint32_t lag = head - rp;
    if (lag > d->mask - (d->mask >> 2)) {
        lag_note(d, lag);
        overrun(d, head_now(d));                     /* (resync to where the DMA is now) */
        return;
    }
    const volatile uint32_t *ring = d->ring;
    uint32_t mask = d->mask;
    do {
        uint32_t w = ring[rp++ & mask];
        if (w > 0xFFu) {
            deselected(d);
            continue;
        }
        uint8_t b = (uint8_t)w;
        uint8_t st = d->st;
        if (st == S_WBLK) {
            unsigned bn = d->bn;
            if (bn < SDEMU_BLOCK) {                  /* a data byte */
                if (d->dest)
                    d->dest[bn] = b;
                uint16_t crc = sd_crc16_byte(d->crc, b);
                d->crc = crc;
                d->bn = (uint16_t)(bn + 1);
                if (bn + 1u == SDEMU_BLOCK)
                    arm_crc(d, rp, crc);             /* the next byte is the first CRC byte: its answer, ready now */
            } else if (bn == SDEMU_BLOCK) {          /* the first CRC byte in the same pass as the data (the fast */
                push_byte(d, b == d->crc_hi ? d->tok_ok : d->tok_bad);   /* path at the top catches it otherwise) */
                d->crc_at = 0;                           /* (rp is already past it here: no crc_byte) */
                d->rxcrc = (uint16_t)(b << 8);
                d->bn = SDEMU_BLOCK + 1u;
            } else {
                block_end(d, b);
            }
        } else if (st == S_CMD) {
            unsigned n = d->ncmd;
            if (!n) {
                if ((b & 0xC0u) != 0x40u)
                    continue;                        /* idle (0xFF, or a stray byte between commands) */
                cmd_start(d);
                d->crc7 = 0;
            }
            d->cmd[n] = b;
            if (n < 5) {
                d->crc7 = sd_crc7_table[d->crc7 ^ b];
                d->ncmd = (uint8_t)(n + 1);
            } else {
                d->ncmd = 0;
                command(d);
            }
        } else if (b != 0xFF && !wtoken(d, b)) {     /* S_WTOK */
            rp--;                                    /* (a command: again, as one) */
        }
        if (rp == head && d->st == S_WBLK && d->bn <= SDEMU_BLOCK)
            head = head_now(d);                      /* a block coming in: keep going while it does (the entry and */
    } while (rp != head);                            /* exit are paid once a burst, not once a byte) */
    d->rp = rp;
    if (d->streaming)
        pump(d);
    else if (!d->idle)                               /* busy: the host is polling for its end, so the ring is never */
        idle_sync(d, false);                         /* empty: look on every pass (the end comes from core 0) */
    lag_note(d, lag);                                /* how far behind this pass found it */
}

/* The stop token was answered inline (busy is on): the rest of it, as wtoken() would. Out of line, after the deadline */
SDEMU_RAM void dmabus_stop_taken(dmabus_t *d)
{
    d->idle = 0x00;
    d->rp++;
    (void)sdemu_write_token(d->eng, 0xFD);           /* (0: no block follows; CMD25 is over) */
    next_state(d);
}

SDEMU_RAM bool dmabus_watching(const dmabus_t *d) { return d->st != S_CMD || d->streaming; }

void dmabus_init(dmabus_t *d, sdemu_t *e, const dmabus_hal_t *hal, const volatile uint32_t *ring, uint32_t words)
{
    memset(d, 0, sizeof *d);
    d->eng = e;
    d->hal = *hal;
    d->ring = ring;
    d->mask = words - 1u;
    d->idle = 0xFF;
}
