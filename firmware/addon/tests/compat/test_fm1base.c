/* fm1-base's real SD driver (refs/w0ts_fm1-base/device/sd.c) and its FatFs layer (lib/sd_fs.c), unchanged, against
 * the addon: the hooks below take felucca-bsp's fm1_sd_hw.h's place (as fm1-base's own tests/sd_card_model.h does),
 * and route the bytes to the emulator through emu_wire.h.
 *
 * What it shows: fm1-base starts the addon as a card (CMD0, CMD8, ACMD41, CMD58, CMD59 CRCs on, CSD 2.0), tunes its
 * clock and DMA, reads and writes sectors one and many at a time, makes a FAT32 file system and works on files, and,
 * with fmx_client.c on fm1-base's own command functions, finds the addon and reads the mic. Plus a slow real-card
 * start-up, and a card pulled and put back.
 *
 * Built by the Makefile in this folder; fm1-base is MPL-2.0 (only compiled here, not copied). */
#include <stdlib.h>
#include <string.h>

#include "emu_wire.h"
#include "../../../common/fmx_client.h"
#include "plat.h"

/* --- felucca-bsp's fm1_sd_hw.h, on the emulator --------------------------------------------------------------- */
static uint32_t fm1_sd_timeouts;
static void fm1_wdt_feed(void) {}
#define SD_TICKS() ((uint32_t)(ew_bytes() * 1000u / EW_BYTES_PER_MS))   /* (device/sd.c's fine clock: us) */
#define SD_TICKS_PER_US 1u
static void fm1_sd_select(uint32_t on) { ew_select(on != 0); }
static void fm1_sd_baud(uint32_t b) { (void)b; }
static uint8_t fm1_sd_xfer(uint8_t b) { return ew_xfer(b); }
static int fm1_sd_rx(void *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        ((uint8_t *)p)[i] = ew_xfer(0xFF);
    return 0;
}
static int fm1_sd_tx(const void *p, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++)
        ew_xfer(((const uint8_t *)p)[i]);
    return 0;
}
static void fm1_sd_open(uint32_t baud) { (void)baud; ew_select(false); }
static void fm1_sd_close(uint32_t lcd_baud) { (void)lcd_baud; ew_select(false); }
static int fm1_sd_dma_ok(const void *p) { return !((uintptr_t)p & 3u); }
static void fm1_sd_rx_start(void *p, uint32_t n) { fm1_sd_rx(p, n); }
static void fm1_sd_tx_start(const void *p, uint32_t n) { fm1_sd_tx(p, n); }
static int fm1_sd_dma_done(void) { return 1; }
static int fm1_sd_dma_end(uint32_t n) { (void)n; return 0; }
static int sdm_irq_pending;
static void fm1_sd_rx_irq_start(void *p, uint32_t n) { fm1_sd_rx(p, n); sdm_irq_pending = 1; }
static void fm1_sd_rx_irq_ack(void) { sdm_irq_pending = 0; }
static void fm1_sd_rx_irq_stop(void) { sdm_irq_pending = 0; }

/* --- what fm1-base's sd_test.c provides around the driver ------------------------------------------------------ */
static void sd_bus_lend(void);
static void lcd_sync(void) { sd_bus_lend(); }
#define LCD_BAUD 0u
uint32_t plat_ms(void) { return ew_ms(); }
#define FM1B_MSC 1
int plat_disk_poll(void) { return PLAT_DISK_MOUNTED; }
uint32_t plat_disk_idle_ms(void) { return 0; }

#include "../device/sd.c"
#include "../lib/sd_fs.c"
#define FMX_EXAMPLE_FM1BASE 1
#include "../../../common/examples/mic_example.c"   /* the sample code, run below as an fm1-base firmware would */
#undef CHECK
#define CHECK EW_CHECK

static uint8_t pat(uint32_t sector, uint32_t i) { return (uint8_t)(sector * 7u + i * 13u + (i >> 9)); }

/* fm1-base's tests/sd_test.c raw_test, on the addon */
static void raw_test(const char *what)
{
    static uint8_t w[16 * 512 + 4] __attribute__((aligned(4))), r[16 * 512 + 4] __attribute__((aligned(4)));
    for (uint32_t n = 1; n <= 16; n += 15)
        for (int off = 0; off < 2; off++) {
            uint32_t lba = 100 + n * 3 + (uint32_t)off * 40;
            for (uint32_t i = 0; i < n * 512; i++)
                w[off + i] = pat(lba, i);
            CHECK(plat_sd_write(lba, w + off, n) == 0, "%s: write %u at %u (off %d)", what, n, lba, off);
            memset(r, 0, sizeof r);
            CHECK(plat_sd_read(lba, r + 3 * off, n) == 0, "%s: read %u", what, n);
            CHECK(!memcmp(r + 3 * off, w + off, n * 512), "%s: read back %u", what, n);
            CHECK(!memcmp(ew_disk() + (size_t)lba * 512, w + off, n * 512), "%s: on the card %u", what, n);
        }
    CHECK(plat_sd_read(plat_sd_sectors() - 1, r, 2) == SD_E_RANGE, "%s: past the end", what);
    CHECK(plat_sd_read(plat_sd_sectors() - 1, r, 1) == 0, "%s: the last sector", what);
}

/* fm1-base's tests/sd_test.c fs_test (FAT32), on the addon */
static void fs_test(void)
{
    static uint8_t work[4096], buf[70000], back[70000];
    MKFS_PARM opt = {FM_FAT32, 0, 0, 0, 0};
    FIL f;
    DIR d;
    FILINFO fi;
    UINT bw;
    uint32_t i, n = 0;
    CHECK(f_mkfs("", &opt, work, sizeof work) == FR_OK, "mkfs FAT32");
    CHECK(plat_sd_start() == 0, "start with a file system");
    CHECK(f_mkdir("SAMPLES") == FR_OK, "mkdir");
    for (i = 0; i < sizeof buf; i++)
        buf[i] = (uint8_t)(i * 31u + (i >> 8));
    static const struct { const char *name; UINT size; } FILES[] = {
        {"SAMPLES/kick.raw", 1}, {"SAMPLES/A rather long file name, kept.txt", 513}, {"SAMPLES/pad.qoa", 70000},
    };
    for (i = 0; i < 3; i++) {
        CHECK(f_open(&f, FILES[i].name, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK, "create %s", FILES[i].name);
        CHECK(f_write(&f, buf, FILES[i].size, &bw) == FR_OK && bw == FILES[i].size, "write %s", FILES[i].name);
        CHECK(f_close(&f) == FR_OK, "close");
    }
    CHECK(f_open(&f, "BIG.BIN", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK, "BIG.BIN");
    CHECK(f_expand(&f, 1u << 20, 1) == FR_OK, "f_expand 1 MiB contiguous");
    CHECK(f_close(&f) == FR_OK, "close");
    plat_sd_stop();
    CHECK(plat_sd_start() == 0, "start again");
    CHECK(f_opendir(&d, "SAMPLES") == FR_OK, "opendir");
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0])
        n++;
    f_closedir(&d);
    CHECK(n == 3, "3 files listed (%u)", n);
    for (i = 0; i < 3; i++) {
        memset(back, 0, sizeof back);
        CHECK(f_open(&f, FILES[i].name, FA_READ) == FR_OK, "open %s", FILES[i].name);
        CHECK(f_read(&f, back, sizeof back, &bw) == FR_OK && bw == FILES[i].size && !memcmp(back, buf, FILES[i].size),
              "read back %s", FILES[i].name);
        f_close(&f);
    }
    CHECK(f_stat("BIG.BIN", &fi) == FR_OK && fi.fsize == 1u << 20, "BIG.BIN's size");
}

/* fmx_client.c on fm1-base's own command and data functions: how an fm1-base firmware would talk to the addon */
static uint8_t io_cmd(void *c, uint8_t idx, uint32_t arg)
{
    (void)c;
    sd_begin();
    return sd_cmd(idx, arg);
}
static bool io_rx(void *c, uint8_t *p, unsigned n) { (void)c; return sd_data_in(p, n, 0) == 0; }
static uint8_t io_tx(void *c, const uint8_t *p) { (void)c; return sd_data_out(p, 0xFEu) == 0 ? 0x05u : 0x0Du; }
static void io_end(void *c) { (void)c; sd_end(); }

static void fmx_test(void)
{
    fmx_io_t io = {io_cmd, io_rx, io_tx, io_end, 0};
    uint8_t fw = 0;
    CHECK(fmx_detect(&io, &fw), "fmx_detect on fm1-base's driver");
    CHECK(fw == ew_fw_bcd(), "firmware version %02x", fw);
    fmx_info_t info;
    CHECK(fmx_get_info(&io, &info) && info.card_sectors == ew_sectors(), "info page");
    CHECK(fmx_command(&io, FMX_CMD_MIC_START, 0) && ew_mic_running(), "mic start");
    ew_wait_ms(50);                              /* 500 samples */
    fmx_audio_t a;
    uint32_t got = 0, next = 0;
    bool seq_ok = true;
    int n;
    while ((n = fmx_read_audio(&io, &a)) > 0) {
        seq_ok &= a.seq == next;
        next = a.seq + (uint32_t)n;
        got += (uint32_t)n;
    }
    CHECK(n == 0 && got >= 500 && seq_ok, "audio read through fm1-base's driver (%u samples)", got);
    CHECK(fmx_command(&io, FMX_CMD_MIC_STOP, 0) && !ew_mic_running(), "mic stop");
    uint8_t r[512];
    CHECK(plat_sd_read(7, r, 1) == 0 && !memcmp(r, ew_disk() + 7 * 512, 512), "card reads still fine after CMD56");
}

/* firmware/common/examples/mic_example.c, as an fm1-base firmware would use it: open, live feed, a WAV recording */
static int still_recording(void) { return 1; }

static void example_test(void)
{
    static fmx_ring_t mic;
    memset(&mic, 0, sizeof mic);
    CHECK(fmx_mic_open(&fmx_fm1base, 2) == 1 && ew_mic_running(), "example: fmx_mic_open finds the addon, starts the mic");

    /* the live feed: the main loop pumps, the audio side takes samples */
    uint32_t got = 0, expect = 0;
    int ok = 1;
    for (int pass = 0; pass < 20; pass++) {
        ew_wait_ms(17);                              /* a 60 Hz main loop's pass, the LCD busy meanwhile */
        int n = fmx_mic_pump(&fmx_fm1base, &mic, 3);
        ok &= n >= 0;
        while (mic.r != mic.w) {
            int16_t s = fmx_mic_sample(&mic);
            ok &= s == (int16_t)expect;              /* the mock mic's ramp, sample by sample */
            expect++;
            got++;
        }
    }
    CHECK(ok && got > 2000 && mic.lost == 0, "example: the live feed, %u samples in order, none lost", got);
    CHECK(fmx_mic_sample(&mic) == 0, "example: an empty ring gives silence");

    /* a recording straight to the card, then read back through FatFs */
    long n = fmx_mic_record(&fmx_fm1base, "TAKE001.WAV", 5000, still_recording);
    CHECK(n == 5000, "example: fmx_mic_record wrote 5000 samples (%ld)", n);
    FIL f;
    UINT br;
    static uint8_t wav[44 + 10000];
    CHECK(f_open(&f, "TAKE001.WAV", FA_READ) == FR_OK && f_read(&f, wav, sizeof wav, &br) == FR_OK && br == sizeof wav,
          "example: the WAV reads back (%u bytes)", br);
    f_close(&f);
    CHECK(!memcmp(wav, "RIFF", 4) && !memcmp(wav + 8, "WAVEfmt ", 8) && !memcmp(wav + 36, "data", 4), "example: a WAV header");
    uint32_t rate = wav[24] | wav[25] << 8 | wav[26] << 16 | (uint32_t)wav[27] << 24;
    uint32_t data = wav[40] | wav[41] << 8 | wav[42] << 16 | (uint32_t)wav[43] << 24;
    CHECK(rate == 44118 && data == 10000, "example: 44118 Hz, 10000 data bytes (%u, %u)", rate, data);
    int16_t first = (int16_t)(wav[44] | wav[45] << 8);
    int seq_ok = 1;
    for (int i = 1; i < 5000; i++)
        seq_ok &= (int16_t)(wav[44 + 2 * i] | wav[45 + 2 * i] << 8) == (int16_t)(first + i);
    CHECK(seq_ok, "example: the recording's samples are the mic's, in order, none lost");
    fmx_mic_close(&fmx_fm1base);
    CHECK(!ew_mic_running(), "example: fmx_mic_close stops the mic");
}

int main(void)
{
    static uint8_t r[512];
    plat_sd_info_t in;
    setvbuf(stdout, 0, _IONBF, 0);

    static const unsigned EVERY[] = {1, 50, 600};   /* the backend: instant, quick, a slow card */
    for (unsigned k = 0; k < 3; k++) {
        ew_reset(131072, EVERY[k], 0);              /* 64 MiB */
        CHECK(plat_sd_start() == SD_E_NOFS, "start (backend every %u): a blank card, sectors only", EVERY[k]);
        CHECK(plat_sd_state() == 1 && plat_sd_sectors() == 131072, "64 MiB (%u)", plat_sd_sectors());
        plat_sd_info(&in);
        CHECK(in.hc == 1 && in.ver == 2, "SDHC, v2 (hc %u ver %u)", in.hc, in.ver);
        printf("  backend every %3u bytes: %u kHz, dma %u, crc errors %u, retries %u\n", EVERY[k], in.khz, in.dma,
               in.crc_errors, in.retries);
        CHECK(in.khz == 20000 && in.dma == 1, "the fastest clock and DMA");
        raw_test("raw");
        if (k == 1) {
            fs_test();
            fmx_test();
            example_test();
        }
        CHECK(ew_stat_crc_errors() == 0, "no CRC errors seen by the emulator (%u)", ew_stat_crc_errors());
        plat_sd_stop();
    }

    printf("  line faults: a damaged written block, a damaged command\n");
    ew_reset(131072, 50, 0);
    CHECK(plat_sd_start() == SD_E_NOFS, "start");
    {
        static uint8_t w[512] __attribute__((aligned(4))), b[512] __attribute__((aligned(4)));
        for (int i = 0; i < 512; i++)
            w[i] = (uint8_t)(i * 5 + 3);
        plat_sd_info(&in);
        uint32_t r0 = in.retries;
        ew_damage_tx(300);                       /* into the block: refused (CMD59 is on), fm1-base retries */
        CHECK(plat_sd_write(4242, w, 1) == 0 && !memcmp(ew_disk() + 4242 * 512, w, 512), "a damaged block: written on the retry");
        plat_sd_info(&in);
        CHECK(in.retries > r0, "fm1-base counted a retry (%u)", in.retries - r0);
        CHECK(ew_stat_crc_errors() >= 1, "the addon refused one block for its CRC (%u)", ew_stat_crc_errors());
        uint32_t e0 = ew_stat_crc_errors();
        ew_damage_tx(4);                         /* into the next command's bytes */
        CHECK(plat_sd_read(4242, b, 1) == 0 && !memcmp(b, w, 512), "a damaged command: read on the retry");
        CHECK(ew_stat_crc_errors() == e0 + 1, "the addon refused the command for its CRC7");
    }
    plat_sd_stop();

    printf("  the real card takes 400 ms to start\n");
    ew_reset(131072, 50, 400);
    CHECK(plat_sd_start() == SD_E_NOFS, "fm1-base waits through it (its ACMD41 loop: 1 s)");
    plat_sd_stop();

    printf("  the real card takes 1500 ms to start\n");
    ew_reset(131072, 50, 1500);
    CHECK(plat_sd_start() < 0 && plat_sd_start() < 0, "longer than fm1-base waits: the start fails ...");
    ew_wait_ms(1500);
    CHECK(plat_sd_start() == SD_E_NOFS, "... and the next one, later, works");
    plat_sd_stop();

    printf("  the card pulled and put back\n");
    ew_reset(131072, 50, 0);
    CHECK(plat_sd_start() == SD_E_NOFS, "start");
    ew_card_out();
    CHECK(plat_sd_read(5, r, 1) != 0, "reads fail with the card out");
    ew_card_in();
    plat_sd_stop();
    CHECK(plat_sd_start() == SD_E_NOFS && plat_sd_read(5, r, 1) == 0 && !memcmp(r, ew_disk() + 5 * 512, 512),
          "a new start reads again");
    return ew_done("fm1-base device/sd.c + lib/sd_fs.c");
}
