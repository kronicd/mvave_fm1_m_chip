/* storage.c, diskio.c and FatFs (the real ff.c, R0.15) over sd_spi.c over a model of a card: the hand-over and the
 * hand-back (the card is given back with nothing open, CRC checking off, FatFs unmounted, the drive's write finished,
 * before the pins are let go), the USB drive / FatFs ownership, a card that isn't there, a switch that isn't ours.
 * Single threaded: the test calls storage_step() where core 1 would. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "sdmodel.h"
#include "../src/psram.h"
#include "../src/storage.h"
#include "../src/wav.h"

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

#define SECTORS 8192u                       /* 4 MiB */
static uint8_t img[SECTORS * 512u];
static sdmodel_t m;
static storage_hw_t hw;
static bool ours;                           /* U9 on the RP2354's side */
static bool pins_held;
static unsigned acquires, releases, bad_releases;
static bool release_saw_open, release_saw_crc;

static bool h_acquire(void *c)
{
    (void)c;
    if (!ours)
        return false;
    pins_held = true;
    acquires++;
    return true;
}

static void h_release(void *c)
{
    (void)c;
    releases++;
    /* the moment the pins go: the card must be idle, CRC off, CS high, nothing open */
    if (sdmodel_open_transfer(&m) || m.cs || m.busy)
        release_saw_open = true;
    if (m.crc_on)
        release_saw_crc = true;
    if (!pins_held)
        bad_releases++;
    pins_held = false;
}

static void setup(model_kind_t k, bool fresh_img)
{
    CHECK(bad_releases == 0, "the pins were only let go when held (%u times not)", bad_releases);
    if (fresh_img)
        memset(img, 0, sizeof img);
    sdmodel_init(&m, k, SECTORS, img);
    hw.sd = sdmodel_hal(&m);
    hw.acquire = h_acquire;
    hw.release = h_release;
    hw.ctx = 0;
    ours = true;
    pins_held = false;
    acquires = releases = bad_releases = 0;
    release_saw_open = release_saw_crc = false;
    storage_init(&hw);
}

static void pump(unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        storage_step();
}

static void wait_ms(unsigned ms) { m.now_ns += (uint64_t)ms * 1000000ull; }

static sto_state_t st(void)
{
    storage_info_t i;
    storage_get_info(&i);
    return (sto_state_t)i.state;
}

static int handback(void)                   /* what lcdproto does: ask again until the card is the FM-1's */
{
    int n = 0;
    while (!storage_hold(false) && n < 1000) {
        storage_step();
        n++;
    }
    return n;
}

static bool mkfs_now(void)                  /* as the core 1 context: format the card (the model's) */
{
    static BYTE work[4096];
    MKFS_PARM opt = {FM_ANY, 0, 0, 0, 0};
    return f_mkfs("", &opt, work, sizeof work) == FR_OK;
}


#include "psram_mock.h"

static fmx_fs_cmd_t mk(unsigned cmd, const char *path)
{
    fmx_fs_cmd_t c;
    memset(&c, 0, sizeof c);
    c.cmd = (uint8_t)cmd;
    if (path)
        strncpy(c.path, path, FMX_PATH_MAX - 1);
    return c;
}

static unsigned run_job(void)               /* core 1 steps until the job isn't busy */
{
    unsigned n = 0;
    fmx_fs_status_t s;
    do {
        storage_step();
        storage_job_status(&s);
        n++;
    } while (s.state == FMX_JOB_BUSY && n < 100000);
    return n;
}

static uint32_t mic_i;                      /* the fake mic: a ramp, sample i = ramp(i) */
static int16_t ramp(uint32_t i) { return (int16_t)(i * 7u + 3u); }
static void rec_feed(unsigned n, uint32_t lost)    /* core 0's side: what lcdproto's pump does with mic samples */
{
    int16_t b[256];
    while (n) {
        unsigned k = n < 256 ? n : 256;
        for (unsigned i = 0; i < k; i++)
            b[i] = ramp(mic_i++);
        storage_rec_push(b, k, lost);
        lost = 0;
        n -= k;
    }
}


/* core 0, run by storage.c between two of core 1's reads (STO_TEST_BETWEEN): at 1, between the recorder's reading of
 * rec_feed and of rec_w; at 2, between storage_step's reading of want and its acting on it */
static void (*between_fn[3])(void);
void sto_test_between(int where)
{
    void (*f)(void) = between_fn[where];
    between_fn[where] = 0;                  /* (once) */
    if (f)
        f();
}
static void last_push_and_stop(void)        /* the limit's last block: pushed, then the feed cleared (as core 0 does) */
{
    rec_feed(100, 0);
}
static bool card_ready(void)
{
    storage_info_t i;
    storage_get_info(&i);
    return i.fs_type != 0;
}
static bool hold_answer;
static void let_go_now(void) { hold_answer = storage_hold(false); }   /* the FM-1 asks for the card back right then */

/* Keep card detect asserted. A failed SD recovery must invalidate the FatFs mount too. */
static void test_rec_reattach(bool swap)
{
    setup(MODEL_SDHC, true);
    storage_hold(true);
    pump(5);
    CHECK(mkfs_now(), "format before recording");
    handback();
    storage_hold(true);
    pump(5);

    fmx_fs_status_t s;
    pmem_reset(true);
    mic_i = 0;
    fmx_fs_cmd_t c = mk(FMX_FS_REC_START, "DIP.WAV");
    c.a = 40000;
    CHECK(storage_job_start(&c) == FMX_E_OK, "start before interruption");
    unsigned before = m.brownouts;
    m.brownout_at = m.blocks_written + 20u;
    m.dead_ms = swap ? 5 : 80;              /* 80 ms exceeds the recovery budget */
    if (swap)
        m.cid_serial++;
    rec_feed(40000, 0);
    run_job();
    storage_job_status(&s);
    CHECK(m.brownouts == before + 1u && s.state == FMX_JOB_ERROR, "interrupted take fails (swap %d)", swap);
    CHECK(st() == STO_ATTACH && !card_ready() && !sd_ready(storage_sd()) && !m.crc_on && !pins_held,
          "failed mount withdrawn (swap %d)", swap);
    wait_ms(STO_RETRY_MS + 1);
    pump(5);
    CHECK(st() == STO_FATFS && card_ready() && sd_ready(storage_sd()), "fresh mount (swap %d)", swap);

    c = mk(FMX_FS_REC_START, "NEXT.WAV");
    c.a = 4000;
    CHECK(storage_job_start(&c) == FMX_E_OK, "start after reattach");
    rec_feed(4000, 0);
    run_job();
    storage_job_status(&s);
    CHECK(s.state == FMX_JOB_DONE && s.done == 4000 && !s.lost, "record after reattach (swap %d)", swap);
    handback();
}

/* An explicit ABORT drains the entire ring. A 16 KiB cluster allows a single write to exceed 20 blocks. */
static void test_rec_abort_crc(void)
{
    static BYTE work[4096];
    MKFS_PARM opt = {FM_ANY, 0, 0, 0, 16384};
    setup(MODEL_SDHC, true);
    storage_hold(true);
    pump(5);
    CHECK(f_mkfs("", &opt, work, sizeof work) == FR_OK, "format with 16 KiB clusters");
    handback();
    storage_hold(true);
    pump(5);
    storage_info_t info;
    storage_get_info(&info);
    CHECK(info.cluster_sectors == 32, "32 sectors per cluster");

    pmem_reset(true);
    mic_i = 0;
    fmx_fs_cmd_t c = mk(FMX_FS_REC_START, "CRC.WAV");
    CHECK(storage_job_start(&c) == FMX_E_OK, "start before abort");
    rec_feed(60000, 0);
    m.write_crc_period = 20;
    c = mk(FMX_FS_ABORT, 0);
    CHECK(storage_job_start(&c) == FMX_E_OK, "abort with a full take buffered");
    run_job();
    fmx_fs_status_t s;
    storage_job_status(&s);
    CHECK(storage_sd()->n_crc_retries > 1, "repeated CRC rejections");
    CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && s.done == 60000 && !s.lost,
          "abort drained the ring (err %u, done %u, lost %u)", s.err, s.done, s.lost);

    FIL f;
    UINT n = 0;
    static uint8_t wav[44 + 2 * 60000];
    bool ok = f_open(&f, "CRC.WAV", FA_READ) == FR_OK;
    if (ok) {
        ok = f_size(&f) == sizeof wav && f_read(&f, wav, sizeof wav, &n) == FR_OK && n == sizeof wav;
        f_close(&f);
    }
    for (unsigned i = 0; ok && i < 60000; i++)
        ok = (int16_t)(wav[44 + 2 * i] | wav[45 + 2 * i] << 8) == ramp(i);
    CHECK(ok, "all buffered samples survived the CRC retries");
    handback();
}

int main(void)
{
    /* 1. nothing happens until the card is handed over, and a switch that isn't ours is never touched */
    setup(MODEL_SDHC, true);
    pump(50);
    CHECK(st() == STO_FM1 && m.ncmds == 0 && acquires == 0, "idle: no card traffic, no pins");
    ours = false;
    CHECK(storage_hold(true), "want");
    pump(50);
    CHECK(st() == STO_ATTACH && m.ncmds == 0 && acquires == 0 && !pins_held, "U9 not on our side: SPI1 untouched (%u cmds)", m.ncmds);
    ours = true;
    pump(5);
    CHECK(st() == STO_FATFS && pins_held && acquires == 1, "handed over: state %d", st());
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(i.type == SD_TYPE_SDHC && i.sectors == SECTORS && i.fs_type == 0 && i.fs_err == FR_NO_FILESYSTEM,
              "blank card: type %d fs %d err %d", i.type, i.fs_type, i.fs_err);
    }
    CHECK(!storage_list_start(), "no listing without a filesystem");

    /* 2. format it, hand it back: nothing open, CRC off, the pins let go last */
    CHECK(mkfs_now(), "f_mkfs");
    CHECK(handback() < 100 && st() == STO_FM1, "hand-back");
    CHECK(!pins_held && releases == 1 && !release_saw_open && !release_saw_crc, "pins let go on an idle card, CRC off (%d %d)",
          release_saw_open, release_saw_crc);
    CHECK(!m.crc_on && !m.idle, "the card is as the FM-1 expects: ready, CRC checking off");
    CHECK(storage_hold(false), "and stays given back");

    /* 3. hand over again: mount, write files with FatFs (LFN, multi block), list them through the job, read back */
    CHECK(storage_hold(true), "want again");
    pump(5);
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(st() == STO_FATFS && i.fs_type != 0 && i.fs_err == FR_OK, "mounted: fs %d err %d", i.fs_type, i.fs_err);
        CHECK(i.attaches == 2, "attaches %u", i.attaches);
    }
    {
        FIL f;
        static uint8_t big[100 * 1024 + 7], back[sizeof big];
        for (size_t k = 0; k < sizeof big; k++)
            big[k] = (uint8_t)(k * 7 + (k >> 8));
        UINT n;
        CHECK(f_open(&f, "A long file name.bin", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK, "open");
        CHECK(f_write(&f, big, sizeof big, &n) == FR_OK && n == sizeof big, "write 100 KB");
        CHECK(f_close(&f) == FR_OK, "close");
        CHECK(f_open(&f, "small.txt", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK, "open small");
        CHECK(f_write(&f, "hello\n", 6, &n) == FR_OK && f_close(&f) == FR_OK, "write small");
        CHECK(f_mkdir("DIR1") == FR_OK, "mkdir");
        CHECK(f_open(&f, "A long file name.bin", FA_READ) == FR_OK, "reopen");
        CHECK(f_read(&f, back, sizeof back, &n) == FR_OK && n == sizeof big && !memcmp(big, back, sizeof big), "read back");
        f_close(&f);
        CHECK(m.crc_data_errors == 0 && m.crc_cmd_errors == 0, "all CRCs the driver sent were right");
        CHECK(sdmodel_count(&m, 25) >= 1, "FatFs used multi block writes (%u)", sdmodel_count(&m, 25));
        const char *text = 0;
        CHECK(storage_list_start(), "list job");
        CHECK(!storage_list_start(), "one at a time");
        CHECK(storage_list_poll(&text) == 0, "not done before core 1 ran");
        pump(2);
        int r = storage_list_poll(&text);
        CHECK(r == 1 && text && strstr(text, "A long file name.bin") && strstr(text, "102407") && strstr(text, "small.txt") &&
                  strstr(text, "DIR1") && strstr(text, "<DIR>") && strstr(text, "3 entries"),
              "listing (%d): %s", r, text ? text : "(null)");
    }

    /* 4. FatFs files survive a hand-back and a hand-over (the card's contents are the card's) */
    CHECK(handback() < 100 && st() == STO_FM1 && !release_saw_open && !release_saw_crc, "hand-back with FatFs mounted");
    storage_hold(true);
    pump(5);
    {
        FIL f;
        char line[16] = {0};
        UINT n;
        CHECK(f_open(&f, "small.txt", FA_READ) == FR_OK && f_read(&f, line, 15, &n) == FR_OK && n == 6 && !strcmp(line, "hello\n"),
              "small.txt is still there");
        f_close(&f);
    }

    /* 5. a hand-back asked for while a multi block transfer is under way: it ends at a block boundary, closed */
    {
        static uint8_t b[16 * 512];
        memset(b, 0x5A, sizeof b);
        sd_t *sd = storage_sd();
        CHECK(!storage_hold(false), "asked: not yet (core 1 hasn't run)");   /* sets the abort flag */
        sd_err_t e = sd_write(sd, 4000, b, 16);
        CHECK(e == SD_E_ABORT && !sdmodel_open_transfer(&m), "write cut at a block boundary: %s", sd_err_str(e));
        CHECK(m.blocks_written >= 1 && m.stop_tokens >= 1, "with the stop token");
        CHECK(handback() < 100 && st() == STO_FM1 && !release_saw_open && !release_saw_crc, "then handed back, idle (open %d crc %d)",
              release_saw_open, release_saw_crc);
        CHECK(storage_hold(true) && (pump(5), st() == STO_FATFS), "and handed over again, the abort forgotten");
        CHECK(sd_write(storage_sd(), 4001, b, 16) == SD_OK, "a full multi block write works again");
    }
    handback();

    /* 6. no card in the socket, then one put in */
    setup(MODEL_SDHC, true);
    m.present = false;
    storage_hold(true);
    pump(5);
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(st() == STO_ATTACH && i.err == SD_E_NOCARD && !pins_held, "no card: waiting, pins let go (err %d)", i.err);
        unsigned a = acquires;
        pump(20);
        CHECK(acquires == a, "not hammering: retries are %u ms apart", STO_RETRY_MS);
        /* put in just before a retry: left to settle (contacts, its supply) for STO_SETTLE_MS from the last empty reading */
        wait_ms(STO_RETRY_MS - 5);
        pump(1);                               /* (the socket still reads empty here) */
        m.present = true;
        unsigned c0 = m.ncmds;
        wait_ms(6);
        pump(5);
        CHECK(st() == STO_ATTACH && m.ncmds == c0, "a card just put in isn't initialised yet (%u commands)", m.ncmds - c0);
        wait_ms(STO_SETTLE_MS);
        pump(5);
        CHECK(st() == STO_FATFS && pins_held, "card put in: found once settled");
        m.present = false;
        pump(3);
        CHECK(st() == STO_ATTACH, "out again");
        m.present = true;
        wait_ms(STO_RETRY_MS + 1);
        pump(5);
        CHECK(st() == STO_FATFS && pins_held, "card put in: found");
        m.present = false;
        pump(3);
        CHECK(st() == STO_ATTACH && !pins_held, "card taken out: let go");
        CHECK(handback() < 100 && st() == STO_FM1, "hand-back with no card");
    }

    /* 7. a card that won't initialise: retried, and the hand-back isn't held up long */
    setup(MODEL_SDHC, true);
    m.never_ready = true;
    storage_hold(true);
    pump(2);
    CHECK(st() == STO_ATTACH, "init failed");
    CHECK(handback() < 10 && st() == STO_FM1, "hand-back of an unusable card");

    /* 8. the USB drive: off by default (a host plugged in for debugging doesn't take the card); on (the console's
     * `u`) it gets the card when the host is there, and FatFs isn't mounted then */
    setup(MODEL_SDHC, true);
    storage_hold(true);
    pump(3);
    CHECK(mkfs_now() && handback() < 100, "formatted, handed back");
    storage_set_usb(true);
    storage_hold(true);
    pump(5);
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(st() == STO_FATFS && !i.msc_enabled && !storage_msc_ready(),
              "drive off by default: with a host there, FatFs still has the card (state %d)", st());
    }
    storage_msc_enable(true);
    pump(5);
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(st() == STO_MSC && i.msc_up && i.fs_type == 0 && storage_msc_ready() && storage_msc_sectors() == SECTORS,
              "host present: the drive has the card, FatFs not mounted (state %d)", st());
        CHECK(storage_msc_take_changed() && !storage_msc_take_changed(), "media change signalled once");
        CHECK(!storage_list_start(), "no FatFs jobs while the host has the drive");
    }
    {
        uint8_t b[512], w[512];
        for (int k = 0; k < 512; k++)
            img[40 * 512 + k] = (uint8_t)(k ^ 0x33);
        CHECK(storage_msc_read(40, b) == 0, "first read: asked for");
        CHECK(storage_msc_read(40, b) == 0, "...still out");
        pump(1);
        CHECK(storage_msc_read(40, b) == 1 && !memcmp(b, img + 40 * 512, 512), "read arrives");
        CHECK(storage_msc_read(41, b) == 1 && !memcmp(b, img + 41 * 512, 512), "the read-ahead has the next one");
        unsigned cmds = m.ncmds;
        CHECK(storage_msc_read(47, b) == 1 && m.ncmds == cmds, "...up to %u sectors, no card traffic", STO_READAHEAD);
        CHECK(storage_msc_read(48, b) == 0, "past it: another request");
        pump(1);
        CHECK(storage_msc_read(48, b) == 1, "ok");
        /* writes are queued one deep; a read waits for it and sees it */
        memset(w, 0xC3, sizeof w);
        CHECK(storage_msc_write(42, w) == 1, "write queued");
        CHECK(storage_msc_write(43, w) == 0, "one deep: busy");
        CHECK(!storage_msc_idle(), "not idle");
        CHECK(storage_msc_read(42, b) == 0, "a read waits for the write");
        pump(1);
        CHECK(!memcmp(img + 42 * 512, w, 512) && storage_msc_idle(), "write landed");
        CHECK(storage_msc_flush() == 1, "flush: done");
        m.write_resp_err = 100;
        CHECK(storage_msc_write(44, w) == 1 && storage_msc_flush() == 0, "a failing write: queued");
        pump(1);
        CHECK(storage_msc_flush() == -1 && storage_msc_flush() == 1, "flush reports the failure, once");
        m.write_resp_err = 0;
        m.status_lo = 0;
        CHECK(storage_msc_read(42, b) == 0, "read of the written sector goes to the card (read-ahead was stale)");
        pump(1);
        CHECK(storage_msc_read(42, b) == 1 && !memcmp(b, w, 512), "and sees the new data");
    }
    /* 9. the hand-back with a write still queued: it's finished first, the host told, the queue closed */
    {
        uint8_t w[512], b[512];
        memset(w, 0x77, sizeof w);
        CHECK(storage_msc_write(60, w) == 1, "write queued");
        CHECK(!storage_hold(false), "hand-back asked (core 1 hasn't run)");
        int n = handback();
        CHECK(n < 100 && st() == STO_FM1, "handed back");
        CHECK(!memcmp(img + 60 * 512, w, 512), "the queued write reached the card first");
        CHECK(!release_saw_open && !release_saw_crc && !pins_held, "idle card, CRC off, pins let go after");
        CHECK(!storage_msc_ready() && storage_msc_read(60, b) == -1 && storage_msc_write(61, w) == -1, "drive: no medium");
        CHECK(storage_msc_take_changed(), "the host is told (media change)");
    }

    /* 10. the drive and FatFs take turns: eject, the console's off switch, the host going away */
    storage_hold(true);
    pump(5);
    CHECK(st() == STO_MSC, "drive again");
    storage_msc_eject(true);
    pump(3);
    {
        storage_info_t i;
        storage_get_info(&i);
        CHECK(st() == STO_FATFS && !i.msc_up && i.fs_type != 0, "ejected by the host: FatFs mounts (state %d fs %d)", st(), i.fs_type);
        CHECK(storage_msc_take_changed(), "change signalled");
        CHECK(storage_list_start(), "FatFs jobs work");
        pump(2);
        const char *t;
        CHECK(storage_list_poll(&t) == 1, "listed");
    }
    storage_msc_enable(true);                 /* turning it on again clears the eject */
    pump(3);
    CHECK(st() == STO_MSC && storage_msc_take_changed(), "drive back on");
    storage_msc_enable(false);
    pump(3);
    CHECK(st() == STO_FATFS && !storage_msc_ready(), "console: drive off, FatFs");
    storage_msc_enable(true);
    pump(3);
    CHECK(st() == STO_MSC, "on");
    storage_set_usb(false);
    pump(3);
    CHECK(st() == STO_FATFS, "host unplugged: FatFs");
    CHECK(handback() < 100 && st() == STO_FM1 && !release_saw_open && !release_saw_crc, "hand-back");

    /* 11. a card taken out while the drive has it */
    storage_set_usb(true);
    storage_hold(true);
    pump(5);
    CHECK(st() == STO_MSC, "drive");
    (void)storage_msc_take_changed();
    m.present = false;
    pump(3);
    CHECK(st() == STO_ATTACH && !storage_msc_ready() && storage_msc_take_changed(), "card pulled: the host is told");
    m.present = true;
    wait_ms(STO_RETRY_MS + 1);
    pump(5);
    CHECK(st() == STO_MSC && storage_msc_ready(), "and back");
    handback();

    /* 11b. issue #7: another card (same size, other CID) after a dip while the drive has it: the write is refused, and
     *      the host must not go on reading the old card's sectors from the cache: the medium is withdrawn and a change
     *      is signalled, CRC is off again, and a fresh attach follows */
    {
        uint8_t b[512], w[512];
        storage_hold(true);
        pump(5);
        CHECK(st() == STO_MSC, "drive");
        CHECK(storage_msc_read(48, b) == 0, "cache sector 48");
        pump(1);
        CHECK(storage_msc_read(48, b) == 1, "cached");
        (void)storage_msc_take_changed();
        memset(w, 0x5A, sizeof w);
        CHECK(storage_msc_write(42, w) == 1, "write to 42 queued");
        m.cid_serial = 7;                            /* the card is swapped under the dip */
        m.brownout_at = m.blocks_written + 1u;
        m.dead_ms = 5;
        pump(1);
        CHECK(!storage_msc_ready() && storage_msc_take_changed(), "another card: the medium is withdrawn, the host told");
        CHECK(storage_msc_read(48, b) == -1, "no stale sector 48");
        CHECK(!m.crc_on, "CRC off again on the card handed back");
        CHECK(st() == STO_ATTACH, "attaching afresh");
        m.cid_serial = 0;
        wait_ms(STO_RETRY_MS + 1);
        pump(5);
        CHECK(st() == STO_MSC && storage_msc_ready() && storage_msc_take_changed(), "a fresh attach: ready, change signalled");
        handback();
    }

    /* 12. a read error reaches the host as an error, and the next try goes to the card again */
    {
        uint8_t b[512];
        storage_hold(true);
        pump(5);
        m.read_err_token = 100;
        CHECK(storage_msc_read(200, b) == 0, "asked");
        pump(1);
        CHECK(storage_msc_read(200, b) == -1, "failed read: -1");
        m.read_err_token = 0;
        CHECK(storage_msc_read(200, b) == 0, "next try is a new request");
        pump(1);
        CHECK(storage_msc_read(200, b) == 1, "works");
        handback();
    }

    /* 13. the stall check */
    {
        setup(MODEL_SDHC, true);
        CHECK(!storage_stalled(1000000u), "not started: never stalled");
        storage_mark_started();
        uint32_t t = (uint32_t)(m.now_ns / 1000000ull);
        CHECK(!storage_stalled(t + STO_STALL_MS - 1u) && storage_stalled(t + STO_STALL_MS + 2u), "stalled after %u ms", STO_STALL_MS);
        storage_step();
        wait_ms(10);
        storage_step();
        CHECK(!storage_stalled((uint32_t)(m.now_ns / 1000000ull) + 100u), "alive");
    }


    /* ===== the FM-1's jobs (FMX_OP_FS): LIST, LOAD, SAVE, REC, EDIT, the PSRAM ===== */
    {
        fmx_fs_status_t s;
        fmx_fs_cmd_t c;
        static uint8_t pat[100 * 1024 + 7];
        for (size_t k = 0; k < sizeof pat; k++)
            pat[k] = (uint8_t)(k * 13 + (k >> 7));

        /* J1. what can be posted when: the card's owner decides */
        setup(MODEL_SDHC, true);
        pmem_reset(true);
        c = mk(FMX_FS_LIST, "/");
        CHECK(storage_job_start(&c) == FMX_E_NOT_OURS, "the card is the FM-1's: NOT_OURS");
        storage_hold(true);
        ours = false;
        pump(3);
        CHECK(storage_job_start(&c) == FMX_E_NO_CARD, "attaching (U9 not ours yet): NO_CARD");
        ours = true;
        pump(5);
        CHECK(st() == STO_FATFS && storage_job_start(&c) == FMX_E_NO_FS, "a blank card: NO_FS");
        CHECK(mkfs_now(), "format");
        handback();
        storage_hold(true);
        pump(5);
        c = mk(FMX_FS_LIST, "/");
        CHECK(storage_job_start(&c) == FMX_E_OK, "listing posted");
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_BUSY && s.kind == FMX_FS_LIST && s.card == FMX_CARD_FATFS, "busy at once, before core 1 has run");
        fmx_fs_cmd_t c2 = mk(FMX_FS_LOAD, "X");
        CHECK(storage_job_start(&c2) == FMX_E_BUSY && storage_job_start(&c) == FMX_E_BUSY, "one job at a time");
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_BUSY && s.kind == FMX_FS_LIST, "a refused command changes nothing");
        run_job();
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_DONE && s.entries == 0, "an empty root");
        c = mk(FMX_FS_LIST, 0);
        memset(c.path, 'a', FMX_PATH_MAX);
        CHECK(storage_job_start(&c) == FMX_E_ARG, "a path without its NUL: ARG");
        c = mk(FMX_FS_LOAD, "");
        CHECK(storage_job_start(&c) == FMX_E_ARG, "an empty path: ARG");
        c = mk(99, "x");
        CHECK(storage_job_start(&c) == FMX_E_ARG, "an unknown sub-command: ARG");
        c = mk(FMX_FS_STATUS, 0);
        CHECK(storage_job_start(&c) == FMX_E_ARG, "(STATUS is not a job)");
        c = mk(FMX_FS_REC_STOP, 0);
        CHECK(storage_job_start(&c) == FMX_E_NO_JOB, "REC_STOP with no recording");
        c = mk(FMX_FS_ABORT, 0);
        CHECK(storage_job_start(&c) == FMX_E_NO_JOB, "ABORT with nothing running");

        /* J2. LIST: names, sizes, dirs, long names cut, paging, the table's limit */
        {
            FIL f;
            UINT n;
            CHECK(f_open(&f, "SONG.WAV", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, pat, 1234, &n) == FR_OK && f_close(&f) == FR_OK, "file");
            CHECK(f_open(&f, "A long file name that is longer than thirty-one characters.txt", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK &&
                      f_write(&f, "hi", 2, &n) == FR_OK && f_close(&f) == FR_OK,
                  "long name");
            CHECK(f_mkdir("MANY") == FR_OK && f_mkdir("EMPTY") == FR_OK, "dirs");
            for (unsigned i = 0; i < 140; i++) {
                char nm[32];
                snprintf(nm, sizeof nm, "MANY/F%03u.TXT", i);
                CHECK(f_open(&f, nm, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, nm, 3, &n) == FR_OK && f_close(&f) == FR_OK, "many %u", i);
            }
            c = mk(FMX_FS_LIST, "/");
            CHECK(storage_job_start(&c) == FMX_E_OK, "list /");
            unsigned steps = run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.entries == 4 && !(s.flags & FMX_FSF_TRUNC), "root: %u entries", s.entries);
            static fmx_fs_page_t pg;
            storage_list_page(0, 6, &pg);
            int seen_song = 0, seen_long = 0, seen_dir = 0;
            for (unsigned i = 0; i < pg.count; i++) {
                if (!strcmp(pg.e[i].name, "SONG.WAV") && pg.e[i].size == 1234 && !pg.e[i].flags)
                    seen_song = 1;
                if (!strncmp(pg.e[i].name, "A long file name that is longer", 31) && strlen(pg.e[i].name) == 31 && (pg.e[i].flags & FMX_ENT_TRUNC))
                    seen_long = 1;
                if (!strcmp(pg.e[i].name, "MANY") && (pg.e[i].flags & FMX_ENT_DIR))
                    seen_dir = 1;
            }
            CHECK(pg.err == 0 && pg.count == 4 && pg.total == 4 && seen_song && seen_long && seen_dir, "the root's entries (song %d long %d dir %d)", seen_song,
                  seen_long, seen_dir);
            storage_list_page(2, 6, &pg);
            CHECK(pg.count == 2 && pg.total == 4, "from entry 2: two");
            storage_list_page(4, 6, &pg);
            CHECK(pg.count == 0 && pg.err == 0, "past the end: none");
            (void)steps;
            c = mk(FMX_FS_LIST, "MANY");
            CHECK(storage_job_start(&c) == FMX_E_OK, "list MANY");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_BUSY, "busy");
            storage_list_page(0, 6, &pg);
            CHECK(pg.err == FMX_E_BUSY, "no pages while it lists");
            unsigned one = 0;
            storage_step();
            storage_job_status(&s);
            one = s.state == FMX_JOB_BUSY;
            CHECK(one, "a step does not finish a 140 entry directory (core 1 stays free for USB)");
            steps = run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.entries == FMX_LIST_MAX && (s.flags & FMX_FSF_TRUNC) && steps >= 6, "more than the table keeps: %u, truncated, %u steps", s.entries, steps);
            storage_list_page(126, 6, &pg);
            CHECK(pg.count == 2 && pg.total == FMX_LIST_MAX && (pg.flags & FMX_FSF_TRUNC), "the last page");
            c = mk(FMX_FS_LIST, "EMPTY");
            CHECK(storage_job_start(&c) == FMX_E_OK, "list EMPTY");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.entries == 0, "an empty directory");
            c = mk(FMX_FS_LIST, "NOPE");
            CHECK(storage_job_start(&c) == FMX_E_OK, "list NOPE");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NOT_FOUND, "no such directory");
            storage_list_page(0, 6, &pg);
            CHECK(pg.err == FMX_E_NO_JOB, "and no listing to read");
        }

        /* J3. LOAD into PSRAM, MEM_READ / MEM_WRITE */
        {
            FIL f;
            UINT n = 0;
            CHECK(f_open(&f, "BIG.BIN", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, pat, sizeof pat, &n) == FR_OK && f_close(&f) == FR_OK, "BIG.BIN");
            CHECK(f_open(&f, "ZERO.BIN", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_close(&f) == FR_OK, "ZERO.BIN");
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            size_t used0 = psram_used();
            CHECK(storage_job_start(&c) == FMX_E_OK, "load");
            unsigned steps = run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.size == sizeof pat && s.done == sizeof pat && s.handle % 64 == 0 &&
                      !memcmp(pmem + s.handle, pat, sizeof pat),
                  "loaded: handle %u size %u", s.handle, s.size);
            CHECK(steps >= sizeof pat / STO_CHUNK, "in chunks of %u (%u steps)", STO_CHUNK, steps);
            CHECK(psram_used() == s.handle + sizeof pat && psram_used() > used0, "the arena grew by the file");
            uint32_t h1 = s.handle;
            uint8_t buf[300];
            CHECK(storage_mem_read(h1 + 5, buf, 300) == FMX_E_OK && !memcmp(buf, pat + 5, 300), "MEM_READ");
            CHECK(storage_mem_read(h1 + (uint32_t)sizeof pat - 10, buf, 10) == FMX_E_OK && !memcmp(buf, pat + sizeof pat - 10, 10), "up to the last byte");
            CHECK(storage_mem_read(h1 + (uint32_t)sizeof pat - 9, buf, 10) == FMX_E_RANGE, "one past what is allocated: RANGE");
            CHECK(storage_mem_read(0xFFFFFFF0u, buf, 32) == FMX_E_RANGE && storage_mem_read(0, buf, 0) == FMX_E_RANGE, "addresses that wrap, no length: RANGE");
            memset(buf, 0xEE, sizeof buf);
            CHECK(storage_mem_write(h1 + 100, buf, 200) == FMX_E_OK && !memcmp(pmem + h1 + 100, buf, 200) && pmem[h1 + 99] == pat[99] &&
                      pmem[h1 + 300] == pat[300],
                  "MEM_WRITE");
            memcpy(pmem + h1, pat, sizeof pat);
            c = mk(FMX_FS_LOAD, "ZERO.BIN");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load an empty file");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.size == 0, "empty: done, size 0");
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load again");
            storage_job_status(&s);
            CHECK(storage_mem_read(h1, buf, 4) == FMX_E_BUSY && storage_mem_write(h1, buf, 4) == FMX_E_BUSY, "MEM ops wait for the job");
            fmx_fs_cmd_t fr = mk(FMX_FS_FREE, 0);
            CHECK(storage_job_start(&fr) == FMX_E_BUSY, "FREE not while a job runs");
            run_job();
            uint32_t h2;
            storage_job_status(&s);
            h2 = s.handle;
            CHECK(h2 >= h1 + sizeof pat && !memcmp(pmem + h2, pat, sizeof pat), "a second copy, after the first (a bump arena)");
            fr = mk(FMX_FS_FREE, 0);
            fr.a = h2;
            CHECK(storage_job_start(&fr) == FMX_E_OK && psram_used() == h2, "FREE from the second handle: it is given back, the first kept");
            fr.a = h2 + 1;
            CHECK(storage_job_start(&fr) == FMX_E_RANGE, "FREE beyond what is used: RANGE");
            fr = mk(FMX_FS_RESET, 0);
            CHECK(storage_job_start(&fr) == FMX_E_OK && psram_used() == 0, "RESET: everything");
            CHECK(storage_mem_read(0, buf, 4) == FMX_E_RANGE, "nothing allocated: RANGE");
            /* too big for what is free, over the caller's limit, or no such file: nothing is taken */
            void *hog = psram_alloc(sizeof pmem - 50000, 64);
            CHECK(hog != 0, "(fill the PSRAM)");
            size_t used = psram_used();
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load into a full PSRAM");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NO_MEM && psram_used() == used, "NO_MEM, the arena as it was");
            psram_reset();
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            c.a = 1000;
            CHECK(storage_job_start(&c) == FMX_E_OK, "load with a limit");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NO_MEM && psram_used() == 0, "bigger than the limit: NO_MEM");
            c = mk(FMX_FS_LOAD, "NOFILE.BIN");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load a missing file");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NOT_FOUND && psram_used() == 0, "NOT_FOUND");
            pmem_reset(false);
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            CHECK(storage_job_start(&c) == FMX_E_NO_PSRAM && storage_mem_read(0, buf, 4) == FMX_E_NO_PSRAM, "no PSRAM: NO_PSRAM");
            fr = mk(FMX_FS_RESET, 0);
            CHECK(storage_job_start(&fr) == FMX_E_NO_PSRAM, "RESET too");
            pmem_reset(true);
        }

        /* J4. SAVE from PSRAM to a file */
        {
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load");
            run_job();
            storage_job_status(&s);
            uint32_t h = s.handle;
            c = mk(FMX_FS_SAVE, "OUT.BIN");
            c.a = h + 10;
            c.b = 70000;
            CHECK(storage_job_start(&c) == FMX_E_OK, "save 70000 bytes from handle + 10");
            unsigned steps = run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.done == 70000 && steps >= 70000 / STO_CHUNK, "saved in chunks (%u steps)", steps);
            FIL f;
            static uint8_t back[sizeof pat];
            UINT n = 0;
            CHECK(f_open(&f, "OUT.BIN", FA_READ) == FR_OK && f_size(&f) == 70000 && f_read(&f, back, 70000, &n) == FR_OK && n == 70000 &&
                      !memcmp(back, pat + 10, 70000) && f_close(&f) == FR_OK,
                  "the file is the PSRAM's bytes");
            c = mk(FMX_FS_SAVE, "OUT.BIN");     /* overwritten, shorter */
            c.a = h;
            c.b = 100;
            CHECK(storage_job_start(&c) == FMX_E_OK, "save over it");
            run_job();
            CHECK(f_open(&f, "OUT.BIN", FA_READ) == FR_OK && f_size(&f) == 100 && f_close(&f) == FR_OK, "overwritten: 100 bytes");
            c.b = 0;
            CHECK(storage_job_start(&c) == FMX_E_RANGE, "no bytes: RANGE");
            c.b = 10;
            c.a = (uint32_t)psram_used() - 5;
            CHECK(storage_job_start(&c) == FMX_E_RANGE, "beyond what is allocated: RANGE");
            c = mk(FMX_FS_SAVE, "NODIR/X.BIN");
            c.b = 10;
            CHECK(storage_job_start(&c) == FMX_E_OK, "save into a missing directory");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NOT_FOUND, "NOT_FOUND");
            fmx_fs_cmd_t rs = mk(FMX_FS_RESET, 0);
            CHECK(storage_job_start(&rs) == FMX_E_OK, "reset");
        }

        /* J5. recording to a WAV: through the PSRAM ring, and the SRAM one */
        for (int sram = 0; sram < 2; sram++) {
            pmem_reset(!sram);
            size_t used = psram_used();
            mic_i = 0;
            char nm[16];
            snprintf(nm, sizeof nm, "REC%d.WAV", sram);
            c = mk(FMX_FS_REC_START, nm);
            CHECK(storage_job_start(&c) == FMX_E_OK && storage_rec_active(), "%s: REC_START", sram ? "SRAM ring" : "PSRAM ring");
            CHECK(sram || psram_used() > used, "(the ring is in PSRAM: %u bytes)", (unsigned)(psram_used() - used));
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_BUSY && s.kind == FMX_FS_REC_START && s.rate == FMX_REC_RATE && s.channels == 1 && s.bits == 16, "busy, 16-bit mono at 44118");
            unsigned want = 300000;                 /* a few ring lengths: it wraps */
            unsigned fed = 0, guard = 0;
            while (fed < want && guard++ < 100000) {
                unsigned sp = storage_rec_space();
                unsigned k = sp < 700u ? sp : 700u;
                if (k > want - fed)
                    k = want - fed;
                rec_feed(k, 0);
                fed += k;
                storage_step();
            }
            CHECK(fed == want, "fed %u samples", fed);
            c = mk(FMX_FS_REC_STOP, 0);
            CHECK(storage_job_start(&c) == FMX_E_OK && !storage_rec_active(), "REC_STOP: no more samples wanted");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_BUSY, "(busy until the file is closed)");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.err == 0 && s.done == want && s.lost == 0 && s.size == want * 2u, "done: %u samples, lost %u", s.done, s.lost);
            CHECK(psram_used() == used, "the ring is given back");
            static uint8_t wavb[44 + 2 * 300000];
            FIL f;
            UINT n = 0;
            CHECK(f_open(&f, nm, FA_READ) == FR_OK && f_size(&f) == 44 + 2 * want && f_read(&f, wavb, sizeof wavb, &n) == FR_OK && n == 44 + 2 * want &&
                      f_close(&f) == FR_OK,
                  "the file: %u bytes", n);
            wav_info_t w;
            CHECK(wav_parse(wavb, n, &w) && w.frames == want && w.rate == FMX_REC_RATE && w.channels == 1 && w.data_off == 44, "a valid WAV with every sample counted");
            int ok = 1;
            for (unsigned i = 0; i < want; i++)
                ok &= (int16_t)(wavb[44 + 2 * i] | wavb[45 + 2 * i] << 8) == ramp(i);
            CHECK(ok, "and the samples are the mic's, in order, across the ring's wrap");
        }
        pmem_reset(true);
        {   /* a limit, silence for a lost stretch, a ring that fills, and a file that can't be made */
            mic_i = 0;
            c = mk(FMX_FS_REC_START, "LIM.WAV");
            c.a = 3000;
            CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START with a limit of 3000 samples");
            rec_feed(1000, 0);
            rec_feed(100, 40);                      /* the mic lost 40 before these: 40 samples of silence */
            CHECK(storage_rec_space() == 3000 - 1140, "space follows the limit (%u)", storage_rec_space());
            rec_feed(1860, 0);
            CHECK(storage_rec_space() == 0 && !storage_rec_active(), "the limit reached: the feed stops by itself");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.done == 3000 && s.lost == 40, "done by itself: %u samples, %u lost", s.done, s.lost);
            FIL f;
            static uint8_t wavb[44 + 6000];
            UINT n = 0;
            CHECK(f_open(&f, "LIM.WAV", FA_READ) == FR_OK && f_read(&f, wavb, sizeof wavb, &n) == FR_OK && n == 44 + 6000 && f_close(&f) == FR_OK, "file");
            CHECK((wavb[44 + 2 * 1000] | wavb[45 + 2 * 1000]) == 0 && (wavb[44 + 2 * 1039] | wavb[45 + 2 * 1039]) == 0 &&
                      (int16_t)(wavb[44 + 2 * 1040] | wavb[45 + 2 * 1040] << 8) == ramp(1000),
                  "the 40 samples of silence are in the file, the mic's go on after them");
            /* the ring fills when core 1 doesn't run: what doesn't fit is not taken */
            c = mk(FMX_FS_REC_START, "FULL.WAV");
            CHECK(storage_job_start(&c) == FMX_E_OK, "again");
            unsigned total = 0, k;
            while ((k = storage_rec_space()) != 0) {
                rec_feed(k < 5000 ? k : 5000, 0);
                total += k < 5000 ? k : 5000;
            }
            CHECK(total == STO_REC_PSRAM && storage_rec_space() == 0 && storage_rec_active(), "a full ring (%u samples): no room, still recording", total);
            int16_t junk[10] = {0};
            storage_rec_push(junk, 10, 5);
            storage_job_status(&s);
            CHECK(s.lost >= 5, "a push into a full ring is counted as lost");
            c = mk(FMX_FS_REC_STOP, 0);
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.done == STO_REC_PSRAM, "everything in the ring was written (%u)", s.done);
            c = mk(FMX_FS_REC_START, "NODIR/R.WAV");
            size_t used = psram_used();
            CHECK(storage_job_start(&c) == FMX_E_OK, "a path that can't be made");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NOT_FOUND && !storage_rec_active() && psram_used() == used, "NOT_FOUND, no recording, the ring given back");
            c = mk(FMX_FS_REC_START, "R2.WAV");
            storage_job_start(&c);
            fmx_fs_cmd_t again = mk(FMX_FS_REC_START, "R3.WAV");
            CHECK(storage_job_start(&again) == FMX_E_BUSY, "a second recording: BUSY");
            c = mk(FMX_FS_ABORT, 0);
            CHECK(storage_job_start(&c) == FMX_E_OK, "ABORT");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && psram_used() == used, "a recording aborted: ABORTED, ring given back");
            CHECK(f_open(&f, "R2.WAV", FA_READ) == FR_OK && f_size(&f) == 44 && f_close(&f) == FR_OK, "(its file is a header, whole)");
        }

        /* J6. EDIT: the WAV parsed in PSRAM, trimmed as a window on its PCM */
        {
            pmem_reset(true);
            FIL f;
            UINT n;
            static uint8_t wf[44 + 40 + 2 * 1000 + 100];
            size_t at = 0;
            /* RIFF, a LIST chunk (odd size, padded) before fmt's and the data, 1000 stereo frames? no: 500 stereo frames at 22050 */
            memcpy(wf, "RIFF\0\0\0\0WAVE", 12);
            at = 12;
            memcpy(wf + at, "LIST", 4);
            wf[at + 4] = 5;
            memset(wf + at + 8, 'L', 5);
            at += 8 + 6;
            memcpy(wf + at, "fmt ", 4);
            wf[at + 4] = 16;
            wf[at + 8] = 1;
            wf[at + 10] = 2;
            wf[at + 12] = 0x22;
            wf[at + 13] = 0x56;                      /* 22050 */
            wf[at + 22] = 16;
            at += 8 + 16;
            memcpy(wf + at, "data", 4);
            wf[at + 4] = (uint8_t)(500 * 4);
            wf[at + 5] = (uint8_t)((500 * 4) >> 8);
            at += 8;
            size_t pcm = at;
            for (unsigned i = 0; i < 500 * 4; i++)
                wf[at++] = (uint8_t)(i * 5 + 1);
            memcpy(wf + at, "LIST", 4);
            wf[at + 4] = 4;
            at += 12;                                /* a chunk after the data */
            CHECK(f_open(&f, "S.WAV", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, wf, (UINT)at, &n) == FR_OK && f_close(&f) == FR_OK, "S.WAV");
            c = mk(FMX_FS_LOAD, "S.WAV");
            CHECK(storage_job_start(&c) == FMX_E_OK, "load it");
            run_job();
            storage_job_status(&s);
            uint32_t h = s.handle, sz = s.size;
            CHECK(s.state == FMX_JOB_DONE && sz == at, "loaded");
            c = mk(FMX_FS_EDIT, 0);
            c.n = FMX_EDIT_INFO;
            c.a = h;
            c.b = sz;
            CHECK(storage_job_start(&c) == FMX_E_OK, "INFO");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 500 && s.rate == 22050 && s.channels == 2 && s.bits == 16 && s.size == 2000 && s.handle == h + pcm,
                  "format: %u frames, %u Hz, %u ch; the PCM at +%u", s.frames, s.rate, s.channels, s.handle - h);
            /* trim 100 frames off the front, 50 off the back */
            c.n = FMX_EDIT_TRIM;
            c.c = 100;
            c.d = 50;
            CHECK(storage_job_start(&c) == FMX_E_OK, "TRIM 100, 50");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 350 && s.size == 1400 && s.handle == h + pcm + 400 && s.rate == 22050 && s.channels == 2,
                  "trimmed: %u frames at +%u", s.frames, s.handle - h);
            uint8_t chunk[1400];
            CHECK(storage_mem_read(s.handle, chunk, 1400) == FMX_E_OK && !memcmp(chunk, wf + pcm + 400, 1400), "its bytes are the slice of the file's PCM");
            /* zero trims: the whole PCM */
            c.c = c.d = 0;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 500 && s.size == 2000 && s.handle == h + pcm, "zero trims: identity");
            /* in milliseconds: 10 ms of 22050 Hz = 220 frames (220.5, down) */
            c.flags = FMX_EDIT_MS;
            c.c = 10;
            c.d = 1000;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_RANGE, "1000 ms off the end of 22 ms: RANGE");
            c.d = 5;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 500 - 220 - 110 && s.handle == h + pcm + 220 * 4, "milliseconds: %u frames", s.frames);
            /* the bounds: start + end must leave a frame */
            c.flags = 0;
            c.c = 300;
            c.d = 200;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_RANGE, "start + end == length: RANGE");
            c.c = 300;
            c.d = 199;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 1 && s.size == 4 && s.handle == h + pcm + 1200, "one frame left is fine");
            c.c = 0xFFFFFFFFu;
            c.d = 0xFFFFFFFFu;
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_RANGE, "sums that would wrap: RANGE");
            c.c = 5;
            c.d = 5;
            c.n = FMX_EDIT_GAIN;
            CHECK(storage_job_start(&c) == FMX_E_UNSUPPORTED, "GAIN: reserved");
            c.n = 77;
            CHECK(storage_job_start(&c) == FMX_E_ARG, "an unknown edit: ARG");
            c.n = FMX_EDIT_TRIM;
            c.b = sz + 1000;
            CHECK(storage_job_start(&c) == FMX_E_RANGE, "a region beyond what is allocated: RANGE");
            c.b = 8;
            CHECK(storage_job_start(&c) == FMX_E_RANGE, "a region too small to be a WAV: RANGE");
            c.a = h;
            c.b = 20;                                /* (inside, but not a WAV: the RIFF header, then nothing) */
            CHECK(storage_job_start(&c) == FMX_E_OK, "a region that is not a WAV");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_FORMAT, "FORMAT");
            /* a file that is not a WAV at all */
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            c = mk(FMX_FS_EDIT, 0);
            c.n = FMX_EDIT_INFO;
            c.a = s.handle;
            c.b = s.size;
            CHECK(storage_job_start(&c) == FMX_E_OK, "INFO on BIG.BIN");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_FORMAT, "FORMAT: not RIFF");
            /* EDIT needs no card: the hand-back first, and with the USB drive as the card's owner */
            c = mk(FMX_FS_EDIT, 0);
            c.n = FMX_EDIT_TRIM;
            c.a = h;
            c.b = sz;
            c.c = 100;
            c.d = 50;
            CHECK(handback() < 100 && st() == STO_FM1, "hand-back");
            CHECK(storage_job_start(&c) == FMX_E_OK, "EDIT with the card the FM-1's");
            pump(2);
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_DONE && s.frames == 350, "runs without the card (core 1 steps even then)");
            CHECK(storage_mem_read(s.handle, chunk, 1400) == FMX_E_OK && !memcmp(chunk, wf + pcm + 400, 1400), "bytes still there after the hand-back");
            c = mk(FMX_FS_LIST, "/");
            CHECK(storage_job_start(&c) == FMX_E_NOT_OURS, "(a card job isn't)");
            storage_hold(true);
            pump(5);
        }

        /* J7. a hand-back, a card pulled, the USB drive: each ends the job first, whole */
        {
            FIL f;
            UINT n = 0;
            static uint8_t wavb[44 + 2 * 40000];
            pmem_reset(true);
            mic_i = 0;
            /* (a) a recording with a lot unwritten in its ring when the FM-1 asks for the card back */
            c = mk(FMX_FS_REC_START, "HB.WAV");
            CHECK(storage_job_start(&c) == FMX_E_OK, "record");
            rec_feed(5000, 0);
            pump(4);
            storage_job_status(&s);
            uint32_t before = s.done;
            rec_feed(30000, 0);
            CHECK(!storage_hold(false), "hand-back asked (core 1 hasn't run)");
            CHECK(handback() < 100 && st() == STO_FM1, "handed back");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && s.done >= before && s.done - before <= FMX_REC_FLUSH_MAX / 2u &&
                      s.done + s.lost == 35000 && s.lost > 0 && psram_used() == 0 && !storage_rec_active(),
                  "ABORTED: %u samples written, %u dropped, the ring given back", s.done, s.lost);
            CHECK(!release_saw_open && !release_saw_crc && !pins_held, "the card was idle when the pins went");
            uint32_t kept = s.done;
            CHECK(storage_hold(true) && (pump(5), st() == STO_FATFS), "handed over again");
            CHECK(f_open(&f, "HB.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 2 * kept && f_read(&f, wavb, sizeof wavb, &n) == FR_OK && f_close(&f) == FR_OK, "the WAV: %u bytes", n);
            wav_info_t w;
            int ok = wav_parse(wavb, n, &w) && w.frames == kept && w.rate == FMX_REC_RATE;
            for (unsigned i = 0; ok && i < kept; i++)
                ok &= (int16_t)(wavb[44 + 2 * i] | wavb[45 + 2 * i] << 8) == ramp(i);
            CHECK(ok, "whole: a valid header with the sizes, the samples in order");

            /* (b) a LOAD, (c) a SAVE, (d) a LIST, (e) a job not yet picked up */
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            storage_job_start(&c);
            pump(3);
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_BUSY && s.done > 0 && s.done < sizeof pat, "a load under way (%u of %u)", s.done, (unsigned)sizeof pat);
            CHECK(handback() < 100 && st() == STO_FM1 && !release_saw_open, "handed back");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && psram_used() == 0, "the load stopped at its chunk, ABORTED, the arena as it was");
            storage_hold(true);
            pump(5);
            c = mk(FMX_FS_LOAD, "BIG.BIN");
            storage_job_start(&c);
            run_job();
            storage_job_status(&s);
            uint32_t h = s.handle;
            CHECK(s.state == FMX_JOB_DONE && f_unlink("BIG.BIN") != FR_LOCKED, "the file wasn't left open: the same file loads, and can be removed");
            CHECK(f_open(&f, "BIG.BIN", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK && f_write(&f, pat, sizeof pat, &n) == FR_OK && f_close(&f) == FR_OK, "(restored)");
            c = mk(FMX_FS_SAVE, "PART.BIN");
            c.a = h;
            c.b = sizeof pat;
            storage_job_start(&c);
            pump(4);
            storage_job_status(&s);
            uint32_t got = s.done;
            CHECK(s.state == FMX_JOB_BUSY && got > 0 && got < sizeof pat, "a save under way (%u)", got);
            CHECK(handback() < 100 && st() == STO_FM1, "handed back");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && s.done == got, "ABORTED at %u bytes", s.done);
            storage_hold(true);
            pump(5);
            CHECK(f_open(&f, "PART.BIN", FA_READ) == FR_OK && f_size(&f) == got && f_close(&f) == FR_OK, "the file is as far as it got, closed");
            c = mk(FMX_FS_LIST, "MANY");
            storage_job_start(&c);
            pump(2);
            CHECK(handback() < 100, "hand-back during a listing");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED, "ABORTED");
            storage_hold(true);
            pump(5);
            c = mk(FMX_FS_LIST, "/");
            storage_job_start(&c);                  /* posted, core 1 hasn't picked it up */
            CHECK(handback() < 100, "hand-back with a job posted");
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED, "it ended too (not left busy)");
            storage_hold(true);
            pump(5);
            c = mk(FMX_FS_LOAD, "BIG.BIN");        /* (f) the ABORT command */
            size_t um = psram_used();
            storage_job_start(&c);
            pump(2);
            c = mk(FMX_FS_ABORT, 0);
            CHECK(storage_job_start(&c) == FMX_E_OK, "ABORT");
            run_job();
            storage_job_status(&s);
            CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && psram_used() == um, "the load ended ABORTED, the arena as before");

            /* (g) the card taken out while recording: nothing more is written, the job fails, the ring is given back */
            pmem_reset(true);
            mic_i = 0;
            c = mk(FMX_FS_REC_START, "PULL.WAV");
            storage_job_start(&c);
            rec_feed(4000, 0);
            pump(3);
            m.present = false;
            unsigned cmds = m.ncmds;
            pump(3);
            storage_job_status(&s);
            CHECK(st() == STO_ATTACH && s.state == FMX_JOB_ERROR && s.err == FMX_E_NO_CARD && !storage_rec_active() && psram_used() == 0 && !pins_held,
                  "card pulled: NO_CARD, no recording, let go");
            CHECK(m.ncmds == cmds, "nothing was sent to the card that is not there");
            m.present = true;
            wait_ms(STO_RETRY_MS + 1);
            pump(5);
            CHECK(st() == STO_FATFS, "and found again");

            /* (h) the USB drive takes the card: the recording is finished first */
            pmem_reset(true);
            mic_i = 0;
            c = mk(FMX_FS_REC_START, "USB.WAV");
            storage_job_start(&c);
            rec_feed(3000, 0);
            pump(3);
            storage_set_usb(true);
            storage_msc_enable(true);
            pump(4);
            storage_job_status(&s);
            CHECK(st() == STO_MSC && s.state == FMX_JOB_ERROR && s.err == FMX_E_USB && s.done > 0 && s.card == FMX_CARD_USB, "the host has the card: USB, %u samples kept", s.done);
            c = mk(FMX_FS_LIST, "/");
            CHECK(storage_job_start(&c) == FMX_E_USB, "no card jobs while the drive has it");
            c = mk(FMX_FS_RESET, 0);
            CHECK(storage_job_start(&c) == FMX_E_OK, "(the PSRAM is free to manage)");
            uint32_t kept2 = s.done;
            storage_msc_enable(false);
            storage_set_usb(false);
            pump(5);
            CHECK(st() == STO_FATFS && f_open(&f, "USB.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 2 * kept2 && f_read(&f, wavb, 44, &n) == FR_OK && f_close(&f) == FR_OK &&
                      wavb[40] == (uint8_t)(2 * kept2) && wavb[41] == (uint8_t)((2 * kept2) >> 8),
                  "its WAV is whole, with its sizes");
            CHECK(handback() < 100 && bad_releases == 0, "hand-back");
        }
    }

    /* J8. the review's fixes (2026-12-15): each fails against the code before it */
    {
        fmx_fs_status_t s;
        fmx_fs_cmd_t c;
        FIL f;
        UINT n = 0;
        static uint8_t wavb[44 + 2 * 120000];
        setup(MODEL_SDHC, true);
        CHECK(storage_hold(true), "want");
        pump(5);
        CHECK(mkfs_now(), "mkfs");
        handback();
        storage_hold(true);
        pump(5);
        CHECK(st() == STO_FATFS && card_ready(), "FatFs, mounted");

        /* (a) the limit's last block lands between core 1 reading the feed (still on) and the count: core 1 must
         * see that block, not close with it unwritten */
        pmem_reset(true);
        mic_i = 0;
        c = mk(FMX_FS_REC_START, "ORD.WAV");
        c.a = 2148;
        CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START, a limit of 2148");
        rec_feed(2048, 0);                               /* (past STO_REC_WRITE: written as it comes) */
        pump(20);                                        /* (it can't finish: the feed is on) */
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_BUSY && s.done == 2048, "recording, the ring drained (%u written)", s.done);
        between_fn[1] = last_push_and_stop;              /* the limit's last 100, and the feed off, mid-check */
        run_job();
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_DONE && s.done == 2148 && s.lost == 0,
              "the last block, pushed between the two reads, written: %u of 2148 (dropped %u)", s.done, s.lost);
        CHECK(f_open(&f, "ORD.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 2 * 2148 && f_close(&f) == FR_OK, "and in the file");

        /* (b) the FM-1's own ABORT writes everything it holds (the 32 KiB cap is the hand-back's: it waits) */
        pmem_reset(true);
        mic_i = 0;
        c = mk(FMX_FS_REC_START, "AB.WAV");
        CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START");
        rec_feed(60000, 0);                              /* more than FMX_REC_FLUSH_MAX / 2 still in the ring */
        c = mk(FMX_FS_ABORT, 0);
        CHECK(storage_job_start(&c) == FMX_E_OK, "ABORT");
        run_job();
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_ABORTED && s.done == 60000 && s.lost == 0,
              "ABORTED, all 60000 written (%u, dropped %u)", s.done, s.lost);
        CHECK(f_open(&f, "AB.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 120000 && f_read(&f, wavb, 44, &n) == FR_OK &&
                  f_close(&f) == FR_OK && wavb[40] == (uint8_t)120000u && wavb[41] == (uint8_t)(120000u >> 8),
              "its WAV whole, with its sizes");

        /* (b2) a supply dip mid-take (issue #6: USB plugged in or pulled out while recording): the card resets for 5 ms;
         * sd_spi.c waits, inits it again and rewrites from the block that failed, so the take carries on whole */
        pmem_reset(true);
        mic_i = 0;
        c = mk(FMX_FS_REC_START, "DIP.WAV");
        c.a = 40000;
        CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START, a limit of 40000");
        m.brownout_at = m.blocks_written + 20u;
        m.dead_ms = 5;
        unsigned bo0 = m.brownouts;
        rec_feed(40000, 0);
        run_job();
        storage_job_status(&s);
        CHECK(m.brownouts == bo0 + 1u, "the dip happened mid-take");
        CHECK(s.state == FMX_JOB_DONE && s.done == 40000 && s.lost == 0, "the take finished: %u written, err %u", s.done, s.err);
        CHECK(f_open(&f, "DIP.WAV", FA_READ) == FR_OK && f_size(&f) == 44 + 80000 && f_read(&f, wavb, 44, &n) == FR_OK &&
                  f_close(&f) == FR_OK && wavb[40] == (uint8_t)80000u && wavb[41] == (uint8_t)(80000u >> 8),
              "its WAV whole, with its sizes");
        static uint8_t dip[80044];
        CHECK(f_open(&f, "DIP.WAV", FA_READ) == FR_OK && f_read(&f, dip, sizeof dip, &n) == FR_OK &&
                  n == sizeof dip && f_close(&f) == FR_OK, "read the entire recording");
        unsigned bad = 0, first = 40000;
        for (unsigned i = 0; i < 40000; ++i) {
            if ((int16_t)(dip[44 + 2 * i] | dip[45 + 2 * i] << 8) != ramp(i)) {
                if (!bad)
                    first = i;
                ++bad;
            }
        }
        printf("DIP.WAV done=%u lost=%u mismatch=%u first=%u\n", s.done, s.lost, bad, first);
        CHECK(!bad, "PCM must match input after the dip");

        /* (c) the card pulled mid-take: what was synced survives (it was 0 bytes long before) */
        pmem_reset(true);
        mic_i = 0;
        c = mk(FMX_FS_REC_START, "SYNC.WAV");
        CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START");
        unsigned fed = 0;
        while (fed < STO_REC_SYNC + 5000u) {
            unsigned k = storage_rec_space();
            k = k < 1000u ? k : 1000u;
            rec_feed(k, 0);
            fed += k;
            pump(2);
        }
        pump(20);
        m.present = false;                               /* pulled: no close, no header from here */
        pump(3);
        storage_job_status(&s);
        CHECK(s.state == FMX_JOB_ERROR && s.err == FMX_E_NO_CARD, "card pulled: NO_CARD");
        m.present = true;
        wait_ms(STO_RETRY_MS + 1);
        pump(5);
        CHECK(st() == STO_FATFS, "the card back");
        wav_info_t w;
        bool opened = f_open(&f, "SYNC.WAV", FA_READ) == FR_OK;
        uint32_t sz = opened ? (uint32_t)f_size(&f) : 0;
        CHECK(opened && sz >= 44u + 2u * STO_REC_SYNC && f_read(&f, wavb, 44 + 2 * STO_REC_SYNC, &n) == FR_OK &&
                  f_close(&f) == FR_OK && wav_parse(wavb, sz < sizeof wavb ? sz : sizeof wavb, &w) &&
                  w.frames >= STO_REC_SYNC && 44u + 2u * w.frames <= sz,
              "its first second synced: %u bytes, a valid WAV of %u samples", (unsigned)sz, opened ? (unsigned)w.frames : 0u);
        int ok = 1;
        for (unsigned i = 0; i < STO_REC_SYNC && ok; i++)
            ok &= (int16_t)(wavb[44 + 2 * i] | wavb[45 + 2 * i] << 8) == ramp(i);
        CHECK(ok, "and its samples are the mic's");

        /* (d) no limit asked: the recording stops itself under 4 GiB (the WAV's 32-bit sizes) */
        pmem_reset(true);
        c = mk(FMX_FS_REC_START, "MAX.WAV");
        CHECK(storage_job_start(&c) == FMX_E_OK, "REC_START, no limit");
        CHECK(44ull + 2ull * STO_REC_MAX < 0x100000000ull && STO_REC_MAX > 44118u * 3600u * 13u,
              "the cap: %u samples (%.1f h), its WAV %llu bytes", STO_REC_MAX, STO_REC_MAX / 44118.0 / 3600.0,
              44ull + 2ull * STO_REC_MAX);
        CHECK(storage_rec_space() > 0, "space under the cap");
        c = mk(FMX_FS_ABORT, 0);
        storage_job_start(&c);
        run_job();

        /* (e) the hand-back while core 1 is between reading want (set) and acting on it: the card isn't said to be
         * free until core 1 has seen the let-go (it was: core 1 then attached to a card the FM-1 had back) */
        CHECK(handback() < 100 && st() == STO_FM1, "handed back");
        CHECK(storage_hold(true), "want again");
        hold_answer = true;
        between_fn[2] = let_go_now;                     /* core 1 read want = true; now core 0 lets go */
        storage_step();
        CHECK(!hold_answer, "not free while core 1 may still act on the old want");
        unsigned cmds = m.ncmds;
        CHECK(handback() < 100 && st() == STO_FM1 && !pins_held, "free once core 1 has seen it");
        CHECK(storage_hold(false), "and stays free");
        (void)cmds;

        /* (f) init failing after CRC went on (CMD16 refused, an SDSC card): CRC off again before the card goes back */
        setup(MODEL_SDSC2, true);
        m.fail_cmd16 = true;
        CHECK(storage_hold(true), "want");
        pump(3);
        CHECK(st() == STO_ATTACH, "init failed: still attaching");
        CHECK(!m.crc_on, "the card's CRC off again (the FM-1's driver sends none)");
        CHECK(handback() < 100 && st() == STO_FM1, "handed back");
        m.fail_cmd16 = false;
    }

    /* J9. Recovery while recording, and CRC retries while closing. */
    test_rec_reattach(false);
    test_rec_reattach(true);
    test_rec_abort_crc();

    CHECK(bad_releases == 0, "pins were only released when held");
    printf("test_storage: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
