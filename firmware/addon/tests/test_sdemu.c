/* Host tests for the SD card emulator (sdemu), its card registers, the backend and the CMD56 pages.
 *
 * The wire is modelled as the RP2354 runs it: the byte sdemu_step() returns for host byte k reaches the host at byte
 * k + 2; after a select the first two bytes are sdemu_idle_byte(). The backend (core 0) runs every `bk_every` wire
 * bytes, so slow and fast cards are both exercised. The host side is a FatFs-style driver written the way the FM-1
 * firmwares' drivers work (Optimist sd_mmc.c, fm1-base device/sd.c): CRCs on, R1 polled for up to 10 bytes, the data
 * response read in the byte right after the block's CRC.
 *
 *   make -C firmware/addon/tests
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/fmx_client.h"
#include "../../common/fmx_proto.h"
#include "../src/backend.h"
#include "../src/cardinfo.h"
#include "../src/mic.h"
#include "../src/sd_crc.h"
#include "../src/sdemu.h"

static int fails, checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            fails++;                                                                                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* --- the RAM disk and the backend ------------------------------------------------------------------------------- */

#define DISK_SECTORS 8192u   /* 4 MiB */
static uint8_t *disk;
static unsigned disk_reads, disk_writes;
static bool disk_fail_reads;

static bool rd(void *ctx, uint32_t s, uint8_t *buf)
{
    (void)ctx;
    if (disk_fail_reads || s >= DISK_SECTORS)
        return false;
    memcpy(buf, disk + (size_t)s * 512, 512);
    disk_reads++;
    return true;
}

static bool wr(void *ctx, uint32_t s, const uint8_t *buf)
{
    (void)ctx;
    if (s >= DISK_SECTORS)
        return false;
    memcpy(disk + (size_t)s * 512, buf, 512);
    disk_writes++;
    return true;
}

static const blockdev_t bd = {rd, wr, 0};
static sdemu_shared_t sh;
static sdemu_t eng;
static unsigned bk_every = 1, bk_count;

/* --- the mic, mocked --------------------------------------------------------------------------------------------- */

static bool m_run;
static unsigned m_gain;
static uint32_t m_seq;
static unsigned m_level;
void mic_init(void) {}
void mic_start(unsigned g)
{
    m_run = true;
    m_gain = g;
    m_seq = 0;
    m_level = 1000;
}
void mic_stop(void) { m_run = false; }
bool mic_running(void) { return m_run; }
void mic_poll(void) {}
unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq, bool *over)
{
    unsigned n = m_level < max ? m_level : max;
    *seq = m_seq;
    *over = false;
    for (unsigned i = 0; i < n; i++)
        dst[i] = (int16_t)((m_seq + i) * 7u);
    m_seq += n;
    m_level -= n;
    return n;
}
uint32_t mic_level(void) { return m_level; }
uint32_t mic_dropped(void) { return 0; }
static unsigned led_mode = 99;
void board_led_mode(unsigned m) { led_mode = m; }

/* --- the wire ------------------------------------------------------------------------------------------------------ */

static bool selected;
static uint8_t pend[2];
static uint8_t x_reg = 0xFF;   /* the PIO's X: bus.c sets it when it sees the deselect */
static unsigned long wire_bytes;

static void tick(void)
{
    if (++bk_count >= bk_every) {
        bk_count = 0;
        backend_service(&sh, &bd);
    }
}

static uint8_t xchg(uint8_t tx)
{
    wire_bytes++;
    tick();
    if (!selected)
        return 0xFF;                                   /* the LCD's turn: the engine never sees it */
    uint8_t rx = pend[0];
    pend[0] = pend[1];
    pend[1] = sdemu_step(&eng, tx);
    return rx;
}

static void cs_card(void)
{
    if (selected)
        return;
    selected = true;
    pend[0] = pend[1] = x_reg;
}

static void cs_lcd(void)
{
    if (!selected)
        return;
    selected = false;
    sdemu_deselect(&eng);
    x_reg = sdemu_idle_byte(&eng);
    for (int i = 0; i < 3; i++)
        xchg(0x55);                                    /* some LCD traffic */
}

/* --- a FatFs-style host driver ------------------------------------------------------------------------------------- */

static bool wait_ready(unsigned n)
{
    while (n--)
        if (xchg(0xFF) == 0xFF)
            return true;
    return false;
}

static void deselect(void) { cs_lcd(); }

static bool select_card(void)
{
    cs_card();
    xchg(0xFF);
    return wait_ready(200000);
}

static bool skip_stuff = true;
static uint8_t r_extra[4];

static uint8_t send_cmd(uint8_t cmd, uint32_t arg)
{
    if (cmd & 0x80u) {                                 /* ACMD */
        uint8_t r = send_cmd(55, 0);
        if (r > 1)
            return r;
        cmd &= 0x7Fu;
    }
    if (cmd != 12) {
        deselect();
        if (!select_card())
            return 0xFF;
    }
    uint8_t c[6] = {(uint8_t)(0x40u | cmd), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8),
                    (uint8_t)arg, 0};
    c[5] = (uint8_t)(sd_crc7(c, 5) << 1 | 1u);
    for (int i = 0; i < 6; i++)
        xchg(c[i]);
    if (cmd == 12 && skip_stuff)
        xchg(0xFF);
    uint8_t r;
    int n = 10;
    do
        r = xchg(0xFF);
    while ((r & 0x80u) && --n);
    return r;
}

static void read_extra(int n)
{
    for (int i = 0; i < n; i++)
        r_extra[i] = xchg(0xFF);
}

static bool rcvr_block(uint8_t *buf, unsigned n)
{
    uint8_t t;
    unsigned w = 400000;
    do
        t = xchg(0xFF);
    while (t == 0xFF && --w);
    if (t != 0xFE)
        return false;
    for (unsigned i = 0; i < n; i++)
        buf[i] = xchg(0xFF);
    uint16_t c = (uint16_t)(xchg(0xFF) << 8);
    c |= xchg(0xFF);
    return c == sd_crc16(buf, n);
}

enum { CRC_GOOD, CRC_BAD_HI, CRC_BAD_LO };

static uint8_t xmit_block(const uint8_t *buf, uint8_t token, int crc_mode)
{
    if (!wait_ready(200000))
        return 0xEE;
    xchg(token);
    if (token == 0xFD)
        return 0x05;
    for (unsigned i = 0; i < 512; i++)
        xchg(buf[i]);
    uint16_t c = sd_crc16(buf, 512);
    xchg((uint8_t)(c >> 8 ^ (crc_mode == CRC_BAD_HI ? 0x5A : 0)));
    xchg((uint8_t)(c ^ (crc_mode == CRC_BAD_LO ? 0x5A : 0)));
    return (uint8_t)(xchg(0xFF) & 0x1Fu);
}

static bool host_init(void)
{
    deselect();
    for (int i = 0; i < 10; i++)
        xchg(0xFF);
    if (send_cmd(0, 0) != 1)
        return false;
    if (send_cmd(8, 0x1AA) != 1)
        return false;
    read_extra(4);
    if (r_extra[2] != 0x01 || r_extra[3] != 0xAA)
        return false;
    int tries = 100000;
    while (send_cmd(0x80 | 41, 1u << 30) != 0)
        if (!--tries)
            return false;
    if (send_cmd(58, 0) != 0)
        return false;
    read_extra(4);
    if (!(r_extra[0] & 0x40))
        return false;
    if (send_cmd(59, 1) != 0)
        return false;
    deselect();
    return true;
}

static bool host_read(uint32_t s, uint8_t *buf)
{
    bool ok = send_cmd(17, s) == 0 && rcvr_block(buf, 512);
    deselect();
    return ok;
}

static bool host_read_multi(uint32_t s, unsigned n, uint8_t *buf)
{
    bool ok = send_cmd(18, s) == 0;
    for (unsigned i = 0; ok && i < n; i++)
        ok = rcvr_block(buf + 512 * i, 512);
    uint8_t r = send_cmd(12, 0);
    ok = ok && r == 0;
    deselect();
    return ok;
}

static uint8_t host_write(uint32_t s, const uint8_t *buf, int crc_mode)
{
    uint8_t r = send_cmd(24, s);
    if (r != 0) {
        deselect();
        return 0xEF;
    }
    r = xmit_block(buf, 0xFE, crc_mode);
    deselect();
    return r;
}

static bool host_write_multi(uint32_t s, unsigned n, const uint8_t *buf)
{
    bool ok = send_cmd(25, s) == 0;
    for (unsigned i = 0; ok && i < n; i++)
        ok = xmit_block(buf + 512 * i, 0xFC, CRC_GOOD) == 0x05;
    if (xmit_block(0, 0xFD, CRC_GOOD) != 0x05)
        ok = false;
    deselect();
    return ok;
}

static bool host_sync(void)
{
    bool ok = select_card();
    deselect();
    return ok;
}

static uint8_t host_status(void)
{
    uint8_t r = send_cmd(13, 0);
    read_extra(1);
    deselect();
    return r == 0 ? r_extra[0] : 0xFF;
}

/* --- tests ----------------------------------------------------------------------------------------------------------- */

static void fill(uint8_t *p, uint32_t seed, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        seed = seed * 1103515245u + 12345u;
        p[i] = (uint8_t)(seed >> 16);
    }
}

static void reset_all(unsigned every)
{
    memset(&sh, 0, sizeof sh);
    sdemu_init(&eng, &sh);
    selected = false;
    x_reg = 0xFF;
    bk_every = every;
    bk_count = 0;
    for (unsigned s = 0; s < DISK_SECTORS; s++)
        fill(disk + (size_t)s * 512, s + 1u, 512);
    cardinfo_fill(&sh, DISK_SECTORS, 0, 0, 1);
    sh.card = CARD_READY;
}

static void test_absent_and_init(void)
{
    reset_all(1);
    sh.card = CARD_ABSENT;
    deselect();
    CHECK(send_cmd(0, 0) == 0xFF, "an empty slot answers nothing");
    sh.card = CARD_INIT;
    CHECK(send_cmd(0, 0) == 0x01, "CMD0 while the real card starts: idle");
    CHECK(send_cmd(0x80 | 41, 1u << 30) == 0x01, "ACMD41 stays idle until the real card is ready");
    CHECK(send_cmd(17, 0) & 0x04, "a read before ready is illegal");
    sh.card = CARD_READY;
    CHECK(host_init(), "init completes once the card is ready");
}

static void test_registers(void)
{
    reset_all(1);
    CHECK(host_init(), "init");
    uint8_t csd[16], cid[16];
    CHECK(send_cmd(9, 0) == 0 && rcvr_block(csd, 16), "CSD with a good CRC16");
    deselect();
    CHECK((uint8_t)(sd_crc7(csd, 15) << 1 | 1u) == csd[15], "CSD CRC7");
    uint32_t sectors = (((uint32_t)(csd[7] & 0x3Fu) << 16 | (uint32_t)csd[8] << 8 | csd[9]) + 1u) << 10;
    CHECK(csd[0] >> 6 == 1 && sectors == DISK_SECTORS, "CSD 2.0 capacity %u", sectors);
    CHECK(send_cmd(10, 0) == 0 && rcvr_block(cid, 16), "CID");
    deselect();
    CHECK(!memcmp(&cid[1], FMX_CID_OID, 2) && !memcmp(&cid[3], FMX_CID_PNM, 5), "CID names the addon");
    CHECK((uint8_t)(sd_crc7(cid, 15) << 1 | 1u) == cid[15], "CID CRC7");
    uint8_t sw[64];
    CHECK(send_cmd(6, 0x00FFFFF1u) == 0 && rcvr_block(sw, 64), "CMD6 query");
    deselect();
    CHECK(!(sw[13] & 2), "high speed not offered");
    CHECK(send_cmd(6, 0x80FFFFF1u) == 0 && rcvr_block(sw, 64), "CMD6 switch to high speed");
    deselect();
    CHECK((sw[16] & 15) == 15, "high speed refused");
    uint8_t scr[8];
    CHECK(send_cmd(0x80 | 51, 0) == 0 && rcvr_block(scr, 8), "SCR");
    deselect();
    CHECK(send_cmd(17, DISK_SECTORS) == 0x20, "a read past the end: address error");
    deselect();
}

static void test_command_crc(void)
{
    reset_all(1);
    CHECK(host_init(), "init");
    select_card();
    uint8_t c[6] = {0x40 | 13, 0, 0, 0, 0, 0x00};      /* wrong CRC7 */
    for (int i = 0; i < 6; i++)
        xchg(c[i]);
    uint8_t r;
    int n = 10;
    do
        r = xchg(0xFF);
    while ((r & 0x80u) && --n);
    CHECK(r == 0x08, "a bad command CRC is refused once CRCs are on (r=%02x)", r);
    deselect();
}

static void test_read_write(unsigned every)
{
    reset_all(every);
    CHECK(host_init(), "init (backend every %u)", every);
    uint8_t buf[512 * 8], want[512 * 8];

    CHECK(host_read(5, buf) && !memcmp(buf, disk + 5 * 512, 512), "single read");

    CHECK(host_read_multi(10, 8, buf) && !memcmp(buf, disk + 10 * 512, 512 * 8), "multi read 8 + CMD12");
    skip_stuff = false;
    CHECK(host_read_multi(40, 3, buf) && !memcmp(buf, disk + 40 * 512, 512 * 3), "multi read, CMD12 without the stuff byte skip");
    skip_stuff = true;
    CHECK(host_read(7, buf) && !memcmp(buf, disk + 7 * 512, 512), "single read after a cut multi read");

    fill(want, 777, 512);
    CHECK(host_write(20, want, CRC_GOOD) == 0x05, "single write accepted");
    CHECK(host_sync(), "busy ends");
    CHECK(!memcmp(disk + 20 * 512, want, 512), "single write on the card");
    CHECK(host_read(20, buf) && !memcmp(buf, want, 512), "read back");

    fill(want, 888, 512 * 4);
    CHECK(host_write_multi(30, 4, want), "multi write 4 + stop");
    CHECK(host_sync(), "busy ends after stop");
    CHECK(!memcmp(disk + 30 * 512, want, 512 * 4), "multi write on the card");

    uint8_t before[512];
    memcpy(before, disk + 50 * 512, 512);
    fill(want, 999, 512);
    CHECK(host_write(50, want, CRC_BAD_HI) == 0x0B, "a bad CRC (first byte) is refused");
    host_sync();
    CHECK(!memcmp(disk + 50 * 512, before, 512), "refused block not written");
    CHECK(host_status() & 0x04, "CMD13 reports it");
    CHECK(host_status() == 0, "and clears");

    CHECK(host_write(51, want, CRC_BAD_LO) == 0x05, "a bad second CRC byte is only caught after the token");
    host_sync();
    memcpy(before, disk + 51 * 512, 512);
    CHECK(!memcmp(disk + 51 * 512, before, 512) && memcmp(disk + 51 * 512, want, 512), "that block is not written");
    CHECK(host_status() & 0x04, "CMD13 reports it");

    disk_fail_reads = true;
    CHECK(!host_read(60, buf), "a failed card read gives a data error token");
    disk_fail_reads = false;
    CHECK(host_status() & 0x04, "CMD13 reports the read error");
    CHECK(host_read(60, buf) && !memcmp(buf, disk + 60 * 512, 512), "reads fine again");
}

static void test_deselect_while_busy(void)
{
    reset_all(400);                                    /* a slow card: the write stays busy for a while */
    CHECK(host_init(), "init");
    uint8_t want[512];
    fill(want, 4242, 512);
    CHECK(send_cmd(24, 70) == 0, "CMD24");
    CHECK(xmit_block(want, 0xFE, CRC_GOOD) == 0x05, "accepted");
    deselect();                                        /* FatFs deselects straight after the token */
    cs_card();
    uint8_t b0 = xchg(0xFF), b1 = xchg(0xFF);
    CHECK(b0 == 0x00 && b1 == 0x00, "still busy right after reselect (%02x %02x)", b0, b1);
    CHECK(wait_ready(200000), "busy ends");
    deselect();
    CHECK(!memcmp(disk + 70 * 512, want, 512), "written");
}

static void test_vendor(void)
{
    reset_all(3);
    CHECK(host_init(), "init");
    uint8_t b[512];
    CHECK(send_cmd(56, FMX_ARG(FMX_PAGE_INFO, FMX_DIR_READ)) == 0 && rcvr_block(b, 512), "CMD56 info read");
    deselect();
    fmx_info_t info;
    memcpy(&info, b, sizeof info);
    CHECK(info.magic == FMX_MAGIC && info.page == FMX_PAGE_INFO && info.card_sectors == DISK_SECTORS, "info page");
    CHECK(info.sample_rate_mhz == MIC_RATE_MHZ, "rate");

    fmx_cmd_t cmd;
    memset(&cmd, 0, sizeof cmd);
    cmd.magic = FMX_MAGIC;
    cmd.arg[0] = 2;
    CHECK(send_cmd(56, FMX_ARG(FMX_CMD_MIC_START, FMX_DIR_WRITE)) == 0 &&
              xmit_block((uint8_t *)&cmd, 0xFE, CRC_GOOD) == 0x05, "CMD56 write MIC_START");
    deselect();
    host_sync();
    CHECK(m_run && m_gain == 2, "mic started, gain 2");

    uint32_t next = 0, total = 0;
    for (int k = 0; k < 6; k++) {
        CHECK(send_cmd(56, FMX_ARG(FMX_PAGE_AUDIO, FMX_DIR_READ)) == 0 && rcvr_block(b, 512), "CMD56 audio read %d", k);
        deselect();
        fmx_audio_t a;
        memcpy(&a, b, sizeof a);
        CHECK(a.magic == FMX_MAGIC && a.page == FMX_PAGE_AUDIO && (a.flags & FMX_AUDIO_RUNNING), "audio page");
        CHECK(a.seq == next, "contiguous (%u, %u)", a.seq, next);
        bool okv = true;
        for (unsigned i = 0; i < a.count; i++)
            okv &= a.samples[i] == (int16_t)((a.seq + i) * 7u);
        CHECK(okv, "samples");
        next = a.seq + a.count;
        total += a.count;
    }
    CHECK(total == 1000, "all 1000 samples came through (%u)", total);

    cmd.arg[0] = 1;
    CHECK(send_cmd(56, FMX_ARG(FMX_CMD_LED, FMX_DIR_WRITE)) == 0 && xmit_block((uint8_t *)&cmd, 0xFE, CRC_GOOD) == 0x05, "LED");
    deselect();
    host_sync();
    CHECK(led_mode == 1, "LED command ran");

    /* card I/O still fine in between */
    uint8_t buf[512];
    CHECK(host_read(3, buf) && !memcmp(buf, disk + 3 * 512, 512), "card read between CMD56s");
}

/* fmx_client.c, as an FM-1 firmware would use it, on this file's host driver */
static uint8_t io_cmd(void *c, uint8_t idx, uint32_t arg) { (void)c; return send_cmd(idx, arg); }
static bool io_rx(void *c, uint8_t *b, unsigned n) { (void)c; return rcvr_block(b, n); }
static uint8_t io_tx(void *c, const uint8_t *b)
{
    (void)c;
    uint8_t r = xmit_block(b, 0xFE, CRC_GOOD);
    wait_ready(200000);
    return r;
}
static void io_end(void *c) { (void)c; deselect(); }

static void test_client(void)
{
    reset_all(5);
    CHECK(host_init(), "init");
    fmx_io_t io = {io_cmd, io_rx, io_tx, io_end, 0};
    uint8_t fw = 0;
    CHECK(fmx_detect(&io, &fw) && fw == 0x01, "fmx_detect finds the addon, firmware 0.1 (%02x)", fw);
    fmx_info_t info;
    CHECK(fmx_get_info(&io, &info) && info.card_sectors == DISK_SECTORS, "fmx_get_info");
    CHECK(fmx_command(&io, FMX_CMD_MIC_START, 0) && m_run, "fmx_command MIC_START");
    fmx_audio_t a;
    uint32_t got = 0;
    int n;
    while ((n = fmx_read_audio(&io, &a)) > 0)
        got += (uint32_t)n;
    CHECK(n == 0 && got == 1000, "fmx_read_audio drains the 1000 samples (%u, last %d)", got, n);
    CHECK(fmx_command(&io, FMX_CMD_MIC_STOP, 0) && !m_run, "fmx_command MIC_STOP");
    /* a plain card is not the addon */
    sh.cid[1] = 'S';
    sh.cid[15] = (uint8_t)(sd_crc7(sh.cid, 15) << 1 | 1u);
    sh.cid_crc = sd_crc16(sh.cid, 16);
    CHECK(!fmx_detect(&io, 0), "a card with another CID is not the addon");
}

static void test_removal(void)
{
    reset_all(1);
    CHECK(host_init(), "init");
    sh.card = CARD_ABSENT;
    uint8_t buf[512];
    CHECK(!host_read(1, buf), "no answers after removal");
    cardinfo_fill(&sh, DISK_SECTORS, 0, 0, 1);
    sh.card = CARD_READY;
    CHECK(host_init() && host_read(1, buf) && !memcmp(buf, disk + 512, 512), "re-init after reinsertion");
}

static void test_random(unsigned every, unsigned rounds, uint32_t seed)
{
    reset_all(every);
    CHECK(host_init(), "init");
    uint8_t *shadow = malloc((size_t)DISK_SECTORS * 512);
    memcpy(shadow, disk, (size_t)DISK_SECTORS * 512);
    uint8_t buf[512 * 4];
    unsigned bad = 0;
    for (unsigned r = 0; r < rounds; r++) {
        seed = seed * 1664525u + 1013904223u;
        uint32_t s = (seed >> 8) % (DISK_SECTORS - 4);
        switch ((seed >> 4) % 5) {
        case 0:
            bad += !(host_read(s, buf) && !memcmp(buf, shadow + (size_t)s * 512, 512));
            break;
        case 1:
            bad += !(host_read_multi(s, 3, buf) && !memcmp(buf, shadow + (size_t)s * 512, 512 * 3));
            break;
        case 2:
            fill(buf, seed, 512);
            bad += host_write(s, buf, CRC_GOOD) != 0x05;
            memcpy(shadow + (size_t)s * 512, buf, 512);
            break;
        case 3:
            fill(buf, seed, 512 * 2);
            bad += !host_write_multi(s, 2, buf);
            memcpy(shadow + (size_t)s * 512, buf, 512 * 2);
            break;
        default:
            skip_stuff = (seed >> 3) & 1;
            break;
        }
    }
    host_sync();
    skip_stuff = true;
    CHECK(bad == 0, "random ops (backend every %u): %u failed", every, bad);
    CHECK(!memcmp(disk, shadow, (size_t)DISK_SECTORS * 512), "disk matches the shadow");
    free(shadow);
}

int main(void)
{
    sd_crc_init();
    disk = malloc((size_t)DISK_SECTORS * 512);
    uint8_t v[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(sd_crc16(v, 9) == 0x31C3, "CRC16-CCITT (XMODEM) check value");
    uint8_t c0[5] = {0x40, 0, 0, 0, 0};
    CHECK((sd_crc7(c0, 5) << 1 | 1) == 0x95, "CMD0's CRC");
    uint8_t c8[5] = {0x48, 0, 0, 1, 0xAA};
    CHECK((sd_crc7(c8, 5) << 1 | 1) == 0x87, "CMD8's CRC");
    {
        uint8_t r[16];
        unsigned bad = 0;
        for (unsigned k = 0; k < 2000; k++) {
            fill(r, k, 16);
            bad += sd_crc7(r, 1 + k % 16) != sd_crc7_slow(r, 1 + k % 16);
        }
        CHECK(bad == 0, "table CRC7 = bitwise CRC7 (%u differ)", bad);
    }

    test_absent_and_init();
    test_registers();
    test_command_crc();
    test_read_write(1);
    test_read_write(13);
    test_read_write(700);
    test_deselect_while_busy();
    test_vendor();
    test_client();
    test_removal();
    test_random(1, 300, 1);
    test_random(37, 300, 2);
    test_random(900, 120, 3);

    printf("%d checks, %d failed (%lu wire bytes)\n", checks, fails, wire_bytes);
    return fails != 0;
}
