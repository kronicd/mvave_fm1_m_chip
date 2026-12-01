/* Runs on an emulated Cortex-M33 (unicorn, step_cost.py): the emulator engine as built for the RP2354 (same compiler,
 * same flags), driven by a FatFs-style FM-1 driver over the lockstep wire, with the backend on a small RAM disk.
 * step_cost.py counts the instructions inside every sdemu_step() call; the harness tags each call with what kind of
 * byte it was (g_kind) so the costs can be told apart. Freestanding: no libc, no SDK. */
#include <stddef.h>
#include <stdint.h>

#include "../../src/backend.h"
#include "../../src/cardinfo.h"
#ifdef M33_DMA
#include "../../src/dmabus.h"
#endif
#include "../../src/mic.h"
#include "../../src/sd_crc.h"
#include "../../src/sdemu.h"
#include "../../src/vendor.h"

/* --- the few libc pieces the engine and backend use ------------------------------------------------------------ */
void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}

/* --- mocks ------------------------------------------------------------------------------------------------------- */
void mic_init(void) {}
void mic_start(unsigned g) { (void)g; }
void mic_stop(void) {}
bool mic_running(void) { return true; }
void mic_poll(void) {}
unsigned mic_take(int16_t *dst, unsigned max, uint32_t *seq, bool *over)
{
    for (unsigned i = 0; i < max; i++)
        dst[i] = (int16_t)i;
    *seq = 0;
    *over = false;
    return max;
}
uint32_t mic_level(void) { return 0; }
uint32_t mic_dropped(void) { return 0; }
void board_led_mode(unsigned m) { (void)m; }

#define SECTORS 64u
static uint8_t disk[SECTORS * 512];
static bool rd(void *c, uint32_t s, uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(b, disk + s * 512, 512); return true; }
static bool wr(void *c, uint32_t s, const uint8_t *b) { (void)c; if (s >= SECTORS) return false; memcpy(disk + s * 512, b, 512); return true; }
static const blockdev_t bd = {rd, wr, 0};

/* --- what step_cost.py reads --------------------------------------------------------------------------------------- */
enum { K_IDLE = 0, K_CMDBYTE, K_CMDLAST, K_DATA_IN, K_DATA_OUT, K_OTHER, K_CRC1, K_CRC2, K_BLOCKOUT, K_MARKER, K_WTOKEN,
       K_STOP, K_N };
volatile uint32_t g_kind;          /* the kind of the step about to run */
volatile uint32_t g_done;          /* 1: the run finished */
volatile uint32_t g_fail;          /* checks failed (the driver's view: must stay 0) */
volatile uint32_t g_mark;          /* step_cost.py times the code between g_mark = 1 and g_mark = 2 */
volatile uint32_t g_late;          /* bytes late, in the harness's own budget check (unused: step_cost.py judges) */
/* bus.c's PIO registers, faked in RAM: step_cost.py adds the peripheral's extra wait states */
volatile uint32_t fake_fstat, fake_rxf, fake_txf;

static sdemu_shared_t sh;
static sdemu_t eng;
static int sel;
static unsigned bk;
static int in_data_in;              /* the host is sending a block (for tagging) */
#ifndef M33_DMA
static uint8_t pend[2] = {0xFF, 0xFF}, xr = 0xFF;

/* one byte as bus.c's loop handles it: FSTAT, the RX pop, the step (inline), FSTAT, the TX push */
static inline uint8_t bus_byte(uint8_t tx)
{
    fake_rxf = tx;
    g_mark = 1;
    uint32_t fs = fake_fstat;
    uint8_t rx = (uint8_t)fake_rxf;
    uint8_t out = sdemu_step(&eng, rx);
    if (!(fake_fstat & 0x100u) || fs)
        fake_txf = (uint32_t)out << 24;
    else
        sdemu_unsend(&eng, out);
    g_mark = 2;
    return out;
}

static uint8_t x(uint8_t tx)
{
    if (++bk >= 16) {
        bk = 0;
        backend_service(&sh, &bd);
    }
    if (!sel)
        return 0xFF;
    /* tag the step: a command's bytes, its last (CRC) byte, a data block coming in, data going out, idle */
    if (eng.in == 1 /*IN_CMD*/)
        g_kind = eng.ncmd == 5 ? K_CMDLAST : K_CMDBYTE;
    else if (in_data_in)
        g_kind = K_DATA_IN;
    else if (eng.out == 1 /*OUT_DATA*/)
        g_kind = K_DATA_OUT;
    else if ((tx & 0xC0u) == 0x40u)
        g_kind = K_CMDBYTE;
    else
        g_kind = K_IDLE;
    uint8_t r = pend[0];
    pend[0] = pend[1];
    pend[1] = bus_byte(tx);
    return r;
}
static void cs(int on)
{
    if (on == sel)
        return;
    sel = on;
    if (on) {
        pend[0] = pend[1] = xr;
    } else {
        sdemu_deselect(&eng);
        xr = sdemu_idle_byte(&eng);
    }
}

#else

/* --- the DMA bus path (M33_DMA): dmabus.c, core 1's per-command, per-block logic, behind the same model of the
 * hardware as tests/compat/emu_wire.c: an RX ring, a 4-deep TX FIFO, a TX stream, the idle byte in X. The service
 * call (the code between the g_mark stores) runs after EVERY byte: the worst case, as when core 1 watches the ring
 * byte by byte (a write block coming in, CMD18 streaming). step_cost.py --dma judges the calls by kind. */
static uint32_t ring[1024] __attribute__((aligned(4096)));
static uint32_t rhead;
static volatile uint32_t wa_reg;   /* the RX channel's WRITE_ADDR: where the next word lands */
static volatile uint32_t txf_reg;  /* the PIO TX FIFO register: a write to it is a FIFO entry (take_txf) */
volatile uint32_t xreg;            /* the PIO's SMx_INSTR: a write sets X, the idle byte (step_cost.py times it) */
static uint32_t txf_seen;          /* txf_writes taken so far */
volatile uint32_t txf_writes;      /* step_cost.py counts the stores to txf_reg here (a value 0 is a write too) */
static uint8_t fifo[4];
static unsigned nfifo;
static const uint32_t *sp;
static unsigned sn;
static uint8_t out_reg = 0xFF, idle_x = 0xFF;
static int marked;
static dmabus_t bus;
#ifndef BURST
#define BURST 1
#endif
static unsigned burst_n;
volatile uint32_t g_burst = BURST;   /* step_cost.py reads it */

static void take_txf(void)                     /* a CPU write to the TX FIFO register is a FIFO entry, at once */
{
    if (xreg) {
        idle_x = xreg == 1u ? 0xFF : 0x00;
        xreg = 0;
    }
    if (txf_writes != txf_seen) {                /* (one write per call at most: the data response, or an R1) */
        txf_seen = txf_writes;
        if (nfifo < 4)
            fifo[nfifo++] = (uint8_t)(txf_reg >> 24);
    }
}

static void stream_fill(void)
{
    take_txf();
    while (sn && nfifo < 4) {
        fifo[nfifo++] = (uint8_t)(*sp++ >> 24);
        sn--;
    }
}
static uint32_t h_head(void *c) { (void)c; return rhead; }
static void h_push(void *c, uint8_t b) { (void)c; g_mark = 3; if (nfifo < 4) fifo[nfifo++] = b; }   /* (3: queued) */
static void h_stream(void *c, unsigned n)
{
    (void)c;
    g_mark = 3;                              /* the reply is queued: the deadline is met from here on */
    if (n > 8)
        g_kind = K_BLOCKOUT;                 /* a block: this call is the per-block cost */
    sp = bus.txw;
    sn = n;
    stream_fill();
}
static bool h_busy(void *c) { (void)c; return sn != 0; }
static void h_cut(void *c) { (void)c; sn = 0; }
static void h_idle(void *c, uint8_t v) { (void)c; g_mark = 3; idle_x = v; }   /* (busy's start: queued too) */
static const dmabus_hal_t hal = {0, h_head, h_push, h_stream, h_busy, h_cut, h_idle};

static void tag(uint8_t tx)
{
    if (bus.st == 0 /* S_CMD */) {
        if (bus.ncmd == 5)
            g_kind = K_CMDLAST;
        else if (bus.ncmd > 0 || (tx & 0xC0u) == 0x40u)
            g_kind = K_CMDBYTE;
        else if (bus.streaming)
            g_kind = K_DATA_OUT;
        else
            g_kind = K_IDLE;
    } else if (bus.st == 2 /* S_WBLK */) {
        g_kind = bus.bn < 512 ? K_DATA_IN : bus.bn == 512 ? K_CRC1 : K_CRC2;
    } else {                                         /* S_WTOK */
        g_kind = tx == 0xFF ? K_IDLE : tx == 0xFD ? K_STOP : (tx == 0xFE || tx == 0xFC) ? K_WTOKEN : K_OTHER;
    }
}

static uint8_t x(uint8_t tx)
{
    if (++bk >= 16) {
        bk = 0;
        backend_service(&sh, &bd);
    }
    if (!sel) {
        if (!marked && rhead) {                     /* the PIO saw CS low as a bit began: the marker */
            ring[rhead++ & 1023u] = 0x100u;
            wa_reg = (uint32_t)(uintptr_t)&ring[rhead & 1023u];
            marked = 1;
            g_kind = K_MARKER;
            g_mark = 1;
            dmabus_service(&bus);
            g_mark = 2;
            take_txf();
        }
        return 0xFF;
    }
    tag(tx);
    uint8_t out = out_reg;
    ring[rhead++ & 1023u] = tx;
    wa_reg = (uint32_t)(uintptr_t)&ring[rhead & 1023u];
    marked = 0;
    out_reg = nfifo ? fifo[0] : idle_x;
    if (nfifo) {
        for (unsigned i = 1; i < nfifo; i++)
            fifo[i - 1] = fifo[i];
        nfifo--;
        stream_fill();
    }
    /* In a block's data core 1 is behind by a few bytes and takes them together (it spins on the ring): the data in
     * is serviced every BURST bytes, so one call's cost / BURST is the cost per byte that keeps up. Every other byte,
     * and the block's CRC bytes (which carry the deadlines), is serviced on its own. */
    if (g_kind == K_DATA_IN && bus.bn + 1u < 512u && ++burst_n < BURST)
        return out;
    burst_n = 0;
    g_mark = 1;
    dmabus_poll(&bus);
    g_mark = 2;
    take_txf();
    return out;
}

static void cs(int on)
{
    if (on == sel)
        return;
    sel = on;
    if (on && marked) {                              /* the PIO realigned: TX FIFO dropped, X for the first bytes */
        nfifo = 0;
        out_reg = idle_x;
    }
}

#endif

static uint8_t cmd(uint8_t c, uint32_t a)
{
    cs(0);
    x(0xFF);
    cs(1);
    for (int i = 0; i < 1000 && x(0xFF) != 0xFF; i++)
        ;
    uint8_t f[6] = {(uint8_t)(0x40 | c), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, 0};
    f[5] = (uint8_t)(sd_crc7(f, 5) << 1 | 1);
    for (int i = 0; i < 6; i++)
        x(f[i]);
    uint8_t r = 0xFF;
    for (int i = 0; i < 10 && ((r = x(0xFF)) & 0x80); i++)
        ;
    return r;
}

static int rx_block(uint8_t *p, unsigned n)
{
    uint8_t t;
    unsigned w = 100000;
    while ((t = x(0xFF)) == 0xFF && --w)
        ;
    if (t != 0xFE)
        return 0;
    for (unsigned i = 0; i < n; i++)
        p[i] = x(0xFF);
    uint16_t c = (uint16_t)(x(0xFF) << 8);
    c |= x(0xFF);
    return c == sd_crc16(p, n);
}

static uint8_t tx_block(const uint8_t *p, uint8_t token)
{
    for (int i = 0; i < 100000 && x(0xFF) != 0xFF; i++)
        ;
    x(token);
    in_data_in = 1;
    for (int i = 0; i < 512; i++)
        x(p[i]);
    uint16_t c = sd_crc16(p, 512);
    x((uint8_t)(c >> 8));
    x((uint8_t)c);
    in_data_in = 0;
    uint8_t r = x(0xFF) & 0x1F;
    for (int i = 0; i < 100000 && x(0xFF) != 0xFF; i++)
        ;
    return r;
}

static uint8_t buf[512 * 3];

int main(void)
{
    sd_crc_init();
    for (unsigned i = 0; i < sizeof disk; i++)
        disk[i] = (uint8_t)(i * 7 + (i >> 9));
    sdemu_init(&eng, &sh);
#ifdef M33_DMA
    dmabus_init(&bus, &eng, &hal, ring, 1024);
    wa_reg = (uint32_t)(uintptr_t)ring;
    bus.head_reg = &wa_reg;
    bus.txf = &txf_reg;
    bus.xreg = &xreg;
    bus.x_ff = 1u;
    bus.x_00 = 2u;
#endif
    cardinfo_fill(&sh, SECTORS * 1024u, 0, 0, 1);   /* (size: the CSD rounds to 512 KiB) */
    sh.sectors = SECTORS;
    sh.card = CARD_READY;

    cs(0);
    for (int i = 0; i < 10; i++)
        x(0xFF);
    g_fail += cmd(0, 0) != 1;
    g_fail += cmd(8, 0x1AA) != 1;
    for (int i = 0; i < 4; i++)
        x(0xFF);
    while (cmd(55, 0) <= 1 && cmd(41, 1u << 30) != 0)
        ;
    g_fail += cmd(58, 0) != 0;
    for (int i = 0; i < 4; i++)
        x(0xFF);
    g_fail += cmd(59, 1) != 0;
    g_fail += !(cmd(9, 0) == 0 && rx_block(buf, 16));
    g_fail += !(cmd(10, 0) == 0 && rx_block(buf, 16));
    g_fail += !(cmd(6, 0x00FFFFF1u) == 0 && rx_block(buf, 64));
    for (uint32_t s = 0; s < 4; s++)
        g_fail += !(cmd(17, s) == 0 && rx_block(buf, 512));
    g_fail += cmd(18, 10) != 0;
    for (int k = 0; k < 3; k++)
        g_fail += !rx_block(buf + 512 * k, 512);
    g_fail += cmd(12, 0) & 0x7E;
    for (int k = 0; k < 512; k++)
        buf[k] = (uint8_t)(k ^ 0x5A);
    g_fail += cmd(24, 20) != 0;
    g_fail += tx_block(buf, 0xFE) != 0x05;
    g_fail += cmd(25, 30) != 0;
    for (int k = 0; k < 2; k++)
        g_fail += tx_block(buf, 0xFC) != 0x05;
    x(0xFD);
    for (int i = 0; i < 100000 && x(0xFF) != 0xFF; i++)
        ;
    g_fail += cmd(13, 0) != 0;
    x(0xFF);
    g_fail += !(cmd(56, 0x101) == 0 && rx_block(buf, 512));
    cs(0);
    g_done = 1;
    for (;;)
        ;
}

/* the reset handler: a stack, then main */
__attribute__((naked, section(".text._start"))) void _start(void)
{
    __asm volatile("ldr r0, =0x200FFF00\n mov sp, r0\n bl main\n b .\n");
}
