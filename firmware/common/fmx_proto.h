/* FMX v2: the addon's protocol in the switching design (hardware/sd-mic-board/DESIGN.md). Shared by the addon's RP2354 firmware and
 * any FM-1 firmware that wants the extras. Plain C99, no dependencies; all multi-byte fields little endian.
 *
 * The board, by default, is m-card: the card is wired to the FM-1 (its CS = NOT LCD_CS) and the LCD to J12, through
 * two bus switches that start on the FM-1's side. The RP2354 only listens. Stock firmware never notices it.
 *
 * FM-1 firmware reaches the RP2354 on the LCD's own select (LCD_CS low), with the LCD's 4-wire protocol: D/C low for
 * a command byte, high for data. Everything here is something an ST7789 ignores, so it is safe while the panel is on
 * the bus too (the default):
 *
 *   Knock:   command 00h (NOP), then the data bytes FMX_KNOCK. Until it has seen this, the RP2354 ignores everything.
 *   Ops:     command FMX_OP_*, then its data bytes (FMX_OP_ARGS of them). CS may go high between the command and its
 *            data, as fm1-base's lcd_cmd / lcd_data do. The ST7789 has no command in F0h..F8h.
 *   Reads:   an op that answers (ID, MIC_READ) is followed, within FMX_READ_DELAY_US, by one read selection: LCD_CS
 *            low, one byte the RP2354 doesn't drive (felucca-bsp's fm1_sd_open sends the panel's NOP there), then with
 *            PC8 (the panel's D/C, J12-2) as SPI1's input, the reply: FMX_SYNC, then the reply's bytes. While reading,
 *            the FM-1 sends 0xFF (so that a panel on the bus sees only bytes it ignores). No other LCD selection may
 *            come between an op and its read. The reply's first bit comes from the line's pull-up, which is why
 *            FMX_SYNC's top bit is 1.
 *
 * Speed:  the knock, the ops and their data are sent at a SPI clock of at most FMX_WRITE_HZ_MAX (10 MHz), the read at
 *            most FMX_READ_HZ_MAX (10 MHz): not at the panel's 60 MHz (lcd_rx polls: lcd_bus.pio). Whatever the FM-1
 *            sends faster is only ever garbled, which is harmless: an exact knock at the slow clock is what counts.
 * Lease:   the knock lasts FMX_LEASE_MS after the last valid op. If none comes (the FM-1 reset or crashed) the RP2354
 *            gives the panel and the card back (between transfers), stops the mic and forgets the knock: the FM-1
 *            is an m-card again. FMX_OP_KEEPALIVE does nothing else; send an op at least every FMX_KEEPALIVE_MS.
 *            A knock always starts from m-card: it gives back whatever an earlier FM-1 had taken.
 * Replies: a reply nobody reads within FMX_REPLY_TIMEOUT_MS of its op is dropped (so is one whose read began before
 *            the RP2354 was ready: the FM-1 reads 0xFF, the sync byte is missing, it asks again).
 * Switches: change only between transfers (LCD_CS high): an op that takes or gives the display or the card takes
 *            effect when its selection ends. An op that needs the display (FMX_OP_FILL) goes in a later selection
 *            than the FMX_OP_DISPLAY that turns it on.
 *
 * The display (FMX_OP_DISPLAY 1): the RP2354 takes the panel (switch U8). From then on, LCD commands below F0h and
 * their data (and FAh, FCh, FEh) are passed on to the panel as the FM-1 sends them, so the firmware's own LCD driver
 * keeps working, and FMX_OP_FILL draws on the RP2354's side. FMX_OP_DISPLAY 0 gives the panel back.
 * The card (FMX_OP_CARD 1): the card goes to the RP2354 (switch U9). Only once the FM-1 has stopped using it: the FM-1
 * must unmount first, and remount after FMX_OP_CARD 0 (the card stays in SPI mode, so no power cycle is needed).
 * The RP2354 gives the card back only when it has finished with it: a write in hand done, its filesystem unmounted, the
 * card idle with CRC checking off (as the FM-1 found it). That is a few ms at most (a card's busy after a block can
 * be 250 ms): the FM-1 must not touch the card until FMX_OP_ID's state has FMX_ST_CARD clear (poll it, e.g. every
 * 5 ms, and give up after a second or so); FMX_ST_CARD means the switch is on the RP2354's side right now.
 */
#pragma once
#include <stdint.h>

#define FMX_KNOCK "FMX2"
#define FMX_MAGIC 0x32584D46u               /* "FMX2", little endian */
#define FMX_PROTO_VERSION 2u
#define FMX_SYNC 0xA5u
#define FMX_READ_DELAY_US 50u               /* the FM-1 waits this long between an op and its read */
#define FMX_REPLY_TIMEOUT_MS 3u             /* the RP2354 drops a reply not read within this long of the op */
#define FMX_LEASE_MS 1000u                  /* the knock lasts this long after the last valid op (FMX_OP_KEEPALIVE) */
#define FMX_KEEPALIVE_MS 250u               /* clients send an op at least this often: 4 per lease, so one may be lost */
/* The SPI clock for what the RP2354 must hear (the knock and every op, command and data): at most this. lcd_rx
 * (lcd_bus.pio) polls at 4 cycles of 150 MHz; the panel's own 60 MHz is far too fast for it (that traffic is only
 * ever garbled, harmlessly). The read has its own limit, the same today: lcd_tx's first bit comes up to 5 cycles after
 * a clock falls. Both are at 10 MHz with a margin of 4 cycles a bit; each phase of the clock at least 40 ns. */
#define FMX_WRITE_HZ_MAX 10000000u
#define FMX_READ_HZ_MAX 10000000u

enum {
    FMX_OP_ID = 0xF0,          /* reply: fmx_id_t */
    FMX_OP_MIC_START = 0xF1,   /* arg: gain, a left shift 0..8 before the 24 -> 16 bit cut */
    FMX_OP_MIC_STOP = 0xF2,
    FMX_OP_MIC_READ = 0xF3,    /* arg: the most samples wanted (u16, 1..FMX_AUDIO_MAX); reply: fmx_audio_t (always
                                * the whole size for that many: hdr.count says how many are real) */
    FMX_OP_LED = 0xF4,         /* arg: 0 off, 1 on, 2 the default blink */
    FMX_OP_DISPLAY = 0xF5,     /* arg: 1 the panel to the RP2354, 0 back to the FM-1 */
    FMX_OP_FILL = 0xF6,        /* args: x0, y0, x1, y1 (u16, inclusive), colour (RGB565): needs the display */
    FMX_OP_CARD = 0xF7,        /* arg: 1 the card to the RP2354, 0 back to the FM-1 */
    FMX_OP_KEEPALIVE = 0xF8,   /* no args, no reply: renews the lease */
};
#define FMX_OP_FIRST FMX_OP_ID
#define FMX_OP_LAST FMX_OP_KEEPALIVE

/* the data bytes each op takes, F0h.. F8h */
#define FMX_OP_ARGS {0u, 1u, 0u, 2u, 1u, 1u, 10u, 1u, 0u}

typedef struct {
    uint32_t magic;            /* FMX_MAGIC */
    uint8_t proto;             /* FMX_PROTO_VERSION */
    uint8_t fw_major, fw_minor;
    uint8_t caps;              /* FMX_CAP_* */
    uint32_t mic_rate_mhz;     /* the mic's rate in mHz: 44117647 = 24 MHz / 544, the FM-1's own */
    uint8_t state;             /* FMX_ST_* */
    uint8_t pad[3];
} fmx_id_t;

#define FMX_CAP_MIC 0x1u
#define FMX_CAP_DISPLAY 0x2u
#define FMX_CAP_CARD 0x4u

#define FMX_ST_DISPLAY 0x1u    /* the panel is the RP2354's */
#define FMX_ST_CARD 0x2u       /* the card's switch (U9) is on the RP2354's side: still, after FMX_OP_CARD 0, until it is let go */
#define FMX_ST_CARD_IN 0x4u    /* a card is in the socket */
#define FMX_ST_MIC 0x8u        /* the mic is running */

#define FMX_AUDIO_MAX 248u

typedef struct {
    uint16_t count;            /* real samples, 0..the number asked for */
    uint8_t flags;             /* FMX_AUDIO_RUNNING, FMX_AUDIO_OVERRUN (samples were lost since the last read) */
    uint8_t pad;
    uint32_t seq;              /* index of samples[0] since FMX_OP_MIC_START: a gap means samples were lost */
} fmx_audio_hdr_t;

typedef struct {
    fmx_audio_hdr_t h;
    int16_t samples[FMX_AUDIO_MAX];   /* mono, signed 16-bit */
} fmx_audio_t;

#define FMX_AUDIO_RUNNING 0x1u
#define FMX_AUDIO_OVERRUN 0x2u

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(fmx_id_t) == 16, "fmx_id_t");
_Static_assert(sizeof(fmx_audio_hdr_t) == 8, "fmx_audio_hdr_t");
#endif
