#include "sd_spi.h"

#include <string.h>

/* SPI mode commands */
#define CMD0 0u      /* GO_IDLE_STATE */
#define CMD8 8u      /* SEND_IF_COND */
#define CMD9 9u      /* SEND_CSD */
#define CMD10 10u    /* SEND_CID */
#define CMD12 12u    /* STOP_TRANSMISSION */
#define CMD13 13u    /* SEND_STATUS */
#define CMD16 16u    /* SET_BLOCKLEN */
#define CMD17 17u    /* READ_SINGLE_BLOCK */
#define CMD18 18u    /* READ_MULTIPLE_BLOCK */
#define CMD23 23u    /* (ACMD23) SET_WR_BLK_ERASE_COUNT */
#define CMD24 24u    /* WRITE_BLOCK */
#define CMD25 25u    /* WRITE_MULTIPLE_BLOCK */
#define CMD41 41u    /* (ACMD41) SD_SEND_OP_COND */
#define CMD55 55u    /* APP_CMD */
#define CMD58 58u    /* READ_OCR */
#define CMD59 59u    /* CRC_ON_OFF */

#define R1_IDLE 0x01u
#define R1_ILLEGAL 0x04u
#define R1_CRC 0x08u

#define TOKEN_START 0xFEu       /* a block (CMD17, 18, 9, 10, and CMD24's start) */
#define TOKEN_START_MULTI 0xFCu /* a block of CMD25 */
#define TOKEN_STOP_TRAN 0xFDu   /* the end of CMD25 */

uint8_t sd_crc7(const uint8_t *p, size_t n)
{
    uint8_t c = 0;                          /* CRC-7, poly x^7 + x^3 + 1, a bit at a time (commands are short) */
    for (size_t i = 0; i < n; i++) {
        for (int k = 0; k < 8; k++) {
            uint8_t fb = (uint8_t)(((p[i] >> (7 - k)) & 1u) ^ ((c >> 6) & 1u));
            c = (uint8_t)((c << 1) & 0x7Fu);
            if (fb)
                c ^= 0x09u;
        }
    }
    return (uint8_t)(c << 1 | 1u);
}

static uint16_t crc16_tab[256];
static bool crc16_ready;

uint16_t sd_crc16(const uint8_t *p, size_t n)
{
    if (!crc16_ready) {                     /* built on first use: 512 bytes of RAM instead of flash, no init order to keep */
        for (unsigned i = 0; i < 256; i++) {
            uint16_t c = (uint16_t)(i << 8);
            for (int k = 0; k < 8; k++)
                c = (uint16_t)((c & 0x8000u) ? (unsigned)(c << 1) ^ 0x1021u : (unsigned)(c << 1));
            crc16_tab[i] = c;
        }
        crc16_ready = true;
    }
    uint16_t c = 0;
    for (size_t i = 0; i < n; i++)
        c = (uint16_t)((c << 8) ^ crc16_tab[(c >> 8) ^ p[i]]);
    return c;
}

/* ---- the bus ---------------------------------------------------------------------------------------------------- */
static uint32_t since(sd_t *sd, uint32_t t0) { return sd->hal->ms(sd->hal->ctx) - t0; }

static void begin(sd_t *sd) { sd->hal->cs(sd->hal->ctx, true); }

static void finish(sd_t *sd)                /* CS high, then a clock so the card lets go of DO */
{
    sd->hal->cs(sd->hal->ctx, false);
    sd->hal->xfer(sd->hal->ctx, 0, 0, 1);
}

static uint8_t rx1(sd_t *sd)
{
    uint8_t b;
    sd->hal->xfer(sd->hal->ctx, 0, &b, 1);
    return b;
}

static void tx_bytes(sd_t *sd, const uint8_t *p, size_t n) { sd->hal->xfer(sd->hal->ctx, p, 0, n); }

/* the card holds DO low while busy: clock until it lets go */
static sd_err_t wait_ready(sd_t *sd, uint32_t timeout_ms)
{
    uint32_t t0 = sd->hal->ms(sd->hal->ctx);
    do {
        if (rx1(sd) == 0xFF)
            return SD_OK;
    } while (since(sd, t0) <= timeout_ms);
    return SD_E_TIMEOUT;
}

/* a command frame, then its R1 (bit 7 clear) within SD_NCR bytes. CS is low (begin). The card must be ready first,
 * except for CMD12 (it is sent while the card is busy with the transfer it stops). */
static sd_err_t cmd(sd_t *sd, uint8_t idx, uint32_t arg, uint8_t *r1)
{
    uint8_t f[6];
    if (idx != CMD12 && wait_ready(sd, SD_BUSY_TIMEOUT_MS) != SD_OK)
        return SD_E_TIMEOUT;
    f[0] = (uint8_t)(0x40u | idx);
    f[1] = (uint8_t)(arg >> 24);
    f[2] = (uint8_t)(arg >> 16);
    f[3] = (uint8_t)(arg >> 8);
    f[4] = (uint8_t)arg;
    f[5] = sd_crc7(f, 5);
    tx_bytes(sd, f, 6);
    if (idx == CMD12)
        (void)rx1(sd);                      /* the stuff byte after a stop */
    for (unsigned i = 0; i <= SD_NCR + 2u; i++) {
        uint8_t r = rx1(sd);
        if (!(r & 0x80u)) {
            *r1 = r;
            return SD_OK;
        }
    }
    return SD_E_TIMEOUT;
}

static sd_err_t r1_err(uint8_t r1)
{
    if (r1 == 0)
        return SD_OK;
    return (r1 & R1_CRC) ? SD_E_CRC : SD_E_CMD;
}

/* an application command: CMD55 first */
static sd_err_t acmd(sd_t *sd, uint8_t idx, uint32_t arg, uint8_t *r1)
{
    sd_err_t e = cmd(sd, CMD55, 0, r1);
    if (e != SD_OK)
        return e;
    if (*r1 & ~R1_IDLE)
        return r1_err(*r1);
    return cmd(sd, idx, arg, r1);
}

static sd_err_t fail(sd_t *sd, sd_err_t e)
{
    if (e != SD_OK) {
        sd->n_errors++;
        sd->last_err = e;
    }
    return e;
}

/* a data block after a read command: the token, n bytes, and the CRC16 */
static sd_err_t read_data(sd_t *sd, uint8_t *buf, size_t n)
{
    uint32_t t0 = sd->hal->ms(sd->hal->ctx);
    uint8_t tok;
    do {
        tok = rx1(sd);
    } while (tok == 0xFF && since(sd, t0) <= SD_READ_TIMEOUT_MS);
    if (tok == 0xFF)
        return SD_E_TIMEOUT;
    if (tok != TOKEN_START)
        return (tok & 0xF0u) == 0 ? SD_E_TOKEN : SD_E_CMD;     /* 0000xxxx: a data error token */
    sd->hal->xfer(sd->hal->ctx, 0, buf, n);
    uint8_t c[2];
    sd->hal->xfer(sd->hal->ctx, 0, c, 2);
    if (sd->crc_on && sd_crc16(buf, n) != (uint16_t)(c[0] << 8 | c[1]))
        return SD_E_CRC;
    return SD_OK;
}

/* ---- init ------------------------------------------------------------------------------------------------------- */
void sd_setup(sd_t *sd, const sd_hal_t *hal)
{
    memset(sd, 0, sizeof *sd);
    sd->hal = hal;
}

bool sd_ready(const sd_t *sd) { return sd->type != SD_TYPE_NONE; }

void sd_abort(sd_t *sd) { sd->abort = true; }

static sd_err_t read_reg16(sd_t *sd, uint8_t idx, uint8_t *dst)    /* CSD / CID */
{
    uint8_t r1;
    sd_err_t e = cmd(sd, idx, 0, &r1);
    if (e == SD_OK)
        e = r1_err(r1);
    if (e == SD_OK)
        e = read_data(sd, dst, 16);
    return e;
}

static void parse_csd(sd_t *sd)
{
    const uint8_t *c = sd->csd;
    if ((c[0] >> 6) == 0) {                 /* CSD version 1: SDSC */
        uint32_t bl = c[5] & 0x0Fu;
        uint32_t csize = (uint32_t)(c[6] & 3u) << 10 | (uint32_t)c[7] << 2 | (uint32_t)(c[8] >> 6);
        uint32_t mult = (uint32_t)(c[9] & 3u) << 1 | (uint32_t)(c[10] >> 7);
        uint64_t blocks = (uint64_t)(csize + 1u) << (mult + 2u);
        sd->sectors = (uint32_t)((blocks << bl) >> 9);
    } else if ((c[0] >> 6) == 1) {          /* version 2: SDHC / SDXC */
        uint32_t csize = (uint32_t)(c[7] & 0x3Fu) << 16 | (uint32_t)c[8] << 8 | c[9];
        sd->sectors = (csize + 1u) * 1024u;
    } else {
        sd->sectors = 0;                    /* version 3 (SDUC): not supported */
    }
}

static sd_err_t init_card(sd_t *sd)
{
    const sd_hal_t *h = sd->hal;
    uint8_t r1, r[4];
    sd_err_t e;
    bool v2 = false;

    if (h->present && !h->present(h->ctx))
        return SD_E_NOCARD;
    sd->hz = SD_HZ_INIT;
    h->set_hz(h->ctx, SD_HZ_INIT);
    h->cs(h->ctx, false);
    for (int i = 0; i < 10; i++)            /* 80 clocks with CS and DI high: the card's power-up sequence (74 at least) */
        (void)rx1(sd);

    begin(sd);
    for (int tries = 0;; tries++) {         /* CMD0 with CS low: the card goes (back) to SPI idle */
        e = cmd(sd, CMD0, 0, &r1);
        if (e == SD_OK && r1 == R1_IDLE)
            break;
        if (tries >= 10 || sd->abort) {
            finish(sd);
            return sd->abort ? SD_E_ABORT : SD_E_NOCARD;
        }
        finish(sd);
        begin(sd);
        for (int i = 0; i < 4; i++)
            (void)rx1(sd);
    }
    e = cmd(sd, CMD8, 0x1AAu, &r1);
    if (e != SD_OK)
        goto out;
    if (r1 & R1_ILLEGAL) {                  /* a version 1 card */
        v2 = false;
    } else if (r1 == R1_IDLE) {
        h->xfer(h->ctx, 0, r, 4);           /* R7: the voltage accepted and the check pattern, echoed */
        if ((r[2] & 0x0Fu) != 1u || r[3] != 0xAAu) {
            e = SD_E_UNSUPPORTED;
            goto out;
        }
        v2 = true;
    } else {
        e = r1_err(r1) ? r1_err(r1) : SD_E_CMD;
        goto out;
    }
    {
        uint32_t t0 = h->ms(h->ctx);
        for (;;) {                          /* ACMD41 until the card leaves idle (1 s at most) */
            e = acmd(sd, CMD41, v2 ? 0x40000000u : 0u, &r1);
            if (e != SD_OK && e != SD_E_CMD)
                goto out;
            if (e == SD_OK && r1 == 0)
                break;
            if (e == SD_E_CMD && (r1 & R1_ILLEGAL)) {   /* not an SD card (an MMC): no ACMD41 */
                e = SD_E_UNSUPPORTED;
                goto out;
            }
            if (sd->abort) {
                e = SD_E_ABORT;
                goto out;
            }
            if (since(sd, t0) > SD_INIT_TIMEOUT_MS) {
                e = SD_E_TIMEOUT;
                goto out;
            }
        }
    }
    e = cmd(sd, CMD58, 0, &r1);             /* the OCR: the supply window, and CCS (block addressing) */
    if (e != SD_OK)
        goto out;
    if (r1 != 0) {
        e = r1_err(r1) ? r1_err(r1) : SD_E_CMD;
        goto out;
    }
    h->xfer(h->ctx, 0, r, 4);
    sd->ocr = (uint32_t)r[0] << 24 | (uint32_t)r[1] << 16 | (uint32_t)r[2] << 8 | r[3];
    if (!(sd->ocr & 0x00300000u)) {         /* 3.2..3.4 V: the board's 3.3 V */
        e = SD_E_UNSUPPORTED;
        goto out;
    }
    sd->type = v2 ? ((sd->ocr & 0x40000000u) ? SD_TYPE_SDHC : SD_TYPE_SDSC2) : SD_TYPE_SDSC1;
    e = cmd(sd, CMD59, 1, &r1);             /* CRC on: commands and data are checked from here */
    sd->crc_on = e == SD_OK && r1 == 0;     /* (a card that refuses runs without) */
    if (e != SD_OK && e != SD_E_TIMEOUT)
        goto out;
    if (sd->type != SD_TYPE_SDHC) {         /* byte addressed: the block length 512 */
        e = cmd(sd, CMD16, SD_BLOCK, &r1);
        if (e == SD_OK)
            e = r1_err(r1);
        if (e != SD_OK)
            goto out;
    }
    sd->hz = SD_HZ_MAX;
    h->set_hz(h->ctx, SD_HZ_MAX);
    e = read_reg16(sd, CMD9, sd->csd);
    if (e == SD_OK)
        e = read_reg16(sd, CMD10, sd->cid);
    if (e == SD_OK) {
        parse_csd(sd);
        if (sd->sectors == 0)
            e = SD_E_UNSUPPORTED;
    }
out:
    if (e != SD_OK && sd->crc_on) {         /* failed after CRC went on: off again, so the card goes back to the FM-1's
                                             * driver (which sends no CRCs) as it was found */
        uint8_t r1b;
        (void)cmd(sd, CMD59, 0, &r1b);
        sd->crc_on = false;
    }
    finish(sd);
    return e;
}

sd_err_t sd_init(sd_t *sd)
{
    const sd_hal_t *h = sd->hal;
    memset(sd->cid, 0, sizeof sd->cid);
    memset(sd->csd, 0, sizeof sd->csd);
    sd->type = SD_TYPE_NONE;
    sd->sectors = 0;
    sd->crc_on = false;
    sd_err_t e = init_card(sd);
    if (e != SD_OK) {
        sd->type = SD_TYPE_NONE;
        h->cs(h->ctx, false);
    }
    return fail(sd, e);
}

sd_err_t sd_release(sd_t *sd)
{
    sd_err_t first = SD_OK;
    uint8_t r1;
    if (sd_ready(sd)) {
        begin(sd);
        if (wait_ready(sd, SD_WRITE_TIMEOUT_MS) != SD_OK)
            first = SD_E_TIMEOUT;           /* still busy: the FM-1 will wait for it as for any card */
        else if (sd->crc_on) {
            sd_err_t e = cmd(sd, CMD59, 0, &r1);    /* the FM-1's driver sends no CRCs: as it found the card */
            if (e == SD_OK && r1 != 0)
                e = r1_err(r1);
            if (e != SD_OK)
                first = e;
        }
        sd->crc_on = false;
        finish(sd);
    } else {
        sd->hal->cs(sd->hal->ctx, false);
    }
    sd->type = SD_TYPE_NONE;
    sd->abort = false;
    return first == SD_OK ? SD_OK : fail(sd, first);
}

/* ---- recovery from a supply dip (issue #6) ---------------------------------------------------------------------- */
/* worth a recovery: what a card reset or a garbled bus looks like, not a pulled card, an abort or a caller's mistake */
static bool recoverable(sd_err_t e)
{
    return e == SD_E_TIMEOUT || e == SD_E_CRC || e == SD_E_CMD || e == SD_E_TOKEN || e == SD_E_WRITE;
}

/* wait for the supply (clocking with CS high, so the time also passes in the host tests' model), then the card again:
 * true if it is the same card, ready */
static bool recover(sd_t *sd, const uint8_t cid[16], uint32_t sectors, bool *other)
{
    const sd_hal_t *h = sd->hal;
    h->cs(h->ctx, false);
    uint32_t t0 = h->ms(h->ctx);
    while (since(sd, t0) < SD_RECOVER_MS && !sd->abort)
        (void)rx1(sd);
    if (sd->abort || (h->present && !h->present(h->ctx)))
        return false;
    begin(sd);                              /* a card that reset lets DO go; one still holding it low is busy (stuck),
                                             * not reset: an init would change nothing, and leave it closed */
    bool busy = rx1(sd) != 0xFFu;
    finish(sd);
    if (busy)
        return false;
    sd->n_recoveries++;
    if (sd_init(sd) != SD_OK)
        return false;
    if (memcmp(cid, sd->cid, sizeof sd->cid) || sectors != sd->sectors) {   /* another card: nothing of ours to finish */
        (void)sd_release(sd);               /* not ours: its CRC checking off again, then nothing is open */
        *other = true;                      /* and no more tries */
        return false;
    }
    return true;
}

/* recover, as many times as this call has left (a dip longer than one wait): true once the card is back */
static bool recover_tries(sd_t *sd, unsigned *used)
{
    uint8_t cid[16];                        /* the card we had (a failed init clears sd's copy) */
    memcpy(cid, sd->cid, sizeof cid);
    uint32_t sectors = sd->sectors;
    if (!sd_ready(sd))
        return false;
    while (*used < SD_RECOVER_TRIES && !sd->abort) {
        (*used)++;
        bool other = false;
        if (recover(sd, cid, sectors, &other))
            return true;
        if (other)
            return false;
        if (sd_ready(sd) || (sd->hal->present && !sd->hal->present(sd->hal->ctx)))
            return false;                   /* (still ready: stuck busy, not reset; or the card was pulled) */
    }
    return false;
}

/* ---- reads ------------------------------------------------------------------------------------------------------ */
static uint32_t addr(const sd_t *sd, uint32_t sector) { return sd->type == SD_TYPE_SDHC ? sector : sector * SD_BLOCK; }

/* up to count blocks from sector, in one CMD17 / CMD18; *done = the blocks received good (also on an error) */
static sd_err_t read_run(sd_t *sd, uint32_t sector, uint8_t *buf, uint32_t count, uint32_t *done)
{
    uint8_t r1;
    sd_err_t e;
    *done = 0;
    begin(sd);
    e = cmd(sd, count == 1 ? CMD17 : CMD18, addr(sd, sector), &r1);
    if (e == SD_OK)
        e = r1_err(r1);
    if (e != SD_OK) {
        finish(sd);
        return e;
    }
    while (*done < count) {
        e = read_data(sd, buf + *done * SD_BLOCK, SD_BLOCK);
        if (e != SD_OK)
            break;
        (*done)++;
        if (*done < count && sd->abort) {
            e = SD_E_ABORT;
            break;
        }
    }
    if (count > 1) {                        /* a stream ends with CMD12, whether it got to its end or not */
        uint8_t r1b;
        sd_err_t e2 = cmd(sd, CMD12, 0, &r1b);
        if (e2 == SD_OK)
            e2 = wait_ready(sd, SD_WRITE_TIMEOUT_MS);
        if (e == SD_OK)
            e = e2;
    }
    finish(sd);
    return e;
}

sd_err_t sd_read(sd_t *sd, uint32_t sector, uint8_t *buf, uint32_t count)
{
    if (!sd_ready(sd))
        return SD_E_NOINIT;
    if (sector > sd->sectors || count > sd->sectors - sector)
        return fail(sd, SD_E_RANGE);
    unsigned retries = 0, recoveries = 0;
    while (count) {
        uint32_t done;
        sd_err_t e = read_run(sd, sector, buf, count, &done);
        sd->n_reads += done;
        sector += done;
        buf += done * SD_BLOCK;
        count -= done;
        if (e == SD_OK)
            continue;
        if (e == SD_E_ABORT)
            return e;
        if ((e == SD_E_CRC || e == SD_E_TOKEN) && retries < SD_RETRIES) {
            retries++;                      /* the block again (a stream restarts at the bad block) */
            sd->n_crc_retries++;
            continue;
        }
        if (recoverable(e) && recover_tries(sd, &recoveries)) {
            retries = 0;                    /* a supply dip may have reset the card: waited, init, from this block on */
            continue;
        }
        return fail(sd, e);
    }
    return SD_OK;
}

/* ---- writes ----------------------------------------------------------------------------------------------------- */
/* one block after its start token: data, CRC16, the card's data response, then its busy */
static sd_err_t write_data(sd_t *sd, uint8_t token, const uint8_t *buf)
{
    uint8_t c[2], resp = 0xFF;
    uint16_t crc = sd_crc16(buf, SD_BLOCK);
    c[0] = (uint8_t)(crc >> 8);
    c[1] = (uint8_t)crc;
    tx_bytes(sd, &token, 1);
    tx_bytes(sd, buf, SD_BLOCK);
    tx_bytes(sd, c, 2);
    for (unsigned i = 0; i < SD_NCR; i++) { /* the data response: xxx0sss1 */
        resp = rx1(sd);
        if ((resp & 0x11u) == 0x01u)
            break;
    }
    if ((resp & 0x11u) != 0x01u)
        return SD_E_TIMEOUT;
    switch ((resp >> 1) & 7u) {
    case 2:
        break;                              /* accepted */
    case 5:
        return SD_E_CRC;
    default:
        return SD_E_WRITE;                  /* 6 (write error) or anything else */
    }
    return wait_ready(sd, SD_WRITE_TIMEOUT_MS);   /* the card programs the block: busy */
}

/* the end of CMD25: the stop token and the card's busy */
static sd_err_t stop_tran(sd_t *sd)
{
    uint8_t t = TOKEN_STOP_TRAN;
    tx_bytes(sd, &t, 1);
    (void)rx1(sd);                          /* (one byte before busy shows) */
    return wait_ready(sd, SD_WRITE_TIMEOUT_MS);
}

/* an error response in the middle of CMD25: CMD12 ends it (spec 7.2.4) */
static void abort_multi(sd_t *sd)
{
    uint8_t r1;
    (void)wait_ready(sd, SD_WRITE_TIMEOUT_MS);
    if (cmd(sd, CMD12, 0, &r1) == SD_OK)
        (void)wait_ready(sd, SD_WRITE_TIMEOUT_MS);
}

static sd_err_t status_in(sd_t *sd, uint16_t *r2)     /* CMD13 with CS already low */
{
    uint8_t r1;
    sd_err_t e = cmd(sd, CMD13, 0, &r1);
    if (e != SD_OK)
        return e;
    *r2 = (uint16_t)(r1 << 8 | rx1(sd));
    return SD_OK;
}

static sd_err_t write_run(sd_t *sd, uint32_t sector, const uint8_t *buf, uint32_t count, uint32_t *done)
{
    uint8_t r1;
    sd_err_t e;
    *done = 0;
    begin(sd);
    if (count > 1) {                        /* ACMD23: erase the blocks first (a hint: the card may refuse) */
        e = acmd(sd, CMD23, count, &r1);
        (void)e;
        if (wait_ready(sd, SD_BUSY_TIMEOUT_MS) != SD_OK) {
            finish(sd);
            return SD_E_TIMEOUT;
        }
    }
    e = cmd(sd, count == 1 ? CMD24 : CMD25, addr(sd, sector), &r1);
    if (e == SD_OK)
        e = r1_err(r1);
    if (e != SD_OK) {
        finish(sd);
        return e;
    }
    while (*done < count) {
        if (*done > 0 && sd->abort) {       /* a hand-back: end the stream at a block boundary */
            e = SD_E_ABORT;
            break;
        }
        e = write_data(sd, count == 1 ? TOKEN_START : TOKEN_START_MULTI, buf + *done * SD_BLOCK);
        if (e != SD_OK) {
            if (count > 1 && (e == SD_E_CRC || e == SD_E_WRITE))
                abort_multi(sd);            /* (the card is waiting for the next block: CMD12) */
            break;
        }
        (*done)++;
    }
    if (count > 1 && (e == SD_OK || e == SD_E_ABORT || e == SD_E_TIMEOUT)) {
        sd_err_t e2 = stop_tran(sd);        /* never leave the card in a multi block write */
        if (e == SD_OK)
            e = e2;
    }
    if (e == SD_OK || e == SD_E_ABORT) {    /* the card's status after the writes: a write error shows there */
        uint16_t st = 0;
        sd_err_t e3 = status_in(sd, &st);
        if (e3 != SD_OK || st != 0)
            e = e3 != SD_OK ? e3 : SD_E_WRITE;
    }
    finish(sd);
    return e;
}

sd_err_t sd_write(sd_t *sd, uint32_t sector, const uint8_t *buf, uint32_t count)
{
    if (!sd_ready(sd))
        return SD_E_NOINIT;
    if (sector > sd->sectors || count > sd->sectors - sector)
        return fail(sd, SD_E_RANGE);
    unsigned retries = 0, recoveries = 0;
    while (count) {
        uint32_t done;
        sd_err_t e = write_run(sd, sector, buf, count, &done);
        sd->n_writes += done;
        if (e == SD_OK || e == SD_E_ABORT) {   /* confirmed by the card's final status: these blocks are written */
            sector += done;
            buf += done * SD_BLOCK;
            count -= done;
            if (e == SD_OK)
                continue;
            return e;
        }
        /* Any other error leaves the whole run unconfirmed: a card that lost its supply while busy answers 0xFF,
         * which wait_ready takes for "done", so blocks counted as sent may not be programmed (issue #7). Keep
         * sector, buffer and count, and replay the run from its first block after the recovery. */
        if (e == SD_E_CRC && retries < SD_RETRIES) {
            retries++;
            sd->n_crc_retries++;
            continue;
        }
        if (recoverable(e) && recover_tries(sd, &recoveries)) {
            retries = 0;                    /* a supply dip may have reset the card: waited, init, rewrite from this block */
            continue;
        }
        return fail(sd, e);
    }
    return SD_OK;
}

sd_err_t sd_status(sd_t *sd, uint16_t *r2)
{
    if (!sd_ready(sd))
        return SD_E_NOINIT;
    begin(sd);
    sd_err_t e = status_in(sd, r2);
    finish(sd);
    return fail(sd, e);
}

const char *sd_err_str(sd_err_t e)
{
    static const char *const s[] = {"ok",           "no card",     "not initialised", "timeout",  "CRC error",
                                    "bad response", "unsupported", "data error",      "write error", "out of range",
                                    "aborted"};
    return (unsigned)e < sizeof s / sizeof s[0] ? s[e] : "?";
}

const char *sd_type_str(sd_type_t t)
{
    switch (t) {
    case SD_TYPE_SDSC1:
        return "SDSC v1";
    case SD_TYPE_SDSC2:
        return "SDSC v2";
    case SD_TYPE_SDHC:
        return "SDHC/SDXC";
    default:
        return "none";
    }
}
