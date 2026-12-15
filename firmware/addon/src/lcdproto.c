#include "lcdproto.h"

#include <string.h>

#define FW_MAJOR 2
#define FW_MINOR 0

static const uint8_t op_args[] = FMX_OP_ARGS;

static bool is_fmx_op(uint8_t c) { return c >= FMX_OP_FIRST && c <= FMX_OP_LAST; }

void lp_init(lp_t *p, const lp_hw_t *hw)
{
    memset(p, 0, sizeof *p);
    p->hw = hw;
}

static uint16_t u16(const uint8_t *a) { return (uint16_t)(a[0] | a[1] << 8); }

static void put_reply(lp_t *p, const void *body, unsigned n)
{
    p->reply[0] = FMX_SYNC;
    memcpy(p->reply + 1, body, n);
    p->reply_len = 1u + n;
    p->reply_out = true;
    p->reply_reading = false;
    p->reply_ms = p->now_ms;
    p->st.replies++;
}

static uint8_t state_bits(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    return (uint8_t)((p->display ? FMX_ST_DISPLAY : 0) | (p->sw_card ? FMX_ST_CARD : 0) |
                     (h->card_in(h->ctx) ? FMX_ST_CARD_IN : 0) | (h->mic_running(h->ctx) ? FMX_ST_MIC : 0));
}

/* The switches follow display and card, between transfers only (the TMUX1574s take ~350 ns to settle, and a clock
 * edge into the wrong side in the middle of a selection is a glitch to the panel or the card). */
static void apply_switches(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    bool card_free = true;
    if (p->sw_card && h->card_hold)
        card_free = h->card_hold(h->ctx, p->card);     /* (true while it is still wanted) */
    if (p->sw_display == p->display && p->sw_card == p->card)
        return;
    if (!h->bus_idle(h->ctx))
        return;
    if (p->sw_display != p->display) {
        p->sw_display = p->display;
        h->set_display(h->ctx, p->display);
    }
    if (p->sw_card != p->card && card_free) {   /* (a card going back waits until the RP2354 is done with it) */
        p->sw_card = p->card;
        h->set_card(h->ctx, p->card);
    }
}

static void run_op(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    const uint8_t *a = p->args;
    p->st.ops++;
    p->lease_ms = p->now_ms;
    switch (p->op) {
    case FMX_OP_ID: {
        fmx_id_t id;
        memset(&id, 0, sizeof id);
        id.magic = FMX_MAGIC;
        id.proto = FMX_PROTO_VERSION;
        id.fw_major = FW_MAJOR;
        id.fw_minor = FW_MINOR;
        id.caps = FMX_CAP_MIC | FMX_CAP_DISPLAY | FMX_CAP_CARD;
        id.mic_rate_mhz = 44117647u;
        id.state = state_bits(p);
        put_reply(p, &id, sizeof id);
        break;
    }
    case FMX_OP_MIC_START:
        h->mic_start(h->ctx, a[0] > 8u ? 8u : a[0]);
        break;
    case FMX_OP_MIC_STOP:
        h->mic_stop(h->ctx);
        break;
    case FMX_OP_MIC_READ: {
        static fmx_audio_t au;
        unsigned max = u16(a);
        if (max < 1u || max > FMX_AUDIO_MAX)
            max = FMX_AUDIO_MAX;
        memset(&au, 0, sizeof au);
        bool over = false;
        unsigned n = h->mic_take(h->ctx, au.samples, max, &au.h.seq, &over);
        au.h.count = (uint16_t)n;
        au.h.flags = (uint8_t)((h->mic_running(h->ctx) ? FMX_AUDIO_RUNNING : 0) | (over ? FMX_AUDIO_OVERRUN : 0));
        put_reply(p, &au, sizeof au.h + 2u * max);       /* the size asked for: the FM-1 reads exactly that */
        break;
    }
    case FMX_OP_LED:
        h->led(h->ctx, a[0]);
        break;
    case FMX_OP_DISPLAY:
        if ((a[0] != 0) != p->display) {
            h->panel_end(h->ctx);
            p->display = a[0] != 0;     /* (the switch follows at the next gap) */
        }
        break;
    case FMX_OP_FILL:
        if (p->display)
            h->panel_fill(h->ctx, u16(a), u16(a + 2), u16(a + 4), u16(a + 6), u16(a + 8));
        break;
    case FMX_OP_CARD:
        if ((a[0] != 0) != p->card) {
            p->card = a[0] != 0;
        }
        break;
    case FMX_OP_KEEPALIVE:              /* the lease, renewed above */
        break;
    }
    p->op = 0;
}

/* a knock is a fresh start: whatever the FM-1 had set up before (it may have reset) is given back */
static void knock_reset(lp_t *p)
{
    if (p->display)
        p->hw->panel_end(p->hw->ctx);
    p->display = p->card = false;
    p->forwarding = false;
    p->op = 0;
    p->reply_out = p->reply_reading = false;
}

static void knock_track(lp_t *p, bool dc, uint8_t b)
{
    if (!dc) {
        p->knock_pos = b == 0x00 ? 1u : 0u;
        return;
    }
    if (p->knock_pos >= 1u && p->knock_pos <= 4u) {
        if (b == (uint8_t)FMX_KNOCK[p->knock_pos - 1u]) {
            if (++p->knock_pos == 5u) {
                knock_reset(p);
                p->knocked = true;
                p->lease_ms = p->now_ms;
                p->st.knocks++;
            }
        } else {
            p->knock_pos = 5u;
        }
    }
}

void lp_byte(lp_t *p, bool dc, uint8_t b)
{
    const lp_hw_t *h = p->hw;
    p->st.bytes++;
    knock_track(p, dc, b);              /* (also while a reply waits: a new knock always gets through, and ends it) */
    if (p->reply_out) {                 /* the read selection: what we hear is our own reply on D/C, and 0xFF */
        p->st.ignored++;
        return;
    }
    if (!dc) {                          /* a command */
        if (p->op) {                    /* the op before it was cut short */
            p->st.bad_args++;
            p->op = 0;
        }
        if (p->knocked && is_fmx_op(b)) {
            p->forwarding = false;
            p->op = b;
            p->nargs = 0;
            if (op_args[b - FMX_OP_FIRST] == 0u)
                run_op(p);
            return;
        }
        p->forwarding = p->display;     /* the panel's own command: passed on in display mode */
    } else if (p->op) {                 /* an op's data */
        if (p->nargs < sizeof p->args)
            p->args[p->nargs++] = b;
        if (p->nargs >= op_args[p->op - FMX_OP_FIRST])
            run_op(p);
        return;
    }
    if (p->forwarding) {
        h->panel_byte(h->ctx, dc, b);
        p->st.forwarded++;
    }
}

void lp_deselect(lp_t *p)
{
    p->st.deselects++;
    if (p->display && !p->reply_out)
        p->hw->panel_end(p->hw->ctx);
    apply_switches(p);
}

const uint8_t *lp_reply(lp_t *p, unsigned *len)
{
    if (!p->reply_out)
        return 0;
    *len = p->reply_len;
    return p->reply;
}

void lp_reply_sent(lp_t *p) { p->reply_out = p->reply_reading = false; }
void lp_reply_started(lp_t *p) { p->reply_reading = true; }

void lp_release(lp_t *p)
{
    if (p->display)
        p->hw->panel_end(p->hw->ctx);
    if (p->hw->mic_running(p->hw->ctx))
        p->hw->mic_stop(p->hw->ctx);
    p->knocked = false;
    p->knock_pos = 0;
    p->display = p->card = false;
    p->forwarding = false;
    p->op = 0;
    p->reply_out = p->reply_reading = false;
    apply_switches(p);
}

void lp_tick(lp_t *p, uint32_t now_ms)
{
    p->now_ms = now_ms;
    if (p->reply_out && !p->reply_reading && now_ms - p->reply_ms > FMX_REPLY_TIMEOUT_MS) {
        p->reply_out = false;           /* nobody came to read it */
        p->st.reply_timeouts++;
    }
    if (p->knocked && now_ms - p->lease_ms > FMX_LEASE_MS) {
        p->st.lease_expiries++;         /* the FM-1 has gone quiet (reset, crashed): back to an m-card */
        lp_release(p);
    }
    apply_switches(p);
}
