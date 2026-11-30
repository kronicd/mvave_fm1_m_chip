/* Using the addon's mic from FM-1 firmware: an example.
 *
 * Three things, on fmx_client.c (../fmx_client.h) and FatFs (fm1-base's lib/fatfs, or Optimist's full FatFs build):
 *   1. fmx_mic_open()     find the addon (its CID) and start the mic;
 *   2. fmx_mic_pump()     a live feed: called from the main loop, it keeps a ring of samples topped up, for a voice,
 *                         a looper or a level meter to read from;
 *   3. fmx_mic_record()   a recording straight to a WAV file on the same card.
 * Plus, at the end, the four hooks for fm1-base's SD driver (device/sd.c), the part that differs per firmware.
 *
 * The mic runs at 44117.647 Hz (24 MHz / 544), the FM-1's own audio rate, so its samples can go to the FM-1's output
 * without resampling. Each CMD56 read brings up to 248 samples (5.6 ms), so the main loop needs to read about 178
 * times a second to keep up. The addon buffers ~186 ms, so a late loop pass or a slow card write loses nothing.
 * fmx_audio_t.seq says if samples were lost anyway (a gap in the sequence).
 *
 * The SD bus is the LCD's too: on fm1-base each fmx_* call is one card session between two LCD transfers, which
 * device/sd.c takes care of. Call these from the main loop, never from the audio interrupt.
 *
 * This file is compiled and run by firmware/addon/tests/compat/test_fm1base.c against the addon's emulator. */
#include <string.h>

#include "../fmx_client.h"
#include "ff.h"

/* ---- 1. Find the addon, start the mic ------------------------------------------------------------------------ */

/* 1: the addon's mic is running. 0: the card is an ordinary card (or the addon isn't answering). gain: a left shift
 * 0..8 applied before the mic's 24-bit samples are cut to 16 (0 = the loudest sounds just fit; 4 for a quiet room). */
int fmx_mic_open(const fmx_io_t *io, unsigned gain)
{
    uint8_t fw;
    fmx_info_t info;
    if (!fmx_detect(io, &fw))
        return 0;                                   /* a plain SD card: no mic here */
    if (!fmx_get_info(io, &info) || !(info.caps & FMX_CAP_MIC))
        return 0;
    return fmx_command(io, FMX_CMD_MIC_START, gain);
}

void fmx_mic_close(const fmx_io_t *io) { (void)fmx_command(io, FMX_CMD_MIC_STOP, 0); }

/* ---- 2. A live feed -------------------------------------------------------------------------------------------- */

#define FMX_RING 4096u                              /* samples, a power of 2: ~93 ms */

typedef struct {
    int16_t s[FMX_RING];
    volatile uint32_t w, r;                         /* written by fmx_mic_pump (main loop), read by the audio code */
    uint32_t next_seq;                              /* the sequence number expected next */
    uint32_t lost;                                  /* samples the addon dropped (gaps in seq) */
} fmx_ring_t;

/* Call every main loop pass. Reads while there's room for a whole block, at most `max_reads` times (each read is a
 * ~1 ms card session at 15-20 MHz, so 2-4 is plenty: a pass at 60 Hz needs 3). Returns samples added, -1 on error. */
int fmx_mic_pump(const fmx_io_t *io, fmx_ring_t *ring, unsigned max_reads)
{
    int added = 0;
    fmx_audio_t a;
    while (max_reads-- && FMX_RING - (ring->w - ring->r) >= FMX_AUDIO_MAX) {
        int n = fmx_read_audio(io, &a);
        if (n < 0)
            return -1;
        if (a.seq != ring->next_seq)                /* a gap: the addon's buffer ran over */
            ring->lost += a.seq - ring->next_seq;
        ring->next_seq = a.seq + (uint32_t)n;
        for (int i = 0; i < n; i++)
            ring->s[(ring->w + (uint32_t)i) & (FMX_RING - 1u)] = a.samples[i];
        ring->w += (uint32_t)n;                     /* (publish after the samples: the audio code reads up to w) */
        added += n;
        if (n < (int)FMX_AUDIO_MAX)
            break;                                  /* the addon is drained for now */
    }
    return added;
}

/* The audio side (e.g. the FM-1's audio interrupt, mixing the mic into its output): one sample, or 0 when the ring
 * is empty (the mic fell behind: silence rather than a click of stale audio). */
static inline int16_t fmx_mic_sample(fmx_ring_t *ring)
{
    if (ring->r == ring->w)
        return 0;
    return ring->s[ring->r++ & (FMX_RING - 1u)];
}

/* ---- 3. Record to a WAV file on the card ---------------------------------------------------------------------- */

static void le16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { le16(p, v); le16(p + 2, v >> 16); }

static void wav_header(uint8_t h[44], uint32_t samples)
{
    uint32_t bytes = samples * 2u;
    memcpy(h, "RIFF", 4);
    le32(h + 4, 36u + bytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    le32(h + 16, 16);                               /* PCM */
    le16(h + 20, 1);
    le16(h + 22, 1);                                /* mono */
    le32(h + 24, 44118);                            /* 44117.647 Hz, rounded: a WAV's rate is a whole number */
    le32(h + 28, 44118u * 2u);
    le16(h + 32, 2);
    le16(h + 34, 16);
    memcpy(h + 36, "data", 4);
    le32(h + 40, bytes);
}

/* Records `samples` mic samples (44118 a second) into a new WAV file. The mic must be running (fmx_mic_open).
 * keep_going: called between reads, so the firmware keeps its UI and audio alive meanwhile and can stop the
 * recording early (return 0); may be 0. Returns the samples written, or -1 on an error.
 *
 * The samples go to the file in 4 KiB chunks: FatFs writes whole sectors straight from the buffer (CMD25), and the
 * card reads (CMD56) and writes take turns on the bus. Audio comes in at 88 KB/s, a fraction of the link. */
long fmx_mic_record(const fmx_io_t *io, const char *path, uint32_t samples, int (*keep_going)(void))
{
    static int16_t chunk[2048];                     /* 4 KiB */
    static fmx_audio_t a;
    uint8_t h[44];
    FIL f;
    UINT bw;
    uint32_t done = 0, fill = 0, next_seq = 0;
    int first = 1;

    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
        return -1;
    wav_header(h, 0);                               /* sizes filled in at the end */
    if (f_write(&f, h, sizeof h, &bw) != FR_OK || bw != sizeof h)
        goto fail;

    while (done + fill < samples) {
        if (keep_going && !keep_going())
            break;
        int n = fmx_read_audio(io, &a);
        if (n < 0)
            goto fail;
        if (first) {                                /* start from whatever the mic has now */
            next_seq = a.seq;
            first = 0;
        }
        if (a.seq != next_seq) {                    /* samples were lost: pad with silence, so time stays right */
            uint32_t gap = a.seq - next_seq;
            while (gap-- && done + fill < samples) {
                chunk[fill++] = 0;
                if (fill == 2048u) {
                    if (f_write(&f, chunk, sizeof chunk, &bw) != FR_OK || bw != sizeof chunk)
                        goto fail;
                    done += fill;
                    fill = 0;
                }
            }
        }
        next_seq = a.seq + (uint32_t)n;
        for (int i = 0; i < n && done + fill < samples; i++) {
            chunk[fill++] = a.samples[i];           /* (little endian, as WAV wants: the FM-1's CPU is too) */
            if (fill == 2048u) {
                if (f_write(&f, chunk, sizeof chunk, &bw) != FR_OK || bw != sizeof chunk)
                    goto fail;
                done += fill;
                fill = 0;
            }
        }
    }
    if (fill && (f_write(&f, chunk, fill * 2u, &bw) != FR_OK || bw != fill * 2u))
        goto fail;
    done += fill;
    wav_header(h, done);                            /* the real sizes */
    if (f_lseek(&f, 0) != FR_OK || f_write(&f, h, sizeof h, &bw) != FR_OK || f_close(&f) != FR_OK)
        return -1;
    return (long)done;
fail:
    f_close(&f);
    return -1;
}

/* ---- The hooks: fm1-base ---------------------------------------------------------------------------------------
 * fmx_client.c needs four things from the firmware's SD driver. fm1-base's device/sd.c has them all (static, so this
 * part goes into a file that includes device/sd.c, or sd.c exports them). For Optimist the same four are send_cmd,
 * a wait_token + sd_rx_crc pair, disk_writeblock's middle, and release_spi. */
#ifdef FMX_EXAMPLE_FM1BASE
static uint8_t fm1base_cmd(void *c, uint8_t idx, uint32_t arg)
{
    (void)c;
    sd_begin();                                     /* the session: the LCD done, SPI1 the card's */
    return sd_cmd(idx, arg);
}
static bool fm1base_rx(void *c, uint8_t *p, unsigned n) { (void)c; return sd_data_in(p, n, 0) == 0; }
static uint8_t fm1base_tx(void *c, const uint8_t *p) { (void)c; return sd_data_out(p, 0xFEu) == 0 ? 0x05u : 0x0Du; }
static void fm1base_end(void *c) { (void)c; sd_end(); }

static const fmx_io_t fmx_fm1base = {fm1base_cmd, fm1base_rx, fm1base_tx, fm1base_end, 0};

/* An fm1-base firmware's use of it, start to end:
 *
 *   static fmx_ring_t mic;
 *   if (plat_sd_start() == 0 && fmx_mic_open(&fmx_fm1base, 2)) {   // once, after the card mounts
 *       ...
 *   }
 *   // main loop:            fmx_mic_pump(&fmx_fm1base, &mic, 3);
 *   // audio callback:       out[i] += fmx_mic_sample(&mic);
 *   // the REC button:       fmx_mic_record(&fmx_fm1base, "REC/TAKE001.WAV", 10 * 44118, ui_still_recording);
 */
#endif
