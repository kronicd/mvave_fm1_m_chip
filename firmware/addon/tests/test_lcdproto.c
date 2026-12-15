/* Host test: the FM-1's side (fmx_client.c, and mic_example.c on top) against the RP2354's protocol engine
 * (lcdproto.c), through a model of the LCD bus between them: what the FM-1 sends while LCD_CS is low goes to
 * lp_byte, each CS rise to lp_deselect, and a read selection gets lp_reply's bytes the way lcd_tx sends them (its
 * first byte not ours, then the reply, the FM-1 sending 0xFF meanwhile). The mic, the panel and FatFs are models.
 *
 *   make -C firmware/addon/tests
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/fmx_client.h"
#include "../src/lcdproto.h"
#include "ff.h"

static int fails;
#define CHECK(c, ...)                                                                                                 \
    do {                                                                                                              \
        if (!(c)) {                                                                                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                               \
            printf(__VA_ARGS__);                                                                                      \
            printf("\n");                                                                                             \
            fails++;                                                                                                  \
        }                                                                                                             \
    } while (0)

/* ---- the RP2354's hardware, modelled ------------------------------------------------------------------------- */
static struct {
    bool display, card, mic_on, card_in;
    unsigned gain, led;
    uint32_t mic_seq;            /* the next sample's index */
    uint32_t mic_avail;          /* samples waiting */
    uint32_t mic_lost;           /* to report as an overrun once */
    uint8_t panel[4096];         /* bytes passed to the panel, D/C in bit 8 of panel_dc */
    uint16_t panel_dc[4096];
    unsigned npanel, panel_ends;
    unsigned fills;
    uint16_t fill[5];
    unsigned hold_calls;
    bool hold_want, hold_released;
} hwm;

static void m_panel_byte(void *c, bool dc, uint8_t b)
{
    (void)c;
    if (hwm.npanel < sizeof hwm.panel)
        hwm.panel_dc[hwm.npanel++] = (uint16_t)(b | (dc ? 0x100 : 0));
}
static void m_panel_end(void *c) { (void)c; hwm.panel_ends++; }
static void m_panel_fill(void *c, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t col)
{
    (void)c;
    hwm.fills++;
    uint16_t f[5] = {x0, y0, x1, y1, col};
    memcpy(hwm.fill, f, sizeof f);
}
static void m_set_display(void *c, bool rp) { (void)c; hwm.display = rp; }
static void m_set_card(void *c, bool rp) { (void)c; hwm.card = rp; }
static void m_mic_start(void *c, unsigned g)
{
    (void)c;
    hwm.mic_on = true;
    hwm.gain = g;
    hwm.mic_seq = 0;
    hwm.mic_avail = 0;
}
static void m_mic_stop(void *c) { (void)c; hwm.mic_on = false; }
static bool m_mic_running(void *c) { (void)c; return hwm.mic_on; }
static int16_t mic_value(uint32_t i) { return (int16_t)(i * 7u - 1000u); }   /* a known ramp */
static unsigned m_mic_take(void *c, int16_t *d, unsigned max, uint32_t *seq, bool *over)
{
    (void)c;
    if (hwm.mic_lost) {                     /* a gap, as a ring that ran over */
        hwm.mic_seq += hwm.mic_lost;
        hwm.mic_lost = 0;
        *over = true;
    }
    unsigned n = hwm.mic_avail < max ? hwm.mic_avail : max;
    *seq = hwm.mic_seq;
    for (unsigned i = 0; i < n; i++)
        d[i] = mic_value(hwm.mic_seq + i);
    hwm.mic_seq += n;
    hwm.mic_avail -= n;
    return n;
}
static void m_led(void *c, unsigned m) { (void)c; hwm.led = m; }
static bool m_card_in(void *c) { (void)c; return hwm.card_in; }

static bool m_card_hold(void *c, bool want)
{
    (void)c;
    hwm.hold_calls++;
    hwm.hold_want = want;
    return want || hwm.hold_released;
}

static bool cs_low;
static bool m_bus_idle(void *c) { (void)c; return !cs_low; }

static const lp_hw_t mhw = {m_panel_byte, m_panel_end, m_panel_fill, m_set_display, m_set_card, m_mic_start,
                            m_mic_stop, m_mic_running, m_mic_take, m_led, m_card_in, m_bus_idle, m_card_hold, 0};
static lp_t eng;
static uint32_t clock_ms;      /* the time lp_tick is given */
static void tick(uint32_t ms) { clock_ms += ms; lp_tick(&eng, clock_ms); }

/* ---- the bus between them ------------------------------------------------------------------------------------ */
static unsigned stray_reads;
static bool slow_clock;                    /* fmx_io_t.slow: the SPI clock the RP2354 can follow */
static unsigned fast_writes, slow_writes;  /* LCD writes at the panel's clock, and at the slow one */   /* read selections with no reply waiting (the FM-1 then sees the pull-up) */

static void bus_select(void) { cs_low = true; }
static void bus_deselect(void)
{
    bool was = cs_low;
    cs_low = false;                        /* (CS is high when lp_deselect hears of it) */
    if (was)
        lp_deselect(&eng);
}
static void bus_byte(bool dc, uint8_t b)
{
    assert(cs_low);
    lp_byte(&eng, dc, b);
}

/* fm1-base's lcd_cmd / lcd_data each raise CS when done: model that (the protocol must allow it) */
static void io_cmd(void *c, uint8_t b)
{
    (void)c;
    if (slow_clock)
        slow_writes++;
    else
        fast_writes++;
    bus_select();
    bus_byte(false, b);
    bus_deselect();
}
static void io_data(void *c, const uint8_t *p, unsigned n)
{
    (void)c;
    if (slow_clock)
        slow_writes++;
    else
        fast_writes++;
    bus_select();
    for (unsigned i = 0; i < n; i++)
        bus_byte(true, p[i]);
    bus_deselect();
}
/* the read selection, as fm1_sd_open / fm1_sd_xfer / fm1_sd_close do it, against lcd_tx (lcd_bus.pio) */
static void io_read(void *c, uint8_t *p, unsigned n)
{
    (void)c;
    unsigned len = 0;
    const uint8_t *r = lp_reply(&eng, &len);   /* what lcd_bus.c armed lcd_tx with */
    bus_select();
    bus_byte(false, 0x00);                     /* fm1_sd_open's NOP: lcd_tx lets it go by */
    if (r)
        lp_reply_started(&eng);                /* lcd_bus.c: the read selection has begun */
    for (unsigned i = 0; i < n; i++) {
        uint8_t v = 0xFF;                      /* the pull-up, with nothing driving */
        if (r && i < len)
            v = r[i];
        if (i == 0)
            v |= 0x80;                         /* the reply's first bit is always the pull-up's */
        p[i] = v;
        bus_byte(v & 1, 0xFF);                 /* the RP2354 hears the FM-1's 0xFF, D/C = its own bits */
    }
    bus_byte(true, 0xFF);                      /* fm1_sd_close's byte */
    bus_deselect();
    if (r)
        lp_reply_sent(&eng);                   /* lcd_bus.c: the read selection is over */
    else
        stray_reads++;
}
static unsigned delays_until_release;    /* the owner lets go after this many of the FM-1's delays (0: as it is) */
static void tick(uint32_t ms);
static void io_delay(void *c, unsigned us)
{
    (void)c;
    if (us >= 1000u) {                         /* a long wait: the RP2354's loop runs meanwhile */
        if (delays_until_release && --delays_until_release == 0)
            hwm.hold_released = true;
        tick(us / 1000u);
    }
}
static void io_slow(void *c, bool on)
{
    (void)c;
    assert(!cs_low);                           /* between transfers */
    slow_clock = on;
}
static const fmx_io_t io = {io_cmd, io_data, io_read, io_delay, io_slow, 0};

/* ---- FatFs, one file in memory ------------------------------------------------------------------------------- */
static uint8_t file[1 << 20];
static uint32_t file_len;
FRESULT f_open(FIL *f, const char *path, BYTE mode)
{
    (void)path;
    (void)mode;
    f->pos = 0;
    file_len = 0;
    return FR_OK;
}
FRESULT f_write(FIL *f, const void *buf, UINT n, UINT *bw)
{
    if (f->pos + n > sizeof file)
        return FR_DISK_ERR;
    memcpy(file + f->pos, buf, n);
    f->pos += n;
    if (f->pos > file_len)
        file_len = f->pos;
    *bw = n;
    return FR_OK;
}
FRESULT f_lseek(FIL *f, uint32_t ofs)
{
    f->pos = ofs;
    return FR_OK;
}
FRESULT f_close(FIL *f)
{
    (void)f;
    return FR_OK;
}

#include "../../common/examples/mic_example.c"

static void reset(void)
{
    memset(&hwm, 0, sizeof hwm);
    hwm.card_in = true;
    hwm.hold_released = true;
    lp_init(&eng, &mhw);
    stray_reads = 0;
    cs_low = slow_clock = false;
    fast_writes = slow_writes = 0;
    clock_ms = 5000;
    lp_tick(&eng, clock_ms);
}

static int keep_going_feed(void)
{
    hwm.mic_avail += 300;                      /* the mic keeps producing while we record */
    return 1;
}

int main(void)
{
    /* the receiver's word layout (lcd_bus.pio): bits 8..2 = data 7..1, bit 1 = D/C, bit 0 = data 0 */
    for (unsigned b = 0; b < 256; b++)
        for (unsigned dc = 0; dc < 2; dc++) {
            uint32_t w = ((b >> 1) << 2) | (dc << 1) | (b & 1u);
            CHECK(lp_word_byte(w) == b && lp_word_dc(w) == (bool)dc, "word %03x", (unsigned)w);
        }

    /* 1. m-card mode: stock firmware's panel traffic, ops among it included, changes nothing */
    reset();
    {
        static const uint8_t init[] = {0x01, 0x11, 0x3A, 0x36, 0x21, 0x29, 0x2A, 0x2B, 0x2C, 0xF0, 0xF5, 0xF7};
        for (unsigned i = 0; i < sizeof init; i++) {
            io_cmd(0, init[i]);
            uint8_t d[4] = {1, 0xF5, 0xF7, 0};
            io_data(0, d, sizeof d);
        }
        uint8_t px[64];
        memset(px, 0xF5, sizeof px);
        io_data(0, px, sizeof px);
        CHECK(!eng.knocked && !hwm.display && !hwm.card, "stock traffic woke the addon");
        CHECK(eng.st.ops == 0 && lp_reply(&eng, &(unsigned){0}) == 0, "an op ran without a knock");
        fmx_id_t id;
        CHECK(!fmx_id(&io, &id), "fmx_id answered without a knock");
        CHECK(stray_reads == 1, "the unanswered read: %u", stray_reads);
        /* a near-knock: NOP, then "FMX1" */
        io_cmd(0, 0x00);
        io_data(0, (const uint8_t *)"FMX1", 4);
        CHECK(!eng.knocked, "a wrong knock woke it");
    }

    /* 2. the knock and the ID */
    reset();
    {
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "fmx_open");
        CHECK(id.magic == FMX_MAGIC && id.proto == FMX_PROTO_VERSION && id.fw_major == 2, "id");
        CHECK(id.caps == (FMX_CAP_MIC | FMX_CAP_DISPLAY | FMX_CAP_CARD), "caps %x", id.caps);
        CHECK(id.mic_rate_mhz == 44117647u && id.state == FMX_ST_CARD_IN, "rate %u state %x", (unsigned)id.mic_rate_mhz,
              id.state);
        CHECK(!hwm.display && !hwm.card, "the knock alone changed the switches");
        CHECK(fmx_id(&io, &id), "fmx_id again");
    }

    /* 3. the mic: start, reads, a gap, the ring and a WAV */
    reset();
    {
        CHECK(fmx_mic_open(&io, 3) == 1 && hwm.mic_on && hwm.gain == 3, "fmx_mic_open");
        fmx_audio_t a;
        CHECK(fmx_read_audio(&io, &a, FMX_AUDIO_MAX) == 0 && (a.h.flags & FMX_AUDIO_RUNNING), "an empty read");
        hwm.mic_avail = 600;
        int n = fmx_read_audio(&io, &a, FMX_AUDIO_MAX);
        CHECK(n == (int)FMX_AUDIO_MAX && a.h.seq == 0, "read 1: %d seq %u", n, (unsigned)a.h.seq);
        int ok = 1;
        for (int i = 0; i < n; i++)
            ok &= a.samples[i] == mic_value((uint32_t)i);
        CHECK(ok, "read 1's samples");
        n = fmx_read_audio(&io, &a, 100);
        CHECK(n == 100 && a.h.seq == FMX_AUDIO_MAX, "a short read: %d seq %u", n, (unsigned)a.h.seq);

        static fmx_ring_t ring;
        memset(&ring, 0, sizeof ring);
        ring.next_seq = FMX_AUDIO_MAX + 100;
        hwm.mic_lost = 50;                     /* the RP2354's ring ran over */
        hwm.mic_avail = 1000;
        int added = fmx_mic_pump(&io, &ring, 8);
        CHECK(added == 1000, "pump: %d", added);
        CHECK(ring.lost == 50, "the gap: %u", (unsigned)ring.lost);
        CHECK(ring.s[0] == mic_value(FMX_AUDIO_MAX + 100 + 50), "after the gap: %d", ring.s[0]);

        hwm.mic_avail = 0;
        long rec = fmx_mic_record(&io, "REC/T.WAV", 2000, keep_going_feed);
        CHECK(rec == 2000, "recorded %ld", rec);
        CHECK(file_len == 44 + 4000 && !memcmp(file, "RIFF", 4) && !memcmp(file + 36, "data", 4), "the WAV: %u",
              (unsigned)file_len);
        uint32_t data_len = (uint32_t)(file[40] | file[41] << 8 | file[42] << 16 | (uint32_t)file[43] << 24);
        CHECK(data_len == 4000, "WAV data size %u", (unsigned)data_len);
        fmx_mic_close(&io);
        CHECK(!hwm.mic_on, "fmx_mic_close");
    }

    /* 4. the display: the FM-1's own LCD traffic passed on, a fill, and back */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_display(&io, true);
        CHECK(hwm.display && eng.display, "fmx_display(on)");
        hwm.npanel = 0;
        io_cmd(0, 0x2A);                       /* CASET 0..239, as fm1-base's lcd_window */
        uint8_t ca[4] = {0, 0, 0, 239};
        io_data(0, ca, 4);
        io_cmd(0, 0x2C);
        uint8_t px[6] = {0xF8, 0x00, 0x07, 0xE0, 0x00, 0x1F};
        io_data(0, px, 6);
        static const uint16_t want[] = {0x2A, 0x100, 0x100, 0x100, 0x100 | 239, 0x2C,
                                        0x1F8, 0x100, 0x107, 0x1E0, 0x100, 0x11F};
        CHECK(hwm.npanel == 12 && !memcmp(hwm.panel_dc, want, sizeof want), "passed on: %u bytes", hwm.npanel);
        CHECK(hwm.panel_ends > 0, "the panel's selection ends");
        fmx_fill(&io, 10, 20, 109, 59, 0x07E0);
        CHECK(hwm.fills == 1 && hwm.fill[0] == 10 && hwm.fill[1] == 20 && hwm.fill[2] == 109 && hwm.fill[3] == 59 &&
                  hwm.fill[4] == 0x07E0,
              "fill");
        CHECK(hwm.npanel == 12, "the fill's op itself went to the panel");
        fmx_id_t id;
        CHECK(fmx_id(&io, &id) && (id.state & FMX_ST_DISPLAY), "state: display");
        CHECK(hwm.npanel == 12, "the read selection went to the panel");
        fmx_display(&io, false);
        CHECK(!hwm.display, "fmx_display(off)");
        io_cmd(0, 0x2C);
        CHECK(hwm.npanel == 12, "passed on after the display went back");
    }

    /* 5. the card, the LED */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_card(&io, true);
        CHECK(hwm.card, "fmx_card(on)");
        fmx_card(&io, false);
        CHECK(!hwm.card, "fmx_card(off)");
        fmx_led(&io, 1);
        CHECK(hwm.led == 1, "fmx_led");
    }

    /* 6. an op cut short by the next command: dropped, the next works */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        io_cmd(0, FMX_OP_FILL);
        uint8_t half[4] = {1, 2, 3, 4};
        io_data(0, half, 4);
        io_cmd(0, FMX_OP_LED);
        uint8_t one = 1;
        io_data(0, &one, 1);
        CHECK(eng.st.bad_args == 1 && hwm.fills == 0 && hwm.led == 1, "cut short: bad %u fills %u led %u",
              (unsigned)eng.st.bad_args, hwm.fills, hwm.led);
    }

    /* 7. the knock and every op go out at the slow clock (the panel's own is too fast for lcd_rx) */
    reset();
    {
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "fmx_open");
        fmx_mic_start(&io, 1);
        fmx_led(&io, 1);
        fmx_keepalive(&io);
        fmx_display(&io, true);
        fmx_fill(&io, 0, 0, 9, 9, 1);
        fmx_mic_stop(&io);
        CHECK(fmx_id(&io, &id), "fmx_id");
        CHECK(fast_writes == 0 && slow_writes > 0 && !slow_clock, "slow writes %u, fast %u, left slow: %d", slow_writes,
              fast_writes, slow_clock);
    }

    /* 8. the lease: ops renew it, a quiet FM-1 loses the display, the card and the knock (at a gap, not mid-transfer) */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_display(&io, true);
        fmx_card(&io, true);
        fmx_mic_start(&io, 0);
        CHECK(hwm.display && hwm.card && hwm.mic_on, "all handed over");
        tick(FMX_LEASE_MS - 100);
        CHECK(eng.knocked, "knocked before the lease runs out");
        fmx_keepalive(&io);                    /* renewed */
        tick(FMX_LEASE_MS - 100);
        CHECK(eng.knocked && hwm.display && hwm.card, "the keepalive renewed the lease");
        fmx_led(&io, 2);                       /* any valid op does */
        tick(FMX_LEASE_MS - 1);
        CHECK(eng.knocked, "an op renewed the lease");
        tick(2);
        CHECK(!eng.knocked && !hwm.display && !hwm.card && !hwm.mic_on, "the lease lapsed: knocked %d display %d card %d mic %d",
              eng.knocked, hwm.display, hwm.card, hwm.mic_on);
        CHECK(eng.st.lease_expiries == 1, "counted");
        fmx_id_t id;
        CHECK(!fmx_id(&io, &id), "ops are ignored after the lapse");
        CHECK(fmx_open(&io, &id) && eng.knocked, "a fresh knock works again");
        CHECK(!hwm.display && !hwm.card, "and starts from m-card");

        /* panel traffic alone doesn't keep a lease alive (a rebooting FM-1 sends plenty) */
        fmx_display(&io, true);
        for (int i = 0; i < 20; i++) {
            io_cmd(0, 0x2C);
            tick(100);
        }
        CHECK(!eng.knocked && !hwm.display, "panel traffic isn't a keepalive");

        /* a lapse during a transfer waits for its end */
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_card(&io, true);
        CHECK(hwm.card, "card");
        bus_select();
        bus_byte(false, 0x2C);                 /* the FM-1 is in the middle of a selection... */
        tick(FMX_LEASE_MS + 10);
        CHECK(!eng.knocked && hwm.card, "the knock lapses at once, the card switch waits for CS");
        bus_deselect();
        CHECK(!hwm.card, "the card goes back at the deselect");
    }

    /* 9. a reply nobody reads times out; a fresh knock gets through a waiting reply */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        unsigned n;
        io_cmd(0, FMX_OP_ID);                  /* an op that answers, and no read follows */
        CHECK(lp_reply(&eng, &n) != 0, "a reply waits");
        tick(FMX_REPLY_TIMEOUT_MS);
        CHECK(lp_reply(&eng, &n) != 0, "not yet");
        tick(1);
        CHECK(lp_reply(&eng, &n) == 0 && eng.st.reply_timeouts == 1, "timed out");
        fmx_id_t id;
        CHECK(fmx_id(&io, &id), "the next op and read work");

        io_cmd(0, FMX_OP_ID);
        lp_reply_started(&eng);                /* its read has begun: no timeout while it goes on */
        tick(FMX_REPLY_TIMEOUT_MS * 10);
        CHECK(lp_reply(&eng, &n) != 0, "a read in progress doesn't time out");
        lp_reply_sent(&eng);

        io_cmd(0, FMX_OP_ID);                  /* a reply waits, the client restarted: it knocks again */
        io_cmd(0, 0x00);
        io_data(0, (const uint8_t *)FMX_KNOCK, 4);
        CHECK(lp_reply(&eng, &n) == 0 && eng.st.knocks == 2, "a new knock got through and ended the reply");
        CHECK(fmx_id(&io, &id), "and the ID works");
    }

    /* 10. a switch changes only between transfers */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        bus_select();                          /* the op and its data in one selection, CS left low */
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 1);
        CHECK(eng.display && !hwm.display, "asked for, not switched while CS is low");
        tick(5);
        CHECK(!hwm.display, "a tick doesn't switch it either");
        bus_deselect();
        CHECK(hwm.display && eng.sw_display, "switched at the deselect");

        bus_select();
        bus_byte(false, FMX_OP_CARD);
        bus_byte(true, 1);
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 0);
        CHECK(hwm.display && !hwm.card, "both pending");
        bus_deselect();
        CHECK(!hwm.display && hwm.card, "both applied together at the deselect");

        /* the deselect's CS already low again (a fast cmd / data pair): it waits for the next gap */
        bus_select();
        bus_byte(false, FMX_OP_CARD);
        bus_byte(true, 0);
        cs_low = true;                         /* (the FM-1's next selection began before the ring was read) */
        lp_deselect(&eng);
        CHECK(hwm.card, "not while CS is low again");
        cs_low = false;
        tick(1);
        CHECK(!hwm.card, "at the next tick with CS high");
    }

    /* 11. a knock starts from m-card: what an earlier FM-1 left is given back */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_display(&io, true);
        fmx_card(&io, true);
        CHECK(hwm.display && hwm.card, "handed over");
        CHECK(fmx_open(&io, 0), "knock again (the FM-1 restarted)");
        CHECK(!eng.display && !eng.card && !hwm.display && !hwm.card, "all given back");
    }

    /* 12. the card goes back only once the RP2354 has let go of it (storage_hold): a write in hand, FatFs, the pins */
    reset();
    {
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "fmx_open");
        fmx_card(&io, true);
        CHECK(hwm.card, "card handed over");
        unsigned calls = hwm.hold_calls;
        tick(1);
        CHECK(hwm.hold_calls > calls && hwm.hold_want, "while it is the RP2354's and wanted, the owner hears so");
        hwm.hold_released = false;             /* storage is still finishing a write */
        fmx_card(&io, false);
        CHECK(hwm.card && !hwm.hold_want, "the FM-1 asked for it back: the owner is told at once, the switch stays");
        tick(1);
        tick(1);
        CHECK(hwm.card, "not while the owner holds on (ticks)");
        bus_select();
        bus_byte(false, 0x2C);
        bus_deselect();
        CHECK(hwm.card, "not at a deselect either");
    }
    reset();
    {
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "fmx_open");
        fmx_card(&io, true);
        hwm.hold_released = false;
        fmx_card(&io, false);
        tick(1);
        CHECK(hwm.card, "held");
        CHECK(fmx_id(&io, &id) && (id.state & FMX_ST_CARD), "FMX_ST_CARD stays set until U9 moves");
        hwm.hold_released = true;
        tick(1);
        CHECK(!hwm.card && !eng.sw_card, "released: U9 goes back at the next tick");
        CHECK(fmx_id(&io, &id) && !(id.state & FMX_ST_CARD), "and the state says so");
        /* wanted again while the owner was still letting go: nothing flips, the owner is told to keep it */
        fmx_card(&io, true);
        hwm.hold_released = false;
        fmx_card(&io, false);
        tick(1);
        fmx_card(&io, true);
        tick(1);
        CHECK(hwm.card && hwm.hold_want, "re-wanted: the owner keeps it, U9 stays");
        /* the lease lapsing starts the same wait */
        hwm.hold_released = false;
        tick(FMX_LEASE_MS + 10);
        CHECK(!eng.knocked && hwm.card && !hwm.hold_want, "lease lapsed: owner told, U9 waits");
        hwm.hold_released = true;
        tick(1);
        CHECK(!hwm.card, "then goes back");
    }
    /* fmx_card_wait: the FM-1 side polls FMX_ST_CARD until the switch is back */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_card(&io, true);
        hwm.hold_released = false;
        fmx_card(&io, false);
        delays_until_release = 4;              /* a write in hand: ~20 ms */
        CHECK(fmx_card_wait(&io, 1000) && !hwm.card, "fmx_card_wait: back once the owner let go");
        CHECK(delays_until_release == 0, "and it waited for it");
        fmx_card(&io, true);
        hwm.hold_released = false;
        fmx_card(&io, false);
        CHECK(!fmx_card_wait(&io, 20) && hwm.card, "never let go: false after the timeout, the card isn't touched");
        CHECK(eng.knocked, "(polling renewed the lease)");
        hwm.hold_released = true;
        CHECK(fmx_card_wait(&io, 20), "then true");
    }

    printf(fails ? "test_lcdproto: %d FAILED\n" : "test_lcdproto: all passed\n", fails);
    return fails != 0;
}
