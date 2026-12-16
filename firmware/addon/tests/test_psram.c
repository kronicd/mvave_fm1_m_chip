/* psram.c's QMI sequence against plain-memory registers and a model of the APS6404L: the command bytes in order, the
 * timing for 150 MHz and across other clocks (the datasheet's limits), a chip that isn't there or isn't that one, the
 * arena, and the self-test in slices. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psram_host.h"
#include "../src/psram.h"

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

qmi_hw_t host_qmi;
xip_ctrl_hw_t host_xip;
unsigned host_gpio_func[48];
uint32_t host_sys_hz = 150000000u;
uint8_t *host_window;
unsigned host_power_up_waits, host_cache_cleans, host_cache_invalidates, host_irq_depth, host_irq_saves;

/* ---- the chip ---- */
typedef struct {
    uint8_t cmd;
    bool quad;                             /* sent on four wires */
    unsigned nbytes;
    unsigned clkdiv;                       /* the direct clock divider it ran at */
} txn_t;
static txn_t txns[32];
static unsigned ntxn;
static bool in_txn;
static bool chip_present, chip_qpi;        /* a chip, and whether it starts in (or is put in) QPI mode */
static uint8_t chip_mf, chip_kgd;
static unsigned spi_cmd_in_qpi, tx_outside_direct;
static unsigned rx_next;

void host_cs(bool on)
{
    if (on && !in_txn && ntxn < 32) {
        txns[ntxn].nbytes = 0;
        txns[ntxn].clkdiv = (host_qmi.direct_csr & QMI_DIRECT_CSR_CLKDIV_BITS) >> QMI_DIRECT_CSR_CLKDIV_LSB;
        ntxn++;
    }
    in_txn = on;
    if (!on)
        return;
}

void host_tx(uint32_t v)
{
    if (!(host_qmi.direct_csr & QMI_DIRECT_CSR_EN_BITS))
        tx_outside_direct++;
    txn_t *t = &txns[ntxn - 1];
    bool quad = (v & QMI_DIRECT_TX_OE_BITS) && ((v >> QMI_DIRECT_TX_IWIDTH_LSB & 3u) == QMI_DIRECT_TX_IWIDTH_VALUE_Q);
    if (t->nbytes == 0) {
        t->cmd = (uint8_t)v;
        t->quad = quad;
        if (!quad && chip_qpi)
            spi_cmd_in_qpi++;              /* the chip would ignore it */
        if (chip_present) {
            if (quad && (uint8_t)v == 0xF5u)
                chip_qpi = false;
            if (!quad && (uint8_t)v == 0x35u && !chip_qpi)
                chip_qpi = true;
        }
    }
    rx_next = 0xFF;
    if (chip_present && !chip_qpi && t->cmd == 0x9Fu && !t->quad) {
        if (t->nbytes == 4)
            rx_next = chip_mf;
        else if (t->nbytes == 5)
            rx_next = chip_kgd;
        else if (t->nbytes == 6)
            rx_next = 0x52;                /* EID */
    }
    t->nbytes++;
}

uint32_t host_rx(void) { return rx_next; }

static void reset(void)
{
    memset(&host_qmi, 0, sizeof host_qmi);
    memset(&host_xip, 0, sizeof host_xip);
    memset(host_gpio_func, 0, sizeof host_gpio_func);
    host_qmi.direct_csr = QMI_DIRECT_CSR_TXEMPTY_BITS;
    ntxn = 0;
    in_txn = false;
    chip_present = true;
    chip_qpi = false;
    chip_mf = PSRAM_MF_ID;
    chip_kgd = PSRAM_KGD;
    spi_cmd_in_qpi = tx_outside_direct = 0;
    host_sys_hz = 150000000u;
    host_power_up_waits = host_cache_cleans = host_cache_invalidates = host_irq_depth = host_irq_saves = 0;
    psram_reset();
}

#define FIELD(reg, name) (((reg) & name##_BITS) >> name##_LSB)

int main(void)
{
    host_window = malloc(PSRAM_BYTES);
    if (!host_window)
        return 1;

    /* 1. the timing for 150 MHz: divisor 2 (75 MHz), tCEM 8 us -> 18 x 64 clocks (7.68 us), tCPH 18 ns -> 3 clocks less the divisor's own 1 */
    {
        psram_timing_t t = psram_timing(150000000u);
        CHECK(t.divisor == 2 && t.hz == 75000000u, "divisor %u hz %u", t.divisor, t.hz);
        CHECK(t.rxdelay == 2, "rxdelay %u", t.rxdelay);
        CHECK(t.max_select == 18, "max_select %u", t.max_select);
        CHECK(t.min_deselect == 2, "min_deselect %u", t.min_deselect);
        /* and for any clock from 20 to 300 MHz: the datasheet's limits hold */
        for (uint32_t f = 20000000u; f <= 300000000u; f += 1000000u) {
            t = psram_timing(f);
            double period_ns = 1e9 / f;
            CHECK(t.hz <= PSRAM_MAX_HZ, "%u Hz: PSRAM at %u Hz", f, t.hz);
            CHECK(t.divisor >= 1 && t.divisor <= 255 && t.rxdelay <= 7 && t.max_select >= 1 && t.max_select <= 63 && t.min_deselect <= 31,
                  "%u Hz: fields in range", f);
            CHECK(t.max_select * 64.0 * period_ns <= PSRAM_TCEM_NS + 0.5, "%u Hz: CE# low <= tCEM (%.0f ns)", f, t.max_select * 64.0 * period_ns);
            CHECK((t.min_deselect + (t.divisor + 1) / 2) * period_ns >= PSRAM_TCPH_NS - 0.01, "%u Hz: CE# high >= tCPH", f);
            if (fails > 20)
                break;
        }
    }

    /* 2. the chip is there: leave QPI, reset, ID, QPI; then the window */
    reset();
    {
        bool ok = psram_init();
        CHECK(ok && psram_size() == PSRAM_BYTES && psram_hz() == 75000000u, "init: %d size %u hz %u", ok, psram_size(), psram_hz());
        CHECK(host_gpio_func[8] == GPIO_FUNC_XIP_CS1, "GPIO8 is XIP_CS1 (%u)", host_gpio_func[8]);
        CHECK(host_power_up_waits == 1, "waited for tPU");
        CHECK(ntxn == 5, "%u transactions", ntxn);
        CHECK(txns[0].cmd == 0xF5 && txns[0].quad && txns[0].nbytes == 1, "F5h on four wires first");
        CHECK(txns[1].cmd == 0x66 && !txns[1].quad && txns[1].nbytes == 1, "66h");
        CHECK(txns[2].cmd == 0x99 && !txns[2].quad && txns[2].nbytes == 1, "99h");
        CHECK(txns[3].cmd == 0x9F && !txns[3].quad && txns[3].nbytes == 7, "9Fh and 6 more bytes");
        /* the ID read's CE# low time against the APS6404L's tCEM (8 us standard grade, 4 us extended; issue #2): the
         * wire time of its 7 SPI bytes at the direct clock (sys / clkdiv). (At the old fixed 5 MHz: 11.2 us) */
        double ce_us = txns[3].nbytes * 8.0 * txns[3].clkdiv / (host_sys_hz / 1e6);
        CHECK(txns[3].clkdiv >= 2 && ce_us < 4.0, "the ID read's CE# %.2f us on the wire (clkdiv %u): inside tCEM, even extended grade's 4 us",
              ce_us, txns[3].clkdiv);
        CHECK(txns[4].cmd == 0x35 && !txns[4].quad && txns[4].nbytes == 1, "35h last");
        CHECK(chip_qpi && spi_cmd_in_qpi == 0 && tx_outside_direct == 0, "the chip ended in QPI, SPI commands only while it was in SPI");
        CHECK(!(host_qmi.direct_csr & QMI_DIRECT_CSR_EN_BITS) && !(host_qmi.direct_csr & QMI_DIRECT_CSR_ASSERT_CS1N_BITS), "direct mode off, CS1 released");
        CHECK(host_irq_saves == 1 && host_irq_depth == 0, "interrupts off for the probe only, restored");
        uint32_t tm = host_qmi.m[1].timing;
        CHECK(FIELD(tm, QMI_M1_TIMING_CLKDIV) == 2 && FIELD(tm, QMI_M1_TIMING_RXDELAY) == 2 && FIELD(tm, QMI_M1_TIMING_MAX_SELECT) == 18 &&
                  FIELD(tm, QMI_M1_TIMING_MIN_DESELECT) == 2 && FIELD(tm, QMI_M1_TIMING_COOLDOWN) == 1 &&
                  FIELD(tm, QMI_M1_TIMING_PAGEBREAK) == QMI_M1_TIMING_PAGEBREAK_VALUE_1024 && FIELD(tm, QMI_M1_TIMING_SELECT_SETUP) == 0 &&
                  FIELD(tm, QMI_M1_TIMING_SELECT_HOLD) == 0,
              "timing %08x", tm);
        uint32_t rf = host_qmi.m[1].rfmt, wf = host_qmi.m[1].wfmt;
        CHECK(host_qmi.m[1].rcmd == 0xEB && host_qmi.m[1].wcmd == 0x38, "EBh / 38h (%x %x)", host_qmi.m[1].rcmd, host_qmi.m[1].wcmd);
        CHECK(FIELD(rf, QMI_M1_RFMT_PREFIX_WIDTH) == 2 && FIELD(rf, QMI_M1_RFMT_ADDR_WIDTH) == 2 && FIELD(rf, QMI_M1_RFMT_DUMMY_WIDTH) == 2 &&
                  FIELD(rf, QMI_M1_RFMT_DATA_WIDTH) == 2 && FIELD(rf, QMI_M1_RFMT_PREFIX_LEN) == QMI_M1_RFMT_PREFIX_LEN_VALUE_8 &&
                  FIELD(rf, QMI_M1_RFMT_DUMMY_LEN) == QMI_M1_RFMT_DUMMY_LEN_VALUE_24 && FIELD(rf, QMI_M1_RFMT_SUFFIX_LEN) == 0,
              "read format %08x: quad all through, 8 bit command, 6 wait cycles (24 bits)", rf);
        CHECK(FIELD(wf, QMI_M1_WFMT_PREFIX_WIDTH) == 2 && FIELD(wf, QMI_M1_WFMT_ADDR_WIDTH) == 2 && FIELD(wf, QMI_M1_WFMT_DATA_WIDTH) == 2 &&
                  FIELD(wf, QMI_M1_WFMT_PREFIX_LEN) == QMI_M1_WFMT_PREFIX_LEN_VALUE_8 && FIELD(wf, QMI_M1_WFMT_DUMMY_LEN) == 0,
              "write format %08x", wf);
        CHECK(host_xip.ctrl & XIP_CTRL_WRITABLE_M1_BITS, "XIP writable for M1");
        CHECK(!(host_xip.ctrl & XIP_CTRL_WRITABLE_M0_BITS), "and not for the flash");
    }

    /* 3. a chip left in QPI mode (a watchdog reset): F5h gets it out first, and it still works */
    reset();
    chip_qpi = true;
    CHECK(psram_init() && spi_cmd_in_qpi == 0 && chip_qpi, "chip in QPI at the start");

    /* 4. wrong ID, no chip: CS1 stays unconfigured, nothing mapped, no quad mode entered */
    reset();
    chip_kgd = 0x00;
    CHECK(!psram_init() && psram_size() == 0 && psram_hz() == 0, "wrong KGD: not used");
    CHECK(host_gpio_func[8] == GPIO_FUNC_NULL, "GPIO8 let go (%u)", host_gpio_func[8]);
    CHECK(host_qmi.m[1].timing == 0 && host_qmi.m[1].rfmt == 0 && host_qmi.m[1].rcmd == 0 && host_qmi.m[1].wfmt == 0 && host_qmi.m[1].wcmd == 0,
          "window 1 left alone");
    CHECK(!(host_xip.ctrl & XIP_CTRL_WRITABLE_M1_BITS), "not writable");
    CHECK(!chip_qpi, "no 35h sent");
    CHECK(ntxn == 4 && !(host_qmi.direct_csr & QMI_DIRECT_CSR_EN_BITS), "direct mode off again");
    CHECK(psram_alloc(16, 4) == 0 && psram_available() == 0 && psram_at(0) == 0, "no arena");
    psram_clock_changed();
    CHECK(host_qmi.m[1].timing == 0, "a clock change doesn't touch an absent window");
    reset();
    chip_mf = 0x9D;                        /* another vendor's */
    CHECK(!psram_init() && psram_size() == 0, "wrong MF");
    reset();
    chip_present = false;                  /* a floating bus reads 0xFF */
    CHECK(!psram_init() && psram_size() == 0 && host_gpio_func[8] == GPIO_FUNC_NULL, "no chip");
    {
        psram_test_t t;
        psram_test_begin(&t);
        CHECK(t.done && psram_test_step(&t, 1000) && t.errors == 0, "the self-test has nothing to do");
    }

    /* 4b. the probe's direct clock for any system clock: at most 15 MHz (ample for the chip), the ID read's CE# inside
     * the board's part's tCEM (APS6404L-3SQR-SN: standard grade, 8 us) from 30 MHz up. (Rounding the divider up,
     * just above a step the clock is ~12 MHz: 4.6 us, past the extended grade's 4 us but not this part's limit) */
    {
        unsigned bad = 0;
        for (uint32_t mhz = 30; mhz <= 300; mhz++) {
            uint32_t d = psram_direct_clkdiv(mhz * 1000000u);
            double f = mhz * 1e6 / d, ce = 7 * 8 / f * 1e6;
            if (d < 2 || f > 15e6 + 1 || ce >= 8.0)
                bad++;
        }
        CHECK(bad == 0, "the direct clock at most 15 MHz and the ID read's CE# under 8 us, 30-300 MHz system clocks (%u bad)", bad);
        CHECK(psram_direct_clkdiv(150000000u) == 10, "150 MHz: divider 10, 15 MHz (%u)", psram_direct_clkdiv(150000000u));
    }

    /* 5. a clock change retimes window 1 only */
    reset();
    CHECK(psram_init(), "init");
    uint32_t rfmt = host_qmi.m[1].rfmt;
    host_sys_hz = 100000000u;
    psram_clock_changed();
    CHECK(FIELD(host_qmi.m[1].timing, QMI_M1_TIMING_CLKDIV) == 1 && psram_hz() == 100000000u && FIELD(host_qmi.m[1].timing, QMI_M1_TIMING_RXDELAY) == 1,
          "100 MHz: divisor 1, rxdelay 1 (%08x)", host_qmi.m[1].timing);
    host_sys_hz = 200000000u;
    psram_clock_changed();
    CHECK(FIELD(host_qmi.m[1].timing, QMI_M1_TIMING_CLKDIV) == 2 && psram_hz() == 100000000u && FIELD(host_qmi.m[1].timing, QMI_M1_TIMING_MAX_SELECT) == 25,
          "200 MHz: divisor 2, max_select 25 (%08x)", host_qmi.m[1].timing);
    CHECK(host_qmi.m[1].rfmt == rfmt, "formats untouched");
    ntxn = 0;
    CHECK(host_irq_saves == 1, "no interrupts off for a retime");

    /* 6. the arena */
    reset();
    host_sys_hz = 150000000u;
    CHECK(psram_init(), "init");
    {
        uint8_t *a = psram_alloc(100, 1), *b = psram_alloc(64, 64), *c = psram_alloc(PSRAM_BYTES, 1);
        CHECK(a == host_window && b == host_window + 128 && c == 0, "bump: %p %p %p", (void *)a, (void *)b, (void *)c);
        CHECK(psram_used() == 192 && psram_available() == PSRAM_BYTES - 192, "used %zu", psram_used());
        CHECK(psram_alloc(PSRAM_BYTES - 192, 1) == host_window + 192 && psram_available() == 0, "to the last byte");
        CHECK(psram_alloc(1, 1) == 0, "full");
        psram_reset();
        CHECK(psram_used() == 0 && psram_alloc(0, 1) == 0 && psram_alloc(8, 8) == host_window, "reset");
        /* the FM-1's handles: offsets in the window; trim gives the last allocations back */
        psram_reset();
        size_t mark = psram_used();
        uint8_t *d = psram_alloc(1000, 64);
        CHECK(psram_off(d) == 0 && psram_at(psram_off(d) + 10) == d + 10 && psram_at(PSRAM_BYTES) == 0 && psram_at(PSRAM_BYTES - 1) == host_window + PSRAM_BYTES - 1,
              "psram_off / psram_at");
        uint8_t *e2 = psram_alloc(500, 64);
        CHECK(psram_off(e2) == 1024 && psram_used() == 1524, "a second place at 1024");
        psram_trim(1024);
        CHECK(psram_used() == 1024 && psram_alloc(10, 1) == e2, "trim: the last one is free again");
        psram_trim(5000);
        CHECK(psram_used() == 1034, "a mark above what is used does nothing");
        psram_trim(mark);
        CHECK(psram_used() == 0 && psram_available() == PSRAM_BYTES, "trim to the start");
    }

    /* 7. the self-test, in slices, clean and with a flipped bit */
    reset();
    CHECK(psram_init(), "init");
    memset(host_window, 0, PSRAM_BYTES);
    {
        psram_test_t t;
        psram_test_begin(&t);
        unsigned steps = 0;
        while (!psram_test_step(&t, 65536u))
            steps++;
        CHECK(t.errors == 0 && t.done, "clean memory: %u errors", t.errors);
        CHECK(steps > 100 && steps < 2000, "in slices: %u steps", steps);
        CHECK(host_cache_cleans == 1 && host_cache_invalidates == 1, "cache maintenance: %u clean, %u invalidate", host_cache_cleans, host_cache_invalidates);
        /* a stuck bit at 0x123456: seen in the first verify, with its offset and the two values */
        memset(host_window, 0, PSRAM_BYTES);
        psram_test_begin(&t);
        while (t.phase < 1)
            psram_test_step(&t, 65536u);
        uint32_t w = *(uint32_t *)(host_window + 0x123456u / 4u * 4u);
        *(uint32_t *)(host_window + 0x123456u / 4u * 4u) = w ^ 0x00010000u;
        while (!psram_test_step(&t, 65536u))
            ;
        CHECK(t.errors == 1 && t.first_bad == 0x123454u && t.expect == w && t.got == (w ^ 0x00010000u),
              "a flipped bit: %u errors at %x (%08x vs %08x)", t.errors, t.first_bad, t.expect, t.got);
        /* while it runs, the test holds the whole arena: a LOAD or a recording posted meanwhile finds no room (it
         * was overwritten); it starts only on an empty arena, and gives it back empty */
        psram_reset();
        CHECK(psram_test_begin(&t) && psram_used() == psram_size() && psram_alloc(64, 4) == 0,
              "running: the arena all the test's (%u used), no allocation", (unsigned)psram_used());
        while (!psram_test_step(&t, 65536u))
            ;
        CHECK(psram_used() == 0 && psram_alloc(64, 4) != 0, "done: the arena empty again");
        CHECK(!psram_test_begin(&t) && t.done && psram_used() == 64u, "not over data already there (%u used)",
              (unsigned)psram_used());
        psram_reset();
    }

    free(host_window);
    printf("test_psram: %d checks, %s\n", checks, fails ? "FAILED" : "all passed");
    return fails != 0;
}
