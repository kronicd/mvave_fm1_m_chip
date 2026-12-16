#include "lcdproto.h"

#include <stddef.h>
#include <string.h>

#include "storage.h"

#define FW_MAJOR 2
#define FW_MINOR 1                 /* 2.1: the storage ops (FMX_OP_FS, FMX_OP_MEM_WRITE) */

static const uint8_t op_args[] = FMX_OP_ARGS;

static bool is_fmx_op(uint8_t c) { return c >= FMX_OP_FIRST && c <= FMX_OP_LAST && op_args[c - FMX_OP_FIRST] != FMX_ARGS_NONE; }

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
    /* (the switches as they are, not as asked: FMX_OP_DISPLAY only takes effect at the next gap, and an FM-1 drawing
     * on the strength of the request drew into the switch's other side: issue #2. The card's bit was already so) */
    return (uint8_t)((p->sw_display ? FMX_ST_DISPLAY : 0) | (p->sw_card ? FMX_ST_CARD : 0) |
                     (h->card_in(h->ctx) ? FMX_ST_CARD_IN : 0) | (h->mic_running(h->ctx) ? FMX_ST_MIC : 0) |
                     ((p->fillq_n || h->panel_busy(h->ctx)) ? FMX_ST_BUSY : 0));
}

/* The queued FILLs, started one at a time, only with U8 on the RP2354's side and the panel done with the one before
 * (issue #4: a FILL taken while the switch was still on the FM-1's side was drawn into nothing, and a second one made the
 * first finish synchronously, 36 ms with the bus loop held). */
static void fills_pump(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    if (!p->fillq_n || !p->sw_display || h->panel_busy(h->ctx))
        return;
    const uint16_t *f = p->fillq[0];
    h->panel_fill(h->ctx, f[0], f[1], f[2], f[3], f[4]);
    p->fillq_n--;
    memmove(p->fillq[0], p->fillq[1], p->fillq_n * sizeof p->fillq[0]);
}

/* The switches follow display and card, between transfers only (the TMUX1574s take ~350 ns to settle, and a clock
 * edge into the wrong side in the middle of a selection is a glitch to the panel or the card). */
static void apply_switches(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    bool card_free = true;
    if (p->sw_card && h->card_hold)
        card_free = h->card_hold(h->ctx, p->card);     /* (true while it is still wanted) */
    if (!p->display && !p->sw_display)
        p->fillq_n = 0;                 /* (never ours, or given up: nothing to draw them on) */
    if (p->sw_display == p->display && p->sw_card == p->card)
        return;
    if (!h->bus_idle(h->ctx))
        return;
    /* the panel goes back only once its fills are out (the idle check is made here, just before the switch moves) */
    if (p->sw_display != p->display && (p->display || (!p->fillq_n && !h->panel_busy(h->ctx)))) {
        p->sw_display = p->display;
        h->set_display(h->ctx, p->display);
    }
    if (p->sw_card != p->card && card_free) {   /* (a card going back waits until the RP2354 is done with it) */
        p->sw_card = p->card;
        h->set_card(h->ctx, p->card);
    }
}

static void service(lp_t *p)
{
    fills_pump(p);
    apply_switches(p);
    fills_pump(p);
}

/* the recording's feed: the mic's samples into storage's ring (a gap in the mic's sequence is silence there, and counted) */
static void rec_pump(lp_t *p)
{
    const lp_hw_t *h = p->hw;
    static int16_t buf[FMX_AUDIO_MAX];
    for (unsigned i = 0; i < 4u; i++) {                 /* (a few blocks a pass: the loop comes round again at once) */
        unsigned room = storage_rec_space();
        if (!room)
            break;
        unsigned want = room < FMX_AUDIO_MAX ? room : FMX_AUDIO_MAX;
        uint32_t seq = 0;
        bool over = false;
        unsigned n = h->mic_take(h->ctx, buf, want, &seq, &over);
        uint32_t lost = p->rec_first ? 0u : seq - p->rec_seq;
        p->rec_first = false;
        p->rec_seq = seq + n;
        if (n || lost)
            storage_rec_push(buf, n, lost);
        if (n < want)
            break;
    }
}

static void rec_mic_stop(lp_t *p)
{
    if (p->rec_mic)
        p->hw->mic_stop(p->hw->ctx);
    p->rec_mic = false;
}

/* FMX_OP_FS's sub-commands that answer, and the ones that start something */
static void run_fs(lp_t *p)
{
    fmx_fs_cmd_t c;
    memcpy(&c, p->args, sizeof c);
    switch (c.cmd) {
    case FMX_FS_STATUS: {
        fmx_fs_status_t s;
        storage_job_status(&s);
        s.rej = p->fs_rej;
        put_reply(p, &s, sizeof s);
        return;
    }
    case FMX_FS_LIST_READ: {
        static fmx_fs_page_t pg;
        unsigned n = c.n >= 1u && c.n <= FMX_LIST_PAGE ? c.n : FMX_LIST_PAGE;
        storage_list_page(c.a, n, &pg);
        put_reply(p, &pg, offsetof(fmx_fs_page_t, e) + n * sizeof pg.e[0]);
        return;
    }
    case FMX_FS_MEM_READ: {
        static fmx_fs_mem_t m;
        unsigned n = c.n >= 1u && c.n <= FMX_MEM_MAX ? c.n : FMX_MEM_MAX;
        m.pad = 0;
        m.err = storage_mem_read(c.a, m.data, n);
        m.len = m.err ? 0u : (uint16_t)n;
        if (m.err)
            memset(m.data, 0, n);
        put_reply(p, &m, offsetof(fmx_fs_mem_t, data) + n);
        return;
    }
    case FMX_FS_LIST:
    case FMX_FS_LOAD:
    case FMX_FS_SAVE:
    case FMX_FS_REC_START:
        if (!p->sw_card) {                              /* (the switch isn't on the RP2354's side yet, or any more) */
            p->fs_rej = FMX_E_NOT_OURS;
            return;
        }
        break;
    case FMX_FS_REC_STOP:
        if (p->rec_mic)
            rec_pump(p);                                /* what the mic holds goes in first */
        break;
    default:
        break;
    }
    p->fs_rej = storage_job_start(&c);
    if (p->fs_rej)
        return;
    if (c.cmd == FMX_FS_REC_START) {                    /* the recorder owns the mic: (re)started at its gain */
        p->hw->mic_start(p->hw->ctx, c.flags > 8u ? 8u : c.flags);
        p->rec_mic = true;
        p->rec_first = true;
    } else if (c.cmd == FMX_FS_REC_STOP || c.cmd == FMX_FS_ABORT) {
        rec_mic_stop(p);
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
        if (!p->rec_mic)                    /* (a recording owns the mic) */
            h->mic_start(h->ctx, a[0] > 8u ? 8u : a[0]);
        break;
    case FMX_OP_MIC_STOP:
        if (!p->rec_mic)
            h->mic_stop(h->ctx);
        break;
    case FMX_OP_MIC_READ: {
        static fmx_audio_t au;
        unsigned max = u16(a);
        if (max < 1u || max > FMX_AUDIO_MAX)
            max = FMX_AUDIO_MAX;
        memset(&au, 0, sizeof au);
        bool over = false;
        unsigned n = p->rec_mic ? 0u : h->mic_take(h->ctx, au.samples, max, &au.h.seq, &over);
        au.h.count = (uint16_t)n;
        au.h.flags = (uint8_t)((h->mic_running(h->ctx) ? FMX_AUDIO_RUNNING : 0) | (over ? FMX_AUDIO_OVERRUN : 0) |
                               (p->rec_mic ? FMX_AUDIO_RECORDING : 0));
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
        if (!p->display) {
            break;
        } else if (p->fillq_n >= LP_FILLQ) {
            p->st.fill_drops++;
        } else {
            for (unsigned i = 0; i < 5u; i++)
                p->fillq[p->fillq_n][i] = u16(a + 2u * i);
            p->fillq_n++;
            fills_pump(p);              /* (started now if the panel is ours and free, else when it is) */
        }
        break;
    case FMX_OP_CARD:
        if ((a[0] != 0) != p->card) {
            p->card = a[0] != 0;
        }
        break;
    case FMX_OP_KEEPALIVE:              /* the lease, renewed above */
        break;
    case FMX_OP_FS:
        run_fs(p);
        break;
    case FMX_OP_MEM_WRITE: {
        fmx_mem_wr_t w;
        memcpy(&w, a, sizeof w);
        p->fs_rej = w.len >= 1u && w.len <= FMX_MEM_WR_MAX ? storage_mem_write(w.addr, w.data, w.len) : FMX_E_ARG;
        break;
    }
    }
    p->op = 0;
}

/* a knock is a fresh start: whatever the FM-1 had set up before (it may have reset) is given back */
static void knock_reset(lp_t *p)
{
    if (p->display)
        p->hw->panel_end(p->hw->ctx);
    p->display = p->card = false;
    p->fillq_n = 0;
    p->forwarding = false;
    p->op = 0;
    p->fs_rej = 0;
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
    service(p);
}

uint8_t lp_state(lp_t *p) { return state_bits(p); }

void lp_resync(lp_t *p)
{
    if (p->op)
        p->st.bad_args++;               /* (counted as cut short, as a command arriving mid-op is) */
    p->op = 0;
    p->nargs = 0;
    p->knock_pos = 0;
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
    p->rec_mic = false;                 /* (the mic is stopped above; the recording ends with the card's hand-back) */
    p->knock_pos = 0;
    p->display = p->card = false;
    p->fillq_n = 0;
    p->forwarding = false;
    p->op = 0;
    p->reply_out = p->reply_reading = false;
    service(p);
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
    service(p);
    if (p->rec_mic) {
        if (storage_rec_active())
            rec_pump(p);
        else
            rec_mic_stop(p);            /* the recording ended (its limit, a failure, the card going): the mic with it */
    }
}
