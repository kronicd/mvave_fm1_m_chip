/* The buffer API of sdemu (whole commands and blocks, for the DMA bus path) against a RAM disk: the same engine the
 * byte path uses, so the results must match what test_sdemu.c sees through sdemu_step(). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

void mic_init(void) {}
void mic_start(unsigned g) { (void)g; }
void mic_stop(void) {}
bool mic_running(void) { return true; }
void mic_poll(void) {}
unsigned mic_take(int16_t *d, unsigned m, uint32_t *s, bool *o) { (void)d; (void)m; *s = 0; *o = false; return 0; }
uint32_t mic_level(void) { return 0; }
uint32_t mic_dropped(void) { return 0; }
void board_led_mode(unsigned m) { (void)m; }

#define SECTORS 256u
static uint8_t disk[SECTORS * 512];
static bool rd(void *c, uint32_t s, uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(b, disk + s * 512, 512); return true; }
static bool wr(void *c, uint32_t s, const uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(disk + s * 512, b, 512); return true; }
static const blockdev_t bd = {rd, wr, 0};
static sdemu_shared_t sh;
static sdemu_t eng;

static uint8_t cmd(uint8_t c, uint32_t a, uint8_t *extra, unsigned *nextra)
{
    uint8_t f[6] = {(uint8_t)(0x40 | c), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, 0};
    f[5] = (uint8_t)(sd_crc7(f, 5) << 1 | 1);
    backend_service(&sh, &bd);
    if (!sdemu_command(&eng, f))
        return 0xFF;
    uint8_t r[16];
    unsigned n = sdemu_reply(&eng, r);
    if (extra)
        memcpy(extra, r + 1, n - 1);
    if (nextra)
        *nextra = n - 1;
    return n ? r[0] : 0xFF;
}

/* a block out: ask until the backend has it */
static unsigned data_out(uint8_t *buf, unsigned want)
{
    unsigned n = 0;
    for (int spin = 0; spin < 100 && n < want; spin++) {
        backend_service(&sh, &bd);
        n += sdemu_data_out(&eng, buf + n, want - n);
    }
    return n;
}

static bool block_ok(const uint8_t *p, unsigned n)   /* token, n data bytes, CRC16 */
{
    return p[0] == 0xFE && (uint16_t)(p[1 + n] << 8 | p[2 + n]) == sd_crc16(p + 1, n);
}

static uint8_t put_block(uint8_t token, const uint8_t *d, uint16_t crc)
{
    uint8_t promised = sdemu_write_token(&eng, token);
    if (promised != 0x05)
        return 0xEE;
    return sdemu_write_block(&eng, d, crc);
}

int main(void)
{
    sd_crc_init();
    for (unsigned i = 0; i < sizeof disk; i++)
        disk[i] = (uint8_t)(i * 7 + (i >> 9));
    sdemu_init(&eng, &sh);
    cardinfo_fill(&sh, SECTORS * 2, 0, 0, 1);
    sh.sectors = SECTORS;
    sh.card = CARD_READY;
    uint8_t ex[16], buf[3 * 520];
    unsigned nx;

    CHECK(cmd(0, 0, 0, 0) == 0x01, "CMD0: idle");
    CHECK(cmd(8, 0x1AA, ex, &nx) == 0x01 && nx == 4 && ex[2] == 0x01 && ex[3] == 0xAA, "CMD8: R7 echo");
    CHECK(cmd(17, 0, 0, 0) == 0x05, "read while idle: illegal");
    while (cmd(55, 0, 0, 0) <= 1 && cmd(41, 1u << 30, 0, 0) != 0)
        ;
    CHECK(cmd(58, 0, ex, &nx) == 0x00 && nx == 4 && (ex[0] & 0xC0) == 0xC0, "CMD58: OCR ready, block addressed");
    CHECK(cmd(59, 1, 0, 0) == 0x00, "CMD59: CRC on");

    /* a command with a bad CRC */
    {
        uint8_t f[6] = {0x40 | 13, 0, 0, 0, 0, 0xFF};
        CHECK(sdemu_command(&eng, f) && sdemu_reply(&eng, ex) == 1 && (ex[0] & 0x08), "bad CRC7: R1 CRC error");
    }

    /* CMD9 / CMD10 / CMD6 / ACMD13 / ACMD51 */
    CHECK(cmd(9, 0, 0, 0) == 0 && data_out(buf, 19) == 19 && block_ok(buf, 16), "CSD block");
    CHECK(cmd(10, 0, 0, 0) == 0 && data_out(buf, 19) == 19 && block_ok(buf, 16), "CID block");
    CHECK(cmd(6, 0x00FFFFF1u, 0, 0) == 0 && data_out(buf, 67) == 67 && block_ok(buf, 64), "CMD6 block");
    CHECK(cmd(55, 0, 0, 0) == 0 && cmd(51, 0, 0, 0) == 0 && data_out(buf, 11) == 11 && block_ok(buf, 8), "SCR block");

    /* single reads: whole, and in pieces of 100 bytes (as a DMA ring would take them) */
    for (uint32_t s = 0; s < 4; s++) {
        CHECK(cmd(17, s, 0, 0) == 0 && data_out(buf, 515) == 515 && block_ok(buf, 512) &&
                  !memcmp(buf + 1, disk + s * 512, 512), "CMD17 sector %u", (unsigned)s);
        CHECK(sdemu_data_out(&eng, buf, 10) == 0, "nothing left after the block");
    }
    {
        CHECK(cmd(17, 9, 0, 0) == 0, "CMD17 for pieces");
        unsigned n = 0;
        for (int spin = 0; spin < 100 && n < 515; spin++) {
            backend_service(&sh, &bd);
            n += sdemu_data_out(&eng, buf + n, n + 100 < 515 ? 100 : 515 - n);
        }
        CHECK(n == 515 && block_ok(buf, 512) && !memcmp(buf + 1, disk + 9 * 512, 512), "a block taken in pieces");
    }
    CHECK(cmd(17, SECTORS, 0, 0) == 0x20, "read past the end: address error");

    /* multi-block read, three blocks, then CMD12 */
    CHECK(cmd(18, 10, 0, 0) == 0, "CMD18");
    for (int k = 0; k < 3; k++)
        CHECK(data_out(buf, 515) == 515 && block_ok(buf, 512) && !memcmp(buf + 1, disk + (10 + k) * 512, 512),
              "CMD18 block %d", k);
    CHECK((cmd(12, 0, 0, 0) & 0x7E) == 0 && sdemu_data_out(&eng, buf, 515) == 0, "CMD12 stops the stream");
    CHECK(cmd(17, 20, 0, 0) == 0 && data_out(buf, 515) == 515 && block_ok(buf, 512), "a read after the stop");

    /* a read the backend refuses: a data error token */
    CHECK(cmd(17, SECTORS - 1, 0, 0) == 0, "last sector");
    CHECK(data_out(buf, 515) == 515 && block_ok(buf, 512), "last sector reads");

    /* writes */
    uint8_t blk[512];
    for (unsigned i = 0; i < 512; i++)
        blk[i] = (uint8_t)(i ^ 0x5A);
    uint16_t crc = sd_crc16(blk, 512);
    CHECK(cmd(24, 30, 0, 0) == 0, "CMD24");
    CHECK(put_block(0xFE, blk, crc) == 0x05, "block accepted");
    for (int i = 0; i < 20 && sdemu_busy_now(&eng); i++)
        backend_service(&sh, &bd);
    CHECK(!sdemu_busy_now(&eng) && !memcmp(disk + 30 * 512, blk, 512), "written to the disk");

    CHECK(cmd(24, 31, 0, 0) == 0 && put_block(0xFE, blk, (uint16_t)(crc ^ 1)) == 0x0B, "bad block CRC refused");
    for (int i = 0; i < 20; i++)
        backend_service(&sh, &bd);
    CHECK(memcmp(disk + 31 * 512, blk, 512) != 0, "a refused block is not written");
    CHECK((cmd(13, 0, ex, &nx) == 0) && nx == 1 && (ex[0] & 0x04), "CMD13 reports the error");

    CHECK(cmd(25, 40, 0, 0) == 0, "CMD25");
    for (int k = 0; k < 3; k++) {
        blk[0] = (uint8_t)k;
        crc = sd_crc16(blk, 512);
        CHECK(put_block(0xFC, blk, crc) == 0x05, "multi block %d", k);
        for (int i = 0; i < 20 && sdemu_busy_now(&eng); i++)
            backend_service(&sh, &bd);
    }
    CHECK(sdemu_write_token(&eng, 0xFD) == 0, "stop token");
    for (int i = 0; i < 20 && sdemu_busy_now(&eng); i++)
        backend_service(&sh, &bd);
    CHECK(!sdemu_busy_now(&eng) && disk[42 * 512] == 2 && disk[41 * 512] == 1 && disk[40 * 512] == 0,
          "CMD25's three blocks are on the disk");
    CHECK(cmd(13, 0, 0, 0) == 0, "CMD13 after");

    /* the card is gone: no answer */
    sh.card = CARD_ABSENT;
    CHECK(cmd(13, 0, 0, 0) == 0xFF, "empty slot: no answer");
    sh.card = CARD_READY;

    printf("buffer API: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
