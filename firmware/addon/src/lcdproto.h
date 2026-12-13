/* The FMX v2 protocol's RP2354 side (../../common/fmx_proto.h): what the FM-1 sends on the LCD's select, byte by
 * byte, decoded. Plain C, hardware free, host tested (tests/test_lcdproto.c). The hardware behind it (the switches,
 * the panel, the mic, the LED) is reached through lp_hw_t.
 *
 * lcd_bus.c feeds it: every byte the FM-1 sends while LCD_CS is low (with its D/C), and a deselect when CS rises.
 * After an op that answers, lp_reply() has the reply (FMX_SYNC first) for the next read selection; lcd_bus.c sends
 * it, ignores the bytes it hears meanwhile (lp_byte drops them while a reply is out), and calls lp_reply_sent().
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "../../common/fmx_proto.h"

typedef struct {
    void (*panel_byte)(void *ctx, bool dc, uint8_t b);  /* display mode: a byte for the panel, D/C as the FM-1 sent it */
    void (*panel_end)(void *ctx);                       /* the FM-1's selection ended: the panel's too */
    void (*panel_fill)(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t rgb565);
    void (*set_display)(void *ctx, bool rp);            /* switch U8: the panel to the RP2354 (true) or the FM-1 */
    void (*set_card)(void *ctx, bool rp);               /* switch U9 */
    void (*mic_start)(void *ctx, unsigned gain);
    void (*mic_stop)(void *ctx);
    bool (*mic_running)(void *ctx);
    unsigned (*mic_take)(void *ctx, int16_t *dst, unsigned max, uint32_t *seq, bool *overrun);
    void (*led)(void *ctx, unsigned mode);
    bool (*card_in)(void *ctx);
    void *ctx;
} lp_hw_t;

typedef struct {
    uint32_t bytes, deselects, knocks, ops, replies, ignored, forwarded;
    uint32_t bad_args;     /* an op's data cut short by the next command */
} lp_stats_t;

typedef struct {
    const lp_hw_t *hw;
    bool knocked;          /* the FM-1 has said FMX_KNOCK: ops are live */
    uint8_t knock_pos;     /* 0: not after a NOP; 1..4: after the NOP, that many knock bytes matched; 5: other */
    bool display, card;    /* who has the panel, the card: true = the RP2354 */
    bool forwarding;       /* display mode: the current command is the panel's (passed on, with its data) */
    uint8_t op;            /* the op collecting its data, 0 if none */
    uint8_t args[16];
    unsigned nargs;
    bool reply_out;        /* a reply waits for (or is in) its read selection */
    uint8_t reply[1 + sizeof(fmx_audio_t)];
    unsigned reply_len;
    lp_stats_t st;
} lp_t;

void lp_init(lp_t *p, const lp_hw_t *hw);
void lp_byte(lp_t *p, bool dc, uint8_t b);
void lp_deselect(lp_t *p);
/* the reply for the next read selection (FMX_SYNC, then its bytes), or 0 */
const uint8_t *lp_reply(lp_t *p, unsigned *len);
void lp_reply_sent(lp_t *p);

/* The receiver's word (lcd_bus.pio): bits 8..2 = data bits 7..1, bit 1 = D/C, bit 0 = data bit 0. A marker (a word
 * above 0x1FF) is a deselect. */
#define LP_MARKER 0xFFFFFFFFu
static inline uint8_t lp_word_byte(uint32_t w) { return (uint8_t)(((w >> 1) & 0xFEu) | (w & 1u)); }
static inline bool lp_word_dc(uint32_t w) { return (w >> 1) & 1u; }
