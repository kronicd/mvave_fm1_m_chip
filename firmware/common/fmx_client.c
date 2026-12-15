#include "fmx_client.h"

#include <string.h>

/* a command and its data, at the slow clock the RP2354 can follow (then the panel's again) */
static void op(const fmx_io_t *io, uint8_t code, const uint8_t *args, unsigned n)
{
    io->slow(io->ctx, true);
    io->cmd(io->ctx, code);
    if (n)
        io->data(io->ctx, args, n);
    io->slow(io->ctx, false);
}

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

bool fmx_id(const fmx_io_t *io, fmx_id_t *id)
{
    fmx_id_t t;
    op(io, FMX_OP_ID, 0, 0);
    if (!reply(io, &t, sizeof t) || t.magic != FMX_MAGIC || t.proto != FMX_PROTO_VERSION)
        return false;
    if (id)
        *id = t;
    return true;
}

bool fmx_open(const fmx_io_t *io, fmx_id_t *id)
{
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
    op(io, FMX_OP_DISPLAY, &v, 1);
}

void fmx_fill(const fmx_io_t *io, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t c)
{
    uint8_t a[10] = {(uint8_t)x0, (uint8_t)(x0 >> 8), (uint8_t)y0, (uint8_t)(y0 >> 8), (uint8_t)x1, (uint8_t)(x1 >> 8),
                     (uint8_t)y1, (uint8_t)(y1 >> 8), (uint8_t)c, (uint8_t)(c >> 8)};
    op(io, FMX_OP_FILL, a, sizeof a);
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
