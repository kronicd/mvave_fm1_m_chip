/* storage.c, diskio.c and FatFs (the real ff.c, R0.15) over sd_spi.c over a model of a card: the hand-over and the
 * hand-back (the card is given back with nothing open, CRC checking off, FatFs unmounted, the drive's write finished,
 * before the pins are let go), the USB drive / FatFs ownership, a card that isn't there, a switch that isn't ours.
 * Single threaded: the test calls storage_step() where core 1 would. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "sdmodel.h"
#include "../src/storage.h"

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

    CHECK(bad_releases == 0, "pins were only released when held");
    printf("test_storage: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
