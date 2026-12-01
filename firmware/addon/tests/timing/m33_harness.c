/* Runs on an emulated Cortex-M33 (unicorn, step_cost.py): the emulator engine as built for the RP2354 (same compiler,
 * same flags), driven by a FatFs-style FM-1 driver over the lockstep wire, with the backend on a small RAM disk.
 * step_cost.py counts the instructions inside every sdemu_step() call; the harness tags each call with what kind of
 * byte it was (g_kind) so the costs can be told apart. Freestanding: no libc, no SDK. */
#include <stddef.h>
#include <stdint.h>

#include "../../src/backend.h"
#include "../../src/cardinfo.h"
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
enum { K_IDLE = 0, K_CMDBYTE, K_CMDLAST, K_DATA_IN, K_DATA_OUT, K_OTHER, K_N };
volatile uint32_t g_kind;          /* the kind of the step about to run */
volatile uint32_t g_done;          /* 1: the run finished */
volatile uint32_t g_fail;          /* checks failed (the driver's view: must stay 0) */
volatile uint32_t g_mark;          /* step_cost.py times the code between g_mark = 1 and g_mark = 2 */
volatile uint32_t g_late;          /* bytes late, in the harness's own budget check (unused: step_cost.py judges) */
/* bus.c's PIO registers, faked in RAM: step_cost.py adds the peripheral's extra wait states */
volatile uint32_t fake_fstat, fake_rxf, fake_txf;

static sdemu_shared_t sh;
static sdemu_t eng;
static uint8_t pend[2] = {0xFF, 0xFF}, xr = 0xFF;
static int sel;
static unsigned bk;
static int in_data_in;              /* the host is sending a block (for tagging) */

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
