/* Editing a recording in the addon's PSRAM and playing it: an example (fmx_proto.h v2, the storage ops).
 *
 *   1. fmx_play_open()   LOAD a WAV from the card into PSRAM (the card is handed over, used, handed back: card_example.c says why
 *                        each step), then ask the RP2354 to EDIT it there: FMX_EDIT_TRIM cuts start_ms off the front and end_ms off
 *                        the back. The RP2354 reads the RIFF header (any chunks before the data, any rate, 16-bit mono or stereo),
 *                        moves no audio, and answers a handle on the PCM that is left, with its frames, rate and channels. The
 *                        edit needs no card: it could as well be done after the card is back, as here.
 *   2. fmx_play_pump()   streams that PCM out of PSRAM with MEM_READ (256 bytes a read, ~0.2 ms each at 10 MHz) into a ring, from
 *                        the main loop, as mic_example.c's fmx_mic_pump does the other way round.
 *   3. fmx_play_frame()  the audio side: the next frame for the FM-1's DAC. The ring is read at the DAC's rate (44117.647 Hz, the
 *                        FM-1's own) by stepping through it at rate / 44118 (nearest sample: a WAV at another rate plays at
 *                        the right pitch, rough but cheap).
 *   4. fmx_play_audio()  the part the FM-1 firmware supplies: mixing frames into its own output buffer. It is marked below.
 *
 * Each read renews the lease; between pumps (nothing to read) call fmx_keepalive at least every FMX_KEEPALIVE_MS.
 * fmx_play_close frees the PSRAM again. Main loop only (LCD transfers); fmx_play_frame is the one call for an audio interrupt.
 *
 * Compiled and run by firmware/addon/tests/test_fmx.c against the RP2354's protocol engine, storage and FatFs. */
#include <string.h>

#include "../fmx_client.h"

#define FMX_PLAY_RING 4096u                         /* samples (a frame is 1 or 2), a power of 2: ~46 ms of stereo */

typedef struct {
    int16_t s[FMX_PLAY_RING];
    volatile uint32_t w, r;                         /* in samples: written by fmx_play_pump, read by the audio code */
    uint32_t load, addr, left;                      /* the load's handle (for freeing it); the PCM's next address; bytes still to read */
    uint32_t rate, step, phase;                     /* the WAV's rate; its steps per output frame (16.16); the position between two */
    unsigned channels;
    uint32_t frames;                                /* in the (trimmed) PCM */
} fmx_play_t;

/* The WAV file on the card -> trimmed PCM in PSRAM, ready to pump. Returns 0 or an FMX_E_* (FMX_E_FORMAT: not a WAV the RP2354
 * knows; FMX_E_RANGE: the trims leave nothing). */
int fmx_play_open(const fmx_io_t *io, const fmx_fm1card_t *fm1, const char *path, uint32_t start_ms, uint32_t end_ms, fmx_play_t *p)
{
    fmx_id_t id;
    fmx_fs_status_t res;
    uint32_t handle, size;
    memset(p, 0, sizeof *p);
    if (!fmx_open(io, &id))
        return FMX_E_NO_ANSWER;
    int e = fmx_psram_reset(io);                    /* (a fresh knock keeps the PSRAM: start clean) */
    if (e)
        return e;

    /* the load needs the card: the FM-1's FatFs lets go, the RP2354's mounts it, loads, and gives it up again */
    fm1->unmount(fm1->ctx);
    fmx_card(io, true);
    e = fmx_fs_card_wait(io, 3000);
    if (!e)
        e = fmx_fs_load(io, path, 2u << 20, &handle, &size, 10000);
    fmx_card(io, false);
    bool back = fmx_card_wait(io, 1000);            /* only then may the FM-1 touch the card again */
    if (back && !fm1->mount(fm1->ctx))
        e = e ? e : FMX_E_IO;
    if (!back)
        e = e ? e : FMX_E_TIMEOUT;
    if (e)
        return e;

    /* the edit: PSRAM only, a job like any other (polled). start_ms / end_ms off the ends; zeros would change nothing. */
    e = fmx_wav_trim(io, handle, size, start_ms, end_ms, true, &res, 2000);
    if (e)
        return e;
    p->load = handle;
    p->addr = res.handle;
    p->left = res.size;
    p->frames = res.frames;
    p->rate = res.rate;
    p->channels = res.channels;
    p->step = (uint32_t)(((uint64_t)res.rate << 16) / FMX_REC_RATE);    /* input frames per output frame, 16.16 */
    return 0;
}

/* Main loop: tops the ring up, at most max_reads reads (each ~0.5 ms with its command). Returns samples added, or a negative FMX_E_*. */
int fmx_play_pump(const fmx_io_t *io, fmx_play_t *p, unsigned max_reads)
{
    int added = 0;
    uint8_t chunk[FMX_MEM_MAX];
    while (max_reads-- && p->left && FMX_PLAY_RING - (p->w - p->r) >= FMX_MEM_MAX / 2u) {
        unsigned n = p->left < FMX_MEM_MAX ? p->left : FMX_MEM_MAX;     /* (whole frames: the data is a whole number of them) */
        int e = fmx_mem_read(io, p->addr, chunk, n);
        if (e)
            return -e;
        for (unsigned i = 0; i < n / 2u; i++)       /* (little endian, as the WAV has it: the FM-1's CPU is too) */
            p->s[(p->w + i) & (FMX_PLAY_RING - 1u)] = (int16_t)(chunk[2u * i] | chunk[2u * i + 1u] << 8);
        p->w += n / 2u;                             /* (published after the samples) */
        p->addr += n;
        p->left -= n;
        added += (int)(n / 2u);
    }
    return added;
}

/* The audio side: the next frame (l, r) for the DAC; 0 when the ring is dry (silence rather than stale audio). Called at 44117.647 Hz. */
static inline int fmx_play_frame(fmx_play_t *p, int16_t *l, int16_t *r)
{
    if (p->r == p->w) {
        *l = *r = 0;
        return 0;
    }
    uint32_t i = p->r & (FMX_PLAY_RING - 1u);
    *l = p->s[i];
    *r = p->channels == 2u ? p->s[(i + 1u) & (FMX_PLAY_RING - 1u)] : *l;
    p->phase += p->step;
    while (p->phase >= 65536u && p->r != p->w) {    /* the input frames passed since the last output frame */
        p->phase -= 65536u;
        p->r += p->channels;
    }
    return 1;
}

/* Done: everything read and played. */
static inline int fmx_play_done(const fmx_play_t *p) { return p->left == 0 && p->r == p->w; }

/* The PSRAM the load took, given back. */
int fmx_play_close(const fmx_io_t *io, fmx_play_t *p) { return fmx_psram_free(io, p->load); }

/* ---- The part the FM-1 firmware supplies: its audio output ------------------------------------------------------
 * Called from its audio code for each buffer of interleaved stereo frames its I2S DAC will send: mix the playback in. Here a plain
 * sum with the clip a mixer needs; the firmware's own mixer (volume, effects) goes in its place. */
static void fmx_play_audio(fmx_play_t *p, int16_t *out_lr, unsigned frames)
{
    for (unsigned i = 0; i < frames; i++) {
        int16_t l, r;
        fmx_play_frame(p, &l, &r);
        int32_t a = out_lr[2u * i] + l, b = out_lr[2u * i + 1u] + r;
        out_lr[2u * i] = (int16_t)(a > 32767 ? 32767 : a < -32768 ? -32768 : a);
        out_lr[2u * i + 1u] = (int16_t)(b > 32767 ? 32767 : b < -32768 ? -32768 : b);
    }
}
