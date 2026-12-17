#include "fmx_client.h"

#include <stddef.h>
#include <string.h>

/* The panel's clock while the RP2354 may own the panel (issue #6): the FM-1's ordinary LCD writes then go through the
 * RP2354's receiver, which can't follow the panel's 60 MHz, so the clock stays slow from fmx_display(on) until a status
 * confirms the panel is back (FMX_ST_DISPLAY and FMX_ST_BUSY clear after fmx_display(off)). One addon per firmware (the
 * client already keeps its buffers in statics). */
static bool panel_slow;                 /* the clock is held slow */
static bool panel_want;                 /* the panel was last asked for: true = the RP2354's */

/* a command and its data, at the slow clock the RP2354 can follow (then the panel's again, unless it is held) */
static void op(const fmx_io_t *io, uint8_t code, const uint8_t *args, unsigned n)
{
    io->slow(io->ctx, true);
    io->cmd(io->ctx, code);
    if (n)
        io->data(io->ctx, args, n);
    if (!panel_slow)
        io->slow(io->ctx, false);
}

/* a status says where the panel is: let the clock go fast once it is confirmed back */
static void panel_seen(const fmx_io_t *io, unsigned state)
{
    if (panel_slow && !panel_want && !(state & (FMX_ST_DISPLAY | FMX_ST_BUSY))) {
        panel_slow = false;
        io->slow(io->ctx, false);
    }
}

bool fmx_display_held(void) { return panel_slow; }

/* the read after an op: the sync byte, then n bytes into p. false if the sync didn't come (no addon, or no reply) */
static bool reply(const fmx_io_t *io, void *p, unsigned n)
{
    static uint8_t buf[1 + sizeof(fmx_audio_t)];
    if (n + 1u > sizeof buf)
        return false;
    io->delay_us(io->ctx, FMX_READ_DELAY_US);
    io->read(io->ctx, buf, n + 1u);
    if (buf[0] != FMX_SYNC)
        return false;
    memcpy(p, buf + 1, n);
    return true;
}

/* An op that only asks (ID, FS_STATUS: asking again changes nothing), asked up to FMX_ASK_TRIES times. A missed
 * read leaves the addon's reply armed for the next selection until FMX_REPLY_TIMEOUT_MS, so each retry waits that out
 * first (otherwise the retry's own op could be taken for the old reply's read). */
static bool ask(const fmx_io_t *io, const uint8_t *cmd, unsigned n, void *p, unsigned len)
{
    for (unsigned i = 0; i < FMX_ASK_TRIES; i++) {
        if (i)
            io->delay_us(io->ctx, (FMX_REPLY_TIMEOUT_MS + 1u) * 1000u);
        op(io, cmd[0], cmd + 1, n);
        if (reply(io, p, len))
            return true;
    }
    return false;
}

bool fmx_id(const fmx_io_t *io, fmx_id_t *id)
{
    static const uint8_t c[1] = {FMX_OP_ID};
    fmx_id_t t;
    if (!ask(io, c, 0, &t, sizeof t) || t.magic != FMX_MAGIC || t.proto != FMX_PROTO_VERSION)
        return false;
    panel_seen(io, t.state);
    if (id)
        *id = t;
    return true;
}

bool fmx_open(const fmx_io_t *io, fmx_id_t *id)
{
    panel_want = false;                 /* (a fresh knock asks for nothing: a lapsed lease gave the panel back) */
    op(io, 0x00, (const uint8_t *)FMX_KNOCK, 4);   /* the panel's NOP: what follows is data it ignores */
    return fmx_id(io, id);
}

void fmx_mic_start(const fmx_io_t *io, unsigned gain)
{
    uint8_t g = (uint8_t)(gain > 8u ? 8u : gain);
    op(io, FMX_OP_MIC_START, &g, 1);
}

void fmx_mic_stop(const fmx_io_t *io) { op(io, FMX_OP_MIC_STOP, 0, 0); }

void fmx_keepalive(const fmx_io_t *io) { op(io, FMX_OP_KEEPALIVE, 0, 0); }

int fmx_read_audio(const fmx_io_t *io, fmx_audio_t *a, unsigned max)
{
    if (max < 1u || max > FMX_AUDIO_MAX)
        return -1;
    uint8_t m[2] = {(uint8_t)max, (uint8_t)(max >> 8)};
    op(io, FMX_OP_MIC_READ, m, 2);
    if (!reply(io, a, sizeof a->h + 2u * max))
        return -1;
    return a->h.count <= max ? (int)a->h.count : -1;
}

void fmx_led(const fmx_io_t *io, unsigned mode)
{
    uint8_t m = (uint8_t)mode;
    op(io, FMX_OP_LED, &m, 1);
}

void fmx_display(const fmx_io_t *io, bool on)
{
    uint8_t v = on;
    panel_want = on;
    panel_slow = true;                  /* (before the op: it stays slow after it, and through the hand-back) */
    op(io, FMX_OP_DISPLAY, &v, 1);
}

void fmx_fill(const fmx_io_t *io, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t c)
{
    uint8_t a[10] = {(uint8_t)x0, (uint8_t)(x0 >> 8), (uint8_t)y0, (uint8_t)(y0 >> 8), (uint8_t)x1, (uint8_t)(x1 >> 8),
                     (uint8_t)y1, (uint8_t)(y1 >> 8), (uint8_t)c, (uint8_t)(c >> 8)};
    op(io, FMX_OP_FILL, a, sizeof a);
}

bool fmx_display_wait(const fmx_io_t *io, bool on, unsigned timeout_ms)
{
    fmx_id_t id;
    for (unsigned t = 0;; t += FMX_CARD_POLL_MS) {
        if (fmx_id(io, &id) && !!(id.state & FMX_ST_DISPLAY) == on && !(id.state & FMX_ST_BUSY))
            return true;
        if (t >= timeout_ms)
            return false;
        io->delay_us(io->ctx, FMX_CARD_POLL_MS * 1000u);
    }
}

void fmx_card(const fmx_io_t *io, bool on)
{
    uint8_t v = on;
    op(io, FMX_OP_CARD, &v, 1);
}

bool fmx_card_wait(const fmx_io_t *io, unsigned timeout_ms)
{
    fmx_id_t id;
    for (unsigned t = 0;; t += FMX_CARD_POLL_MS) {
        if (fmx_id(io, &id) && !(id.state & FMX_ST_CARD))
            return true;
        if (t >= timeout_ms)
            return false;
        io->delay_us(io->ctx, FMX_CARD_POLL_MS * 1000u);
    }
}

/* ---- storage and PSRAM ----------------------------------------------------------------------------------------- */
bool fmx_fs_status(const fmx_io_t *io, fmx_fs_status_t *s)
{
    uint8_t c[1u + FMX_FS_ARGS] = {FMX_OP_FS, FMX_FS_STATUS};
    return ask(io, c, FMX_FS_ARGS, s, sizeof *s);
}

int fmx_fs_wait(const fmx_io_t *io, fmx_fs_status_t *out, unsigned timeout_ms)
{
    fmx_fs_status_t s;
    for (unsigned t = 0;; t += FMX_FS_POLL_MS) {
        if (!fmx_fs_status(io, &s))
            return FMX_E_NO_ANSWER;
        if (s.state != FMX_JOB_BUSY) {
            if (out)
                *out = s;
            return s.state == FMX_JOB_ERROR ? (s.err ? s.err : FMX_E_IO) : 0;
        }
        if (t >= timeout_ms)
            return FMX_E_TIMEOUT;
        io->delay_us(io->ctx, FMX_FS_POLL_MS * 1000u);
    }
}

int fmx_fs_card_wait(const fmx_io_t *io, unsigned timeout_ms)
{
    fmx_fs_status_t s;
    for (unsigned t = 0;; t += FMX_FS_POLL_MS) {
        if (!fmx_fs_status(io, &s))
            return FMX_E_NO_ANSWER;
        if (s.card == FMX_CARD_FATFS)
            return 0;
        if (s.card == FMX_CARD_USB)
            return FMX_E_USB;
        if (t >= timeout_ms)
            return s.card == FMX_CARD_FM1 ? FMX_E_NOT_OURS : FMX_E_NO_CARD;
        io->delay_us(io->ctx, FMX_FS_POLL_MS * 1000u);
    }
}

/* a command block: the sub-command, its path (cut short: FMX_E_ARG) */
static bool fs_cmd(fmx_fs_cmd_t *c, unsigned cmd, const char *path)
{
    memset(c, 0, sizeof *c);
    c->cmd = (uint8_t)cmd;
    if (path) {
        size_t n = strlen(path);
        if (n >= FMX_PATH_MAX)
            return false;
        memcpy(c->path, path, n);
    }
    return true;
}

/* send it, and ask whether it was taken: 0 (the job runs), or why not */
static int fs_start(const fmx_io_t *io, const fmx_fs_cmd_t *c)
{
    fmx_fs_status_t s;
    op(io, FMX_OP_FS, (const uint8_t *)c, sizeof *c);
    if (!fmx_fs_status(io, &s))
        return FMX_E_NO_ANSWER;
    return s.rej;
}

static int fs_run(const fmx_io_t *io, const fmx_fs_cmd_t *c, fmx_fs_status_t *s, unsigned timeout_ms)
{
    int e = fs_start(io, c);
    return e ? e : fmx_fs_wait(io, s, timeout_ms);
}

int fmx_fs_list(const fmx_io_t *io, const char *path, unsigned *entries, unsigned timeout_ms)
{
    fmx_fs_cmd_t c;
    fmx_fs_status_t s;
    if (!fs_cmd(&c, FMX_FS_LIST, path))
        return FMX_E_ARG;
    int e = fs_run(io, &c, &s, timeout_ms);
    if (!e && entries)
        *entries = s.entries;
    return e;
}

int fmx_fs_list_read(const fmx_io_t *io, unsigned first, fmx_fs_entry_t *out, unsigned max, unsigned *n)
{
    static fmx_fs_page_t pg;
    unsigned got = 0;
    while (got < max) {
        fmx_fs_cmd_t c;
        unsigned want = max - got < FMX_LIST_PAGE ? max - got : FMX_LIST_PAGE;
        fs_cmd(&c, FMX_FS_LIST_READ, 0);
        c.a = first + got;
        c.n = (uint16_t)want;
        op(io, FMX_OP_FS, (const uint8_t *)&c, sizeof c);
        if (!reply(io, &pg, offsetof(fmx_fs_page_t, e) + want * sizeof pg.e[0]))
            return FMX_E_NO_ANSWER;
        if (pg.err)
            return pg.err;
        if (pg.count > want)
            return FMX_E_IO;
        memcpy(out + got, pg.e, pg.count * sizeof pg.e[0]);
        got += pg.count;
        if (pg.count < want)
            break;                                      /* (the end of the listing) */
    }
    if (n)
        *n = got;
    return 0;
}

int fmx_fs_load(const fmx_io_t *io, const char *path, uint32_t max_bytes, uint32_t *handle, uint32_t *size, unsigned timeout_ms)
{
    fmx_fs_cmd_t c;
    fmx_fs_status_t s;
    if (!fs_cmd(&c, FMX_FS_LOAD, path))
        return FMX_E_ARG;
    c.a = max_bytes;
    int e = fs_run(io, &c, &s, timeout_ms);
    if (!e) {
        if (handle)
            *handle = s.handle;
        if (size)
            *size = s.size;
    }
    return e;
}

int fmx_fs_save(const fmx_io_t *io, const char *path, uint32_t handle, uint32_t len, unsigned timeout_ms)
{
    fmx_fs_cmd_t c;
    if (!fs_cmd(&c, FMX_FS_SAVE, path))
        return FMX_E_ARG;
    c.a = handle;
    c.b = len;
    return fs_run(io, &c, 0, timeout_ms);
}

int fmx_mem_read(const fmx_io_t *io, uint32_t addr, void *dst, uint32_t len)
{
    static fmx_fs_mem_t m;
    uint8_t *d = dst;
    while (len) {
        fmx_fs_cmd_t c;
        unsigned n = len < FMX_MEM_MAX ? len : FMX_MEM_MAX;
        fs_cmd(&c, FMX_FS_MEM_READ, 0);
        c.a = addr;
        c.n = (uint16_t)n;
        op(io, FMX_OP_FS, (const uint8_t *)&c, sizeof c);
        if (!reply(io, &m, offsetof(fmx_fs_mem_t, data) + n))
            return FMX_E_NO_ANSWER;
        if (m.err)
            return m.err;
        if (m.len != n)
            return FMX_E_IO;
        memcpy(d, m.data, n);
        d += n;
        addr += n;
        len -= n;
    }
    return 0;
}

int fmx_mem_write(const fmx_io_t *io, uint32_t addr, const void *src, uint32_t len)
{
    static fmx_mem_wr_t w;
    fmx_fs_status_t s;
    const uint8_t *p = src;
    /* a job can only start from the FM-1, so one that isn't busy now can't turn up while the blocks go out: each block's
     * result (the status's rej) is then the same for all of them or worse for the later ones, and the last one's is enough */
    if (!fmx_fs_status(io, &s))
        return FMX_E_NO_ANSWER;
    if (s.state == FMX_JOB_BUSY)
        return FMX_E_BUSY;
    while (len) {
        unsigned n = len < FMX_MEM_WR_MAX ? len : FMX_MEM_WR_MAX;
        memset(&w, 0, sizeof w);
        w.addr = addr;
        w.len = (uint16_t)n;
        memcpy(w.data, p, n);
        op(io, FMX_OP_MEM_WRITE, (const uint8_t *)&w, sizeof w);
        p += n;
        addr += n;
        len -= n;
    }
    if (!fmx_fs_status(io, &s))
        return FMX_E_NO_ANSWER;
    return s.rej;
}

static int fs_simple(const fmx_io_t *io, unsigned cmd, uint32_t a)
{
    fmx_fs_cmd_t c;
    fs_cmd(&c, cmd, 0);
    c.a = a;
    return fs_start(io, &c);
}

int fmx_psram_free(const fmx_io_t *io, uint32_t handle) { return fs_simple(io, FMX_FS_FREE, handle); }
int fmx_psram_reset(const fmx_io_t *io) { return fs_simple(io, FMX_FS_RESET, 0); }
int fmx_fs_abort(const fmx_io_t *io) { return fs_simple(io, FMX_FS_ABORT, 0); }

int fmx_rec_start(const fmx_io_t *io, const char *path, unsigned gain, uint32_t max_samples)
{
    fmx_fs_cmd_t c;
    if (!fs_cmd(&c, FMX_FS_REC_START, path))
        return FMX_E_ARG;
    c.flags = (uint8_t)(gain > 8u ? 8u : gain);
    c.a = max_samples;
    return fs_start(io, &c);
}

int fmx_rec_stop(const fmx_io_t *io, uint32_t *samples, uint32_t *lost, unsigned timeout_ms)
{
    fmx_fs_status_t s;
    int e = fs_simple(io, FMX_FS_REC_STOP, 0);
    if (e == FMX_E_NO_JOB) {                            /* nothing running: it may have ended by itself (its limit, a failure) */
        e = fmx_fs_wait(io, &s, timeout_ms);
        if (e == FMX_E_NO_ANSWER || e == FMX_E_TIMEOUT)
            return e;
        if (s.kind != FMX_FS_REC_START)
            return FMX_E_NO_JOB;
    } else if (e) {
        return e;
    } else {
        e = fmx_fs_wait(io, &s, timeout_ms);
    }
    if (e == FMX_E_NO_ANSWER || e == FMX_E_TIMEOUT)
        return e;
    if (samples)
        *samples = s.done;
    if (lost)
        *lost = s.lost;
    return e;
}

int fmx_edit(const fmx_io_t *io, unsigned edit, unsigned flags, uint32_t handle, uint32_t size, uint32_t c, uint32_t d,
             fmx_fs_status_t *res, unsigned timeout_ms)
{
    fmx_fs_cmd_t k;
    fs_cmd(&k, FMX_FS_EDIT, 0);
    k.n = (uint16_t)edit;
    k.flags = (uint8_t)flags;
    k.a = handle;
    k.b = size;
    k.c = c;
    k.d = d;
    return fs_run(io, &k, res, timeout_ms);
}

int fmx_wav_info(const fmx_io_t *io, uint32_t handle, uint32_t size, fmx_fs_status_t *res, unsigned timeout_ms)
{
    return fmx_edit(io, FMX_EDIT_INFO, 0, handle, size, 0, 0, res, timeout_ms);
}

int fmx_wav_trim(const fmx_io_t *io, uint32_t handle, uint32_t size, uint32_t start, uint32_t end, bool ms,
                 fmx_fs_status_t *res, unsigned timeout_ms)
{
    return fmx_edit(io, FMX_EDIT_TRIM, ms ? FMX_EDIT_MS : 0, handle, size, start, end, res, timeout_ms);
}
