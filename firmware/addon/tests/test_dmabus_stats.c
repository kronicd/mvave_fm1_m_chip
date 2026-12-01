/* dmabus.c's bring-up counters (dmabus_stats_t): each one fires when its fault happens, and only then, and an
 * overrun leaves the bus working. Drives dmabus.c directly behind a small model of the hardware (a 64-word RX ring,
 * a 4-deep TX FIFO, the direct TX FIFO register and its "full" flag), so a stall of a few dozen bytes overruns it.
 *
 *   make -C firmware/addon/tests test
 */
#include <stdio.h>
#include <string.h>

#include "../src/backend.h"
#include "../src/cardinfo.h"
#include "../src/dmabus.h"
#include "../src/sd_crc.h"
#include "../src/sdemu.h"

static int fails, checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            fails++;                                                                                                   \
            printf("FAIL %d: ", __LINE__);                                                                             \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

void mic_init(void) {}
void mic_start(unsigned g) { (void)g; }
void mic_stop(void) {}
bool mic_running(void) { return false; }
void mic_poll(void) {}
unsigned mic_take(int16_t *d, unsigned m, uint32_t *s, bool *o) { (void)d; (void)m; *s = 0; *o = false; return 0; }
uint32_t mic_level(void) { return 0; }
uint32_t mic_dropped(void) { return 0; }
void board_led_mode(unsigned m) { (void)m; }

#define SECTORS 64u
static uint8_t disk[SECTORS * 512];
static bool rd(void *c, uint32_t s, uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(b, disk + s * 512, 512); return true; }
static bool wr(void *c, uint32_t s, const uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(disk + s * 512, b, 512); return true; }
static const blockdev_t bd = {rd, wr, 0};
static sdemu_shared_t sh;
static sdemu_t eng;
static dmabus_t bus;

/* --- the hardware model ----------------------------------------------------------------------------------------- */

#define RING 64u
static uint32_t ring[RING] __attribute__((aligned(RING * 4)));
static uint32_t head;                     /* words landed */
static volatile uint32_t wa;              /* the RX channel's write address */
static volatile uint32_t txf_reg = 0xFFFFFFFFu, fstat, xreg;
#define TXFULL 1u
static uint8_t fifo[4];
static unsigned nfifo;
static const uint32_t *sp;
static unsigned sn;
static uint8_t out_reg = 0xFF, idle = 0xFF;

static void take_txf(void)
{
    if (xreg) {
        idle = xreg == 1u ? 0xFF : 0x00;
        xreg = 0;
    }
    if (txf_reg != 0xFFFFFFFFu) {
        if (nfifo < 4)
            fifo[nfifo++] = (uint8_t)(txf_reg >> 24);
        txf_reg = 0xFFFFFFFFu;
    }
    while (sn && nfifo < 4) {
        fifo[nfifo++] = (uint8_t)(*sp++ >> 24);
        sn--;
    }
    fstat = nfifo >= 4 ? TXFULL : 0;
}
static uint32_t h_head(void *c) { (void)c; return head; }
static void h_push(void *c, uint8_t b) { (void)c; if (nfifo < 4) fifo[nfifo++] = b; }
static void h_stream(void *c, unsigned n) { (void)c; sp = bus.txw; sn = n; take_txf(); }
static bool h_busy(void *c) { (void)c; return sn != 0; }
static void h_cut(void *c) { (void)c; sn = 0; }
static void h_idle(void *c, uint8_t v) { (void)c; idle = v; }
static const dmabus_hal_t hal = {0, h_head, h_push, h_stream, h_busy, h_cut, h_idle};

static int stalled;                       /* core 1 not looking at all */
static int jam;                           /* the PIO not pulling (the TX FIFO stays full) */

/* one byte on the wire; core 1 looks after every byte unless stalled */
static uint8_t x(uint8_t tx)
{
    backend_service(&sh, &bd);
    uint8_t o = out_reg;
    ring[head++ & (RING - 1)] = tx;
    wa = (uint32_t)(uintptr_t)&ring[head & (RING - 1)];
    if (!jam) {
        out_reg = nfifo ? fifo[0] : idle;
        if (nfifo)
            memmove(fifo, fifo + 1, --nfifo);
    }
    take_txf();
    if (!stalled) {
        dmabus_poll(&bus);
        take_txf();
    }
    return o;
}

static void deselect(void)
{
    ring[head++ & (RING - 1)] = 0x100u;   /* the PIO's marker */
    wa = (uint32_t)(uintptr_t)&ring[head & (RING - 1)];
    dmabus_poll(&bus);
    nfifo = 0;                            /* (the PIO drains its TX FIFO at the reselect) */
    out_reg = idle;
    take_txf();
}

static uint8_t cmd(uint8_t c, uint32_t a)
{
    deselect();
    x(0xFF);
    uint8_t f[6] = {(uint8_t)(0x40 | c), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, 0};
    f[5] = (uint8_t)(sd_crc7(f, 5) << 1 | 1);
    for (int i = 0; i < 6; i++)
        x(f[i]);
    uint8_t r = 0xFF;
    for (int i = 0; i < 8 && ((r = x(0xFF)) & 0x80); i++)
        ;
    return r;
}

static void reset(void)
{
    sd_crc_init();
    memset(&sh, 0, sizeof sh);
    sdemu_init(&eng, &sh);
    cardinfo_fill(&sh, SECTORS * 2, 0, 0, 1);
    sh.sectors = SECTORS;
    sh.card = CARD_READY;
    memset(ring, 0, sizeof ring);
    head = 0;
    wa = (uint32_t)(uintptr_t)ring;
    nfifo = sn = 0;
    out_reg = idle = 0xFF;
    stalled = jam = 0;
    dmabus_init(&bus, &eng, &hal, ring, RING);
    bus.head_reg = &wa;
    bus.txf = &txf_reg;
    bus.txf_full = &fstat;
    bus.txf_full_bit = TXFULL;
    bus.xreg = &xreg;
    bus.x_ff = 1u;
    bus.x_00 = 2u;
    for (int i = 0; i < 10; i++)
        x(0xFF);
}

static void init_card(void)
{
    cmd(0, 0);
    cmd(8, 0x1AA);
    for (int i = 0; i < 4; i++)
        x(0xFF);
    for (int n = 0; n < 20 && cmd(55, 0) <= 1 && cmd(41, 1u << 30) != 0; n++)
        ;
}

static int zero(const dmabus_stats_t *s) { return !s->overruns && !s->crc_late && !s->tx_full; }

int main(void)
{
    /* 1. Normal traffic: no counter fires */
    reset();
    init_card();
    CHECK(cmd(13, 0) == 0x00, "a clean session answers");
    CHECK(zero(&bus.stats), "normal traffic: overruns %u, late %u, TX full %u", bus.stats.overruns,
          bus.stats.crc_late, bus.stats.tx_full);
    CHECK(bus.stats.lag_max < 8, "normal traffic: lag stays small (%u words)", bus.stats.lag_max);

    /* 2. Core 1 stalls for most of the ring: an overrun, counted; then the bus works again. The bytes clocked during
     * the stall look like the start of commands (0x4D: CMD13's first byte), so a bus that went on reading the stale,
     * overwritten ring instead of resyncing would take them for command frames and answer garbage. */
    reset();
    init_card();
    stalled = 1;
    for (unsigned i = 0; i < RING - 8; i++)   /* (more than three quarters of the 64-word ring) */
        x(i % 7 == 0 ? 0x4D : 0x00);
    uint32_t cmds0 = sh.stat_cmds;
    stalled = 0;
    x(0xFF);                                   /* core 1 looks again */
    CHECK(bus.stats.overruns == 1, "a stall of %u bytes is one overrun (%u)", RING - 8, bus.stats.overruns);
    CHECK(bus.stats.lag_max >= RING - 16, "lag max shows it (%u words)", bus.stats.lag_max);
    for (int i = 0; i < 8; i++)
        x(0xFF);
    CHECK(sh.stat_cmds == cmds0, "nothing stale is dispatched as a command, in the overrun's pass or after (%u)",
          (unsigned)(sh.stat_cmds - cmds0));
    CHECK(cmd(13, 0) == 0x00 && x(0xFF) == 0x00, "after the overrun the next command is answered (CMD13)");

    /* a stall short of the threshold: no overrun */
    reset();
    init_card();
    stalled = 1;
    for (unsigned i = 0; i < RING / 2; i++)
        x(0xFF);
    stalled = 0;
    x(0xFF);
    CHECK(bus.stats.overruns == 0, "a stall of half the ring is not an overrun (%u)", bus.stats.overruns);
    CHECK(cmd(13, 0) == 0x00, "and the bus carries on");

    /* 3. Core 1 stalls across a block's first CRC byte: the data response is late, counted */
    reset();
    init_card();
    CHECK(cmd(24, 5) == 0x00, "CMD24");
    x(0xFF);
    x(0xFE);
    uint8_t blk[512];
    for (int i = 0; i < 512; i++)
        blk[i] = (uint8_t)i;
    for (int i = 0; i < 512; i++)
        x(blk[i]);
    uint16_t c = sd_crc16(blk, 512);
    stalled = 1;                               /* core 1 misses the CRC bytes as they land */
    x((uint8_t)(c >> 8));
    x((uint8_t)c);
    x(0xFF);
    stalled = 0;
    x(0xFF);
    CHECK(bus.stats.crc_late >= 1, "a data response sent after its slot is counted late (%u)", bus.stats.crc_late);
    CHECK(bus.stats.overruns == 0, "(and it is not an overrun)");

    /* an on-time block: not late */
    reset();
    init_card();
    cmd(24, 6);
    x(0xFF);
    x(0xFE);
    for (int i = 0; i < 512; i++)
        x(blk[i]);
    x((uint8_t)(c >> 8));
    x((uint8_t)c);
    uint8_t resp = x(0xFF) & 0x1F;
    CHECK(resp == 0x05 && bus.stats.crc_late == 0, "an on-time block: response %02X, late %u", resp, bus.stats.crc_late);

    /* 4. The TX FIFO full when R1 is written: counted */
    reset();
    init_card();
    deselect();
    x(0xFF);
    jam = 1;                                   /* the PIO stops pulling: fill the FIFO */
    nfifo = 4;
    fstat = TXFULL;
    uint8_t f[6] = {0x40 | 13, 0, 0, 0, 0, 0};
    f[5] = (uint8_t)(sd_crc7(f, 5) << 1 | 1);
    for (int i = 0; i < 6; i++)
        x(f[i]);
    CHECK(bus.stats.tx_full >= 1, "R1 written into a full TX FIFO is counted (%u)", bus.stats.tx_full);

    printf("dmabus counters: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
