/* Using the addon from FM-1 firmware: an example (switching design, fmx_proto.h v2).
 *
 * The board is an m-card until the firmware knocks: the card is the FM-1's own, through its normal SD driver and
 * FatFs, at any time. These calls reach the RP2354 on the LCD's select instead, so the two never get in each other's
 * way: recording is "read mic samples (an LCD-select transfer), write them to the card (a card transfer)", taking
 * turns on SPI1 exactly as the firmware's screen and card already do.
 *
 *   1. fmx_mic_open()     knock, check the addon is there, start the mic;
 *   2. fmx_mic_pump()     a live feed: called from the main loop, it keeps a ring of samples topped up, for a voice,
 *                         a looper or a level meter to read from;
 *   3. fmx_mic_record()   a recording straight to a WAV file on the card (FatFs, the firmware's own);
 *   4. the display:       fmx_display(on) and the firmware's own LCD driver keeps working (the RP2354 passes it on),
 *                         plus fmx_fill drawn on the RP2354's side.
 * At the end, the six hooks for fm1-base (device/lcd.c, felucca-bsp's SPI1 helpers), the part that differs per
 * firmware.
 *
 * The knock lasts FMX_LEASE_MS after the last op (so the addon gives the panel and the card back if the FM-1 resets):
 * the mic feed's reads renew it, anything idle for longer than FMX_KEEPALIVE_MS must call fmx_keepalive().
 *
 * The mic runs at 44117.647 Hz (24 MHz / 544), the FM-1's own audio rate: no resampling. Each read brings up to 248
 * samples (5.6 ms), so the main loop reads about 178 times a second to keep up; the RP2354 buffers ~93 ms.
 * fmx_audio_t's h.seq says if samples were lost anyway (a gap in the sequence).
 *
 * Main loop only (these are LCD transfers), never from the audio interrupt.
 *
 * Compiled and run by firmware/addon/tests/test_lcdproto.c against the RP2354's protocol engine. */
#include <string.h>

#include "../fmx_client.h"
#include "ff.h"

/* ---- 1. Find the addon, start the mic ------------------------------------------------------------------------ */

/* 1: the addon's mic is running. 0: no addon (a plain m-card, or nothing answering): carry on without a mic.
 * gain: a left shift 0..8 before the mic's 24-bit samples are cut to 16 (0 = the loudest sounds just fit). */
int fmx_mic_open(const fmx_io_t *io, unsigned gain)
{
    fmx_id_t id;
    if (!fmx_open(io, &id) || !(id.caps & FMX_CAP_MIC))
        return 0;
    fmx_mic_start(io, gain);
    return 1;
}

void fmx_mic_close(const fmx_io_t *io) { fmx_mic_stop(io); }

/* ---- 2. A live feed -------------------------------------------------------------------------------------------- */

#define FMX_RING 4096u                              /* samples, a power of 2: ~93 ms */

typedef struct {
    int16_t s[FMX_RING];
    volatile uint32_t w, r;                         /* written by fmx_mic_pump (main loop), read by the audio code */
    uint32_t next_seq;                              /* the sequence number expected next */
    uint32_t lost;                                  /* samples the addon dropped (gaps in seq) */
} fmx_ring_t;

/* Call every main loop pass. Reads while there's room for a whole block, at most `max_reads` times (each read is a
 * ~0.5 ms transfer at 10 MHz, so 2-4 is plenty: a pass at 60 Hz needs 3). Returns samples added, -1 on error. */
int fmx_mic_pump(const fmx_io_t *io, fmx_ring_t *ring, unsigned max_reads)
{
    int added = 0;
    static fmx_audio_t a;
    if (FMX_RING - (ring->w - ring->r) < FMX_AUDIO_MAX) {
        fmx_keepalive(io);                          /* (the ring is full, nothing read: the lease renewed anyway) */
        return 0;
    }
    while (max_reads-- && FMX_RING - (ring->w - ring->r) >= FMX_AUDIO_MAX) {
        int n = fmx_read_audio(io, &a, FMX_AUDIO_MAX);
        if (n < 0)
            return -1;
        if (n == 0)
            break;                                  /* none (or a recording has the mic): seq means nothing yet */
        uint32_t gap = a.h.seq - ring->next_seq;
        if (gap < 0x80000000u)                      /* a gap: the addon's buffer ran over */
            ring->lost += gap;
        /* (backwards: the mic was started again, from 0: a new sequence, not a loss) */
        ring->next_seq = a.h.seq + (uint32_t)n;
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

/* Records `samples` mic samples (44118 a second) into a new WAV file on the card. The mic must be running
 * (fmx_mic_open). keep_going: called between reads, so the firmware keeps its UI and audio alive meanwhile and can
 * stop the recording early (return 0); may be 0. Returns the samples written (fewer if the mic stops, or the addon's own
 * recording takes it: the file is finished all the same), or -1 on an error.
 *
 * The mic reads (LCD select) and the file's writes (the card, through FatFs and the firmware's own SD driver) take
 * turns on SPI1. The samples go to the file in 4 KiB chunks, which FatFs writes as whole sectors. */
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
        int n = fmx_read_audio(io, &a, FMX_AUDIO_MAX);
        if (n < 0)
            goto fail;
        if (!(a.h.flags & FMX_AUDIO_RUNNING) || (a.h.flags & FMX_AUDIO_RECORDING))
            break;                                  /* the mic stopped (the lease), or a recording has it: the file ends */
        if (n == 0)
            continue;                               /* (none yet: the mic's first 30 ms are thrown away) */
        if (first) {                                /* start from whatever the mic has now */
            next_seq = a.h.seq;
            first = 0;
        }
        if (a.h.seq - next_seq >= 0x80000000u)     /* backwards: the mic was started again, from 0 (no gap to pad) */
            next_seq = a.h.seq;
        if (a.h.seq != next_seq) {                  /* samples were lost: pad with silence, so time stays right */
            uint32_t gap = a.h.seq - next_seq;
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
        next_seq = a.h.seq + (uint32_t)n;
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

/* ---- 4. The display -------------------------------------------------------------------------------------------
 *
 * While the RP2354 has the panel, the firmware's own LCD writes go through it, so the client keeps the LCD's clock
 * slow (10 MHz) from fmx_display(on) until the hand-back is confirmed: they work, just slower. Wait after the switch
 * and after every fill before the firmware's own LCD writes: a fill is queued, and LCD bytes sent before it has been
 * taken can be drawn ahead of it (FILL A, FILL B, 0x29 drawn as A, 0x29, B: issue #6).
 *
 * 1: done, 0: the addon didn't confirm in time (the panel may be on either side: the clock stays slow, which is safe). */
int fmx_display_example(const fmx_io_t *io, void (*draw_own)(void))
{
    fmx_display(io, true);                          /* the panel is the RP2354's; the clock is held slow from here */
    if (!fmx_display_wait(io, true, 50))            /* the switch has moved: only now the firmware's own LCD writes */
        return 0;
    fmx_fill(io, 0, 0, 239, 23, 0x001F);            /* a blue bar, drawn by the RP2354 */
    if (!fmx_display_wait(io, true, 50))            /* the fill is drawn (FMX_ST_BUSY clear) */
        return 0;
    fmx_fill(io, 0, 24, 239, 47, 0xF800);           /* a red one under it */
    if (!fmx_display_wait(io, true, 50))            /* after each fill, before anything of the firmware's own */
        return 0;
    if (draw_own)
        draw_own();                                 /* lcd_cmd / lcd_data, passed on, at the slow clock */
    fmx_display(io, false);                         /* back to the FM-1 (after any queued fills) */
    return fmx_display_wait(io, false, 100) ? 1 : 0;   /* confirmed back: the panel's own clock again */
}

/* ---- The hooks: fm1-base ---------------------------------------------------------------------------------------
 * fmx_client.c needs six things. In fm1-base they come from device/lcd.c (lcd_sync, lcd_cmd, lcd_data: static, so
 * this part goes into a file that includes lcd.c, or lcd.c exports them) and felucca-bsp's SPI1 helpers
 * (boards/fm1/fm1_sd_hw.h: fm1_sd_open sends the panel's NOP, the byte the RP2354 lets go by, and makes PC8 SPI1's
 * input; fm1_sd_close puts it back). FMX_SPI_BAUD: SPI1's divider for the reads, lsb / (b + 1): 5 = 10 MHz
 * (FMX_READ_HZ_MAX). FMX_WRITE_BAUD: the same for the knock and the ops: 5 = 10 MHz (FMX_WRITE_HZ_MAX), where the
 * panel's own LCD_BAUD is 60 MHz, which the RP2354 can't follow. The slow hook has not been run on an FM-1: it uses
 * fm1_sd_baud(baud) to set SPI1's divider (fm1_sd_close would send a 0xFF and restore PC8 even before an open). */
#ifdef FMX_EXAMPLE_FM1BASE
#ifndef FMX_SPI_BAUD
#define FMX_SPI_BAUD 5u
#endif
#ifndef FMX_WRITE_BAUD
#define FMX_WRITE_BAUD 5u
#endif
static void fm1base_cmd(void *c, uint8_t b) { (void)c; lcd_cmd(b); }
static void fm1base_data(void *c, const uint8_t *p, unsigned n)
{
    static uint8_t buf[FMX_ARGS_MAX] __attribute__((aligned(4)));   /* (lcd_data's DMA: a buffer in RAM, 4-byte aligned; the storage
                                                                     * ops send up to FMX_MEM_WR_ARGS bytes at once) */
    (void)c;
    if (n > sizeof buf)
        n = sizeof buf;
    memcpy(buf, p, n);
    lcd_data(buf, n);
    lcd_sync();
}
static unsigned fm1base_baud = LCD_BAUD;          /* the clock slow() last set: the read puts it back */
static void fm1base_read(void *c, uint8_t *p, unsigned n)
{
    (void)c;
    lcd_sync();                                     /* the panel's DMA done, CS high */
    fm1_sd_baud(FMX_SPI_BAUD);                      /* the read's 10 MHz BEFORE fm1_sd_open: it clocks the NOP first
                                                     * and only then sets its baud, so the NOP went out at the panel's
                                                     * 60 MHz, which lcd_tx can't follow, and the reply's first byte
                                                     * was missed (issue #2; felucca-bsp's fm1_sd_hw.h, fm1_sd_open) */
    fm1_sd_open(FMX_SPI_BAUD);                      /* CS low, the NOP, PC8 an input */
    for (unsigned i = 0; i < n; i++)
        p[i] = fm1_sd_xfer(0xFFu);                  /* 0xFF out: the panel, if on the bus, ignores it */
    fm1_sd_close(fm1base_baud);                     /* PC8 the panel's D/C again, CS high, and the clock as it was: while
                                                     * the RP2354 has the panel that is the slow one, since the
                                                     * firmware's own LCD writes go through it (issue #6) */
}
static void fm1base_delay(void *c, unsigned us)
{
    (void)c;
    lcd_spin(us * 40u);                             /* (lcd.c's busy wait: about 40 loops a microsecond, not measured) */
}

static void fm1base_slow(void *c, bool on)
{
    (void)c;
    lcd_sync();                                     /* the transfer before is done, CS high */
    fm1base_baud = on ? FMX_WRITE_BAUD : LCD_BAUD;
    fm1_sd_baud(fm1base_baud);                      /* (the divider: 10 MHz for the RP2354, the panel's own again; not
                                                     * fm1_sd_close, which sends a 0xFF and restores PC8 before any open: issue #4) */
}

static const fmx_io_t fmx_fm1base = {fm1base_cmd, fm1base_data, fm1base_read, fm1base_delay, fm1base_slow, 0};

/* An fm1-base firmware's use of it, start to end:
 *
 *   static fmx_ring_t mic;
 *   if (fmx_mic_open(&fmx_fm1base, 2)) {           // once, after lcd_init
 *       ...
 *   }
 *   // main loop:            fmx_mic_pump(&fmx_fm1base, &mic, 3);
 *   // audio callback:       out[i] += fmx_mic_sample(&mic);
 *   // the REC button:       fmx_mic_record(&fmx_fm1base, "REC/TAKE001.WAV", 10 * 44118, ui_still_recording);
 */
#endif
