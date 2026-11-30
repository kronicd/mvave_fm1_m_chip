/* m-bootloader's SD stage 1 (refs/w0ts_m-bootloader/src/sdboot.c, MIT) against the addon. sdboot.c writes the FM-1's
 * SPI1 registers itself, so its card code can't be compiled on the host: x, card, cmd, rd, init, next, cluster_ok,
 * find and load are ported below line for line, with only the bus (x, card), the delay and the load address swapped
 * for the host's. The FAT32 card it reads is built here, with /MBOOT/MENU.BIN in its "STG2" format.
 *
 * What it shows: the bootloader starts the addon with no CMD59 and fixed command CRCs (0x95, 0x87, then 0x01), finds
 * /MBOOT/MENU.BIN through the FAT, with and without an MBR, loads it and checks its trailer; it waits through a real
 * card that starts slowly (its ACMD41 loop: 1000 x 1 ms), and fails cleanly with no card. */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "emu_wire.h"

#define CHECK EW_CHECK
#define BIT(n) (1u << (n))
#define SD_STAGE2_MAX 0x8000u

static uint8_t stage2[SD_STAGE2_MAX];
#define SD_STAGE2_ADDRESS ((uintptr_t)stage2)

/* m-bootloader src/core.c */
static uint16_t core_le16(const void *p) { const uint8_t *b = p; return (uint16_t)(b[0] | b[1] << 8); }
static uint32_t core_le32(const void *p) { const uint8_t *b = p; return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static uint16_t core_crc16(uint16_t r, const void *data, size_t size)
{
    const uint8_t *b = data;
    while (size--) {
        unsigned i;
        r ^= (uint16_t)*b++ << 8;
        for (i = 0; i < 8; ++i)
            r = (uint16_t)((r << 1) ^ ((r & 0x8000) ? 0x1021 : 0));
    }
    return r;
}

/* ---- sdboot.c, ported (MIT, Julius Vitkauskas): the bus and the delay swapped, nothing else ------------------- */
static uint8_t sb[512] __attribute__((aligned(4)));
static bool hc;
static uint32_t fat_lba, data_lba;
static unsigned spc;

static uint8_t x(uint8_t b) { return ew_xfer(b); }          /* was: SPI1's buffer, its busy bit */
static void card(bool on) { ew_select(on); }                 /* was: gpio_level(2, 7, on) (CS = NOT PC7) */
static void hal_delay_us(unsigned us) { ew_wait_ms(us / 1000u); }

static uint8_t cmd(unsigned c, uint32_t a) {
    card(false);
    x(0xff);
    card(true);
    x(0xff);
    x((uint8_t)(0x40 | c));
    for (int s = 24; s >= 0; s -= 8)
        x((uint8_t)(a >> s));
    x(c == 0 ? 0x95:c == 8 ? 0x87:1);
    uint8_t r = 0xff;
    for (unsigned i = 0; i < 16 && ((r = x(0xff))&0x80); ++i)
        ;
    return r;
}

static bool rd(uint32_t lba, uint8_t *p) {
    bool ok = false;
    if (!cmd(17, hc ? lba:lba << 9)) {
        uint8_t r;
        unsigned i = 0;
        while ((r = x(0xff)) == 0xff && ++i < 100000)
            ;
        if (r == 0xfe) {
            for (i = 0; i < 512; ++i)
                p[i] = x(0xff);
            x(0xff);
            x(0xff);
            ok = true;
        }
    }
    card(false);
    return ok;
}

static bool init(void) {
    card(false);
    for (unsigned i = 0; i < 10; ++i)
        x(0xff);
    uint8_t r = 0;
    for (unsigned i = 0; i < 20 && (r = cmd(0, 0)) != 1; ++i)
        ;
    if (r != 1)
        return false;
    bool v2 = cmd(8, 0x1aa) == 1;
    for (unsigned i = 0; i < 4; ++i)
        x(0xff);
    for (unsigned i = 0; i < 1000; ++i) {
        cmd(55, 0);
        if (!(r = cmd(41, v2 ? BIT(30):0)))
            break;
        hal_delay_us(1000);
    }
    hc = false;
    if (!r && v2 && !cmd(58, 0)) {
        hc = (x(0xff)&0x40) != 0;
        x(0xff);
        x(0xff);
        x(0xff);
    }
    return !r;
}

static uint32_t next(uint32_t c) {
    if (!rd(fat_lba+c/128, sb))
        return 0;
    return core_le32(sb+(c%128)*4)&0x0fffffff;
}

static bool cluster_ok(uint32_t c) {
    return c >= 2 && c < 0x0ffffff8;
}

#define NO_MENU "NO /MBOOT/MENU.BIN"

static const char *find(uint32_t c, const char *name, unsigned type, uint32_t *start, uint32_t *size) {
    for (; cluster_ok(c); c = next(c))
        for (unsigned s = 0; s < spc; ++s) {
            if (!rd(data_lba+(c-2)*spc+s, sb))
                return "SD READ ERROR";
            for (unsigned e = 0; e < 512; e += 32) {
                if (!sb[e])
                    return NO_MENU;
                if (!memcmp(sb+e, name, 11) && (sb[e+11]&0x18) == type) {
                    *start = core_le16(sb+e+26) | (uint32_t)core_le16(sb+e+20) << 16;
                    *size = core_le32(sb+e+28);
                    return 0;
                }
            }
        }
    return NO_MENU;
}

static const char *load(void) {
    uint32_t base = 0;
    if (!rd(0, sb) || core_le16(sb+510) != 0xaa55)
        return "NO SD CARD";
    if (core_le16(sb+11) != 512) {
        base = core_le32(sb+454);
        if (!rd(base, sb))
            return "SD READ ERROR";
    }
    if (core_le16(sb+11) != 512 || core_le16(sb+17) || !sb[13])
        return "SD NOT FAT32";
    spc = sb[13];
    fat_lba = base+core_le16(sb+14);
    data_lba = fat_lba+sb[16]*core_le32(sb+36);
    uint32_t c = core_le32(sb+44), start = 0, size = 0;
    const char *error = find(c, "MBOOT      ", 0x10, &start, &size);
    if (!error)
        error = find(start, "MENU    BIN", 0, &start, &size);
    if (error)
        return error;
    if (size < 16 || size > SD_STAGE2_MAX)
        return "BAD MENU.BIN";
    c = start;
    uint8_t *p = (uint8_t *)(uintptr_t)SD_STAGE2_ADDRESS;
    for (uint32_t done = 0; done < size; c = next(c)) {
        if (!cluster_ok(c))
            return "BAD MENU.BIN";
        for (unsigned s = 0; s < spc && done < size; ++s, done += 512)
            if (!rd(data_lba+(c-2)*spc+s, p+done))
                return "SD READ ERROR";
    }
    p += size-8;
    if (memcmp(p, "STG2", 4) || core_le16(p+4) != core_crc16(0, (uint8_t *)(uintptr_t)SD_STAGE2_ADDRESS, size-8))
        return "BAD MENU.BIN";
    return 0;
}
/* ---- end of the port ------------------------------------------------------------------------------------------ */

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

/* A minimal FAT32 volume at sector `base` (an MBR before it if base > 0): 1 sector per cluster, so a file of n
 * sectors is a chain of n clusters (the FAT walk gets exercised), and the file's clusters out of order on purpose.
 *   cluster 2: the root (an "MBOOT" folder entry), 3: MBOOT (MENU.BIN's entry), 10..: MENU.BIN, chained backwards */
static void make_card(uint32_t base, const uint8_t *menu, uint32_t size)
{
    uint8_t *d = ew_disk();
    memset(d, 0, (size_t)ew_sectors() * 512);
    if (base) {                                      /* MBR: one partition at base */
        d[446 + 4] = 0x0C;
        put32(d + 446 + 8, base);
        put32(d + 446 + 12, ew_sectors() - base);
        put16(d + 510, 0xAA55);
    }
    uint8_t *bs = d + (size_t)base * 512;
    const uint32_t reserved = 32, fats = 2, fatsz = 64;
    memcpy(bs, "\xEB\x58\x90MSWIN4.1", 11);
    put16(bs + 11, 512);
    bs[13] = 1;                                      /* sectors per cluster */
    put16(bs + 14, reserved);
    bs[16] = (uint8_t)fats;
    put16(bs + 17, 0);                               /* FAT32: no fixed root */
    bs[21] = 0xF8;
    put32(bs + 32, ew_sectors() - base);
    put32(bs + 36, fatsz);
    put32(bs + 44, 2);                               /* the root's cluster */
    put16(bs + 510, 0xAA55);
    uint32_t fat_lba = base + reserved, data_lba = fat_lba + fats * fatsz;
    uint32_t n = (size + 511) / 512;
    uint32_t *fat = calloc(fatsz * 128, 4);
    fat[0] = 0x0FFFFFF8;
    fat[1] = 0x0FFFFFFF;
    fat[2] = 0x0FFFFFFF;                             /* root: one cluster */
    fat[3] = 0x0FFFFFFF;                             /* MBOOT: one cluster */
    /* MENU.BIN: clusters 10 + (n - 1) ... 10, the chain backwards through them */
    for (uint32_t k = 0; k < n; k++) {
        uint32_t c = 10 + (n - 1 - k);
        fat[c] = k + 1 < n ? 10 + (n - 2 - k) : 0x0FFFFFFF;
        memcpy(d + (size_t)(data_lba + c - 2) * 512, menu + (size_t)k * 512, k + 1 < n ? 512 : size - k * 512);
    }
    for (uint32_t f = 0; f < fats; f++)
        for (uint32_t i = 0; i < fatsz * 128; i++)
            put32(d + (size_t)(fat_lba + f * fatsz) * 512 + i * 4, fat[i]);
    free(fat);
    uint8_t *root = d + (size_t)(data_lba + 0) * 512, *mb = d + (size_t)(data_lba + 1) * 512;
    memcpy(root, "FM1 CARD   ", 11);
    root[11] = 0x08;                                 /* a volume label first: find must skip it */
    memcpy(root + 32, "MBOOT      ", 11);
    root[32 + 11] = 0x10;
    put16(root + 32 + 26, 3);
    memcpy(mb, ".          ", 11);
    mb[11] = 0x10;
    memcpy(mb + 32, "MENU    BIN", 11);
    put16(mb + 32 + 26, (10 + n - 1) & 0xFFFF);
    put16(mb + 32 + 20, (10 + n - 1) >> 16);
    put32(mb + 32 + 28, size);
}

static uint32_t make_menu(uint8_t *m, uint32_t size, uint32_t seed)
{
    for (uint32_t i = 0; i < size - 8; i++) {
        seed = seed * 1103515245u + 12345u;
        m[i] = (uint8_t)(seed >> 16);
    }
    memcpy(m + size - 8, "STG2", 4);
    put16(m + size - 4, core_crc16(0, m, size - 8));
    m[size - 2] = m[size - 1] = 0;
    return size;
}

static void boot(const char *what, uint32_t base, uint32_t size, unsigned every, uint32_t init_ms)
{
    static uint8_t menu[SD_STAGE2_MAX];
    ew_reset(16384, every, init_ms);                 /* 8 MiB */
    make_menu(menu, size, size + base);
    make_card(base, menu, size);
    memset(stage2, 0, sizeof stage2);
    uint32_t t0 = ew_ms();
    bool up = init();
    const char *err = up ? load() : "NO SD CARD";
    card(false);
    CHECK(up && hc, "%s: init (block addressed)", what);
    CHECK(err == 0, "%s: load: %s", what, err ? err : "ok");
    CHECK(!memcmp(stage2, menu, size), "%s: MENU.BIN in RAM as on the card", what);
    printf("  %s: %u bytes in %u ms\n", what, size, ew_ms() - t0);
}

int main(void)
{
    setvbuf(stdout, 0, _IONBF, 0);
    boot("FAT32, no MBR, 20 KiB", 0, 20000, 1, 0);
    boot("FAT32 in an MBR partition, 32 KiB", 2048, SD_STAGE2_MAX, 40, 0);
    boot("a slow card (backend every 700 bytes)", 0, 9000, 700, 0);
    boot("the real card starts in 600 ms", 0, 5000, 40, 600);

    ew_reset(16384, 40, 3000);                       /* past the bootloader's 1000 x 1 ms */
    CHECK(!init(), "a card starting in 3 s: the bootloader gives up (its 1 s ACMD41 loop)");
    card(false);

    ew_reset(16384, 40, 0);
    ew_card_out();
    CHECK(!init(), "no card: init fails");
    card(false);

    ew_reset(16384, 40, 0);
    uint8_t m[600];
    make_card(0, m, make_menu(m, 600, 1));
    ew_disk()[(size_t)(32 + 128 + 10 - 2) * 512 + 3] ^= 0xFF;   /* damage MENU.BIN on the card */
    CHECK(init() && load() != 0, "a damaged MENU.BIN is refused (its CRC16)");
    card(false);
    return ew_done("m-bootloader src/sdboot.c (ported)");
}
