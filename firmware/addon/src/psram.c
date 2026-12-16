/* The APS6404L on QMI window 1. The register sequence follows the approach of Pimoroni's pimoroni-pico psram_display /
 * SparkFun's sparkfun-pico psram setup and the MicroPython rp2 port (direct mode: leave QPI, reset, read the ID, enter
 * QPI; then M1's formats and timing, and XIP_CTRL.WRITABLE_M1), written again here against the APS6404L-3SQR datasheet
 * (docs/parts/APS6404L-3SQR_datasheet.txt) and the RP2350 datasheet's QMI chapter. */
#include "psram.h"

#ifdef PSRAM_HOST_TEST
#include "psram_host.h"
#else
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/regs/qmi.h"
#include "hardware/regs/xip.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/xip_ctrl.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "hardware/xip_cache.h"
#include "pico/platform.h"
#include "pins.h"

#define PSRAM_TX(v) (qmi_hw->direct_tx = (v))
#define PSRAM_RX() (qmi_hw->direct_rx)
#define PSRAM_TX_WAIT() while (!(qmi_hw->direct_csr & QMI_DIRECT_CSR_TXEMPTY_BITS)) ;
#define PSRAM_RAM_FN(x) __no_inline_not_in_flash_func(x)
#define PSRAM_WAIT_POWER_UP() while (time_us_64() < 150u) tight_loop_contents()   /* tPU >= 150 us after power up */
#define PSRAM_SYS_HZ() clock_get_hz(clk_sys)
#define PSRAM_CACHED() ((uint8_t *)PSRAM_BASE)
#define PSRAM_UNCACHED() ((uint8_t *)PSRAM_BASE_UNCACHED)
#define PSRAM_CACHE_CLEAN() xip_cache_clean_all()
#define PSRAM_CACHE_INVALIDATE() xip_cache_invalidate_all()
#define PSRAM_NOW_US() time_us_64()
#endif

#ifndef PSRAM_CS_TRACE
#define PSRAM_CS_TRACE(on) ((void)0)
#endif

#if !defined(RASPBERRYPI_PICO2) || defined(PSRAM_HOST_TEST)

#define DIRECT_MAX_HZ 15000000u            /* direct mode (the probe): at most 15 MHz. The ID read keeps CE# low for 7
                                            * bytes, and the APS6404L allows tCEM 8 us (standard grade; 4 us extended):
                                            * at 5 MHz (the old fixed divider of 30) it took 11.2 us (issue #2). 15 MHz
                                            * is 3.7 us on the wire, well inside, and far below its 84-133 MHz */
#define QUAD_READ 0xEBu                    /* fast quad read: 6 wait cycles */
#define QUAD_WRITE 0x38u
#define M1_PAGE_1K QMI_M1_TIMING_PAGEBREAK_VALUE_1024

static uint32_t size_bytes, clk_hz_now;
static size_t arena_used;

psram_timing_t psram_timing(uint32_t sys_hz)
{
    psram_timing_t t;
    t.divisor = (sys_hz + PSRAM_MAX_HZ - 1u) / PSRAM_MAX_HZ;
    if (t.divisor < 1u)
        t.divisor = 1u;
    if (t.divisor == 1u && sys_hz > 100000000u)
        t.divisor = 2u;                    /* (a divisor of 1 above 100 MHz leaves the read data no margin: Pimoroni, SparkFun) */
    if (t.divisor > 255u)
        t.divisor = 255u;
    t.hz = sys_hz / t.divisor;
    t.rxdelay = t.divisor + (t.hz > 100000000u ? 1u : 0u);   /* the sampling point, in HALF sys clocks (RP2350 datasheet 12.14.3.1): divisor 2 gives 1 sys clock, half a
                                                                 * PSRAM clock; +1 (half a sys clock more) above 100 MHz. The value is the one
                                                                 * known to work (Pimoroni's, SparkFun's); check it on the board */
    if (t.rxdelay > 7u)
        t.rxdelay = 7u;
    uint64_t ms = (uint64_t)sys_hz * PSRAM_TCEM_NS / 64u / 1000000000u;   /* units of 64 sys clocks, rounded down: CE# low <= tCEM */
    t.max_select = ms < 1u ? 1u : ms > 63u ? 63u : (uint32_t)ms;
    uint32_t cph = (uint32_t)(((uint64_t)sys_hz * PSRAM_TCPH_NS + 999999999u) / 1000000000u);   /* tCPH in sys clocks, rounded up */
    uint32_t half = (t.divisor + 1u) / 2u;                                  /* what the QMI adds by itself */
    t.min_deselect = cph > half ? cph - half : 0u;
    if (t.min_deselect > 31u)
        t.min_deselect = 31u;
    return t;
}

uint32_t psram_direct_clkdiv(uint32_t sys_hz)
{
    uint32_t d = (sys_hz + DIRECT_MAX_HZ - 1u) / DIRECT_MAX_HZ;     /* (rounded up: never above DIRECT_MAX_HZ) */
    if (d < 2u)
        d = 2u;
    return d > 255u ? 255u : d;           /* (DIRECT_CSR.CLKDIV is 8 bits) */
}

static inline __attribute__((always_inline)) void direct_wait(void)
{
    while (qmi_hw->direct_csr & QMI_DIRECT_CSR_BUSY_BITS)
        ;
}

static inline __attribute__((always_inline)) void cs1(bool on)
{
    PSRAM_CS_TRACE(on);
    if (on)
        qmi_hw->direct_csr |= QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
    else
        qmi_hw->direct_csr &= ~QMI_DIRECT_CSR_ASSERT_CS1N_BITS;
}

/* one byte in plain SPI (one wire), what came back */
static inline __attribute__((always_inline)) uint32_t sbyte(uint32_t tx)
{
    PSRAM_TX_WAIT();
    PSRAM_TX(tx);
    direct_wait();
    return PSRAM_RX() & 0xFFu;
}

/* one byte on four wires (outputs enabled) */
static inline __attribute__((always_inline)) void qbyte(uint32_t tx)
{
    PSRAM_TX_WAIT();
    PSRAM_TX(QMI_DIRECT_TX_OE_BITS | (QMI_DIRECT_TX_IWIDTH_VALUE_Q << QMI_DIRECT_TX_IWIDTH_LSB) | tx);
    direct_wait();
    (void)PSRAM_RX();
}

/* With XIP live, the QMI can't be in direct mode while flash code runs: this runs from RAM with interrupts off (the
 * other core isn't started yet). Leaves QPI mode in case a reset left the chip in it, resets it, reads the ID, and
 * enters QPI (35h) only if it is the APS6404L. Returns MF << 8 | KGD. */
static uint32_t PSRAM_RAM_FN(probe)(uint32_t clkdiv)
{
    uint32_t irq = save_and_disable_interrupts();
    qmi_hw->direct_csr = clkdiv << QMI_DIRECT_CSR_CLKDIV_LSB | QMI_DIRECT_CSR_EN_BITS;   /* (worked out before: this
                                                                                         * runs from RAM, no flash calls) */
    direct_wait();                         /* (the last XIP transfer's cooldown) */
    cs1(true);
    qbyte(0xF5u);                          /* exit quad mode (a SPI-mode chip takes it as a short, ignored command) */
    cs1(false);
    cs1(true);
    (void)sbyte(0x66u);                    /* reset enable */
    cs1(false);
    cs1(true);
    (void)sbyte(0x99u);                    /* reset (tRST 50 ns: the gap before the next CE# is more) */
    cs1(false);
    cs1(true);
    uint32_t mf = 0, kgd = 0;
    for (unsigned i = 0; i < 7; i++) {     /* 9Fh, 3 address bytes, then MF, KGD, EID */
        uint32_t b = sbyte(i == 0 ? 0x9Fu : 0xFFu);
        if (i == 4)
            mf = b;
        else if (i == 5)
            kgd = b;
    }
    cs1(false);
    if (mf == PSRAM_MF_ID && kgd == PSRAM_KGD) {
        cs1(true);
        (void)sbyte(0x35u);                /* enter quad mode */
        cs1(false);
    }
    qmi_hw->direct_csr = 0;                /* direct mode off: XIP is back */
    restore_interrupts(irq);
    return mf << 8 | kgd;
}

static void apply_timing(void)
{
    psram_timing_t t = psram_timing(PSRAM_SYS_HZ());
    qmi_hw->m[1].timing = 1u << QMI_M1_TIMING_COOLDOWN_LSB | M1_PAGE_1K << QMI_M1_TIMING_PAGEBREAK_LSB |
                          t.max_select << QMI_M1_TIMING_MAX_SELECT_LSB | t.min_deselect << QMI_M1_TIMING_MIN_DESELECT_LSB |
                          t.rxdelay << QMI_M1_TIMING_RXDELAY_LSB | t.divisor << QMI_M1_TIMING_CLKDIV_LSB;
    clk_hz_now = t.hz;
}

bool psram_init(void)
{
    size_bytes = 0;
    clk_hz_now = 0;
    arena_used = 0;
    gpio_set_function(PIN_PSRAM_CS, GPIO_FUNC_XIP_CS1);
    PSRAM_WAIT_POWER_UP();
    uint32_t id = probe(psram_direct_clkdiv(PSRAM_SYS_HZ()));
    if (id != ((uint32_t)PSRAM_MF_ID << 8 | PSRAM_KGD)) {
        gpio_set_function(PIN_PSRAM_CS, GPIO_FUNC_NULL);   /* nothing (or something else) there: CS1 stays unconfigured; R60 holds it high */
        return false;
    }
    apply_timing();
    /* quad reads: EBh, then the address on four wires, 6 wait cycles (24 bits), data on four wires. The command is
     * sent on four wires too: the chip is in QPI mode now. */
    qmi_hw->m[1].rfmt = QMI_M1_RFMT_PREFIX_WIDTH_VALUE_Q << QMI_M1_RFMT_PREFIX_WIDTH_LSB |
                        QMI_M1_RFMT_ADDR_WIDTH_VALUE_Q << QMI_M1_RFMT_ADDR_WIDTH_LSB |
                        QMI_M1_RFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M1_RFMT_SUFFIX_WIDTH_LSB |
                        QMI_M1_RFMT_DUMMY_WIDTH_VALUE_Q << QMI_M1_RFMT_DUMMY_WIDTH_LSB |
                        QMI_M1_RFMT_DATA_WIDTH_VALUE_Q << QMI_M1_RFMT_DATA_WIDTH_LSB |
                        QMI_M1_RFMT_PREFIX_LEN_VALUE_8 << QMI_M1_RFMT_PREFIX_LEN_LSB |
                        QMI_M1_RFMT_DUMMY_LEN_VALUE_24 << QMI_M1_RFMT_DUMMY_LEN_LSB;
    qmi_hw->m[1].rcmd = QUAD_READ << QMI_M1_RCMD_PREFIX_LSB;
    /* quad writes: 38h, the address and data on four wires, no wait cycles */
    qmi_hw->m[1].wfmt = QMI_M1_WFMT_PREFIX_WIDTH_VALUE_Q << QMI_M1_WFMT_PREFIX_WIDTH_LSB |
                        QMI_M1_WFMT_ADDR_WIDTH_VALUE_Q << QMI_M1_WFMT_ADDR_WIDTH_LSB |
                        QMI_M1_WFMT_SUFFIX_WIDTH_VALUE_Q << QMI_M1_WFMT_SUFFIX_WIDTH_LSB |
                        QMI_M1_WFMT_DUMMY_WIDTH_VALUE_Q << QMI_M1_WFMT_DUMMY_WIDTH_LSB |
                        QMI_M1_WFMT_DATA_WIDTH_VALUE_Q << QMI_M1_WFMT_DATA_WIDTH_LSB |
                        QMI_M1_WFMT_PREFIX_LEN_VALUE_8 << QMI_M1_WFMT_PREFIX_LEN_LSB;
    qmi_hw->m[1].wcmd = QUAD_WRITE << QMI_M1_WCMD_PREFIX_LSB;
    xip_ctrl_hw->ctrl |= XIP_CTRL_WRITABLE_M1_BITS;
    size_bytes = PSRAM_BYTES;
    return true;
}

void psram_clock_changed(void)
{
    if (size_bytes)
        apply_timing();
}

uint32_t psram_size(void) { return size_bytes; }
uint32_t psram_hz(void) { return clk_hz_now; }
void psram_cache_clean(void) { PSRAM_CACHE_CLEAN(); }

/* ---- the arena -------------------------------------------------------------------------------------------------- */
void *psram_alloc(size_t bytes, size_t align)
{
    if (!size_bytes || bytes == 0)
        return 0;
    if (align < 1u)
        align = 1u;
    size_t off = (arena_used + align - 1u) / align * align;
    if (off > size_bytes || bytes > size_bytes - off)
        return 0;
    arena_used = off + bytes;
    return PSRAM_CACHED() + off;
}

void psram_reset(void) { arena_used = 0; }
size_t psram_used(void) { return arena_used; }
size_t psram_available(void) { return size_bytes - arena_used; }
/* the last allocations given back (a mark taken from psram_used earlier); a mark above what is used does nothing */
void psram_trim(size_t used)
{
    if (used < arena_used)
        arena_used = used;
}
void *psram_at(uint32_t off) { return size_bytes && off < size_bytes ? PSRAM_CACHED() + off : 0; }
uint32_t psram_off(const void *p) { return (uint32_t)((const uint8_t *)p - (const uint8_t *)PSRAM_CACHED()); }

/* ---- the self-test ---------------------------------------------------------------------------------------------- */
enum { T_WRITE_UC, T_VERIFY_UC, T_WRITE_C, T_VERIFY_AFTER_CLEAN, T_BYTES_WRITE, T_BYTES_VERIFY_C, T_DONE };
#define BYTE_SAMPLES 4096u

static uint32_t word(uint32_t i) { return i * 0x9E3779B1u ^ 0xA5A5A5A5u; }
static uint32_t sample_off(uint32_t k) { return (k * 131071u + 5u) % size_bytes; }

bool psram_test_begin(psram_test_t *t)
{
    t->phase = T_WRITE_UC;
    t->pos = 0;
    t->errors = 0;
    t->first_bad = 0;
    t->expect = t->got = 0;
    t->t_us = 0;
    t->done = true;
    if (!size_bytes || arena_used)
        return false;                      /* (nothing to test, or the arena is someone's) */
    arena_used = size_bytes;               /* the whole window the test's while it runs: a LOAD or a recording posted
                                            * meanwhile finds no room, a MEM op no range, instead of being overwritten */
    t->done = false;
    return true;
}

static void bad(psram_test_t *t, uint32_t off, uint32_t expect, uint32_t got)
{
    if (!t->errors++) {
        t->first_bad = off;
        t->expect = expect;
        t->got = got;
    }
}

bool psram_test_step(psram_test_t *t, uint32_t budget)
{
    if (t->done)
        return true;
    uint64_t t0 = PSRAM_NOW_US();
    volatile uint32_t *uc = (volatile uint32_t *)PSRAM_UNCACHED();
    volatile uint32_t *c = (volatile uint32_t *)PSRAM_CACHED();
    uint32_t words = size_bytes / 4u;
    while (budget && !t->done) {
        uint32_t i = t->pos / 4u;
        switch (t->phase) {
        case T_WRITE_UC:
        case T_VERIFY_UC:
        case T_WRITE_C:
        case T_VERIFY_AFTER_CLEAN: {
            uint32_t n = words - i;
            if (n > budget / 4u + 1u)
                n = budget / 4u + 1u;
            for (uint32_t k = 0; k < n; k++, i++) {
                uint32_t w = word(i);
                if (t->phase == T_WRITE_UC) {
                    uc[i] = w;
                } else if (t->phase == T_VERIFY_UC) {
                    uint32_t g = uc[i];
                    if (g != w)
                        bad(t, i * 4u, w, g);
                } else if (t->phase == T_WRITE_C) {
                    c[i] = ~w;
                } else {
                    uint32_t g = uc[i];
                    if (g != ~w)
                        bad(t, i * 4u, ~w, g);
                }
            }
            t->pos = i * 4u;
            budget = budget > n * 4u ? budget - n * 4u : 0u;
            if (i >= words) {
                if (t->phase == T_WRITE_C)
                    PSRAM_CACHE_CLEAN();   /* the cached writes must reach the chip */
                t->phase++;
                t->pos = 0;
            }
            break;
        }
        case T_BYTES_WRITE:
        case T_BYTES_VERIFY_C: {
            volatile uint8_t *u8 = (volatile uint8_t *)PSRAM_UNCACHED();
            volatile uint8_t *c8 = (volatile uint8_t *)PSRAM_CACHED();
            uint32_t k = t->pos;
            uint32_t n = BYTE_SAMPLES - k;
            if (n > budget)
                n = budget;
            for (uint32_t j = 0; j < n; j++, k++) {
                uint32_t off = sample_off(k);
                uint8_t v = (uint8_t)(k * 13u + 7u);
                if (t->phase == T_BYTES_WRITE) {
                    u8[off] = v;
                } else {
                    uint8_t g = c8[off];   /* (the cache was invalidated after the byte writes) */
                    if (g != v)
                        bad(t, off, v, g);
                }
            }
            t->pos = k;
            budget -= n;
            if (k >= BYTE_SAMPLES) {
                if (t->phase == T_BYTES_WRITE)
                    PSRAM_CACHE_INVALIDATE();
                t->phase++;
                t->pos = 0;
            }
            break;
        }
        default:
            t->done = true;
            break;
        }
        if (t->phase >= T_DONE)
            t->done = true;
    }
    if (t->done)
        arena_used = 0;                    /* (the window given back, empty, as the test found it) */
    t->t_us += PSRAM_NOW_US() - t0;
    return t->done;
}

#else  /* a Pico 2: no PSRAM */

psram_timing_t psram_timing(uint32_t sys_hz)
{
    psram_timing_t t = {1, sys_hz, 0, 0, 0};
    return t;
}
bool psram_init(void) { return false; }
uint32_t psram_size(void) { return 0; }
uint32_t psram_hz(void) { return 0; }
void psram_clock_changed(void) {}
void psram_cache_clean(void) {}
void *psram_alloc(size_t bytes, size_t align) { (void)bytes; (void)align; return 0; }
void psram_reset(void) {}
size_t psram_used(void) { return 0; }
size_t psram_available(void) { return 0; }
void psram_trim(size_t used) { (void)used; }
void *psram_at(uint32_t off) { (void)off; return 0; }
uint32_t psram_off(const void *p) { (void)p; return 0; }
bool psram_test_begin(psram_test_t *t) { t->phase = 0; t->pos = t->errors = 0; t->first_bad = t->expect = t->got = 0; t->t_us = 0; t->done = true; return false; }
bool psram_test_step(psram_test_t *t, uint32_t budget_bytes) { (void)budget_bytes; return t->done; }

#endif
