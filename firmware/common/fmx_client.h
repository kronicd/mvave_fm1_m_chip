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
 * panel's 60 MHz: every op goes out between slow(true) and slow(false). Reads are clocked at most FMX_READ_HZ_MAX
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
     * n bytes clocked in while sending 0xFF, then LCD_CS high and PC8 the panel's D/C again (fm1_sd_close) */
    void (*read)(void *ctx, uint8_t *p, unsigned n);
    void (*delay_us)(void *ctx, unsigned us);
    /* the LCD's SPI clock for what the RP2354 must hear: on = FMX_WRITE_HZ_MAX at most (the divider that gives
     * 10 MHz or less), off = the panel's own again. Called with LCD_CS high, between transfers (after lcd_sync) */
    void (*slow)(void *ctx, bool on);
    void *ctx;
} fmx_io_t;

/* Knock and ask: true if the addon answered (id gets its fmx_id_t, if not 0). On an m-card, a plain LCD or an absent
 * addon this reads the line's pull-up (0xFF) and returns false, having sent only bytes an ST7789 ignores. */
bool fmx_open(const fmx_io_t *io, fmx_id_t *id);
bool fmx_id(const fmx_io_t *io, fmx_id_t *id);        /* fmx_open's question again (no knock) */

void fmx_mic_start(const fmx_io_t *io, unsigned gain);
void fmx_mic_stop(const fmx_io_t *io);
/* Up to max (1..FMX_AUDIO_MAX) mic samples into a: returns the count, or -1 if the addon didn't answer */
int fmx_read_audio(const fmx_io_t *io, fmx_audio_t *a, unsigned max);
void fmx_led(const fmx_io_t *io, unsigned mode);
/* Renew the lease (FMX_OP_KEEPALIVE): at least every FMX_KEEPALIVE_MS while nothing else is sent to the addon. */
void fmx_keepalive(const fmx_io_t *io);

/* The display: on = the panel to the RP2354 (the firmware's LCD writes are passed on to it), off = back. */
void fmx_display(const fmx_io_t *io, bool on);
void fmx_fill(const fmx_io_t *io, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t rgb565);
/* The card: on = to the RP2354 (unmount it first), off = back to the FM-1 (then fmx_card_wait, then remount). */
void fmx_card(const fmx_io_t *io, bool on);
/* After fmx_card(off): wait until the RP2354 has let go of the card and its switch is back (FMX_ST_CARD clear: it
 * finishes a write in hand and unmounts first, usually within a few ms). Polls FMX_OP_ID every FMX_CARD_POLL_MS (which
 * also renews the lease). false: not within timeout_ms (or the addon didn't answer): don't touch the card. */
#define FMX_CARD_POLL_MS 5u
bool fmx_card_wait(const fmx_io_t *io, unsigned timeout_ms);
