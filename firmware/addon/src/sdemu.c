/* sdemu: see sdemu.h. Every path through sdemu_step() is short and constant time: on the RP2354 it runs once per
 * byte at up to ~20 MHz SPI (one byte per ~400 ns), on core 1, from RAM. */
#include "sdemu.h"

#include <string.h>

#include "sd_crc.h"

enum { IN_IDLE = 0, IN_CMD, IN_WTOKEN, IN_WDATA, IN_WCRCH, IN_WCRCL };   /* (sdemu.h uses the numbers) */
enum { OUT_NONE = 0, OUT_DATA };
enum { D_WAIT = 0, D_TOKEN, D_DATA, D_CRCH, D_CRCL };
enum { K_REG = 0, K_READ, K_MREAD, K_VENDOR };
enum { W_SINGLE = 0, W_MULTI, W_VENDOR };   /* (sdemu.h uses W_MULTI = 1) */
/* fast paths (sdemu_step): the few states where most bytes go, handled in ~10 instructions */
enum { F_NONE = SDEMU_F_NONE, F_IDLE = SDEMU_F_IDLE, F_BUSY = SDEMU_F_BUSY, F_DOUT = SDEMU_F_DOUT, F_DIN = SDEMU_F_DIN,
       F_CMD = SDEMU_F_CMD };

/* R1 bits */
#define R1_IDLE 0x01u
#define R1_ILLEGAL 0x04u
#define R1_CRC 0x08u
#define R1_ADDR 0x20u
#define R1_PARAM 0x40u

/* data response tokens, data error token */
#define TOK_ACCEPT 0x05u
#define TOK_CRC 0x0Bu
#define TOK_WERR 0x0Du
#define DERR_ERROR 0x01u
#define DERR_RANGE 0x08u

/* R2 second byte (CMD13): bit 2 "error" (a failed transfer: refused CRC, failed read or write) */
#define ST_ERROR 0x04u

static SDEMU_RAM void q_put(sdemu_t *e, uint8_t b)
{
    e->q[e->qt] = b;
    e->qt = (uint8_t)((e->qt + 1u) & (sizeof e->q - 1u));
}

static SDEMU_RAM void q_clear(sdemu_t *e) { e->qh = e->qt = 0; }

static SDEMU_RAM uint8_t r1(const sdemu_t *e, uint8_t bits) { return (uint8_t)(bits | (e->idle ? R1_IDLE : 0u)); }

/* --- buffers ----------------------------------------------------------------------------------------------------- */

/* A read buffer for a new request: a FREE one, or a READY / ERR one left from a cancelled request (old gen). */
static SDEMU_RAM sdemu_buf_t *rd_take(sdemu_t *e, unsigned i)
{
    sdemu_buf_t *b = &e->sh->rd[i];
    uint8_t s = b->state;
    if (s == BUF_FREE)
        return b;
    if ((s == BUF_READY || s == BUF_ERR) && b->gen != e->gen) {
        b->state = BUF_FREE;
        return b;
    }
    return 0;
}

static SDEMU_RAM bool rd_request(sdemu_t *e, unsigned i, uint32_t sector)
{
    sdemu_buf_t *b = rd_take(e, i);
    if (!b)
        return false;
    b->sector = sector;
    b->gen = e->gen;
    SDEMU_FENCE();
    b->state = BUF_REQ;
    return true;
}

static SDEMU_RAM sdemu_buf_t *wr_free(sdemu_t *e)
{
    for (unsigned i = 0; i < 2; i++)
        if (e->sh->wr[i].state == BUF_FREE)
            return &e->sh->wr[i];
    return 0;
}

#define busy sdemu_busy

/* --- the data stream ------------------------------------------------------------------------------------------- */

static SDEMU_RAM void stream_reg(sdemu_t *e, const uint8_t *p, uint16_t n, uint16_t crc)
{
    e->out = OUT_DATA;
    e->dkind = K_REG;
    e->dph = D_TOKEN;
    e->dp = p;
    e->dlen = n;
    e->dcrc = crc;
    e->dbuf = 0;
}

static SDEMU_RAM void stream_stop(sdemu_t *e)
{
    if (e->out == OUT_DATA && e->dbuf && (e->dbuf->state == BUF_READY || e->dbuf->state == BUF_ERR) &&
        e->dbuf->gen == e->gen)
        e->dbuf->state = BUF_FREE;
    e->out = OUT_NONE;
    e->gen++;   /* any request still at the backend is now stale: its buffer is freed when it comes back */
}

static SDEMU_RAM uint8_t stream_byte(sdemu_t *e)
{
    switch (e->dph) {
    case D_WAIT: {
        sdemu_buf_t *b = e->dbuf;
        if (!b) {                                     /* waiting for a buffer to come back from a cancelled read */
            unsigned i;
            for (i = 0; i < 2; i++)
                if (rd_request(e, i, e->mr_next))
                    break;
            if (i == 2)
                return 0xFF;
            e->mr_cur = (uint8_t)i;
            e->dbuf = b = &e->sh->rd[i];
            e->mr_next++;
        }
        uint8_t s = b->state;
        if (s == BUF_READY) {
            SDEMU_FENCE();
            e->dp = b->data;
            e->dlen = SDEMU_BLOCK;
            e->dcrc = b->crc;
            e->dph = D_TOKEN;
            if (e->dkind == K_MREAD) {                /* read ahead into the other buffer */
                unsigned o = e->mr_cur ^ 1u;
                if (rd_request(e, o, e->mr_next))
                    e->mr_next++;
            }
            return 0xFF;
        }
        if (s == BUF_ERR) {
            uint8_t tok = b->sector >= e->sh->sectors ? DERR_RANGE : DERR_ERROR;
            b->state = BUF_FREE;
            e->out = OUT_NONE;
            e->dbuf = 0;
            e->status2 |= ST_ERROR;
            return tok;
        }
        return 0xFF;
    }
    case D_TOKEN:
        e->dph = D_DATA;
        e->dleft = e->dlen;
        return 0xFE;
    case D_DATA:
        if (--e->dleft == 0)
            e->dph = D_CRCH;
        return *e->dp++;
    case D_CRCH:
        e->dph = D_CRCL;
        return (uint8_t)(e->dcrc >> 8);
    default: /* D_CRCL */
        if (e->dkind == K_MREAD) {
            /* this block is out: free its buffer, go on with the other one (already requested, or now) */
            e->dbuf->state = BUF_FREE;
            e->mr_cur ^= 1u;
            sdemu_buf_t *n = &e->sh->rd[e->mr_cur];
            e->dbuf = (n->state != BUF_FREE && n->gen == e->gen) ? n : 0;
            e->dph = D_WAIT;
        } else {
            if (e->dbuf)
                e->dbuf->state = BUF_FREE;
            e->dbuf = 0;
            e->out = OUT_NONE;
        }
        return (uint8_t)e->dcrc;
    }
}

static SDEMU_RAM uint8_t next_out(sdemu_t *e)
{
    if (e->has_resend) {                             /* the byte that didn't go out last time */
        e->has_resend = 0;
        return e->resend;
    }
    if (e->tok) {
        uint8_t t = e->tok;
        e->tok = 0;
        return t;
    }
    if (e->qh != e->qt) {
        uint8_t b = e->q[e->qh];
        e->qh = (uint8_t)((e->qh + 1u) & (sizeof e->q - 1u));
        return b;
    }
    if (e->out == OUT_DATA)
        return stream_byte(e);
    return busy(e) ? 0x00 : 0xFF;
}

/* --- commands ----------------------------------------------------------------------------------------------------- */

static SDEMU_RAM void start_read(sdemu_t *e, uint32_t sector, uint8_t kind)
{
    e->gen++;
    e->out = OUT_DATA;
    e->dkind = kind;
    e->dph = D_WAIT;
    e->mr_cur = 0;
    e->mr_next = sector;
    e->dbuf = 0;
    /* try now; stream_byte() retries while the buffer is still held by a cancelled request */
    for (unsigned i = 0; i < 2; i++)
        if (rd_request(e, i, sector)) {
            e->mr_cur = (uint8_t)i;
            e->dbuf = &e->sh->rd[i];
            e->mr_next = sector + 1u;
            break;
        }
}

static SDEMU_RAM void dispatch(sdemu_t *e)
{
    sdemu_shared_t *sh = e->sh;
    uint8_t idx = e->cmd[0] & 0x3Fu;
    uint32_t arg = (uint32_t)e->cmd[1] << 24 | (uint32_t)e->cmd[2] << 16 | (uint32_t)e->cmd[3] << 8 | e->cmd[4];
    bool app = e->app;
    e->app = false;
    sh->stat_cmds++;

    if (e->crc_on || idx == 0 || idx == 8) {
        /* CMD0 and CMD8 are always checked, as on a real card; the rest once CMD59 turned CRCs on. The CRC7 was
         * worked out byte by byte as the command came in (e->crc7, left-aligned) */
        if ((uint8_t)(e->crc7 | 1u) != e->cmd[5]) {
            sh->stat_crc_errors++;
            q_put(e, r1(e, R1_CRC));
            return;
        }
    }

    if (sh->card != CARD_READY && !(idx == 0 || idx == 8 || idx == 55 || idx == 58 || idx == 59 || (app && idx == 41))) {
        q_put(e, r1(e, R1_ILLEGAL));
        return;
    }

    if (app) {
        switch (idx) {
        case 41:
            if (sh->card == CARD_READY)
                e->idle = false;
            q_put(e, r1(e, 0));
            return;
        case 13:                                     /* SD status: R2, then 64 bytes */
            q_put(e, r1(e, 0));
            q_put(e, 0);
            stream_reg(e, e->sd_status, 64, e->sd_status_crc);
            return;
        case 51:                                     /* SCR: 8 bytes */
            q_put(e, r1(e, 0));
            stream_reg(e, sh->scr, 8, sh->scr_crc);
            return;
        case 23:
        case 42:
            q_put(e, r1(e, 0));
            return;
        default:
            break;                                   /* not an ACMD we know: as the plain command */
        }
    }

    if (e->idle && !(idx == 0 || idx == 1 || idx == 8 || idx == 55 || idx == 58 || idx == 59 || idx == 9 ||
                     idx == 10 || idx == 16)) {
        q_put(e, r1(e, R1_ILLEGAL));
        return;
    }

    switch (idx) {
    case 0:                                          /* a reset: the card's status cleared too, as a real card's */
        stream_stop(e);
        e->idle = true;
        e->crc_on = false;
        e->status2 = 0;
        e->werr_seen = sh->write_errors;
        e->in = IN_IDLE;
        q_put(e, R1_IDLE);
        return;
    case 8:                                          /* R7: voltage accepted, check pattern echoed */
        q_put(e, r1(e, 0));
        q_put(e, 0);
        q_put(e, 0);
        q_put(e, (uint8_t)(arg >> 8 & 0x0Fu));
        q_put(e, (uint8_t)arg);
        return;
    case 58: {                                       /* R3: OCR. Power-up done and CCS (block addressing) once ready */
        bool up = sh->card == CARD_READY && !e->idle;
        q_put(e, r1(e, 0));
        q_put(e, up ? 0xC0u : 0x00u);
        q_put(e, 0xFF);
        q_put(e, 0x80);
        q_put(e, 0x00);
        return;
    }
    case 59:
        e->crc_on = arg & 1u;
        q_put(e, r1(e, 0));
        return;
    case 55:
        e->app = true;
        q_put(e, r1(e, 0));
        return;
    case 9:
        q_put(e, r1(e, 0));
        stream_reg(e, sh->csd, 16, sh->csd_crc);
        return;
    case 10:
        q_put(e, r1(e, 0));
        stream_reg(e, sh->cid, 16, sh->cid_crc);
        return;
    case 13:                                         /* R2: errors since the last CMD13 */
        if (sh->write_errors != e->werr_seen) {
            e->werr_seen = sh->write_errors;
            e->status2 |= ST_ERROR;
        }
        q_put(e, r1(e, 0));
        q_put(e, e->status2);
        e->status2 = 0;
        return;
    case 16:
        q_put(e, r1(e, arg == SDEMU_BLOCK ? 0u : R1_PARAM));
        return;
    case 6: {                                        /* SWITCH_FUNC: default speed only */
        unsigned v = ((arg & 0xFu) == 1u) ? 1u : 0u; /* group 1 asked for high speed: refused */
        q_put(e, r1(e, 0));
        stream_reg(e, e->sw_status[v], 64, e->sw_crc[v]);
        return;
    }
    case 12:                                         /* stop: the stream was already cut at this command's first byte */
        stream_stop(e);
        q_put(e, r1(e, 0));
        return;
    case 17:
    case 18:
        if (arg >= sh->sectors) {
            q_put(e, r1(e, R1_ADDR));
            return;
        }
        q_put(e, r1(e, 0));
        start_read(e, arg, idx == 17 ? K_READ : K_MREAD);
        return;
    case 24:
    case 25:
        if (arg >= sh->sectors) {
            q_put(e, r1(e, R1_ADDR));
            return;
        }
        q_put(e, r1(e, 0));
        e->in = IN_WTOKEN;
        e->wkind = idx == 24 ? W_SINGLE : W_MULTI;
        e->waddr = arg;
        return;
    case 56:
        q_put(e, r1(e, 0));
        if (arg & 1u) {                              /* read a block from the addon */
            sdemu_buf_t *b = &sh->vrd;
            e->gen++;
            e->out = OUT_DATA;
            e->dkind = K_VENDOR;
            e->dph = D_WAIT;
            e->dbuf = 0;
            if (b->state == BUF_FREE || ((b->state == BUF_READY || b->state == BUF_ERR) && b->gen != e->gen)) {
                b->sector = arg;
                b->gen = e->gen;
                SDEMU_FENCE();
                b->state = BUF_REQ;
                e->dbuf = b;
            }
            /* else: a stale vendor read still at the backend; very rare. Answer with an error token. */
            if (!e->dbuf) {
                e->out = OUT_NONE;
                q_put(e, DERR_ERROR);
            }
        } else {
            e->in = IN_WTOKEN;
            e->wkind = W_VENDOR;
            e->waddr = arg;
        }
        return;
    case 32:
    case 33:
    case 38:                                         /* erase: accepted, nothing done (FatFs only uses it for TRIM) */
        q_put(e, r1(e, 0));
        return;
    case 1:                                          /* MMC init: not an MMC */
    default:
        q_put(e, r1(e, R1_ILLEGAL));
        return;
    }
}

/* --- the received byte -------------------------------------------------------------------------------------------- */

static SDEMU_RAM void rx_byte(sdemu_t *e, uint8_t rx)
{
    switch (e->in) {
    case IN_IDLE:
        if ((rx & 0xC0u) == 0x40u) {
            e->cmd[0] = rx;
            e->ncmd = 1;
            e->crc7 = sd_crc7_table[rx];
            e->in = IN_CMD;
            /* a command cuts a data stream at once (CMD12 during CMD18), so the byte after its CRC is 0xFF
             * (the "stuff byte") and the R1 after it is clean */
            if (e->out == OUT_DATA && e->dkind == K_MREAD)
                stream_stop(e);
        }
        return;
    case IN_CMD:
        e->cmd[e->ncmd++] = rx;
        if (e->ncmd < 6)
            e->crc7 = sd_crc7_table[e->crc7 ^ rx];
        if (e->ncmd == 6) {
            e->in = IN_IDLE;
            dispatch(e);
        }
        return;
    case IN_WTOKEN:
        if (rx == 0xFF)
            return;
        if (rx == 0xFE || (rx == 0xFC && e->wkind == W_MULTI)) {
            if (e->wkind == W_VENDOR)
                e->wbuf = e->sh->vwr.state == BUF_FREE ? &e->sh->vwr : 0;
            else
                e->wbuf = wr_free(e);
            e->wn = 0;
            e->wcrc = 0;
            e->in = IN_WDATA;
            return;
        }
        if (rx == 0xFD && e->wkind == W_MULTI) {     /* stop transmission: busy until it's all on the card */
            e->in = IN_IDLE;
            e->wbusy_all = true;
            return;
        }
        if ((rx & 0xC0u) == 0x40u) {                 /* the host gave up on the write: take it as a command */
            e->in = IN_IDLE;
            rx_byte(e, rx);
        }
        return;
    case IN_WDATA:
        if (e->wbuf)
            e->wbuf->data[e->wn] = rx;
        e->wcrc = sd_crc16_byte(e->wcrc, rx);
        if (++e->wn == SDEMU_BLOCK)
            e->in = IN_WCRCH;
        return;
    case IN_WCRCH:
        /* the data response goes out in the byte after the NEXT one: decide it now (see sdemu.h) */
        if (!e->wbuf)
            e->wtok = TOK_WERR;
        else if (e->crc_on && rx != (uint8_t)(e->wcrc >> 8))
            e->wtok = TOK_CRC;
        else
            e->wtok = TOK_ACCEPT;
        e->tok = e->wtok;
        e->in = IN_WCRCL;
        return;
    default: /* IN_WCRCL */
        if (e->wtok == TOK_ACCEPT && e->crc_on && rx != (uint8_t)e->wcrc)
            e->wtok = TOK_CRC;                       /* caught late: already said "accepted"; don't write it */
        if (e->wtok == TOK_CRC) {
            e->sh->stat_crc_errors++;
            e->status2 |= ST_ERROR;
        }
        if (e->wbuf && e->wtok == TOK_ACCEPT) {
            e->wbuf->sector = e->waddr++;
            SDEMU_FENCE();
            e->wbuf->state = BUF_FULL;
        }
        e->wbuf = 0;
        if (e->wkind == W_MULTI) {
            e->in = IN_WTOKEN;
        } else {
            e->in = IN_IDLE;
            e->wbusy_all = e->wkind == W_SINGLE;
        }
        return;
    }
}

/* --- interface ---------------------------------------------------------------------------------------------------- */

/* Which fast path the next byte can take, if any: only in states where the answer is known without the general
 * code. Busy can only END behind our back (the backend frees a buffer), never start: F_IDLE is safe to keep. */
static SDEMU_RAM void pick_fast(sdemu_t *e)
{
    e->fast = F_NONE;
    if (e->tok || e->qh != e->qt || e->has_resend)
        return;
    bool maybe_busy = e->wbusy_all || e->sh->vwr.state != BUF_FREE || e->in == IN_WTOKEN;
    if (e->out == OUT_DATA) {
        if (e->dph == D_DATA && e->dleft > 1 && e->in == IN_IDLE)
            e->fast = F_DOUT;
        return;
    }
    switch (e->in) {
    case IN_IDLE:
        e->fast = maybe_busy ? F_BUSY : F_IDLE;
        return;
    case IN_WTOKEN:
        e->fast = F_BUSY;
        return;
    case IN_WDATA:
        if (e->wbuf && e->wn < SDEMU_BLOCK)
            e->fast = F_DIN;
        return;
    case IN_CMD:
        if (e->ncmd < 5 && !maybe_busy)
            e->fast = F_CMD;
        return;
    default:
        return;
    }
}

/* the general path: every byte the fast paths don't take */
static SDEMU_RAM uint8_t step_slow(sdemu_t *e, uint8_t rx)
{
    if (e->sh->card == CARD_ABSENT) {                /* an empty slot: never answers */
        if (e->in != IN_IDLE || e->out != OUT_NONE || !e->idle) {
            stream_stop(e);
            q_clear(e);
            e->tok = 0;
            e->in = IN_IDLE;
            e->idle = true;
            e->app = false;
            e->crc_on = false;
        }
        e->fast = F_NONE;
        return 0xFF;
    }
    if (e->wbusy_all && e->sh->wr[0].state == BUF_FREE && e->sh->wr[1].state == BUF_FREE)
        e->wbusy_all = false;
    rx_byte(e, rx);
    uint8_t out = next_out(e);
    pick_fast(e);
    return out;
}

SDEMU_RAM uint8_t sdemu_step_slow(sdemu_t *e, uint8_t rx) { return step_slow(e, rx); }

SDEMU_RAM void sdemu_unsend(sdemu_t *e, uint8_t b)
{
    e->resend = b;
    e->has_resend = 1;
    e->fast = F_NONE;
}

SDEMU_RAM void sdemu_deselect(sdemu_t *e)
{
    e->fast = F_NONE;
    e->has_resend = 0;
    q_clear(e);
    e->tok = 0;
    if (e->out == OUT_DATA)
        stream_stop(e);
    if (e->in == IN_CMD || e->in == IN_WDATA || e->in == IN_WCRCH || e->in == IN_WCRCL) {
        e->wbuf = 0;                                 /* a half-received block is dropped */
        e->in = IN_IDLE;
    }
}

SDEMU_RAM uint8_t sdemu_idle_byte(const sdemu_t *e) { return busy(e) || e->wbusy_all ? 0x00u : 0xFFu; }

void sdemu_init(sdemu_t *e, sdemu_shared_t *sh)
{
    memset(e, 0, sizeof *e);
    e->sh = sh;
    e->idle = true;

    /* CMD6 switch status (64 bytes, SD spec 4.3.10): 200 mA; function group 1 supports only 0 (default speed); every
     * other group only 0; selections: all 0, or 0xF in group 1 when high speed was asked for */
    for (unsigned v = 0; v < 2; v++) {
        uint8_t *s = e->sw_status[v];
        memset(s, 0, 64);
        s[0] = 0x00;
        s[1] = 0xC8;                                 /* max current 200 mA */
        for (unsigned g = 0; g < 6; g++) {           /* support bits: bit 15 set (reserved, always 1), function 0 */
            s[2 + 2 * g] = 0x80;
            s[3 + 2 * g] = 0x01;
        }
        s[16] = v ? 0x0Fu : 0x00u;                   /* group 1's selection (low nibble) */
        s[17] = 0x00;                                /* data structure version 0 */
        e->sw_crc[v] = sd_crc16(s, 64);
    }
    memset(e->sd_status, 0, sizeof e->sd_status);
    e->sd_status_crc = sd_crc16(e->sd_status, 64);
}
