/* Optimist's real SD driver (refs/w0ts_optimist/firmware/src/storage/sd/sd_mmc.c), unchanged, against the addon. Its
 * SD_* macros (the bus, the clock steps, the DMA) are given here as Optimist's own tests/sd_card_model.h gives them,
 * routed to the emulator through emu_wire.h. Its DMA model the same way: a block moves only after a few polls.
 *
 * What it shows: Optimist starts the addon (CMD59 CRCs on, CSD 2.0), reads by CMD17 and CMD18 + CMD12 (bytes and
 * DMA), partial reads (sd_readp), the polled reader (sd_rd_*), single writes, the recorder's CMD25 writer
 * (sd_wr_*: the card let go between blocks and while it programs, the screen's bytes in between), and its clock
 * probe, which must settle on 20 MHz without high speed (the addon refuses CMD6's switch).
 *
 * Built by the Makefile in this folder; Optimist is GPL-3.0 (only compiled here, not copied). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "emu_wire.h"
#include "../hal/fm1_sd_clock.h"

/* --- the bus, as Optimist's tests/sd_card_model.h maps it ------------------------------------------------------- */
static int t_step;
static int dma_on;
static struct {
    int active, polls;
    uint8_t *p;
    const uint8_t *tp;
    uint32_t n;
    int tx;
    uint32_t ops, clash;
} D;

static uint8_t cpu_xchg(uint8_t in)
{
    if (D.active)
        D.clash++;                               /* the CPU on the bus while the DMA has it */
    return ew_xfer(in);
}
static void dma_run(void)
{
    for (uint32_t i = 0; i < D.n; i++) {
        if (D.tx)
            (void)ew_xfer(D.tp[i]);
        else
            D.p[i] = ew_xfer(0xFF);
    }
    D.active = 0;
}
static void dma_start(const void *p, uint32_t n, int tx)
{
    D.p = (uint8_t *)p;
    D.tp = (const uint8_t *)p;
    D.n = n;
    D.tx = tx;
    D.active = 1;
    D.polls = 3;
    D.ops++;
}
static int dma_done(void)
{
    if (!D.active)
        return 1;
    if (--D.polls > 0)
        return 0;
    dma_run();
    return 1;
}
static int dma_end(void)
{
    if (D.active)
        dma_run();
    return 1;
}
static void rx_block(uint8_t *p, unsigned n)
{
    while (n--)
        *p++ = cpu_xchg(0xFF);
}

#define SD_TX(b) ((void)cpu_xchg((uint8_t)(b)))
#define SD_RX() cpu_xchg(0xFF)
#define SD_RXBLK(p, n) rx_block(p, n)
#define SD_DMA_OK() dma_on
#define SD_RXDMA(p, n) dma_start(p, n, 0)
#define SD_TXDMA(p, n) dma_start(p, n, 1)
#define SD_DMA_DONE() dma_done()
#define SD_DMA_END() dma_end()
#define SD_RD_CRC 1
#define SD_SEL() ew_select(true)
#define SD_DESEL() ew_select(false)
#define SD_FAST() ((void)0)
#define SD_SLOW() ((void)0)
#define SD_NSTEP FM1_SD_NSTEP
#define SD_NSTEP_HS FM1_SD_NSTEP_HS
#define SD_SET_STEP(k) (t_step = (int)(k))
#define SD_STEP_KHZ(k) FM1_SD_STEP_KHZ(k)
#define SD_CLOCK_FIXED() 0
#define SD_NOW() ((uint32_t)(ew_bytes() * 1000u / EW_BYTES_PER_MS))   /* 1000 ticks a ms */
#define SD_TICKS_MS 1000u

#include "storage/sd/sd_mmc.c"

#define CHECK EW_CHECK

static int ew_slow;

static int same(const uint8_t *buf, uint32_t s, uint32_t n) { return !memcmp(buf, ew_disk() + (size_t)s * 512, (size_t)n * 512); }

static void reads(const char *what)
{
    static uint8_t buf[16 * 512 + 8] __attribute__((aligned(4)));
    BYTE one[16];
    for (int d = 0; d < 2; d++) {
        dma_on = d;
        for (UINT n = 1; n <= 16; n += 5) {
            DWORD s = 1000u + n * 17u + (DWORD)d * 300u;
            memset(buf, 0, sizeof buf);
            CHECK(disk_readblocks(buf, s, n) == RES_OK && same(buf, s, n), "%s dma %d: %u blocks", what, d, n);
        }
        CHECK(disk_readblocks(buf + 1, 77, 3) == RES_OK && same(buf + 1, 77, 3), "%s dma %d: unaligned buffer", what, d);
        CHECK(sd_readp(one, 5, 100, 16) == RES_OK && !memcmp(one, ew_disk() + 5 * 512 + 100, 16), "%s dma %d: sd_readp", what, d);
        CHECK(disk_readblocks(buf, ew_sectors() - 2, 4) == RES_ERROR, "%s dma %d: past the end", what, d);
        CHECK(disk_readblocks(buf, ew_sectors() - 2, 2) == RES_OK && same(buf, ew_sectors() - 2, 2), "%s dma %d: the last two", what, d);
    }
    dma_on = 0;
    /* the polled reader: CMD18, one block at a time, the caller doing other work while it waits */
    CHECK(sd_rd_open(2000, 12) == RES_OK, "%s: sd_rd_open 12", what);
    unsigned polls = 0;
    for (int i = 0; i < 12; i++) {
        BYTE st;
        sd_rd_next(buf + (unsigned)(i % 16) * 512);
        while ((st = sd_rd_poll()) == SDR_BUSY)
            polls++;
        CHECK(st == SDR_READY, "%s: polled block %d (%u)", what, i, st);
        CHECK(same(buf + (unsigned)(i % 16) * 512, 2000u + (DWORD)i, 1), "%s: polled block %d's data", what, i);
    }
    CHECK(sd_rd_close() == RES_OK, "%s: sd_rd_close", what);
}

static void writes(const char *what)
{
    static uint8_t b[512] __attribute__((aligned(4))), back[512] __attribute__((aligned(4)));
    for (int d = 0; d < 2; d++) {
        dma_on = d;
        for (int i = 0; i < 512; i++)
            b[i] = (uint8_t)(i * 3 + d);
        CHECK(disk_writeblock(b, 3000u + (DWORD)d) == RES_OK, "%s dma %d: a block written", what, d);
        CHECK(same(b, 3000u + (DWORD)d, 1), "%s dma %d: on the card", what, d);
        CHECK(disk_readblocks(back, 3000u + (DWORD)d, 1) == RES_OK && !memcmp(back, b, 512), "%s dma %d: read back", what, d);
    }
    dma_on = 0;

    /* the recorder: CMD25, 64 blocks, the card deselected between blocks and while it programs, the screen's bytes
     * in between, nothing sent while busy (sd_wr_poll first) */
    static uint8_t rec[64][512] __attribute__((aligned(4)));
    for (int k = 0; k < 64; k++)
        for (int i = 0; i < 512; i++)
            rec[k][i] = (uint8_t)(k * 11 + i);
    for (int d = 0; d < 2; d++) {
        dma_on = d;
        DWORD s0 = 4000u + (DWORD)d * 100u;
        CHECK(sd_wr_open(s0) == RES_OK, "%s dma %d: sd_wr_open", what, d);
        unsigned busy = 0;
        int k = 0, bad = 0;
        while (k < 64) {
            BYTE st = sd_wr_poll();
            if (st == SDW_BUSY) {
                busy++;
                ew_wait_ms(0);
                for (int j = 0; j < 40; j++)
                    ew_xfer(0x2C);               /* a strip of pixels to the screen */
                continue;
            }
            if (st != SDW_READY) {
                bad = 1;
                break;
            }
            if (sd_wr_block(rec[k]) != SDW_BUSY) {
                bad = 1;
                break;
            }
            k++;
            for (int j = 0; j < 200; j++)
                ew_xfer(0x2C);
        }
        CHECK(!bad && k == 64, "%s dma %d: 64 blocks through the recorder (stopped at %d)", what, d, k);
        BYTE st;
        while ((st = sd_wr_poll()) == SDW_BUSY)
            ew_xfer(0x2C);
        CHECK(st == SDW_READY && sd_wr_stop() == SDW_STOP, "%s dma %d: stop", what, d);
        while ((st = sd_wr_poll()) == SDW_BUSY || st == SDW_STOP)
            ew_xfer(0x2C);
        CHECK(st == SDW_IDLE, "%s dma %d: the write over (%u)", what, d, st);
        int ok = 1;
        for (int j = 0; j < 64; j++)
            ok &= same(rec[j], s0 + (DWORD)j, 1);
        CHECK(ok, "%s dma %d: all 64 recorded blocks on the card", what, d);
        printf("    %s dma %d: recorder busy polls %u\n", what, d, busy);
        if (ew_slow)
            CHECK(busy > 0, "%s dma %d: a slow card makes the recorder wait", what, d);
    }
    dma_on = 0;
}

static void clock_probe(const char *what)
{
    static uint8_t buf[8 * 512] __attribute__((aligned(4)));
    CHECK(sd_clock_probe(buf, 8, 0) == 0, "%s: the probe finds no failing step", what);
    printf("    %s: the probe kept step %u (%u kHz) in %lu ms\n", what, sd_step, (unsigned)FM1_SD_STEP_KHZ(sd_step),
           (unsigned long)sd_clk_ms);
    if (ew_slow) {                     /* a card this slow runs out the probe's 1 s budget before 20 MHz: lower */
        CHECK(sd_step >= 2u && disk_readblocks(buf, 10, 8) == RES_OK && same(buf, 10, 8), "%s: slow card", what);
        return;
    }
    /* Optimist walks up from the floor: 30 MHz needs CMD6's high speed, which the addon refuses, so the walk ends at
     * 20 MHz (the fastest that passed), and with no failure seen it keeps the step below that as its margin: 15 MHz */
    CHECK(sd_clk_res[0] == SDK_NOHS, "%s: 30 MHz not tried: no high speed (%u)", what, sd_clk_res[0]);
    CHECK(sd_clk_top == 1u && sd_clk_res[1] == SDK_PASS, "%s: 20 MHz passes (top %u)", what, sd_clk_top);
    CHECK(sd_step == 2u && t_step == 2, "%s: Optimist runs the addon at 15 MHz (step %u)", what, sd_step);
    CHECK(sd_switch_hs() == 0, "%s: CMD6 refuses high speed", what);
    CHECK(disk_readblocks(buf, 10, 8) == RES_OK && same(buf, 10, 8), "%s: reads after the probe", what);
}

int main(void)
{
    setvbuf(stdout, 0, _IONBF, 0);
    static const unsigned EVERY[] = {1, 40, 500, 5000};   /* the last: a slow card, so CMD25 has to wait */
    for (unsigned k = 0; k < 4; k++) {
        char what[32];
        snprintf(what, sizeof what, "backend every %u", EVERY[k]);
        ew_reset(65536, EVERY[k], 0);
        ew_slow = EVERY[k] >= 5000;
        ew_fill(k + 1);
        CHECK(disk_initialize() == 0, "%s: disk_initialize", what);
        CHECK(sd_crc_on == 1, "%s: CRCs on (CMD59 taken)", what);
        CHECK(sd_sectors == 65536u, "%s: capacity from the CSD (%lu)", what, (unsigned long)sd_sectors);
        CHECK(CardType & CT_BLOCK, "%s: block addressed", what);
        printf("  %s\n", what);
        reads(what);
        writes(what);
        clock_probe(what);
        CHECK(D.clash == 0, "%s: no CPU byte during a DMA (%u)", what, D.clash);
        CHECK(ew_stat_crc_errors() == 0, "%s: no CRC refusals (%u)", what, ew_stat_crc_errors());
    }

    printf("  line faults\n");
    ew_reset(65536, 40, 0);
    ew_fill(9);
    CHECK(disk_initialize() == 0, "start");
    {
        static uint8_t w[512] __attribute__((aligned(4))), before[512];
        for (int i = 0; i < 512; i++)
            w[i] = (uint8_t)(i * 9 + 4);
        memcpy(before, ew_disk() + 5000 * 512, 512);
        ew_damage_tx(300);
        CHECK(disk_writeblock(w, 5000) == RES_ERROR, "a damaged block: Optimist sees it refused");
        CHECK(!memcmp(ew_disk() + 5000 * 512, before, 512), "and the card was not written");
        CHECK(disk_writeblock(w, 5000) == RES_OK && same(w, 5000, 1), "written on the caller's retry");
        ew_damage_tx(4);
        static uint8_t r[512] __attribute__((aligned(4)));
        CHECK(disk_readblocks(r, 5000, 1) == RES_OK && same(r, 5000, 1), "a damaged command: Optimist retries the read");
    }

    printf("  the real card starts in 300 ms\n");
    ew_reset(65536, 40, 300);
    CHECK(disk_initialize() == 0, "Optimist waits through it (ACMD41 for 1 s)");

    printf("  no card\n");
    ew_reset(65536, 40, 0);
    ew_card_out();
    CHECK(disk_initialize() != 0, "no card: the start fails");
    ew_card_in();
    CHECK(disk_initialize() == 0, "card in: it starts");
    return ew_done("Optimist storage/sd/sd_mmc.c");
}
