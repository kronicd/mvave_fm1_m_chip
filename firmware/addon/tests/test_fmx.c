/* End to end on the host: the FM-1's side (fmx_client.c, examples/card_example.c, examples/edit_example.c) against the RP2354's
 * protocol engine (lcdproto.c), storage (storage.c, on core 1's steps) and the real FatFs, over a model of the LCD bus, of an SD
 * card (sdmodel.c), of the mic and of the PSRAM. What the FM-1 does with the card, the PSRAM and the mic, start to end.
 *
 *   make -C firmware/addon/tests fmx
 *
 * The one thread plays both cores: storage_step runs from the FM-1's delays, one step per STEP_US of the time that passes (a
 * 4 KiB chunk on a real card takes about that), so a job takes as many polls as it would. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "sdmodel.h"
#include "psram_mock.h"
#include "../src/lcdproto.h"
#include "../src/storage.h"
#include "../src/wav.h"
#include "../../common/fmx_client.h"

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

#define STEP_US 3000u
#define SECTORS 16384u                      /* 8 MiB */
static uint8_t img[SECTORS * 512u];
static sdmodel_t m;
static storage_hw_t shw;
static bool ours;                           /* U9 on the RP2354's side */
static bool pins_held;
static bool released_dirty;                 /* the pins let go with the card busy or in a transfer */

static bool h_acquire(void *c)
{
    (void)c;
    if (!ours)
        return false;
    pins_held = true;
    return true;
}
static void h_release(void *c)
{
    (void)c;
    if (sdmodel_open_transfer(&m) || m.cs || m.busy || m.crc_on)
        released_dirty = true;
    pins_held = false;
}

/* ---- the RP2354's hardware behind lcdproto: the mic is a ramp that runs while it is on ---- */
static struct {
    bool mic_on;
    unsigned gain, led;
    uint32_t mic_seq, mic_avail, mic_lost;
    uint64_t mic_acc;                       /* microseconds * rate, for the whole samples that came */
    bool display;
    unsigned set_card_calls;
} hw;
static int16_t ramp(uint32_t i) { return (int16_t)(i * 7u + 3u); }

static void m_panel_byte(void *c, bool dc, uint8_t b) { (void)c; (void)dc; (void)b; }
static void m_panel_end(void *c) { (void)c; }
static void m_panel_fill(void *c, uint16_t a, uint16_t b, uint16_t d, uint16_t e, uint16_t f) { (void)c; (void)a; (void)b; (void)d; (void)e; (void)f; }
static void m_set_display(void *c, bool rp) { (void)c; hw.display = rp; }
static bool fm1_mounted = true;
static void m_set_card(void *c, bool rp)
{
    (void)c;
    hw.set_card_calls++;
    ours = rp;
    if (rp)
        CHECK(!fm1_mounted, "U9 goes to the RP2354 only after the FM-1 unmounted");
}
static void m_mic_start(void *c, unsigned g) { (void)c; hw.mic_on = true; hw.gain = g; hw.mic_seq = 0; hw.mic_avail = 0; hw.mic_acc = 0; }
static void m_mic_stop(void *c) { (void)c; hw.mic_on = false; }
static bool m_mic_running(void *c) { (void)c; return hw.mic_on; }
static unsigned m_mic_take(void *c, int16_t *d, unsigned max, uint32_t *seq, bool *over)
{
    (void)c;
    if (hw.mic_lost) {
        hw.mic_seq += hw.mic_lost;
        hw.mic_lost = 0;
        *over = true;
    }
    unsigned n = hw.mic_avail < max ? hw.mic_avail : max;
    *seq = hw.mic_seq;
    for (unsigned i = 0; i < n; i++)
        d[i] = ramp(hw.mic_seq + i);
    hw.mic_seq += n;
    hw.mic_avail -= n;
    return n;
}
static void m_led(void *c, unsigned v) { (void)c; hw.led = v; }
static bool m_card_in(void *c) { (void)c; return m.present; }
static bool cs_low;
static bool m_panel_busy(void *c) { (void)c; return false; }
static bool m_bus_idle(void *c) { (void)c; return !cs_low; }
static bool m_card_hold(void *c, bool want) { (void)c; return storage_hold(want); }
static const lp_hw_t mhw = {m_panel_byte, m_panel_end, m_panel_fill, m_set_display, m_set_card, m_mic_start, m_mic_stop,
                            m_mic_running, m_mic_take, m_led, m_card_in, m_panel_busy, m_bus_idle, m_card_hold, 0};
static lp_t eng;
static uint32_t clock_ms;
static void tick(uint32_t ms) { clock_ms += ms; lp_tick(&eng, clock_ms); }

/* ---- the bus (as in test_lcdproto.c) ---- */
static void bus_select(void) { cs_low = true; }
static void bus_deselect(void)
{
    bool was = cs_low;
    cs_low = false;
    if (was)
        lp_deselect(&eng);
}
static void bus_byte(bool dc, uint8_t b)
{
    assert(cs_low);
    lp_byte(&eng, dc, b);
}
static void io_cmd(void *c, uint8_t b) { (void)c; bus_select(); bus_byte(false, b); bus_deselect(); }
static void io_data(void *c, const uint8_t *p, unsigned n)
{
    (void)c;
    bus_select();
    for (unsigned i = 0; i < n; i++)
        bus_byte(true, p[i]);
    bus_deselect();
}
static unsigned miss_reads;                /* the next reads come before the reply is armed (lcd_bus.c drops it) */
static void io_read(void *c, uint8_t *p, unsigned n)
{
    (void)c;
    unsigned len = 0;
    const uint8_t *r = lp_reply(&eng, &len);
    if (r && miss_reads) {
        miss_reads--;
        lp_reply_sent(&eng);
        r = 0;
    }
    bus_select();
    bus_byte(false, 0x00);
    if (r)
        lp_reply_started(&eng);
    for (unsigned i = 0; i < n; i++) {
        uint8_t v = 0xFF;
        if (r && i < len)
            v = r[i];
        if (i == 0)
            v |= 0x80;
        p[i] = v;
        bus_byte(v & 1, 0xFF);
    }
    bus_byte(true, 0xFF);
    bus_deselect();
    if (r)
        lp_reply_sent(&eng);
}
static uint32_t acc_us, core1_us;
static void delay_slice(unsigned us)       /* at most a millisecond: the mic, core 1 and the engine's clock move together */
{
    m.now_ns += (uint64_t)us * 1000ull;
    if (hw.mic_on) {                        /* the mic: 44117.647 Hz into a ring of 4096 frames that runs over */
        hw.mic_acc += (uint64_t)us * 44118u;
        hw.mic_avail += (uint32_t)(hw.mic_acc / 1000000u);
        hw.mic_acc %= 1000000u;
        if (hw.mic_avail > 4096u) {
            hw.mic_lost += hw.mic_avail - 4096u;
            hw.mic_avail = 4096u;
        }
    }
    core1_us += us;
    while (core1_us >= STEP_US) {
        core1_us -= STEP_US;
        storage_step();
    }
    acc_us += us;
    while (acc_us >= 1000u) {
        acc_us -= 1000u;
        tick(1);
    }
}
static void io_delay(void *c, unsigned us)
{
    (void)c;
    while (us) {
        unsigned k = us < 1000u ? us : 1000u;
        delay_slice(k);
        us -= k;
    }
}
static void io_slow(void *c, bool on) { (void)c; assert(!cs_low); (void)on; }
static const fmx_io_t io = {io_cmd, io_data, io_read, io_delay, io_slow, 0};

/* the FM-1's own card driver (FatFs on its side, here a flag) */
static unsigned fm1_unmounts, fm1_mounts;
static void fm1_unmount(void *c) { (void)c; fm1_mounted = false; fm1_unmounts++; }
static bool fm1_mount(void *c)
{
    (void)c;
    CHECK(!ours && !pins_held, "the FM-1 mounts only once the RP2354 has let go (U9 %s, pins %s)", ours ? "RP2354's" : "back", pins_held ? "held" : "free");
    fm1_mounted = true;
    fm1_mounts++;
    return true;
}
static const fmx_fm1card_t fm1card = {fm1_unmount, fm1_mount, 0};

#include "../../common/examples/card_example.c"
#include "../../common/examples/edit_example.c"

/* ---- setup and the test's own look at the card (as core 1's context, with the card handed over by hand) ---- */
static void pump(unsigned n) { for (unsigned i = 0; i < n; i++) storage_step(); }
static bool mkfs_now(void)
{
    static BYTE work[4096];
    MKFS_PARM opt = {FM_ANY, 0, 0, 0, 0};
    return f_mkfs("", &opt, work, sizeof work) == FR_OK;
}
static bool put_file(const char *name, const void *p, size_t n)
{
    FIL f;
    UINT bw = 0;
    FRESULT r = f_open(&f, name, FA_WRITE | FA_CREATE_ALWAYS);
    if (r == FR_OK) {
        r = f_write(&f, p, (UINT)n, &bw);
        FRESULT r2 = f_close(&f);
        return r == FR_OK && r2 == FR_OK && bw == n;
    }
    return false;
}
static int handback_by_hand(void)
{
    int n = 0;
    while (!storage_hold(false) && n < 1000) {
        storage_step();
        n++;
    }
    return n;
}
/* with the lcdproto engine out of it: look at the card as the RP2354 would */
static void look_begin(void)
{
    ours = true;
    storage_hold(true);
    pump(6);
}
static void look_end(void)
{
    handback_by_hand();
    ours = false;
}

static bool st_is_fm1(void)
{
    storage_info_t i;
    storage_get_info(&i);
    return i.state == STO_FM1;
}

static void card_setup(bool fresh)
{
    if (fresh)
        memset(img, 0, sizeof img);
    sdmodel_init(&m, MODEL_SDHC, SECTORS, img);
    shw.sd = sdmodel_hal(&m);
    shw.acquire = h_acquire;
    shw.release = h_release;
    shw.ctx = 0;
    ours = false;
    pins_held = false;
    released_dirty = false;
    storage_init(&shw);
    memset(&hw, 0, sizeof hw);
    pmem_reset(true);
    lp_init(&eng, &mhw);
    cs_low = false;
    clock_ms = 5000;
    acc_us = core1_us = 0;
    fm1_mounted = true;
    fm1_unmounts = fm1_mounts = 0;
    lp_tick(&eng, clock_ms);
    if (fresh) {
        look_begin();
        mkfs_now();
        look_end();
    }
}

/* a WAV in memory, as a file's bytes: optional LIST chunk first, then fmt, then the data of `frames` frames: byte j of the PCM is f(j) */
static size_t make_wav(uint8_t *out, unsigned ch, uint32_t rate, uint32_t frames, bool list_first, size_t *pcm_at)
{
    size_t at = 12;
    memset(out, 0, 12);
    memcpy(out, "RIFF", 4);
    memcpy(out + 8, "WAVE", 4);
    if (list_first) {
        memcpy(out + at, "LIST", 4);
        out[at + 4] = 7;                           /* odd: padded */
        memset(out + at + 8, 'x', 8);
        at += 8 + 8;
    }
    memcpy(out + at, "fmt ", 4);
    out[at + 4] = 16;
    out[at + 8] = 1;
    out[at + 10] = (uint8_t)ch;
    for (int i = 0; i < 4; i++)
        out[at + 12 + i] = (uint8_t)(rate >> (8 * i));
    out[at + 20] = (uint8_t)(ch * 2);
    out[at + 22] = 16;
    at += 8 + 16;
    memcpy(out + at, "data", 4);
    uint32_t bytes = frames * ch * 2u;
    for (int i = 0; i < 4; i++)
        out[at + 4 + i] = (uint8_t)(bytes >> (8 * i));
    at += 8;
    *pcm_at = at;
    for (uint32_t j = 0; j < bytes; j++)
        out[at + j] = (uint8_t)(j * 31u + (j >> 8) + 5u);
    return at + bytes;
}

int main(void)
{
    static uint8_t wf[200000], back[200000];
    size_t pcm;

    /* 1. card_example: the whole hand-over, with a file loaded, a recording made, the lease kept */
    {
        card_setup(true);
        size_t wlen = make_wav(wf, 2, 22050, 3000, true, &pcm);
        look_begin();
        CHECK(put_file("SONG.WAV", wf, wlen) && put_file("NOTES.TXT", "some text\n", 10) && f_mkdir("TAKES") == FR_OK, "files on the card");
        look_end();
        fmx_card_report_t r;
        unsigned unm = fm1_unmounts;
        int e = fmx_card_example(&io, &fm1card, "SONG.WAV", "TAKE1.WAV", 600, &r);
        CHECK(e == 0, "fmx_card_example: %d", e);
        CHECK(r.id.fw_major == 2 && r.id.fw_minor >= 1, "version %u.%u", r.id.fw_major, r.id.fw_minor);
        CHECK(r.entries == 3 && r.first.name[0], "the root: %u entries, first %s", r.entries, r.first.name);
        CHECK(r.size == wlen && r.handle % 64 == 0 && !memcmp(r.head, wf, 16) && !memcmp(r.head_after, wf, 16), "the file in PSRAM: %u bytes, head read twice", r.size);
        CHECK(!memcmp(pmem + r.handle, wf, wlen), "PSRAM has the whole file");
        CHECK(fm1_unmounts == unm + 1 && fm1_mounted && !ours && !pins_held && !released_dirty, "unmounted, handed over, handed back, mounted: pins let go on an idle card");
        CHECK(eng.knocked && eng.st.lease_expiries == 0, "the lease held all the way (%u lapses)", (unsigned)eng.st.lease_expiries);
        CHECK(hw.led == 2 && !hw.mic_on && !eng.rec_mic, "LED back to its default, the mic off");
        CHECK(r.rec_samples > 0.55 * 44118 && r.rec_samples < 0.66 * 44118 && r.rec_lost == 0, "recorded %u samples in 600 ms, lost %u", r.rec_samples, r.rec_lost);
        look_begin();
        FIL f;
        UINT n = 0;
        CHECK(f_open(&f, "TAKE1.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 2 * r.rec_samples && f_read(&f, back, (UINT)f_size(&f), &n) == FR_OK && f_close(&f) == FR_OK,
              "TAKE1.WAV is %u bytes", n);
        wav_info_t w;
        int ok = wav_parse(back, n, &w) && w.frames == r.rec_samples && w.rate == FMX_REC_RATE && w.channels == 1;
        for (unsigned i = 0; ok && i < r.rec_samples; i++)
            ok &= (int16_t)(back[44 + 2 * i] | back[45 + 2 * i] << 8) == ramp(i);
        CHECK(ok, "a valid WAV: the mic's samples, in order, none missing");
        look_end();
    }

    /* 2. edit_example: LOAD, EDIT (trim), then play it: the trimmed audio streamed with MEM_READ */
    for (int variant = 0; variant < 3; variant++) {
        card_setup(true);
        unsigned ch = variant == 1 ? 1 : 2;
        uint32_t rate = variant == 2 ? 22059 : 44118;        /* 22059 is half of 44118: each frame plays twice */
        uint32_t frames = 4410;                              /* 100 ms */
        size_t wlen = make_wav(wf, ch, rate, frames, true, &pcm);
        look_begin();
        CHECK(put_file("CLIP.WAV", wf, wlen), "CLIP.WAV");
        look_end();
        static fmx_play_t pl;
        int e = fmx_play_open(&io, &fm1card, "CLIP.WAV", 10, 20, &pl);
        CHECK(e == 0, "fmx_play_open: %d", e);
        uint32_t sf = rate * 10u / 1000u, ef = rate * 20u / 1000u;
        CHECK(pl.frames == frames - sf - ef && pl.rate == rate && pl.channels == ch && pl.addr == pl.load + (uint32_t)pcm + sf * ch * 2u,
              "trimmed to %u frames at %u Hz, %u ch (expected %u frames)", pl.frames, pl.rate, pl.channels, frames - sf - ef);
        CHECK(fm1_mounted && !ours, "the card is back with the FM-1 before the audio starts");
        /* stream it all out, as the main loop and the audio interrupt would: 3 reads a pass, then the DAC's frames */
        static int16_t got[2 * 9000];
        uint32_t step = (uint32_t)(((uint64_t)rate << 16) / FMX_REC_RATE);
        unsigned outf = 0, guard = 0;
        {   /* the firmware's mixer: a copy of the player, 8 frames summed into a buffer that already has something in it */
            static fmx_play_t cp;
            int16_t out[16];
            CHECK(fmx_play_pump(&io, &pl, 3) > 0, "first pump");
            cp = pl;
            for (int i = 0; i < 16; i++)
                out[i] = 100;
            fmx_play_audio(&cp, out, 8);
            const uint8_t *s0 = wf + pcm + sf * ch * 2u;
            int okm = 1;
            for (unsigned k = 0; k < 8; k++) {
                uint32_t idx = (uint32_t)(((uint64_t)k * step) >> 16);
                int16_t el = (int16_t)(s0[idx * ch * 2u] | s0[idx * ch * 2u + 1] << 8);
                int16_t er = ch == 2 ? (int16_t)(s0[idx * 4u + 2] | s0[idx * 4u + 3] << 8) : el;
                int32_t sl = 100 + el, sr = 100 + er;
                okm &= out[2 * k] == (sl > 32767 ? 32767 : sl < -32768 ? -32768 : sl) && out[2 * k + 1] == (sr > 32767 ? 32767 : sr < -32768 ? -32768 : sr);
            }
            CHECK(okm, "fmx_play_audio mixes the frames into the output buffer");
        }
        while (!fmx_play_done(&pl) && guard++ < 100000) {
            int added = fmx_play_pump(&io, &pl, 3);
            if (added < 0) {
                CHECK(0, "pump: %d", added);
                break;
            }
            for (unsigned k = 0; k < 100 && !fmx_play_done(&pl) && outf < 9000; k++) {     /* (the DAC takes a frame at a time) */
                int16_t l, r;
                if (!fmx_play_frame(&pl, &l, &r))
                    break;
                got[2 * outf] = l;
                got[2 * outf + 1] = r;
                outf++;
            }
        }
        /* what it should be: the DAC's k-th frame is the input frame floor(k * step / 65536) of the trimmed PCM */
        const uint8_t *src = wf + pcm + sf * ch * 2u;
        int ok = 1;
        unsigned checked = 0;
        for (unsigned k = 0; k < outf; k++) {
            uint32_t idx = (uint32_t)(((uint64_t)k * step) >> 16);
            if (idx >= pl.frames)
                break;
            int16_t el = (int16_t)(src[idx * ch * 2u] | src[idx * ch * 2u + 1] << 8);
            int16_t er = ch == 2 ? (int16_t)(src[idx * 4u + 2] | src[idx * 4u + 3] << 8) : el;
            ok &= got[2 * k] == el && got[2 * k + 1] == er;
            checked++;
        }
        CHECK(ok && checked > 0 && outf >= (variant == 2 ? 2u * (pl.frames - 1) : pl.frames - 1u), "variant %d (%u ch, %u Hz): %u output frames, all match the slice", variant, ch, rate, outf);
        CHECK(eng.knocked, "lease alive");
        CHECK(fmx_play_close(&io, &pl) == 0 && psram_used() == pl.load, "the load is freed");
        /* trims that leave nothing, and a file that isn't a WAV */
        look_begin();
        CHECK(put_file("TEXT.WAV", "this is not a RIFF file at all, just text, long enough to look like a header\n", 77), "TEXT.WAV");
        look_end();
        uint32_t dur = frames * 1000u / rate;
        e = fmx_play_open(&io, &fm1card, "CLIP.WAV", dur / 2u + 1u, dur / 2u + 1u, &pl);
        CHECK(e == FMX_E_RANGE && fm1_mounted && !ours, "trims of %u + %u ms of %u: RANGE, the card is back and mounted (%d)", dur / 2 + 1, dur / 2 + 1, dur, e);
        e = fmx_play_open(&io, &fm1card, "TEXT.WAV", 0, 0, &pl);
        CHECK(e == FMX_E_FORMAT && fm1_mounted, "a text file: FORMAT (%d)", e);
        e = fmx_play_open(&io, &fm1card, "NOFILE.WAV", 0, 0, &pl);
        CHECK(e == FMX_E_NOT_FOUND && fm1_mounted && !ours && !pins_held, "a missing file: NOT_FOUND, the card still handed back (%d)", e);
    }

    /* 3. LOAD -> EDIT TRIM -> MEM_READ over the SD model: the bytes are the expected slice (client calls, one by one) */
    {
        card_setup(true);
        size_t wlen = make_wav(wf, 2, 8000, 1000, true, &pcm);
        look_begin();
        CHECK(put_file("E.WAV", wf, wlen), "E.WAV");
        look_end();
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "knock");
        fm1_unmount(0);
        fmx_card(&io, true);
        CHECK(fmx_fs_card_wait(&io, 3000) == 0, "the card is up on the RP2354's side");
        uint32_t handle = 0, size = 0;
        CHECK(fmx_fs_load(&io, "E.WAV", 0, &handle, &size, 5000) == 0 && size == wlen, "LOAD: %u bytes at %u", size, handle);
        fmx_fs_status_t res;
        CHECK(fmx_wav_info(&io, handle, size, &res, 1000) == 0 && res.frames == 1000 && res.rate == 8000 && res.channels == 2 && res.bits == 16 &&
                  res.handle == handle + pcm && res.size == 4000,
              "INFO: %u frames, %u Hz, %u ch, PCM at +%u", res.frames, res.rate, res.channels, res.handle - handle);
        CHECK(fmx_wav_trim(&io, handle, size, 100, 300, false, &res, 1000) == 0 && res.frames == 600 && res.size == 2400 && res.handle == handle + pcm + 400,
              "TRIM 100 + 300 frames: %u left", res.frames);
        static uint8_t pcm_back[2400];
        CHECK(fmx_mem_read(&io, res.handle, pcm_back, 2400) == 0 && !memcmp(pcm_back, wf + pcm + 400, 2400), "MEM_READ: the expected slice of the file's PCM");
        CHECK(fmx_wav_trim(&io, handle, size, 500, 500, false, &res, 1000) == FMX_E_RANGE, "trims of the whole length: RANGE");
        CHECK(fmx_wav_trim(&io, handle, size, 0, 0, false, &res, 1000) == 0 && res.frames == 1000 && res.handle == handle + pcm, "zero trims: identity");
        CHECK(fmx_wav_trim(&io, handle, size, 25, 25, true, &res, 1000) == 0 && res.frames == 1000 - 200 - 200 && res.handle == handle + pcm + 800, "in ms: 25 ms of 8 kHz is 200 frames");
        uint32_t th = res.handle, ts = res.size;
        CHECK(fmx_wav_trim(&io, handle + 5, size - 5, 0, 0, false, &res, 1000) == FMX_E_FORMAT, "a handle that isn't the file's start: FORMAT");
        /* SAVE what was edited, to a new file on the card */
        CHECK(fmx_fs_save(&io, "OUT.PCM", th, ts, 5000) == 0, "SAVE the trimmed PCM");
        /* the listing, paged */
        unsigned n = 0;
        static fmx_fs_entry_t ent[8];
        CHECK(fmx_fs_list(&io, "/", &n, 2000) == 0 && n == 2, "the root: %u entries", n);
        CHECK(fmx_fs_list_read(&io, 0, ent, 8, &n) == 0 && n == 2 && ((!strcmp(ent[0].name, "E.WAV") && !strcmp(ent[1].name, "OUT.PCM")) ||
                                                                       (!strcmp(ent[1].name, "E.WAV") && !strcmp(ent[0].name, "OUT.PCM"))),
              "both files listed");
        /* a block of 3000 bytes to PSRAM and back; free; reset */
        static uint8_t blk[3000], blk2[3000];
        for (unsigned i = 0; i < sizeof blk; i++)
            blk[i] = (uint8_t)(i * 7u);
        CHECK(fmx_mem_read(&io, th, blk2, 4) == 0 && fmx_mem_write(&io, handle + 100000, blk, 4) == FMX_E_RANGE, "(the trimmed PCM is still there; far past it is not)");
        CHECK(fmx_mem_write(&io, handle, blk, sizeof blk) == 0 && fmx_mem_read(&io, handle, blk2, sizeof blk2) == 0 && !memcmp(blk, blk2, sizeof blk),
              "MEM_WRITE then MEM_READ of 3000 bytes");
        CHECK(fmx_mem_write(&io, (uint32_t)psram_used() - 10, blk, 20) == FMX_E_RANGE, "a write past what is allocated: RANGE");
        CHECK(fmx_psram_free(&io, handle) == 0 && psram_used() == handle, "free from the load's handle");
        CHECK(fmx_psram_reset(&io) == 0 && psram_used() == 0, "reset");
        CHECK(fmx_mem_write(&io, 0, blk, 128) == FMX_E_RANGE, "after RESET nothing is allocated: an upload needs a reservation first (issue #6)");
        fmx_card(&io, false);
        CHECK(fmx_card_wait(&io, 1000) && !ours, "card back");
        fm1_mount(0);
        look_begin();
        FIL f;
        UINT rn = 0;
        CHECK(f_open(&f, "OUT.PCM", FA_READ) == FR_OK && f_size(&f) == 600 * 4 && f_read(&f, back, 2400, &rn) == FR_OK && !memcmp(back, wf + pcm + 800, 2400) && f_close(&f) == FR_OK, "OUT.PCM is on the card");
        look_end();
    }

    /* 4. the card isn't ours, the USB drive has it, no PSRAM */
    {
        card_setup(true);
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "knock");
        unsigned n;
        CHECK(fmx_fs_list(&io, "/", &n, 100) == FMX_E_NOT_OURS && fmx_fs_load(&io, "A", 0, 0, 0, 100) == FMX_E_NOT_OURS && fmx_rec_start(&io, "R.WAV", 0, 0) == FMX_E_NOT_OURS,
              "before FMX_OP_CARD 1: NOT_OURS");
        fmx_fs_status_t s;
        CHECK(fmx_fs_status(&io, &s) && s.card == FMX_CARD_FM1 && s.psram_size == sizeof pmem && s.state == FMX_JOB_IDLE, "status: the FM-1's card, %u KiB PSRAM", s.psram_size / 1024);
        fm1_unmount(0);
        fmx_card(&io, true);
        CHECK(fmx_fs_card_wait(&io, 3000) == 0, "up");
        /* a status read missed (its reply armed late), right after a job is taken: the client asks again, so the
         * job that is running isn't reported as "no answer" (and isn't then cut short by a hand-back) */
        miss_reads = 1;
        CHECK(fmx_fs_list(&io, "/", &n, 1000) == 0 && miss_reads == 0, "a LIST with its first status read missed");
        miss_reads = 1;
        CHECK(fmx_fs_card_wait(&io, 100) == 0 && miss_reads == 0, "fmx_fs_card_wait: a missed read asked again");
        miss_reads = FMX_ASK_TRIES;
        CHECK(fmx_fs_card_wait(&io, 100) == FMX_E_NO_ANSWER && miss_reads == 0, "every try missed: no answer");
        storage_set_usb(true);
        storage_msc_enable(true);                       /* the console's 'u': the host gets the card (the engine's own steps run in the delays) */
        io_delay(0, 20000);
        CHECK(fmx_fs_status(&io, &s) && s.card == FMX_CARD_USB, "USB drive: status.card");
        CHECK(fmx_fs_list(&io, "/", &n, 100) == FMX_E_USB && fmx_fs_card_wait(&io, 10) == FMX_E_USB, "storage jobs say USB");
        CHECK(fmx_psram_reset(&io) == 0 && fmx_wav_info(&io, 0, 100, 0, 100) == FMX_E_RANGE, "PSRAM calls still work");
        storage_msc_enable(false);
        storage_set_usb(false);
        io_delay(0, 20000);
        CHECK(fmx_fs_card_wait(&io, 2000) == 0, "the drive off: FatFs again");
        pmem_reset(false);                              /* a board without PSRAM */
        uint32_t h, sz;
        CHECK(fmx_fs_load(&io, "X", 0, &h, &sz, 100) == FMX_E_NO_PSRAM, "no PSRAM: LOAD refused");
        uint8_t b[4];
        CHECK(fmx_mem_read(&io, 0, b, 4) == FMX_E_NO_PSRAM && fmx_mem_write(&io, 0, b, 4) == FMX_E_NO_PSRAM && fmx_psram_reset(&io) == FMX_E_NO_PSRAM,
              "no PSRAM: the memory ops say NO_PSRAM");
        CHECK(fmx_fs_status(&io, &s) && s.psram_size == 0 && s.psram_free == 0, "status: no PSRAM");
        fmx_card(&io, false);
        CHECK(fmx_card_wait(&io, 1000), "back");
        fm1_mount(0);
    }

    /* 5. a recording without PSRAM (the SRAM ring), then the hand-back and the lease ending a recording */
    {
        card_setup(true);
        pmem_reset(false);
        fmx_id_t id;
        CHECK(fmx_open(&io, &id), "knock");
        fm1_unmount(0);
        fmx_card(&io, true);
        CHECK(fmx_fs_card_wait(&io, 3000) == 0, "up");
        CHECK(fmx_rec_start(&io, "NOPSRAM.WAV", 1, 0) == 0 && hw.mic_on && hw.gain == 1, "REC_START, no PSRAM");
        for (int i = 0; i < 20; i++) {
            fmx_keepalive(&io);
            io_delay(0, 50000);
        }
        uint32_t samples = 0, lost = 9;
        CHECK(fmx_rec_stop(&io, &samples, &lost, 3000) == 0 && samples > 40000 && lost == 0 && !hw.mic_on, "a second: %u samples, lost %u", samples, lost);
        /* the hand-back asked for with a recording going: no REC_STOP */
        CHECK(fmx_rec_start(&io, "CUT.WAV", 0, 0) == 0, "record again");
        for (int i = 0; i < 6; i++) {
            fmx_keepalive(&io);
            io_delay(0, 50000);
        }
        fmx_card(&io, false);
        CHECK(fmx_card_wait(&io, 1000) && !ours && !pins_held && !released_dirty, "the card is handed back: the recording was finished first");
        fm1_mount(0);
        CHECK(!hw.mic_on && !eng.rec_mic, "the mic stopped with the recording");
        look_begin();
        FIL f;
        UINT n = 0;
        CHECK(f_open(&f, "CUT.WAV", FA_READ) == FR_OK && f_read(&f, back, sizeof back, &n) == FR_OK && f_close(&f) == FR_OK && n > 44, "CUT.WAV exists, %u bytes", n);
        wav_info_t w;
        CHECK(wav_parse(back, n, &w) && w.frames == (n - 44) / 2 && w.frames > 10000, "a valid WAV with its sizes: %u samples", w.frames);
        look_end();
        /* the lease: the FM-1 hands the card over, records, and goes quiet */
        CHECK(fmx_open(&io, &id), "knock again");
        fm1_unmount(0);
        fmx_card(&io, true);
        CHECK(fmx_fs_card_wait(&io, 3000) == 0 && fmx_rec_start(&io, "LEASE.WAV", 0, 0) == 0, "recording");
        for (int i = 0; i < 4; i++) {
            fmx_keepalive(&io);
            io_delay(0, 50000);
        }
        io_delay(0, 1200000);                           /* the FM-1 crashed: a second and more of silence */
        CHECK(!eng.knocked && !hw.mic_on && !ours && !pins_held && !released_dirty && st_is_fm1(), "the lease ended it: mic off, card given back");
        fm1_mount(0);
        look_begin();
        CHECK(f_open(&f, "LEASE.WAV", FA_READ) == FR_OK && f_read(&f, back, sizeof back, &n) == FR_OK && f_close(&f) == FR_OK && wav_parse(back, n, &w) && w.frames == (n - 44) / 2 && w.frames > 5000,
              "LEASE.WAV is a whole WAV: %u samples", w.frames);
        look_end();
    }

    printf("test_fmx: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
