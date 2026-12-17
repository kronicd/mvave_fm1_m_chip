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
#include "../src/storage.h"
#include "ff.h"

static int fails, checks;
#define CHECK(c, ...)                                                                                                 \
    do {                                                                                                              \
        checks++;                                                                                                     \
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

static bool panel_is_busy;           /* a test sets it: the panel is still drawing */
static bool fills_slow;              /* a fill takes the panel's time: busy from its start until the test clears it */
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
    if (fills_slow)
        panel_is_busy = true;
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
static bool m_panel_busy(void *c) { (void)c; return panel_is_busy; }
static bool m_bus_idle(void *c) { (void)c; return !cs_low; }

static const lp_hw_t mhw = {m_panel_byte, m_panel_end, m_panel_fill, m_set_display, m_set_card, m_mic_start,
                            m_mic_stop, m_mic_running, m_mic_take, m_led, m_card_in, m_panel_busy, m_bus_idle, m_card_hold, 0};
static lp_t eng;
static uint32_t clock_ms;      /* the time lp_tick is given */
static void tick(uint32_t ms) { clock_ms += ms; lp_tick(&eng, clock_ms); }


/* ---- storage.h's core 0 side, modelled (the real one is tested in test_storage.c and, with this engine, test_fmx.c) ---- */
static struct {
    unsigned starts;
    fmx_fs_cmd_t last;
    uint8_t start_err;                     /* what storage_job_start answers */
    fmx_fs_status_t st;                    /* what storage_job_status gives */
    bool rec_on;
    unsigned room;                         /* storage_rec_space */
    int16_t rec_buf[8192];
    unsigned rec_n, rec_pushes;
    uint32_t rec_lost;
    uint8_t mem[1024];                     /* the PSRAM that is allocated */
    uint8_t mem_err;                       /* what a mem read / write answers (0: the bytes) */
    uint32_t last_wr_addr;
    unsigned wr_n;
    unsigned total_entries;
    uint8_t list_err;
} sm;

uint8_t storage_job_start(const fmx_fs_cmd_t *c)
{
    sm.starts++;
    sm.last = *c;
    if (sm.start_err)
        return sm.start_err;
    if (c->cmd == FMX_FS_REC_START)
        sm.rec_on = true;
    if (c->cmd == FMX_FS_REC_STOP || c->cmd == FMX_FS_ABORT)
        sm.rec_on = false;
    return 0;
}
void storage_job_status(fmx_fs_status_t *o) { *o = sm.st; }
void storage_list_page(unsigned first, unsigned max, fmx_fs_page_t *pg)
{
    memset(pg, 0, sizeof *pg);
    pg->err = sm.list_err;
    pg->total = (uint16_t)sm.total_entries;
    unsigned n = first < sm.total_entries ? sm.total_entries - first : 0;
    if (n > max)
        n = max;
    for (unsigned i = 0; i < n; i++) {
        pg->e[i].size = (first + i) * 100u;
        pg->e[i].flags = (first + i) % 2u ? FMX_ENT_DIR : 0;
        snprintf(pg->e[i].name, sizeof pg->e[i].name, "FILE%03u", first + i);
    }
    pg->count = (uint16_t)n;
}
uint8_t storage_mem_read(uint32_t addr, void *dst, unsigned n)
{
    if (sm.mem_err)
        return sm.mem_err;
    if (addr + n > sizeof sm.mem)
        return FMX_E_RANGE;
    memcpy(dst, sm.mem + addr, n);
    return 0;
}
uint8_t storage_mem_write(uint32_t addr, const void *src, unsigned n)
{
    sm.last_wr_addr = addr;
    sm.wr_n++;
    if (sm.mem_err)
        return sm.mem_err;
    if (addr + n > sizeof sm.mem)
        return FMX_E_RANGE;
    memcpy(sm.mem + addr, src, n);
    return 0;
}
bool storage_rec_active(void) { return sm.rec_on; }
unsigned storage_rec_space(void) { return sm.rec_on ? sm.room : 0; }
void storage_rec_push(const int16_t *s, unsigned n, uint32_t lost)
{
    sm.rec_pushes++;
    sm.rec_lost += lost;
    if (n > sm.room)
        n = sm.room;
    sm.room -= n;
    for (unsigned i = 0; i < n && sm.rec_n < 8192u; i++)
        sm.rec_buf[sm.rec_n++] = s[i];
}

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
static unsigned miss_reads;    /* the next reads that come before the RP2354 has armed its reply (as lcd_bus.c drops it) */
static void io_read(void *c, uint8_t *p, unsigned n)
{
    (void)c;
    unsigned len = 0;
    const uint8_t *r = lp_reply(&eng, &len);   /* what lcd_bus.c armed lcd_tx with */
    if (r && miss_reads) {
        miss_reads--;
        lp_reply_sent(&eng);                   /* armed too late: lcd_bus.c's reply_arm drops it */
        r = 0;
    }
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

/* the firmware's own LCD write in fmx_display_example (7c): 0x29, DISPON */
static unsigned fills_at_own;
static bool own_was_slow;
static void draw_own_29(void)
{
    fills_at_own = hwm.fills;
    own_was_slow = slow_clock;
    io_cmd(0, 0x29);
}

static void reset(void)
{
    memset(&hwm, 0, sizeof hwm);
    memset(&sm, 0, sizeof sm);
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

/* (a source check: the hardware code this host test can't run uses what it tests) */
static int src_has(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    static char buf[1 << 16];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, needle) != 0;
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
        CHECK(stray_reads == FMX_ASK_TRIES, "the unanswered reads (asked again): %u", stray_reads);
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

        /* a recording owns the mic: MIC_READ answers none (seq 0) and the feed books no loss */
        eng.rec_mic = true;
        hwm.mic_avail = 0;
        uint32_t lost0 = ring.lost, want_seq = ring.next_seq;
        ring.r = ring.w;
        CHECK(fmx_mic_pump(&io, &ring, 4) == 0 && ring.lost == lost0 && ring.next_seq == want_seq,
              "pump while recording: nothing, no false gap (lost %u)", (unsigned)ring.lost);
        CHECK(fmx_mic_record(&io, "REC/U.WAV", 100, 0) == 0, "fmx_mic_record stops when a recording has the mic");
        eng.rec_mic = false;
        /* the mic started again (from seq 0): a new sequence, not a loss */
        fmx_mic_start(&io, 3);
        hwm.mic_avail = 100;
        CHECK(fmx_mic_pump(&io, &ring, 4) == 100 && ring.lost == lost0 && ring.next_seq == 100,
              "after a restart: no false gap (lost %u, next %u)", (unsigned)ring.lost, (unsigned)ring.next_seq);
        /* the ring full (the audio side not draining): a keepalive still goes, so the lease holds */
        ring.w = ring.r + FMX_RING;
        uint32_t ops = eng.st.ops;
        CHECK(fmx_mic_pump(&io, &ring, 4) == 0 && eng.st.ops == ops + 1u, "a full ring: a keepalive (%u ops)",
              (unsigned)(eng.st.ops - ops));
        /* the mic stopped under the recorder (a lease lapse): fmx_mic_record ends instead of spinning */
        fmx_mic_close(&io);
        CHECK(!hwm.mic_on, "fmx_mic_close");
        CHECK(fmx_mic_record(&io, "REC/V.WAV", 100, keep_going_feed) == 0, "fmx_mic_record ends when the mic is off");
        /* a reply armed late: fmx_id asks again, past the reply's timeout */
        miss_reads = 1;
        fmx_id_t idr;
        CHECK(fmx_id(&io, &idr) && idr.magic == FMX_MAGIC && miss_reads == 0, "fmx_id asks again after a missed read");
        miss_reads = FMX_ASK_TRIES;
        CHECK(!fmx_id(&io, &idr), "fmx_id gives up after FMX_ASK_TRIES");
        miss_reads = 0;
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
        CHECK(fast_writes == 0 && slow_writes > 0 && slow_clock && fmx_display_held(),
              "slow writes %u, fast %u, held slow for the display: %d", slow_writes, fast_writes, slow_clock);
        fmx_display(&io, false);
        CHECK(fmx_display_wait(&io, false, 50) && !slow_clock && !fmx_display_held(), "the panel's clock after the hand-back");
        fmx_led(&io, 0);
        CHECK(fast_writes == 0 && !slow_clock, "ops still slow, then back to the panel's: fast %u", fast_writes);
    }

    /* 7b. the clock while the RP2354 has the panel (issue #6): the FM-1's own LCD writes go through lcd_rx, so they must
     * be slow from fmx_display(on), through status reads, until the hand-back is confirmed; then the panel's own again */
    reset();
    {
        CHECK(fmx_open(&io, 0) && !slow_clock, "open, at the panel's clock");
        fmx_display(&io, true);
        CHECK(slow_clock, "slow straight after fmx_display(on)");
        CHECK(fmx_display_wait(&io, true, 50), "display_wait(on)");
        CHECK(slow_clock, "still slow after the wait's status reads");
        fast_writes = slow_writes = 0;
        io_cmd(0, 0x2C);                           /* the firmware's own LCD writes */
        uint8_t px[32];
        memset(px, 0x5A, sizeof px);
        io_data(0, px, sizeof px);
        fmx_keepalive(&io);
        fmx_id_t id;
        CHECK(fmx_id(&io, &id), "a status read in between");
        io_data(0, px, sizeof px);
        CHECK(fast_writes == 0 && slow_writes == 5, "every write slow while the RP2354 has the panel: fast %u slow %u",
              fast_writes, slow_writes);
        fmx_display(&io, false);
        CHECK(slow_clock, "still slow after fmx_display(off): not confirmed yet");
        panel_is_busy = true;                      /* a fill still drawing: the hand-back waits, so does the clock */
        fills_slow = false;
        fmx_fill(&io, 0, 0, 1, 1, 0);
        CHECK(!fmx_display_wait(&io, false, 10) && slow_clock, "slow while the hand-back is held up");
        panel_is_busy = false;
        CHECK(fmx_display_wait(&io, false, 50) && !slow_clock, "the panel's clock once it is confirmed back");

        /* without fmx_display_wait: any later status that shows the panel back releases it */
        fmx_display(&io, true);
        tick(1);
        fmx_display(&io, false);
        tick(1);
        CHECK(slow_clock, "slow until a status says so");
        CHECK(fmx_id(&io, &id) && !slow_clock, "fmx_id's status releases it");

        /* a lapsed lease gave the panel back: the next knock's status releases it too */
        fmx_display(&io, true);
        tick(FMX_LEASE_MS + 10);
        CHECK(!hwm.display && slow_clock, "lapsed, still slow (safe)");
        CHECK(fmx_open(&io, 0) && !slow_clock, "a fresh knock releases it");
    }

    /* 7c. mic_example.c's display example: a wait after the switch and after every fill, then the firmware's own writes
     * come after both fills (without the waits they could be drawn between them: issue #6) */
    reset();
    {
        CHECK(fmx_open(&io, 0), "open");
        hwm.npanel = 0;
        CHECK(fmx_display_example(&io, draw_own_29), "fmx_display_example");
        CHECK(hwm.fills == 2 && fills_at_own == 2, "both fills before the firmware's own write: %u of %u", fills_at_own, hwm.fills);
        CHECK(hwm.npanel == 1 && hwm.panel_dc[0] == 0x29 && own_was_slow, "0x29 passed on, at the slow clock");
        CHECK(!hwm.display && !slow_clock, "handed back, the panel's clock");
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


    /* 13. FMX_OP_FS (F9h) and FMX_OP_MEM_WRITE (FBh): the framing. Fixed lengths, FAh is still the panel's */
    reset();
    {
        static const uint8_t args[] = FMX_OP_ARGS;
        CHECK(sizeof args == FMX_OP_LAST - FMX_OP_FIRST + 1u, "FMX_OP_ARGS covers F0h..FBh");
        CHECK(args[FMX_OP_FS - FMX_OP_FIRST] == 52 && args[FMX_OP_MEM_WRITE - FMX_OP_FIRST] == 136 &&
                  args[0xFA - FMX_OP_FIRST] == FMX_ARGS_NONE && FMX_ARGS_MAX == 136,
              "the table");
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_fs_cmd_t c;
        memset(&c, 0, sizeof c);
        c.cmd = FMX_FS_STATUS;
        unsigned n;
        io_cmd(0, FMX_OP_FS);
        io_data(0, (const uint8_t *)&c, FMX_FS_ARGS - 1u);          /* one byte short, then another command */
        uint8_t one = 1;
        io_cmd(0, FMX_OP_LED);
        io_data(0, &one, 1);
        CHECK(eng.st.bad_args == 1 && hwm.led == 1 && lp_reply(&eng, &n) == 0, "a short FMX_OP_FS is dropped (bad_args %u)",
              (unsigned)eng.st.bad_args);
        io_cmd(0, FMX_OP_FS);
        io_data(0, (const uint8_t *)&c, FMX_FS_ARGS);
        const uint8_t *r = lp_reply(&eng, &n);
        CHECK(r && r[0] == FMX_SYNC && n == 1u + sizeof(fmx_fs_status_t), "FMX_FS_STATUS answers: %u bytes", n);
        lp_reply_sent(&eng);
        fmx_mem_wr_t w;
        memset(&w, 0, sizeof w);
        w.len = 4;
        io_cmd(0, FMX_OP_MEM_WRITE);
        io_data(0, (const uint8_t *)&w, FMX_MEM_WR_ARGS - 1u);
        io_cmd(0, FMX_OP_LED);
        io_data(0, &one, 1);
        CHECK(eng.st.bad_args == 2 && sm.wr_n == 0, "a short FMX_OP_MEM_WRITE is dropped");
        /* FAh is the ST7789's PROMEN: in display mode it goes to the panel as before, and is not an op */
        fmx_display(&io, true);
        hwm.npanel = 0;
        unsigned ops = eng.st.ops;
        io_cmd(0, 0xFA);
        io_data(0, &one, 1);
        io_cmd(0, 0xFC);
        io_cmd(0, 0xFE);
        CHECK(hwm.npanel == 4 && eng.st.ops == ops, "FAh / FCh / FEh still go to the panel (%u bytes, %u ops)", hwm.npanel,
              (unsigned)(eng.st.ops - ops));
        io_cmd(0, 0x2C);
        CHECK(hwm.npanel == 5, "and ordinary commands");
        fmx_display(&io, false);
    }

    /* 14. FMX_FS_STATUS: the job's state from storage, rej from the last command; the card gates the card jobs */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        sm.st.state = FMX_JOB_DONE;
        sm.st.kind = FMX_FS_LOAD;
        sm.st.card = FMX_CARD_FATFS;
        sm.st.psram_size = 8u << 20;
        sm.st.psram_free = 1234567;
        sm.st.handle = 0x1000;
        sm.st.size = 777;
        fmx_fs_status_t s;
        CHECK(fmx_fs_status(&io, &s) && s.state == FMX_JOB_DONE && s.kind == FMX_FS_LOAD && s.card == FMX_CARD_FATFS &&
                  s.psram_size == (8u << 20) && s.psram_free == 1234567 && s.handle == 0x1000 && s.size == 777 && s.rej == 0,
              "status");
        unsigned ops = eng.st.ops;
        unsigned entries = 99;
        CHECK(fmx_fs_list(&io, "/", &entries, 10) == FMX_E_NOT_OURS && sm.starts == 0 && entries == 99,
              "a card job before FMX_OP_CARD 1: not ours, storage not asked");
        CHECK(fmx_fs_save(&io, "A.BIN", 0, 10, 10) == FMX_E_NOT_OURS && fmx_rec_start(&io, "R.WAV", 0, 0) == FMX_E_NOT_OURS &&
                  fmx_fs_load(&io, "A.BIN", 0, 0, 0, 10) == FMX_E_NOT_OURS && sm.starts == 0 && !eng.rec_mic && !hwm.mic_on,
              "load, save, rec likewise");
        CHECK(eng.st.ops > ops, "(they were sent)");
        char longpath[FMX_PATH_MAX + 1];
        memset(longpath, 'x', FMX_PATH_MAX);
        longpath[FMX_PATH_MAX] = 0;
        ops = eng.st.ops;
        CHECK(fmx_fs_load(&io, longpath, 0, 0, 0, 10) == FMX_E_ARG && eng.st.ops == ops, "a path of 32 characters: refused by the client");
        fmx_card(&io, true);
        CHECK(hwm.card, "card handed over");
        sm.st.state = FMX_JOB_DONE;
        uint32_t handle = 0, size = 0;
        CHECK(fmx_fs_load(&io, "DIR/SONG.WAV", 5000, &handle, &size, 10) == 0 && handle == 0x1000 && size == 777 && sm.starts == 1,
              "load: taken, done, the handle and size from the status");
        CHECK(sm.last.cmd == FMX_FS_LOAD && !strcmp(sm.last.path, "DIR/SONG.WAV") && sm.last.a == 5000 && sm.last.b == 0 &&
                  sm.last.n == 0 && sm.last.flags == 0,
              "storage got the block as sent (path NUL padded)");
        sm.start_err = FMX_E_BUSY;
        CHECK(fmx_fs_save(&io, "OUT.BIN", 64, 500, 10) == FMX_E_BUSY && sm.last.cmd == FMX_FS_SAVE && sm.last.a == 64 && sm.last.b == 500,
              "a job that storage refuses: its error, from rej");
        sm.start_err = 0;
        sm.st.state = FMX_JOB_ERROR;
        sm.st.err = FMX_E_NO_FS;
        CHECK(fmx_fs_list(&io, "", &entries, 10) == FMX_E_NO_FS, "a job that fails: its err");
        sm.st.state = FMX_JOB_BUSY;
        CHECK(fmx_fs_wait(&io, 0, 10) == FMX_E_TIMEOUT && fmx_fs_wait(&io, 0, 0) == FMX_E_TIMEOUT, "still busy at the timeout");
        sm.st.state = FMX_JOB_IDLE;
        CHECK(fmx_psram_free(&io, 64) == 0 && sm.last.cmd == FMX_FS_FREE && sm.last.a == 64 && fmx_psram_reset(&io) == 0 &&
                  sm.last.cmd == FMX_FS_RESET && fmx_fs_abort(&io) == 0 && sm.last.cmd == FMX_FS_ABORT,
              "free, reset, abort");
        fmx_card(&io, false);
        CHECK(!hwm.card, "card back");
        sm.starts = 0;
        CHECK(fmx_psram_reset(&io) == 0 && fmx_edit(&io, FMX_EDIT_TRIM, FMX_EDIT_MS, 0x100, 4000, 10, 20, &s, 10) == 0 && sm.starts == 2 &&
                  sm.last.cmd == FMX_FS_EDIT && sm.last.n == FMX_EDIT_TRIM && sm.last.flags == FMX_EDIT_MS && sm.last.a == 0x100 &&
                  sm.last.b == 4000 && sm.last.c == 10 && sm.last.d == 20,
              "reset and edit need no card");
        sm.st.state = FMX_JOB_IDLE;
        CHECK(fmx_fs_status(&io, &s) && s.rej == 0, "rej 0 after a command that was taken");
        {
            uint8_t blk[FMX_FS_ARGS];
            memset(blk, 0, sizeof blk);
            blk[0] = 99;                                    /* a sub-command nobody has: storage says ARG */
            sm.start_err = FMX_E_ARG;
            io_cmd(0, FMX_OP_FS);
            io_data(0, blk, sizeof blk);
            CHECK(fmx_fs_status(&io, &s) && s.rej == FMX_E_ARG, "an unknown sub-command: rej ARG");
        }
    }

    /* 15. LIST_READ pages */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        sm.total_entries = 20;
        static fmx_fs_entry_t e[20];
        unsigned n = 0;
        CHECK(fmx_fs_list_read(&io, 0, e, 20, &n) == 0 && n == 20 && !strcmp(e[13].name, "FILE013") && e[13].flags == FMX_ENT_DIR &&
                  e[7].size == 700 && !strcmp(e[0].name, "FILE000"),
              "paged read of 20: %u", n);
        CHECK(fmx_fs_list_read(&io, 15, e, 20, &n) == 0 && n == 5 && !strcmp(e[0].name, "FILE015"), "from 15: the last five (%u)", n);
        CHECK(fmx_fs_list_read(&io, 25, e, 20, &n) == 0 && n == 0, "past the end: none");
        for (unsigned want = 0; want <= 8; want++) {        /* the reply is sized for the count asked, 1..6 (else 6) */
            fmx_fs_cmd_t c;
            memset(&c, 0, sizeof c);
            c.cmd = FMX_FS_LIST_READ;
            c.n = (uint16_t)want;
            io_cmd(0, FMX_OP_FS);
            io_data(0, (const uint8_t *)&c, sizeof c);
            unsigned len;
            const uint8_t *r = lp_reply(&eng, &len);
            unsigned k = want >= 1 && want <= FMX_LIST_PAGE ? want : FMX_LIST_PAGE;
            CHECK(r && len == 1u + 8u + k * sizeof(fmx_fs_entry_t) && len <= 1u + sizeof(fmx_audio_t), "list reply for %u: %u bytes", want, len);
            lp_reply_sent(&eng);
        }
        sm.list_err = FMX_E_NO_JOB;
        CHECK(fmx_fs_list_read(&io, 0, e, 6, &n) == FMX_E_NO_JOB, "no listing: the error");
    }

    /* 16. MEM_READ: chunks, sizes, errors */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        for (unsigned i = 0; i < sizeof sm.mem; i++)
            sm.mem[i] = (uint8_t)(i * 3u);
        static uint8_t buf[700];
        unsigned reps = eng.st.replies;
        CHECK(fmx_mem_read(&io, 10, buf, 600) == 0 && !memcmp(buf, sm.mem + 10, 600), "600 bytes");
        CHECK(eng.st.replies - reps == 3, "in three reads (256, 256, 88): %u", (unsigned)(eng.st.replies - reps));
        fmx_fs_cmd_t c;
        memset(&c, 0, sizeof c);
        c.cmd = FMX_FS_MEM_READ;
        c.a = 0;
        for (unsigned want = 1; want <= 300; want += 99) {
            c.n = (uint16_t)want;
            io_cmd(0, FMX_OP_FS);
            io_data(0, (const uint8_t *)&c, sizeof c);
            unsigned len;
            const uint8_t *r = lp_reply(&eng, &len);
            unsigned k = want <= FMX_MEM_MAX ? want : FMX_MEM_MAX;
            CHECK(r && len == 1u + 4u + k && len <= 1u + 4u + FMX_MEM_MAX && !memcmp(r + 5, sm.mem, k), "mem reply for %u: %u bytes", want, len);
            lp_reply_sent(&eng);
        }
        CHECK(fmx_mem_read(&io, 1000, buf, 100) == FMX_E_RANGE, "beyond what is allocated: RANGE");
        sm.mem_err = FMX_E_NO_PSRAM;
        memset(buf, 0x55, sizeof buf);
        CHECK(fmx_mem_read(&io, 0, buf, 10) == FMX_E_NO_PSRAM && buf[0] == 0x55, "no PSRAM: the error, no data");
        c.n = 4;
        io_cmd(0, FMX_OP_FS);
        io_data(0, (const uint8_t *)&c, sizeof c);
        unsigned len;
        const uint8_t *r = lp_reply(&eng, &len);
        CHECK(r && r[3] == FMX_E_NO_PSRAM && r[1] == 0 && r[2] == 0 && !r[5] && !r[6], "(len 0, err in the header, the data zeroed)");
        lp_reply_sent(&eng);
        /* the reply is read well within the reply timeout: 261 bytes at the read clock, vs FMX_REPLY_TIMEOUT_MS */
        CHECK((1u + 4u + FMX_MEM_MAX) * 8u * 1000u / (FMX_READ_HZ_MAX / 1000u) < FMX_REPLY_TIMEOUT_MS * 1000u / 10u,
              "the biggest reply takes under a tenth of the reply timeout");
    }

    /* 17. MEM_WRITE: blocks, padding, busy, errors */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        static uint8_t src[300];
        for (unsigned i = 0; i < sizeof src; i++)
            src[i] = (uint8_t)(255u - i);
        CHECK(fmx_mem_write(&io, 5, src, 300) == 0 && sm.wr_n == 3 && !memcmp(sm.mem + 5, src, 300) && sm.mem[305] == 0,
              "300 bytes in blocks of 128, 128, 44 (the padding isn't written): %u blocks", sm.wr_n);
        sm.st.state = FMX_JOB_BUSY;
        unsigned wr = sm.wr_n;
        CHECK(fmx_mem_write(&io, 0, src, 10) == FMX_E_BUSY && sm.wr_n == wr, "a job is busy: nothing sent");
        sm.st.state = FMX_JOB_DONE;
        CHECK(fmx_mem_write(&io, 2000, src, 10) == FMX_E_RANGE, "out of range: RANGE");
        sm.mem_err = FMX_E_NO_PSRAM;
        CHECK(fmx_mem_write(&io, 0, src, 10) == FMX_E_NO_PSRAM, "no PSRAM");
        sm.mem_err = 0;
        fmx_mem_wr_t w;
        memset(&w, 0, sizeof w);
        wr = sm.wr_n;
        for (unsigned bad = 0; bad < 2; bad++) {
            w.len = bad ? FMX_MEM_WR_MAX + 1u : 0u;
            io_cmd(0, FMX_OP_MEM_WRITE);
            io_data(0, (const uint8_t *)&w, sizeof w);
            fmx_fs_status_t s;
            CHECK(fmx_fs_status(&io, &s) && s.rej == FMX_E_ARG && sm.wr_n == wr, "a length of %u: ARG, not written", w.len);
        }
    }

    /* 18. a recording owns the mic: the feed into storage's ring, the other mic ops ignored, the end */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_card(&io, true);
        sm.room = 5000;
        sm.st.state = FMX_JOB_BUSY;
        sm.st.kind = FMX_FS_REC_START;
        CHECK(fmx_rec_start(&io, "R.WAV", 3, 0) == 0 && hwm.mic_on && hwm.gain == 3 && sm.last.cmd == FMX_FS_REC_START &&
                  sm.last.flags == 3 && eng.rec_mic && !strcmp(sm.last.path, "R.WAV"),
              "REC_START starts the mic at its gain");
        hwm.mic_avail = 600;
        tick(1);
        int ok = sm.rec_n == 600;
        for (unsigned i = 0; i < sm.rec_n; i++)
            ok &= sm.rec_buf[i] == mic_value(i);
        CHECK(ok, "the mic's samples reached the ring: %u", sm.rec_n);
        fmx_mic_stop(&io);
        fmx_mic_start(&io, 1);
        CHECK(hwm.mic_on && hwm.gain == 3, "MIC_START / MIC_STOP are ignored while it records");
        fmx_audio_t a;
        hwm.mic_avail = 50;
        CHECK(fmx_read_audio(&io, &a, 100) == 0 && (a.h.flags & FMX_AUDIO_RECORDING) && hwm.mic_avail == 50, "MIC_READ: no samples, RECORDING");
        hwm.mic_lost = 50;                                  /* the mic's ring ran over */
        hwm.mic_avail = 100;
        unsigned before = sm.rec_n;
        tick(1);
        CHECK(sm.rec_lost == 50 && sm.rec_n - before == 100 && sm.rec_buf[before] == mic_value(650), "a gap in the mic's sequence is passed on (lost %u, %u samples)", (unsigned)sm.rec_lost,
              sm.rec_n - before);
        sm.room = 10;
        hwm.mic_avail = 500;
        before = sm.rec_n;
        tick(1);
        CHECK(sm.rec_n - before == 10 && hwm.mic_avail == 490, "no more is taken than the ring has room for");
        sm.room = 1000;
        hwm.mic_avail = 30;
        before = sm.rec_n;
        sm.st.state = FMX_JOB_DONE;
        sm.st.done = 1234;
        sm.st.lost = 7;
        uint32_t samples = 0, lost = 0;
        CHECK(fmx_rec_stop(&io, &samples, &lost, 10) == 0 && samples == 1234 && lost == 7, "REC_STOP: the status's numbers");
        CHECK(sm.rec_n - before >= 30 && !hwm.mic_on && !eng.rec_mic && !sm.rec_on, "the mic's last samples went in first, then it stopped");
        /* the recording ends by itself (storage's limit, a failure, the card going): the mic follows */
        sm.st.state = FMX_JOB_BUSY;
        CHECK(fmx_rec_start(&io, "R.WAV", 0, 1000) == 0 && hwm.mic_on && sm.last.a == 1000, "again, with a limit");
        sm.rec_on = false;
        tick(1);
        CHECK(!hwm.mic_on && !eng.rec_mic, "storage's ring no longer wanted: the mic is stopped");
        /* a refused start leaves the mic alone */
        sm.start_err = FMX_E_BUSY;
        CHECK(fmx_rec_start(&io, "R.WAV", 0, 0) == FMX_E_BUSY && !hwm.mic_on, "refused: no mic");
        sm.start_err = 0;
        /* the mic is the FM-1's again when no recording runs */
        fmx_mic_start(&io, 2);
        CHECK(hwm.mic_on && hwm.gain == 2, "MIC_START works again");
        fmx_mic_stop(&io);
        /* the lease lapsing stops the mic of a recording; the card's hand-back is the rest of the lease's story (test 12) */
        CHECK(fmx_rec_start(&io, "R.WAV", 0, 0) == 0 && hwm.mic_on, "record");
        tick(FMX_LEASE_MS + 10);
        CHECK(!eng.knocked && !hwm.mic_on && !eng.rec_mic, "the lease lapsed: the mic is stopped");
        CHECK(!hwm.card && hwm.hold_calls > 0 && !hwm.hold_want, "and the card's owner is told to let go");
    }

    /* 19. every new op renews the lease */
    reset();
    {
        CHECK(fmx_open(&io, 0), "fmx_open");
        fmx_fs_cmd_t c;
        memset(&c, 0, sizeof c);
        c.cmd = FMX_FS_FREE;
        tick(FMX_LEASE_MS - 100);
        io_cmd(0, FMX_OP_FS);
        io_data(0, (const uint8_t *)&c, sizeof c);
        tick(FMX_LEASE_MS - 100);
        CHECK(eng.knocked, "FMX_OP_FS renewed the lease");
        fmx_mem_wr_t w;
        memset(&w, 0, sizeof w);
        w.len = 1;
        io_cmd(0, FMX_OP_MEM_WRITE);
        io_data(0, (const uint8_t *)&w, sizeof w);
        tick(FMX_LEASE_MS - 100);
        CHECK(eng.knocked, "FMX_OP_MEM_WRITE too");
        tick(200);
        CHECK(!eng.knocked, "and it lapses after");
    }

    /* 20. no addon answering: the storage calls say so */
    reset();
    {
        fmx_fs_status_t s;
        fmx_fs_entry_t e[2];
        unsigned n;
        uint8_t buf[4];
        CHECK(!fmx_fs_status(&io, &s) && fmx_fs_wait(&io, 0, 5) == FMX_E_NO_ANSWER && fmx_fs_card_wait(&io, 5) == FMX_E_NO_ANSWER &&
                  fmx_fs_list_read(&io, 0, e, 2, &n) == FMX_E_NO_ANSWER && fmx_mem_read(&io, 0, buf, 4) == FMX_E_NO_ANSWER &&
                  fmx_mem_write(&io, 0, buf, 4) == FMX_E_NO_ANSWER && fmx_psram_reset(&io) == FMX_E_NO_ANSWER &&
                  fmx_rec_stop(&io, 0, 0, 5) == FMX_E_NO_ANSWER,
              "not knocked: no sync byte, FMX_E_NO_ANSWER");
    }

    /* FMX_ST_DISPLAY says where the switch IS (issue #2): FMX_OP_DISPLAY 1 moves it at the next gap, and until then
     * the state bit stays clear; the same going back */
    {
        reset();
        CHECK(fmx_open(&io, 0), "fmx_open");
        bus_select();                                  /* the op, in a selection still going (the bus busy) */
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 1);
        CHECK(eng.display && !eng.sw_display && !hwm.display, "asked for, the switch not moved yet");
        CHECK(!(lp_state(&eng) & FMX_ST_DISPLAY), "so the state doesn't say the panel is the RP2354's (it isn't yet)");
        bus_deselect();                                /* the gap: the switch moves */
        CHECK(eng.sw_display && hwm.display && (lp_state(&eng) & FMX_ST_DISPLAY), "moved: now it says so");
        bus_select();
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 0);
        CHECK(!eng.display && eng.sw_display && (lp_state(&eng) & FMX_ST_DISPLAY), "given back, not moved yet: still set");
        bus_deselect();
        CHECK(!eng.sw_display && !(lp_state(&eng) & FMX_ST_DISPLAY), "moved back: clear");
    }

    /* the review's fixes (2026-12-15) */
    {
        /* lp_arm_late: arm only if the read can't have begun. The old rule (late only with a marker AND the next
         * selection going) armed when a whole selection, the read, had come and gone: lcd_tx then drove J12-2 in
         * the next, unrelated selection */
        CHECK(!lp_arm_late(0, 3, false), "in the op's own selection (CS low): arm, its end comes first");
        CHECK(!lp_arm_late(0, 0, true), "nothing since: arm");
        CHECK(!lp_arm_late(1, 0, true), "the op's selection ended, nothing since: arm");
        CHECK(lp_arm_late(1, 1, false), "the next selection (the read) begun: late");
        CHECK(lp_arm_late(1, 0, false), "CS low again, no byte yet: late");
        CHECK(lp_arm_late(2, 0, true), "a whole selection after the op's (the read, come and gone), CS high: late");
        CHECK(lp_arm_late(5, 0, true), "several: late");

        /* lp_resync: after the ring ran over, an op in progress takes no later bytes as its arguments */
        reset();
        CHECK(fmx_open(&io, 0), "fmx_open");
        bus_select();
        bus_byte(false, FMX_OP_FILL);              /* FILL wants 10 bytes */
        bus_byte(true, 1);
        bus_byte(true, 2);
        uint32_t bad0 = eng.st.bad_args;
        lp_resync(&eng);                           /* (lcd_bus.c: the DMA lapped it, bytes lost) */
        unsigned fills0 = hwm.fills;
        for (unsigned i = 0; i < 10; i++)
            bus_byte(true, 0x55);                  /* the bytes after the gap: not the FILL's */
        bus_deselect();
        CHECK(eng.op == 0 && hwm.fills == fills0 && eng.st.bad_args == bad0 + 1u,
              "the op dropped at the gap, not run with spliced data (fills %u, cut %u)", hwm.fills - fills0,
              (unsigned)(eng.st.bad_args - bad0));

        /* lcd_bus.c's counters: 32 bits both (only the difference counts). With a 64-bit written and a 32-bit rd,
         * past 2^32 words every poll saw an overrun */
        uint32_t rd32 = 0xFFFFFF00u, wr32 = 0xFFFFFF00u;
        wr32 += 0x200u;                            /* across 2^32 */
        CHECK(wr32 - rd32 == 0x200u && !(wr32 - rd32 > 4096u), "32-bit counters across the wrap: 512 waiting");
        uint64_t wr64 = 0xFFFFFF00ull + 0x200u;
        CHECK(wr64 - rd32 == 0x200u, "(the 64-bit count against the 32-bit rd: fine until rd wraps)");
        rd32 += 0x200u;                            /* rd wraps to 0x100; written, 64-bit, doesn't */
        CHECK(wr64 - rd32 > 4096u, "...then it isn't: %llu 'waiting' (the old bug)", (unsigned long long)(wr64 - rd32));
        CHECK(src_has("../src/lcd_bus.c", "static uint32_t written;") == 1, "lcd_bus.c's written is 32 bits");
        CHECK(src_has("../src/lcd_bus.c", "lp_arm_late(m, sel_bytes, lcd_bus_idle())") == 1 &&
                  src_has("../src/lcd_bus.c", "lp_resync(&proto);") == 1 &&
                  src_has("../src/lcd_bus.c", "lp_lapped(written, rd, RING_WORDS)") == 1 &&
                  src_has("../src/lcd_bus.c", "lp_produced(h1, pend, idx, HALF_WORDS)") == 1 &&
                  src_has("../src/lcd_bus.c", "(1u << 28) | HALF_WORDS") == 1,
              "lcd_bus.c uses lp_arm_late, lp_resync, and the interrupt-counted producer (TRIGGER_SELF)");
        /* the producer count: right however late the poll, and across 2^32 */
        {
            const uint32_t W = 4096u, H = W / 2u;
            uint32_t rd = 0, produced = 0;
            /* a poll that sleeps through more than a whole ring: 3 laps and a bit (6 halves counted by the interrupt, write
             * position wrapped back near the start). The write address alone says "300 words"; the count says otherwise */
            uint32_t idx = 300u;
            produced = lp_produced(6u, false, idx, H);
            CHECK(produced == 6u * H + 300u - 0u && lp_lapped(produced, rd, W),
                  "3 laps while polling asleep: produced %u, lapped %d", (unsigned)produced, lp_lapped(produced, rd, W));
            CHECK(!lp_lapped(idx, rd, W), "(by the write address alone, 300 words, it looks fine: the old blind spot)");
            CHECK(!lp_lapped(lp_produced(1u, false, 100u, H), 0, W), "one and a bit halves behind: not lapped");
            CHECK(lp_lapped(lp_produced(2u, false, 1u, H), 0, W), "a ring and a word behind: lapped");
            CHECK(!lp_lapped(lp_produced(2u, false, 0u, H), 0, W), "exactly a ring behind: not yet lost");
            /* a half just finished, its interrupt not yet run: the pending flag stands in for it */
            CHECK(lp_produced(5u, true, 0u, H) == lp_produced(6u, false, 0u, H), "pending flag counts the finished half");
            /* across 2^32: 2^32 is a multiple of HALF, the difference stays right */
            uint32_t base = 0xFFFFF000u;
            CHECK(!lp_lapped(base + 100u, base, W) && lp_lapped(base + W + 1u, base, W) &&
                      lp_lapped(base + 5u * W, base, W),
                  "produced - rd across the 32-bit wrap");
        }
    }

    /* issue #4: FILL against a switch that has not moved yet, back-to-back fills, and the hand-back with a fill out */
    {
        reset();
        CHECK(fmx_open(&io, 0), "open");
        bus_select();
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 1);
        bus_byte(false, FMX_OP_FILL);              /* the next selection began before the first one's end was processed */
        for (unsigned j = 0; j < 10; j++)
            bus_byte(true, j == 0 ? 7 : 0);
        CHECK(eng.display && !eng.sw_display && hwm.fills == 0 && eng.fillq_n == 1u,
              "FILL before U8 moved is queued, not drawn: fills %u, queued %u, hardware %d", hwm.fills, eng.fillq_n,
              hwm.display);
        CHECK(lp_state(&eng) & FMX_ST_BUSY, "and shows as busy");
        bus_deselect();
        tick(1);
        CHECK(hwm.display && hwm.fills == 1u && hwm.fill[0] == 7u && eng.fillq_n == 0, "drawn once the switch has moved");

        /* a second FILL while the first is still drawing: queued, started when it is done, never forced out */
        fills_slow = true;
        panel_is_busy = true;
        for (unsigned k = 0; k < 2; k++) {
            bus_select();
            bus_byte(false, FMX_OP_FILL);
            for (unsigned j = 0; j < 10; j++)
                bus_byte(true, j == 0 ? (uint8_t)(20 + k) : 0);
            bus_deselect();
        }
        CHECK(hwm.fills == 1u && eng.fillq_n == 2u, "two more wait behind a busy panel: fills %u, queued %u", hwm.fills, eng.fillq_n);
        panel_is_busy = false;
        tick(1);
        CHECK(hwm.fills == 2u && hwm.fill[0] == 20u && eng.fillq_n == 1u, "one starts when it frees (in order)");
        tick(1);
        CHECK(hwm.fills == 2u && eng.fillq_n == 1u, "the other waits while that one draws");

        /* the hand-back waits for the fills, rechecked just before U8 moves */
        bus_select();
        bus_byte(false, FMX_OP_DISPLAY);
        bus_byte(true, 0);
        bus_deselect();
        tick(1);
        CHECK(hwm.display && (lp_state(&eng) & FMX_ST_DISPLAY), "U8 stays while the panel is busy");
        panel_is_busy = false;
        tick(1);
        CHECK(hwm.fills == 3u && hwm.fill[0] == 21u && hwm.display, "the queued fill is drawn before the hand-back");
        CHECK(hwm.display, "(still on while that last fill draws)");
        panel_is_busy = false;
        tick(1);
        CHECK(!hwm.display && !(lp_state(&eng) & (FMX_ST_DISPLAY | FMX_ST_BUSY)), "then U8 goes back, nothing busy");

        /* queue overflow is counted, not drawn late; a hand-back that was never completed drops the queue */
        reset();
        CHECK(fmx_open(&io, 0), "open");
        io_cmd(0, FMX_OP_DISPLAY);
        panel_is_busy = true;
        for (unsigned k = 0; k < LP_FILLQ + 2u; k++) {
            bus_select();
            bus_byte(false, FMX_OP_FILL);
            for (unsigned j = 0; j < 10; j++)
                bus_byte(true, 0);
            bus_deselect();
        }
        CHECK(eng.fillq_n <= LP_FILLQ, "the queue is bounded");
        panel_is_busy = fills_slow = false;
        reset();
        /* the client's wait: U8 where asked, nothing queued */
        CHECK(fmx_open(&io, 0), "open");
        fmx_display(&io, true);
        CHECK(fmx_display_wait(&io, true, 50), "display_wait(on) once the switch has moved");
        fmx_fill(&io, 0, 0, 9, 9, 3);
        panel_is_busy = true;
        CHECK(!fmx_display_wait(&io, true, 20), "not while a fill is drawing");
        panel_is_busy = false;
        CHECK(fmx_display_wait(&io, true, 50), "and again when it is done");
        fmx_display(&io, false);
        CHECK(fmx_display_wait(&io, false, 50), "display_wait(off) once it is back");
    }

    printf("test_lcdproto: %d checks, ", checks);
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
