/* FMX client: the FM-1 side of the addon's protocol (fmx_proto.h), on top of the firmware's own LCD driver.
 *
 * The board is an m-card until this code knocks: the card stays the FM-1's own, through the firmware's normal SD
 * driver. These calls reach the RP2354 on the LCD's select, so they are LCD transfers: call them from wherever the
 * firmware talks to its panel (the main loop), never from an interrupt.
 *
 * The firmware supplies six hooks (mic_example.c has fm1-base's, on felucca-bsp's SPI1 helpers). Plain C99; assumes
 * a little-endian CPU (the FM-1's pi32v2 is).
 *
 * Speed: the RP2354 hears the knock and the ops at a SPI clock of at most FMX_WRITE_HZ_MAX (10 MHz), not at the
 * panel's 60 MHz: every op goes out between slow(true) and slow(false), and while the RP2354 has the panel the clock
 * stays slow throughout (fmx_display). Reads are clocked at most FMX_READ_HZ_MAX
 * (10 MHz) by the read hook.
 *
 * Lease: the knock lasts FMX_LEASE_MS (1 s) after the last op. If the FM-1 goes quiet (reset, crash) the RP2354 gives
 * the panel and the card back and forgets the knock, so the FM-1 is an m-card again. Anything that talks to the addon
 * at least every FMX_KEEPALIVE_MS (a mic feed does; an idle display does not) keeps it; otherwise call fmx_keepalive.
 * After a lapse (fmx_id says no) knock again with fmx_open.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "fmx_proto.h"

typedef struct {
    /* one LCD command byte (D/C low), LCD_CS low for it; may leave CS low or raise it */
    void (*cmd)(void *ctx, uint8_t c);
    /* n LCD data bytes (D/C high), LCD_CS low for them; may leave CS low or raise it */
    void (*data)(void *ctx, const uint8_t *p, unsigned n);
    /* a read selection: LCD_CS low, one byte the FM-1 drives D/C for (fm1_sd_open's NOP), then PC8 as SPI1's input and
     * n bytes clocked in while sending 0xFF, then LCD_CS high and PC8 the panel's D/C again (fm1_sd_close), and the
     * LCD's clock back to what slow() last set (not always the panel's: see fmx_display) */
    void (*read)(void *ctx, uint8_t *p, unsigned n);
    void (*delay_us)(void *ctx, unsigned us);
    /* the LCD's SPI clock for what the RP2354 must hear: on = FMX_WRITE_HZ_MAX at most (the divider that gives
     * 10 MHz or less), off = the panel's own again. Called with LCD_CS high, between transfers (after lcd_sync) */
    void (*slow)(void *ctx, bool on);
    void *ctx;
} fmx_io_t;

/* The FM-1's own card driver, as the examples reach it: its FatFs (or SD driver) must let go of the card before
 * fmx_card(io, true) and take it again after fmx_card_wait. The firmware supplies both. */
typedef struct {
    void (*unmount)(void *ctx);        /* f_mount(0, "", 0): nothing may be open */
    bool (*mount)(void *ctx);          /* f_mount(&fs, "", 1): true if it worked */
    void *ctx;
} fmx_fm1card_t;

/* Knock and ask: true if the addon answered (id gets its fmx_id_t, if not 0). On an m-card, a plain LCD or an absent
 * addon this reads the line's pull-up (0xFF) and returns false, having sent only bytes an ST7789 ignores. */
bool fmx_open(const fmx_io_t *io, fmx_id_t *id);
bool fmx_id(const fmx_io_t *io, fmx_id_t *id);        /* fmx_open's question again (no knock) */
/* fmx_id and fmx_fs_status ask again when the reply's sync byte doesn't come (a reply armed late), this many times in
 * all, FMX_REPLY_TIMEOUT_MS + 1 ms apart: with no addon, fmx_open takes ~8 ms to say so */
#define FMX_ASK_TRIES 3u

void fmx_mic_start(const fmx_io_t *io, unsigned gain);
void fmx_mic_stop(const fmx_io_t *io);
/* Up to max (1..FMX_AUDIO_MAX) mic samples into a: returns the count, or -1 if the addon didn't answer */
int fmx_read_audio(const fmx_io_t *io, fmx_audio_t *a, unsigned max);
void fmx_led(const fmx_io_t *io, unsigned mode);
/* Renew the lease (FMX_OP_KEEPALIVE): at least every FMX_KEEPALIVE_MS while nothing else is sent to the addon. */
void fmx_keepalive(const fmx_io_t *io);

/* The display: on = the panel to the RP2354 (the firmware's LCD writes are passed on to it), off = back.
 * The clock: from fmx_display(on) the LCD's clock stays slow (slow(true), no slow(false) after the ops), because the
 * firmware's own LCD writes then go through the RP2354, which can't follow the panel's 60 MHz. It goes back to the
 * panel's own (slow(false)) only when a status (fmx_id, so fmx_display_wait) confirms the panel is back after
 * fmx_display(off). The read hook must leave the clock as it found it (not reset it to the panel's). */
void fmx_display(const fmx_io_t *io, bool on);
/* true while the clock is held slow for the display (from fmx_display(on) until the hand-back is confirmed) */
bool fmx_display_held(void);
/* After fmx_display / fmx_fill: wait until U8 is where asked (FMX_ST_DISPLAY == on) and nothing is queued or drawing
 * (FMX_ST_BUSY clear). Draw only after it returns true (a FILL sent before then is queued, but the FM-1's own LCD writes
 * would go to the wrong side of the switch). Polls FMX_OP_ID every FMX_CARD_POLL_MS. false: not within timeout_ms. */
bool fmx_display_wait(const fmx_io_t *io, bool on, unsigned timeout_ms);
void fmx_fill(const fmx_io_t *io, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t rgb565);
/* The card: on = to the RP2354 (unmount it first), off = back to the FM-1 (then fmx_card_wait, then remount). */
void fmx_card(const fmx_io_t *io, bool on);
/* After fmx_card(off): wait until the RP2354 has let go of the card and its switch is back (FMX_ST_CARD clear: it
 * finishes a write in hand and unmounts first, usually within a few ms). Polls FMX_OP_ID every FMX_CARD_POLL_MS (which
 * also renews the lease). false: not within timeout_ms (or the addon didn't answer): don't touch the card. */
#define FMX_CARD_POLL_MS 5u
bool fmx_card_wait(const fmx_io_t *io, unsigned timeout_ms);

/* ---- storage and PSRAM (FMX_OP_FS, FMX_OP_MEM_WRITE: fmx_proto.h) ----
 * The card must be the RP2354's first (unmount it, fmx_card(1), then fmx_fs_card_wait) and handed back after (fmx_card(0),
 * fmx_card_wait, remount). They return 0 or an FMX_E_* (FMX_E_NO_ANSWER: no sync byte, no addon or an older one;
 * FMX_E_TIMEOUT: still busy after timeout_ms). The jobs run on the RP2354 while the FM-1 polls (every FMX_FS_POLL_MS: each
 * poll is an op, so it renews the lease; a job that is just left running, a recording, needs fmx_keepalive or any op at least
 * every FMX_KEEPALIVE_MS). timeout_ms is counted in the polls' delays (the transfers themselves are not counted). The hooks'
 * data() takes up to FMX_MEM_WR_ARGS bytes at once (FMX_OP_MEM_WRITE's block): size its buffer so. */
#define FMX_FS_POLL_MS 2u

bool fmx_fs_status(const fmx_io_t *io, fmx_fs_status_t *s);               /* false: no answer (an addon without the storage ops too) */
int fmx_fs_wait(const fmx_io_t *io, fmx_fs_status_t *s, unsigned timeout_ms);   /* until the job isn't busy: its err (0 if DONE); s may be 0 */
int fmx_fs_card_wait(const fmx_io_t *io, unsigned timeout_ms);             /* after fmx_card(1): until FatFs has the card (status.card FATFS) */
int fmx_fs_list(const fmx_io_t *io, const char *path, unsigned *entries, unsigned timeout_ms);   /* "" or "/": the root */
int fmx_fs_list_read(const fmx_io_t *io, unsigned first, fmx_fs_entry_t *out, unsigned max, unsigned *n);   /* entries first.. into out, n of them */
int fmx_fs_load(const fmx_io_t *io, const char *path, uint32_t max_bytes, uint32_t *handle, uint32_t *size, unsigned timeout_ms);
int fmx_fs_save(const fmx_io_t *io, const char *path, uint32_t handle, uint32_t len, unsigned timeout_ms);
int fmx_mem_read(const fmx_io_t *io, uint32_t addr, void *dst, uint32_t len);       /* PSRAM [addr, addr + len): chunks of FMX_MEM_MAX */
int fmx_mem_write(const fmx_io_t *io, uint32_t addr, const void *src, uint32_t len);   /* blocks of FMX_MEM_WR_MAX (no job may be running) */
int fmx_psram_free(const fmx_io_t *io, uint32_t handle);                           /* it and everything after it */
int fmx_psram_reset(const fmx_io_t *io);
/* A recording: started and left running (the job is busy until fmx_rec_stop, or max_samples (0: none) are in the file) */
int fmx_rec_start(const fmx_io_t *io, const char *path, unsigned gain, uint32_t max_samples);
/* ends it and waits for the file to be finished: samples, lost = what the status says (either may be 0). Returns the job's err:
 * FMX_E_ABORTED means it was ended early by something else, the WAV is whole all the same. */
int fmx_rec_stop(const fmx_io_t *io, uint32_t *samples, uint32_t *lost, unsigned timeout_ms);
int fmx_fs_abort(const fmx_io_t *io);
/* FMX_FS_EDIT: op = FMX_EDIT_*, flags FMX_EDIT_MS, c, d its numbers; res (may be 0) gets the status: handle, size, frames, rate, channels */
int fmx_edit(const fmx_io_t *io, unsigned edit, unsigned flags, uint32_t handle, uint32_t size, uint32_t c, uint32_t d,
             fmx_fs_status_t *res, unsigned timeout_ms);
/* the PCM of a WAV that was loaded at handle, size bytes: its format and the PCM as a handle (FMX_EDIT_INFO) */
int fmx_wav_info(const fmx_io_t *io, uint32_t handle, uint32_t size, fmx_fs_status_t *res, unsigned timeout_ms);
/* FMX_EDIT_TRIM: start frames off the front, end off the back (ms: both in milliseconds) */
int fmx_wav_trim(const fmx_io_t *io, uint32_t handle, uint32_t size, uint32_t start, uint32_t end, bool ms,
                 fmx_fs_status_t *res, unsigned timeout_ms);
