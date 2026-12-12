/* The real spi_target.pio, run cycle by cycle in epio (https://github.com/piersfinlayson/epio) against a model of the
 * FM-1 clocking SPI mode 0 bytes. The instruction words come from the pioasm output (build/spi_target.pio.h), so this
 * tests what the board will run. A minimal core 1 pops each received byte and queues the reply, with no latency: the
 * point here is the PIO's own alignment (a reply queued after byte k goes out in byte k + 2), its MISO timing and
 * the deselect/restart cases, not core 1's speed.
 *
 *   make -C firmware/addon/tests pio    (needs EPIO=<epio checkout> built with make, and the pioasm header)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "epio.h"

#define PICO_NO_HARDWARE 1
typedef unsigned int uint;
#include SPI_TARGET_HEADER   /* the pioasm output */

#define CS 19                /* (pins.h: GPIO19..22) */
#define SCK 20
#define MOSI 21
#define MISO 22
#define SM_RX 0
#define SM_GUARD 1
#define TARGET_LEN ((unsigned)(sizeof sd_spi_target_program_instructions / sizeof(uint16_t)))
#define GUARD_BASE TARGET_LEN   /* the guard program follows the target in instruction memory */

static int fails, checks, quiet;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (!quiet) { printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static epio_t *p;
static unsigned half = 4, lo_c, hi_c;   /* SCK low / high cycles (0: half) */            /* cycles per SCK half period: 4 = 18.75 MHz at 150 MHz */

/* PINCTRL: OUT_BASE 0-4, SET_BASE 5-9, IN_BASE 15-19, OUT_COUNT 20-25, SET_COUNT 26-28 */
static void setup(void)
{
    p = epio_init();
    for (unsigned i = 0; i < TARGET_LEN; i++)
        epio_set_instr(p, 0, i, sd_spi_target_program_instructions[i]);
    for (unsigned i = 0; i < 4; i++) {          /* the guard's jump targets are absolute-free (no jmp): copy as is */
        epio_set_instr(p, 0, GUARD_BASE + i, sd_spi_guard_program_instructions[i]);
    }
    epio_sm_reg_t r = {0};
    r.clkdiv = 1u << 16;
    /* EXECCTRL: STATUS_N = 1 (bits 0-3), STATUS_SEL = TX level (bit 4 = 0), wrap, JMP_PIN = CS (bits 24-28) */
    r.execctrl = 1u | (uint32_t)(sd_spi_target_wrap_target) << 7 | (uint32_t)sd_spi_target_wrap << 12 | (uint32_t)CS << 24;
    r.shiftctrl = (8u << 20) | (8u << 25);      /* shift left, no autopush/pull; PUSH/PULL thresholds 8 (bus.c) */
    r.pinctrl = MISO | (MISO << 5) | (MOSI << 15) | (1u << 20) | (1u << 26);
    epio_set_sm_reg(p, 0, SM_RX, &r);
    epio_sm_reg_t g = {0};
    g.clkdiv = 1u << 16;
    g.execctrl = (uint32_t)(GUARD_BASE) << 7 | (uint32_t)(GUARD_BASE + 3) << 12;
    g.pinctrl = (MISO << 5) | (1u << 26);
    epio_set_sm_reg(p, 0, SM_GUARD, &g);
    for (unsigned pin = CS; pin <= MOSI; pin++)
        epio_set_gpio_input(p, pin);
    epio_set_gpio_input_level(p, CS, 0);
    epio_set_gpio_input_level(p, SCK, 0);
    epio_set_gpio_input_level(p, MOSI, 0);
    epio_set_gpio_output_control(p, MISO, 0);   /* pio_gpio_init(): PIO0 owns MISO */
    epio_set_gpio_pull_up(p, MISO, 1);          /* R2 on the board */
    epio_force_sm_instr(p, 0, SM_RX, 0xE001);   /* set pins, 1: MISO's idle level (bus.c: pio_sm_set_pins_with_mask) */
}

static void rx_start(uint8_t idle)               /* bus.c's rx_restart (and bus_init): X = idle byte, back to entry */
{
    epio_force_sm_instr(p, 0, SM_RX, idle ? 0xA02B : 0xA023);   /* mov x, ~null / mov x, null */
    epio_force_sm_instr(p, 0, SM_RX, 0x0000);   /* jmp entry */
}

static uint8_t level(unsigned pin) { return (epio_read_pin_states(p) >> pin) & 1u; }

/* Time passes one PIO cycle at a time; core 1 (a minimal one: every received byte is answered, for byte k + 2, by
 * reply(byte)) notices a byte in the RX FIFO and handles it `lat` cycles later. */
static unsigned lat = 4;
static long due = -1;
static uint8_t reply(uint8_t b) { return (uint8_t)~b; }
static int served, markers;
static void tick(unsigned n)
{
    while (n--) {
        epio_step_cycles(p, 1);
        if (due < 0 && epio_rx_fifo_depth(p, 0, SM_RX))
            due = (long)lat;
        if (due >= 0 && due-- == 0) {
            while (epio_rx_fifo_depth(p, 0, SM_RX)) {
                uint32_t w = epio_pop_rx_fifo(p, 0, SM_RX);
                if (w > 0xFFu) {                 /* the marker: the LCD took the bus (bus.c: sdemu_deselect + set X) */
                    while (epio_tx_fifo_depth(p, 0, SM_RX))   /* replies queued late for the old selection */
                        (void)epio_pop_tx_fifo(p, 0, SM_RX);
                    epio_force_sm_instr(p, 0, SM_RX, 0xA02B);   /* mov x, ~null */
                    markers++;
                    continue;
                }
                epio_push_tx_fifo(p, 0, SM_RX, (uint32_t)reply((uint8_t)w) << 24);
                served++;
            }
            due = -1;
        }
    }
}

/* one byte on the wire: returns MISO as the host samples it (just before each rising edge) */
static uint8_t spi_byte(uint8_t tx)
{
    uint8_t rx = 0;
    for (int b = 7; b >= 0; b--) {
        epio_set_gpio_input_level(p, SCK, 0);
        epio_set_gpio_input_level(p, MOSI, (tx >> b) & 1u);
        tick(lo_c ? lo_c : half);
        rx = (uint8_t)(rx << 1 | level(MISO));
        epio_set_gpio_input_level(p, SCK, 1);
        tick(hi_c ? hi_c : half);
    }
    epio_set_gpio_input_level(p, SCK, 0);
    return rx;
}

static void cs(int on) { epio_set_gpio_input_level(p, CS, on); tick(8); }

static void run(void)
{
    setup();
    rx_start(1);
    epio_force_sm_instr(p, 0, SM_GUARD, GUARD_BASE);   /* jmp to the guard's first instruction */
    epio_enable_sm(p, 0, SM_GUARD);
    epio_enable_sm(p, 0, SM_RX);
    tick(16);
}

static void lockstep(unsigned h, unsigned l)
{
    half = h;
    lat = l;
    run();
    CHECK(!(epio_read_driven_pins(p) & (1ull << MISO)), "half %u lat %u: MISO floats while the LCD has the bus", h, l);
    cs(1);
    CHECK(epio_read_driven_pins(p) & (1ull << MISO), "half %u lat %u: MISO driven once selected", h, l);
    uint8_t tx[24], got[24];
    for (unsigned i = 0; i < 24; i++)
        tx[i] = (uint8_t)(0x40 + i * 7);
    for (unsigned i = 0; i < 24; i++) {
        got[i] = spi_byte(tx[i]);
    }
    CHECK(got[0] == 0xFF && got[1] == 0xFF, "half %u lat %u: the first two bytes are the idle byte (%02X %02X)", h, l, got[0], got[1]);
    int ok = 1;
    for (unsigned i = 2; i < 24; i++)
        ok &= got[i] == reply(tx[i - 2]);
    CHECK(ok, "half %u lat %u: a reply queued after byte k goes out in byte k + 2", h, l);
    if (!ok && !quiet) {
        for (unsigned i = 0; i < 24; i++)
            printf(" %02X", got[i]);
        printf("\n");
    }
    tick(lat + 16);                              /* (let core 1 finish the last byte) */
    CHECK(served == 24, "half %u lat %u: all 24 bytes reached core 1 (%d)", h, l, served);
    served = 0;
    epio_free(p);
}


/* How late may core 1 be? Find the largest reaction time (cycles after the byte lands in the RX FIFO) at which every
 * reply still goes out in byte k + 2. The byte is 16 * half cycles: a reply has to be queued before the PIO's `pull`
 * of byte k + 2's slot, one byte after the push that made byte k + 1. */
static int lockstep_ok(unsigned h, unsigned l)
{
    int f0 = fails, c0 = checks;
    quiet = 1;
    lockstep(h, l);
    quiet = 0;
    int ok = fails == f0;
    fails = f0;
    checks = c0;
    return ok;
}

/* The FM-1 deselects (the LCD gets the bus), clocks one LCD byte, and selects the card again. Core 1 (bus.c) sees CS
 * fall, then restarts the shifter with X = the idle byte. Does the first byte after the reselect come out clean? */
static void deselect_cycle(unsigned h, unsigned react, unsigned lcd_bytes, unsigned gap)
{
    half = h;
    lat = react;                                 /* core 1's reaction time to the marker (and to every byte) */
    run();
    tick(lat + 8);                               /* (core 1 sees that first marker) */
    markers = 0;                                 /* (run() starts with CS low: that is a marker too) */
    cs(1);
    for (int i = 0; i < 6; i++)
        spi_byte((uint8_t)(0x10 + i));
    epio_set_gpio_input_level(p, CS, 0);         /* the LCD gets the bus ... */
    for (unsigned i = 0; i < lcd_bytes; i++)
        (void)spi_byte(0x2C);                    /* ... and clocks its byte(s), the PIO realigning itself */
    tick(gap);
    cs(1);
    uint8_t got[8];
    for (int i = 0; i < 8; i++)
        got[i] = spi_byte((uint8_t)(0x80 + i));
    tick(lat + 16);
    CHECK(got[0] == 0xFF && got[1] == 0xFF, "half %u, core 1 reacts in %u, %u LCD byte(s), gap %u: the first two bytes after the reselect are the idle byte (%02X %02X)", h, react, lcd_bytes, gap, got[0], got[1]);
    int ok = 1;
    for (unsigned i = 2; i < 8; i++)
        ok &= got[i] == reply((uint8_t)(0x80 + i - 2));
    CHECK(ok, "half %u, core 1 reacts in %u, %u LCD byte(s), gap %u: the replies are in step after it", h, react, lcd_bytes, gap);
    CHECK(markers == 1, "half %u, core 1 reacts in %u, %u LCD byte(s), gap %u: one deselect marker (%d)", h, react, lcd_bytes, gap, markers);
    epio_free(p);
}

/* The guard: how many PIO cycles from CS changing to MISO floating (the LCD's D/C is then the FM-1's again) or
 * driven. The FM-1 changes CS in software, a long way from the next SCK edge, so a few cycles is plenty. */
static void guard_speed(void)
{
    half = 4;
    run();
    for (int k = 0; k < 4; k++) {
        cs(1);
        spi_byte(0x55);
        epio_set_gpio_input_level(p, CS, 0);
        unsigned off = 0;
        while ((epio_read_driven_pins(p) & (1ull << MISO)) && off < 50) {
            epio_step_cycles(p, 1);
            off++;
        }
        tick(20);
        epio_set_gpio_input_level(p, CS, 1);
        unsigned on = 0;
        while (!(epio_read_driven_pins(p) & (1ull << MISO)) && on < 50) {
            epio_step_cycles(p, 1);
            on++;
        }
        CHECK(off <= 3, "the guard floats MISO within 3 PIO cycles (20 ns) of CS falling (%u)", off);
        CHECK(on <= 3, "the guard drives MISO within 3 PIO cycles of CS rising (%u)", on);
        if (k == 0)
            printf("  the guard: MISO floats %u and is driven %u PIO cycles after CS changes (%.0f / %.0f ns)\n", off, on,
                   off * 6.67, on * 6.67);
    }
    epio_free(p);
}

int main(void)
{
    /* half period in PIO cycles at 150 MHz: 4 = 18.75 MHz SPI, 3 = 25 MHz, 5 = 15 MHz, 6 = 12.5 MHz */
    for (unsigned h = 4; h <= 8; h++)
        for (unsigned l = 2; l <= 12; l += 5)
            lockstep(h, l);
    /* 20 MHz: 7.5 PIO cycles a bit, so the phases are 4 and 3 (and 3 and 4): what m-apps' top step and fm1-base's
     * fastest give from a 60 MHz LSB. Required: spi_target.pio's header promises it. */
    for (int k = 0; k < 2; k++) {
        lo_c = k ? 3u : 4u;
        hi_c = k ? 4u : 3u;
        for (unsigned l = 2; l <= 50; l += 12)
            lockstep(4, l);
    }
    printf("  20 MHz (SCK 4+3 and 3+4 cycles): checked\n");
    /* above 20 MHz: 21.4 (3+3 needs 25) is beyond it. Reported, not required: the FM-1 only goes faster from a 48 MHz
     * LSB (m-apps from run-ram: 24 MHz), and CRC errors step every driver down */
    int f0 = fails, c0 = checks;
    quiet = 1;
    lo_c = 3;
    hi_c = 3;
    lockstep(4, 2);
    quiet = 0;
    lo_c = hi_c = 0;
    printf("(25 MHz, for information: %d of %d checks fail; the PIO stops at 20 MHz)\n", fails - f0, checks - c0);
    fails = f0;
    checks = c0;
    for (unsigned h = 4; h <= 8; h++) {
        unsigned l = 2;
        while (l < 20 * h && lockstep_ok(h, l))
            l++;
        printf("  half %u (%.1f MHz): replies land in step while core 1 reacts within %u PIO cycles (a byte is %u)\n", h,
               150.0 / (2.0 * h), l - 1, 16 * h);
    }
    /* deselect, LCD byte(s), reselect: the PIO realigns itself, whatever core 1 does and however short the gap */
    for (unsigned h = 4; h <= 6; h++)
        for (unsigned react = 2; react <= 16 * h - 6; react += 15)   /* (within core 1's budget, measured above) */
            for (unsigned n = 1; n <= 2; n++)         /* (CS blips nobody clocked are not deselects: nothing is lost) */
                for (unsigned gap = 0; gap <= 40; gap += 10)
                    deselect_cycle(h, react, n, gap);
    guard_speed();
    printf("spi_target.pio in epio: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
