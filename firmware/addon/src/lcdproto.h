/* The FMX v2 protocol's RP2354 side (../../common/fmx_proto.h): what the FM-1 sends on the LCD's select, byte by
 * byte, decoded. Plain C, hardware free, host tested (tests/test_lcdproto.c). The hardware behind it (the switches,
 * the panel, the mic, the LED) is reached through lp_hw_t.
 *
 * lcd_bus.c feeds it: every byte the FM-1 sends while LCD_CS is low (with its D/C), a deselect when CS rises, and the
 * time (lp_tick, a few times a millisecond at least).
 * After an op that answers, lp_reply() has the reply (FMX_SYNC first) for the next read selection; lcd_bus.c sends
 * it, ignores the bytes it hears meanwhile (lp_byte drops them while a reply is out), and calls lp_reply_sent(). A
 * reply nobody reads within FMX_REPLY_TIMEOUT_MS is dropped (lp_tick).
 * The storage ops (FMX_OP_FS, FMX_OP_MEM_WRITE) call storage.h's core 0 side, which posts jobs for core 1 and never waits; while a
 * recording runs lp_tick moves the mic's samples (lp_hw_t.mic_take) into its ring (storage_rec_push) and stops the mic when it ends.
 * The knock is a lease: every valid op renews it, and FMX_LEASE_MS without one is as if the FM-1 had gone: lp_release.
 * The switches change only between transfers: an op (or the lease) only says which side each should be on, and
 * lp_deselect / lp_tick make it so, once bus_idle says LCD_CS is high. The card's goes back only after card_hold says
 * the RP2354 has finished with it (it may take a few ms: a write in hand): FMX_ST_CARD (FMX_OP_ID's state) stays
 * set until U9 has moved, so an FM-1 that wants to be sure polls it before it mounts.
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
    bool (*panel_busy)(void *ctx);                      /* a fill (or bytes behind it) is still going out on the panel */
    bool (*bus_idle)(void *ctx);                        /* LCD_CS is high now: the switches may change */
    /* The card's owner on the RP2354's side (storage.c), 0 = none. Called (every lp_tick, deselect and release) while U9
     * is on the RP2354's side, with whether the card is still wanted there: true. When it isn't wanted, the answer says
     * whether the RP2354 has let go (the write in hand finished, FatFs unmounted, the card idle, the pins released):
     * U9 goes back only once it has. Never blocks. */
    bool (*card_hold)(void *ctx, bool want);
    void *ctx;
} lp_hw_t;

typedef struct {
    uint32_t bytes, deselects, knocks, ops, replies, ignored, forwarded;
    uint32_t bad_args;     /* an op's data cut short by the next command */
    uint32_t reply_timeouts, lease_expiries;
    uint32_t fill_drops;   /* FILLs dropped: the queue was full */
} lp_stats_t;

#define LP_FILLQ 4u            /* FILLs waiting for the switch or for the one before */
typedef struct {
    const lp_hw_t *hw;
    bool knocked;          /* the FM-1 has said FMX_KNOCK: ops are live */
    uint8_t knock_pos;     /* 0: not after a NOP; 1..4: after the NOP, that many knock bytes matched; 5: other */
    bool display, card;    /* who should have the panel, the card: true = the RP2354 */
    bool sw_display, sw_card;   /* who has them: the switches as they are (they follow display, card between transfers) */
    bool forwarding;       /* display mode: the current command is the panel's (passed on, with its data) */
    uint8_t op;            /* the op collecting its data, 0 if none */
    uint8_t args[FMX_ARGS_MAX];
    unsigned nargs;
    bool reply_out;        /* a reply waits for (or is in) its read selection */
    bool reply_reading;    /* its read selection has begun (lp_reply_started) */
    uint32_t now_ms;       /* lp_tick's time */
    uint32_t reply_ms;     /* when the reply was made */
    uint32_t lease_ms;     /* when the last valid op came */
    uint8_t reply[1 + sizeof(fmx_audio_t)];
    unsigned reply_len;
    uint8_t fs_rej;        /* FMX_E_* of the last FMX_OP_FS / FMX_OP_MEM_WRITE job command (FMX_FS_STATUS's rej) */
    bool rec_mic;          /* a recording (FMX_FS_REC_START) owns the mic: lp_tick feeds its ring from it */
    bool rec_first;        /* ... and has not taken a sample yet */
    uint32_t rec_seq;      /* the mic's sequence number expected next */
    uint16_t fillq[LP_FILLQ][5];   /* the FILLs asked for and not yet started, oldest first */
    unsigned fillq_n;
    lp_stats_t st;
} lp_t;

void lp_init(lp_t *p, const lp_hw_t *hw);
void lp_byte(lp_t *p, bool dc, uint8_t b);
void lp_deselect(lp_t *p);
void lp_resync(lp_t *p);
uint8_t lp_state(lp_t *p);             /* the FMX_ST_* bits FMX_OP_ID answers with */
/* lcd_bus.c's question before arming a reply: is it too late (the read selection begun, or come and gone)? markers:
 * selections that ended since the reply was made; sel_bytes: bytes heard in the selection going on now; cs_idle: CS
 * high now. The op's own selection ends at most once after its reply is made; anything after that is the read. */
static inline bool lp_arm_late(unsigned markers, unsigned sel_bytes, bool cs_idle)
{
    if (markers == 0)
        return false;                      /* still in the op's own selection (or it ended and nothing since) */
    if (markers >= 2u)
        return true;                       /* a whole selection after the op's: the read came and went */
    return sel_bytes > 0 || !cs_idle;      /* the op's selection over, and the next (the read) already begun */
}               /* bytes were lost (the receive ring ran over): an op in progress is dropped */
/* words the DMA has produced, as a running count: `halves` half rings finished (counted by the half-ring interrupt), `pend`
 * a finished half whose interrupt hasn't run yet, `idx` the write position in the ring (words) */
static inline uint32_t lp_produced(uint32_t halves, bool pend, uint32_t idx, uint32_t half_words)
{
    return (halves + (pend ? 1u : 0u)) * half_words + (idx & (half_words - 1u));
}
/* the ring's overrun test (lcd_bus.c): produced and rd are running word counts that may wrap past 2^32; only the difference
 * counts. More than a whole ring unread means the DMA has overwritten words not yet decoded */
static inline bool lp_lapped(uint32_t produced, uint32_t rd, uint32_t ring_words)
{
    return produced - rd > ring_words;
}
/* the reply for the next read selection (FMX_SYNC, then its bytes), or 0 */
const uint8_t *lp_reply(lp_t *p, unsigned *len);
void lp_reply_sent(lp_t *p);
void lp_reply_started(lp_t *p);        /* the read selection has begun: the reply's timeout stops */
void lp_tick(lp_t *p, uint32_t now_ms);    /* the time: reply timeout, lease, pending switch changes */
void lp_release(lp_t *p);              /* forget the knock: both switches back to the FM-1 (at the next gap), mic off */

/* The receiver's word (lcd_bus.pio): bits 8..2 = data bits 7..1, bit 1 = D/C, bit 0 = data bit 0. A marker (a word
 * above 0x1FF) is a deselect. */
#define LP_MARKER 0xFFFFFFFFu
static inline uint8_t lp_word_byte(uint32_t w) { return (uint8_t)(((w >> 1) & 0xFEu) | (w & 1u)); }
static inline bool lp_word_dc(uint32_t w) { return (w >> 1) & 1u; }
