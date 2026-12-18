#include "sdmodel.h"

#include <string.h>

static void q_clear(sdmodel_t *m) { m->out_n = m->out_pos = 0; }
static void q_put(sdmodel_t *m, uint8_t b)
{
    if (m->out_n < sizeof m->out)
        m->out[m->out_n++] = b;
}

static uint32_t sector_of(const sdmodel_t *m, uint32_t arg, bool *ok)
{
    uint32_t s = m->kind == MODEL_SDHC ? arg : arg / 512u;
    *ok = (m->kind == MODEL_SDHC || arg % 512u == 0) && s < m->sectors;
    return s;
}

/* a data block the way a read sends it: a gap byte, the token, 512 bytes, CRC16 */
static void q_block(sdmodel_t *m, uint32_t sector)
{
    q_put(m, 0xFF);
    if (m->read_no_token)
        return;
    if (m->read_err_token) {
        m->read_err_token--;
        q_put(m, 0x01);                     /* "error" data error token */
        return;
    }
    q_put(m, 0xFE);
    const uint8_t *d = m->img + (size_t)sector * 512u;
    for (int i = 0; i < 512; i++)
        q_put(m, d[i]);
    uint16_t crc = sd_crc16(d, 512);
    if (m->bad_read_crc) {
        m->bad_read_crc--;
        crc ^= 0x0101u;
    }
    q_put(m, (uint8_t)(crc >> 8));
    q_put(m, (uint8_t)crc);
    m->blocks_read++;
}

static void q_reg(sdmodel_t *m, const uint8_t *r)
{
    q_put(m, 0xFF);
    q_put(m, 0xFE);
    for (int i = 0; i < 16; i++)
        q_put(m, r[i]);
    uint16_t crc = sd_crc16(r, 16);
    q_put(m, (uint8_t)(crc >> 8));
    q_put(m, (uint8_t)crc);
}

static void make_csd(const sdmodel_t *m, uint8_t *c)
{
    memset(c, 0, 16);
    if (m->kind == MODEL_SDHC) {
        uint32_t cs = m->sectors / 1024u - 1u;
        c[0] = 0x40;
        c[5] = 0x09;
        c[7] = (uint8_t)(cs >> 16);
        c[8] = (uint8_t)(cs >> 8);
        c[9] = (uint8_t)cs;
    } else {
        uint32_t cs = (m->sectors >> 9) - 1u;   /* blocks = (C_SIZE + 1) << (7 + 2), of 512 bytes */
        c[0] = 0x00;
        c[5] = 0x09;
        c[6] = (uint8_t)(cs >> 10 & 3u);
        c[7] = (uint8_t)(cs >> 2);
        c[8] = (uint8_t)(cs << 6);
        c[9] = 0x03;                         /* C_SIZE_MULT = 7: bits 49..47 = 111 (c[9] & 3 = 3, c[10] >> 7 = 1) */
        c[10] = 0x80;
    }
    c[15] = 1;
}

static void exec(sdmodel_t *m)
{
    uint8_t idx = m->frame[0] & 0x3Fu;
    uint32_t arg = (uint32_t)m->frame[1] << 24 | (uint32_t)m->frame[2] << 16 | (uint32_t)m->frame[3] << 8 | m->frame[4];
    bool was_app = m->app;
    m->app = false;
    if (m->hz > m->hz_max)
        m->hz_max = m->hz;
    if (m->ncmds < sizeof m->cmds)
        m->cmds[m->ncmds++] = (uint8_t)((was_app ? 0x80u : 0u) | idx);
    if (idx == 12)
        m->cmd12s++;
    if (m->no_response)
        return;
    bool needcrc = idx == 0 || idx == 8 || m->crc_on;
    uint8_t r1 = m->idle ? 0x01u : 0x00u;
    q_clear(m);
    if ((needcrc && m->frame[5] != sd_crc7(m->frame, 5)) || !(m->frame[5] & 1u)) {
        m->crc_cmd_errors++;
        q_put(m, 0xFF);
        q_put(m, (uint8_t)(r1 | 0x08u));
        return;
    }
    if (idx == 12) {                         /* ends a stream or a multi block write */
        m->streaming = false;
        m->in_multi_write = false;
        m->multi_err = false;
        q_put(m, 0xFF);                      /* the stuff byte */
        q_put(m, r1);
        m->busy_after = 20;
        return;
    }
    q_put(m, 0xFF);
    bool ok;
    uint32_t s;
    if (was_app) {
        switch (idx) {
        case 41:
            if (m->hz_at_acmd41 == 0)
                m->hz_at_acmd41 = m->hz;
            if (!m->never_ready && ++m->acmd41_polls >= m->acmd41_needed)
                m->idle = false;
            q_put(m, m->idle ? 0x01 : 0x00);
            return;
        case 23:
            q_put(m, r1);
            return;
        default:
            q_put(m, (uint8_t)(r1 | 0x04u));
            return;
        }
    }
    switch (idx) {
    case 0:
        if (m->hz_at_cmd0 == 0)
            m->hz_at_cmd0 = m->hz;
        m->idle = true;
        m->crc_on = false;
        m->streaming = m->in_multi_write = m->w_single = m->multi_err = false;
        m->acmd41_polls = 0;
        if (!m->status_sticky)
            m->status_lo = 0;               /* a transient fault goes with a reset */
        q_put(m, 0x01);
        break;
    case 8:
        if (m->kind == MODEL_SDSC1) {
            q_put(m, 0x05);
        } else {
            q_put(m, 0x01);
            q_put(m, 0x00);
            q_put(m, 0x00);
            q_put(m, (uint8_t)(arg >> 8) & 0x0F);
            q_put(m, (uint8_t)arg);
        }
        break;
    case 55:
        m->app = true;
        q_put(m, r1);
        break;
    case 58:
        q_put(m, r1);
        {
            uint32_t ocr = 0x00FF8000u | (m->idle ? 0u : 0x80000000u) | (m->kind == MODEL_SDHC && !m->idle ? 0x40000000u : 0u);
            q_put(m, (uint8_t)(ocr >> 24));
            q_put(m, (uint8_t)(ocr >> 16));
            q_put(m, (uint8_t)(ocr >> 8));
            q_put(m, (uint8_t)ocr);
        }
        break;
    case 59:
        m->crc_on = arg & 1u;
        q_put(m, r1);
        break;
    case 16:
        m->blocklen = arg;
        q_put(m, arg == 512u && !m->fail_cmd16 ? r1 : (uint8_t)(r1 | 0x40u));
        break;
    case 9:
    case 10: {
        uint8_t reg[16];
        if (idx == 9) {
            make_csd(m, reg);
        } else {
            memset(reg, 0, 16);
            memcpy(reg, "MODELSD", 7);
            reg[8] = m->cid_serial;     /* another card, same size */
            reg[15] = 1;
        }
        q_put(m, r1);
        q_reg(m, reg);
        break;
    }
    case 13:
        q_put(m, r1);
        q_put(m, m->status_lo);
        break;
    case 17:
    case 18:
        s = sector_of(m, arg, &ok);
        if (!ok) {
            q_put(m, (uint8_t)(r1 | 0x40u));
            break;
        }
        q_put(m, r1);
        q_block(m, s);
        if (idx == 18) {
            m->streaming = true;
            m->cur = s + 1u;
        }
        break;
    case 24:
    case 25:
        s = sector_of(m, arg, &ok);
        if (!ok) {
            q_put(m, (uint8_t)(r1 | 0x40u));
            break;
        }
        q_put(m, r1);
        m->cur = s;
        m->w_data = false;
        if (idx == 24)
            m->w_single = true;
        else
            m->in_multi_write = true;
        break;
    default:
        q_put(m, (uint8_t)(r1 | 0x04u));
        break;
    }
}

static void finish_block(sdmodel_t *m)
{
    uint8_t resp;
    uint16_t got = (uint16_t)(m->wbuf[512] << 8 | m->wbuf[513]);
    m->w_data = false;
    q_clear(m);
    if (m->write_resp_crc) {
        m->write_resp_crc--;
        resp = 0xEB;
    } else if (m->crc_on && got != sd_crc16(m->wbuf, 512)) {
        m->crc_data_errors++;
        resp = 0xEB;
    } else if (m->write_resp_err) {
        m->write_resp_err--;
        resp = 0xED;
        m->status_lo |= 0x02;
    } else {
        if (m->blocks_written + 1 != m->brownout_at)    /* a dip in the busy period: this block is not programmed */
            memcpy(m->img + (size_t)m->cur * 512u, m->wbuf, 512);
        m->cur++;
        m->blocks_written++;
        if (m->write_crc_period && m->blocks_written % m->write_crc_period == 0)
            m->write_resp_crc = 1;
        resp = 0xE5;
    }
    if (resp != 0xE5 && m->in_multi_write)
        m->multi_err = true;
    if (m->w_single)
        m->w_single = false;
    q_put(m, resp);
    m->busy_after = m->stuck_busy ? 0x7FFFFFFFu : (m->write_busy_bytes ? m->write_busy_bytes : 3000u);
    if (m->in_multi_write && !m->multi_err && m->cur >= m->sectors)
        m->in_multi_write = false;
}

/* the supply came back: a card just powered up */
static void power_up(sdmodel_t *m)
{
    m->idle = true;
    m->crc_on = m->app = m->in_multi_write = m->streaming = m->w_single = m->w_data = m->multi_err = false;
    m->acmd41_polls = 0;
    m->blocklen = 512;
    m->frame_n = 0;
    m->busy = m->busy_after = 0;
    m->status_lo = 0;
    q_clear(m);
}

static uint8_t step(sdmodel_t *m, uint8_t in)
{
    uint8_t o = 0xFF;
    if (m->brownout_at && m->blocks_written >= m->brownout_at &&
        m->busy == 2900) {   /* the dip: 100 bytes into the busy after the block */
        m->brownout_at = 0;
        m->brownouts++;
        m->dead_until_ns = m->now_ns + (uint64_t)m->dead_ms * 1000000ull;
        power_up(m);
    }
    if (m->now_ns < m->dead_until_ns)
        return 0xFF;                         /* unpowered: nothing heard, nothing driven */
    if (m->out_pos >= m->out_n && m->busy_after && !m->busy) {
        m->busy = m->busy_after;
        m->busy_after = 0;
    }
    if (m->busy) {
        if (m->busy != 0x7FFFFFFFu)
            m->busy--;
        o = 0x00;
    } else {
        if (m->out_pos >= m->out_n && m->streaming && !m->frame_n) {
            q_clear(m);
            if (m->cur < m->sectors)
                q_block(m, m->cur++);
            else
                m->streaming = false;
        }
        if (m->out_pos < m->out_n)
            o = m->out[m->out_pos++];
    }
    if (m->w_data) {
        m->wbuf[m->w_n++] = in;
        if (m->w_n == 514)
            finish_block(m);
        return o;
    }
    if (m->frame_n) {
        m->frame[m->frame_n++] = in;
        if (m->frame_n == 6) {
            m->frame_n = 0;
            exec(m);
        }
        return o;
    }
    if ((m->w_single || m->in_multi_write) && !m->multi_err) {
        if ((in == 0xFE && m->w_single) || (in == 0xFC && m->in_multi_write)) {
            m->w_data = true;
            m->w_n = 0;
            return o;
        }
        if (in == 0xFD && m->in_multi_write) {
            m->stop_tokens++;
            m->in_multi_write = false;
            m->busy_after = m->stuck_busy ? 0x7FFFFFFFu : 40u;
            return o;
        }
    }
    if ((in & 0xC0u) == 0x40u) {
        m->frame[0] = in;
        m->frame_n = 1;
    }
    return o;
}

static void h_cs(void *c, bool sel)
{
    sdmodel_t *m = c;
    if (sel == m->cs)
        return;
    m->cs = sel;
    if (!sel) {                              /* deselected: what was being said or sent is dropped (a transfer stays open) */
        m->frame_n = 0;
        m->w_data = false;
        q_clear(m);
        m->busy = m->busy;                   /* (a card keeps programming) */
    }
}

static void h_xfer(void *c, const uint8_t *tx, uint8_t *rx, size_t n)
{
    sdmodel_t *m = c;
    for (size_t i = 0; i < n; i++) {
        uint8_t in = tx ? tx[i] : 0xFF, o = 0xFF;
        m->now_ns += 8000000000ull / (m->hz ? m->hz : 400000u);
        if (m->present && m->cs)
            o = step(m, in);
        if (rx)
            rx[i] = o;
    }
}

static void h_hz(void *c, uint32_t hz) { ((sdmodel_t *)c)->hz = hz; }
static uint32_t h_ms(void *c) { return (uint32_t)(((sdmodel_t *)c)->now_ns / 1000000ull); }
static bool h_present(void *c) { return ((sdmodel_t *)c)->present; }

sd_hal_t sdmodel_hal(sdmodel_t *m)
{
    sd_hal_t h = {h_cs, h_xfer, h_hz, h_ms, h_present, m};
    return h;
}

void sdmodel_init(sdmodel_t *m, model_kind_t kind, uint32_t sectors, uint8_t *img)
{
    memset(m, 0, sizeof *m);
    m->kind = kind;
    m->present = true;
    m->sectors = sectors;
    m->img = img;
    m->idle = true;
    m->acmd41_needed = 3;
    m->hz = 400000u;
    m->blocklen = 512;
}

bool sdmodel_open_transfer(const sdmodel_t *m) { return m->streaming || m->in_multi_write || m->w_single; }

unsigned sdmodel_count(const sdmodel_t *m, uint8_t cmd)
{
    unsigned n = 0;
    for (unsigned i = 0; i < m->ncmds; i++)
        n += m->cmds[i] == cmd;
    return n;
}
