/* The real lcd_bus.pio, run cycle by cycle in epio (https://github.com/piersfinlayson/epio) against a model of the
 * FM-1 clocking SPI mode 0 bytes on the LCD bus. The instruction words come from pioasm's output
 * (pio/lcd_bus.pio.h), so this tests what the board will run, with the register values lcd_bus.c sets (in_base, jmp
 * pin, shift directions, wraps). A DMA model empties lcd_rx's FIFO into a list of words and fills lcd_tx's from a
 * queue, as the two DMA channels do.
 *
 *   lcd_rx        PIO0 SM0: the words and markers, CS rising between bytes with no further clock, a byte cut short, SCK
 *                 toggling while CS is high, the sweep of SCK rates (cycles per bit, duty), the knock at the slow clock
 *                 (and garbled but harmless at 60 MHz), through lcdproto.c
 *   lcd_tx        PIO1 SM0: GPIO22 undriven until the second byte of a read selection, the reply's bits, a one-byte
 *                 selection ahead of it, armed in the op's own selection; the clock sweep for the read
 *   lcd_cs_watch  PIO1 SM1: GPIO22 floats within a few cycles of CS rising, with lcd_tx still running
 *
 *   make -C firmware/addon/tests pio    (needs epio and pioasm: sh .toolchain/fetch.sh)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "epio.h"

#define PICO_NO_HARDWARE 1
typedef unsigned int uint;
#include "lcd_bus.pio.h"                    /* pioasm's output */

#include "../../src/lcdproto.c"             /* the engine behind it (plain C) */

/* storage.h's core 0 side, which the engine's storage ops call: nothing here sends those ops (test_lcdproto.c and test_fmx.c do) */
uint8_t storage_job_start(const fmx_fs_cmd_t *c) { (void)c; return FMX_E_NO_FS; }
void storage_job_status(fmx_fs_status_t *o) { memset(o, 0, sizeof *o); }
void storage_list_page(unsigned first, unsigned max, fmx_fs_page_t *pg) { (void)first; (void)max; memset(pg, 0, sizeof *pg); }
uint8_t storage_mem_read(uint32_t addr, void *dst, unsigned n) { (void)addr; (void)dst; (void)n; return FMX_E_NO_PSRAM; }
uint8_t storage_mem_write(uint32_t addr, const void *src, unsigned n) { (void)addr; (void)src; (void)n; return FMX_E_NO_PSRAM; }
bool storage_rec_active(void) { return false; }
unsigned storage_rec_space(void) { return 0; }
void storage_rec_push(const int16_t *s, unsigned n, uint32_t lost) { (void)s; (void)n; (void)lost; }

#define CS 19                               /* (pins.h) */
#define SCK 20
#define MOSI 21
#define DC 22
#define RX_BLK 0
#define TX_BLK 1
#define SM_RX 0
#define SM_TX 0
#define SM_WATCH 1
#define LEN(a) ((unsigned)(sizeof(a) / sizeof((a)[0])))
#define MARK LP_MARKER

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

static epio_t *p;

/* ---- the DMA model -------------------------------------------------------------------------------------------- */
static uint32_t words[4096];                /* lcd_rx's output */
static unsigned nwords;
static uint8_t txq[600];                    /* what lcd_tx's DMA has left to send */
static unsigned txq_n, txq_i;

static unsigned level(unsigned n);
static unsigned driven(unsigned n);
static void pin(unsigned n, unsigned v);
static void tick1(void)
{
    epio_step_cycles(p, 1);
    if (driven(DC))                         /* the pad: what PIO1 drives on GPIO22 is what PIO0's input reads */
        pin(DC, level(DC));
    while (epio_rx_fifo_depth(p, RX_BLK, SM_RX))
        if (nwords < LEN(words))
            words[nwords++] = epio_pop_rx_fifo(p, RX_BLK, SM_RX);
        else
            (void)epio_pop_rx_fifo(p, RX_BLK, SM_RX);
    while (txq_i < txq_n && epio_tx_fifo_depth(p, TX_BLK, SM_TX) < 4)   /* (epio's FIFOs are 4 deep, joined or not) */
        epio_push_tx_fifo(p, TX_BLK, SM_TX, txq[txq_i++] * 0x01010101u);   /* an 8-bit write is replicated */
}
static void tick(unsigned n)
{
    while (n--)
        tick1();
}

/* ---- the chip, as lcd_bus.c sets it up ---------------------------------------------------------------------------- */
#define SHIFT_IN_RIGHT (1u << 18)
#define SHIFT_OUT_RIGHT (1u << 19)
#define AUTOPULL (1u << 17)

static unsigned rx_len(void) { return LEN(lcd_rx_program_instructions); }
static unsigned tx_len(void) { return LEN(lcd_tx_program_instructions); }

static uint32_t exec_wrap(unsigned off, unsigned wt, unsigned w, unsigned jmp_pin)
{
    return (off + wt) << 7 | (off + w) << 12 | (uint32_t)jmp_pin << 24;
}

static void setup(void)
{
    p = epio_init();
    memset(words, 0, sizeof words);
    nwords = txq_n = txq_i = 0;
    /* PIO0: lcd_rx at 0. PIO1: lcd_tx at 0, lcd_cs_watch after it */
    for (unsigned i = 0; i < rx_len(); i++)
        epio_set_instr(p, RX_BLK, (uint8_t)i, lcd_rx_program_instructions[i]);
    for (unsigned i = 0; i < tx_len(); i++)
        epio_set_instr(p, TX_BLK, (uint8_t)i, lcd_tx_program_instructions[i]);
    for (unsigned i = 0; i < LEN(lcd_cs_watch_program_instructions); i++)
        epio_set_instr(p, TX_BLK, (uint8_t)(tx_len() + i), lcd_cs_watch_program_instructions[i]);
    epio_sm_reg_t r = {0};
    r.clkdiv = 1u << 16;
    r.execctrl = exec_wrap(0, lcd_rx_wrap_target, lcd_rx_wrap, CS);
    r.shiftctrl = SHIFT_OUT_RIGHT;                       /* in left, no autopush; out right, no autopull */
    r.pinctrl = SCK << 15;                                          /* in_base = SCK */
    epio_set_sm_reg(p, RX_BLK, SM_RX, &r);
    epio_sm_reg_t t = {0};
    t.clkdiv = 1u << 16;
    t.execctrl = exec_wrap(0, lcd_tx_wrap_target, lcd_tx_wrap, CS);
    t.shiftctrl = AUTOPULL | (8u << 25);                  /* both left, autopull at 8 */
    t.pinctrl = DC | (DC << 5) | (SCK << 15) | (1u << 20) | (1u << 26);   /* out, set = GPIO22; in = SCK */
    epio_set_sm_reg(p, TX_BLK, SM_TX, &t);
    epio_sm_reg_t w = {0};
    w.clkdiv = 1u << 16;
    w.execctrl = exec_wrap(tx_len(), lcd_cs_watch_wrap_target, lcd_cs_watch_wrap, 0);
    w.pinctrl = (DC << 5) | (1u << 26);                              /* set = GPIO22 */
    epio_set_sm_reg(p, TX_BLK, SM_WATCH, &w);

    for (unsigned pin = CS; pin <= MOSI; pin++)
        epio_set_gpio_input(p, pin);
    epio_set_gpio_input_level(p, CS, 1);                            /* deselected */
    epio_set_gpio_input_level(p, SCK, 0);
    epio_set_gpio_input_level(p, MOSI, 0);
    epio_set_gpio_output_control(p, DC, TX_BLK);                    /* pio_gpio_init(PIO1, GPIO22) */
    epio_set_gpio_input(p, DC);
    epio_set_gpio_pull_up(p, DC, 1);                                /* R2 */
    epio_set_gpio_input_level(p, DC, 1);

    epio_force_sm_instr(p, RX_BLK, SM_RX, (uint16_t)lcd_rx_offset_start);                 /* jmp start */
    epio_force_sm_instr(p, TX_BLK, SM_WATCH, (uint16_t)(tx_len() + lcd_cs_watch_offset_start));
    epio_enable_sm(p, RX_BLK, SM_RX);
    epio_enable_sm(p, TX_BLK, SM_WATCH);
}

static void tx_arm(const uint8_t *b, unsigned n)                   /* lcd_bus.c's tx_arm */
{
    memcpy(txq, b, n);
    memset(txq + n, 0xFF, 4);
    txq_n = n + 4;
    txq_i = 0;
    while (epio_tx_fifo_depth(p, TX_BLK, SM_TX))
        (void)epio_pop_tx_fifo(p, TX_BLK, SM_TX);
    epio_force_sm_instr(p, TX_BLK, SM_TX, (uint16_t)lcd_tx_offset_start);                /* jmp start */
    epio_enable_sm(p, TX_BLK, SM_TX);
}

/* ---- the FM-1 --------------------------------------------------------------------------------------------------- */
static unsigned hi_c = 6, lo_c = 6;         /* cycles SCK is high, low (6 + 6: 12.5 MHz at 150 MHz) */
static unsigned gap_c = 6;                  /* from the last SCK fall to CS rising */

static void pin(unsigned n, unsigned v) { epio_set_gpio_input_level(p, (uint8_t)n, (uint8_t)v); }
static unsigned level(unsigned n) { return (epio_read_pin_states(p) >> n) & 1u; }
static unsigned driven(unsigned n) { return (epio_read_driven_pins(p) >> n) & 1u; }

static void select_lo(void)
{
    pin(CS, 0);
    tick(4);
}
static void deselect(void)                  /* CS rises after the last clock; NO more clocks */
{
    tick(gap_c);
    pin(CS, 1);
    tick(12);
}

/* one byte the FM-1 sends, D/C driven by it */
static void send(uint8_t b, unsigned dc)
{
    pin(DC, dc);
    for (int i = 7; i >= 0; i--) {
        pin(SCK, 0);
        pin(MOSI, (b >> i) & 1u);
        tick(lo_c);
        pin(SCK, 1);
        tick(hi_c);
    }
    pin(SCK, 0);
    pin(MOSI, 0);
}

/* one selection of bytes, all with the same D/C */
static void sel(const uint8_t *b, unsigned n, unsigned dc)
{
    select_lo();
    for (unsigned i = 0; i < n; i++)
        send(b[i], dc);
    deselect();
}

/* a read byte: the FM-1 sends 0xFF and samples the line at the rising edge */
static uint8_t read_byte(void)
{
    uint8_t v = 0;
    for (int i = 7; i >= 0; i--) {
        pin(SCK, 0);
        pin(MOSI, 1);
        tick(lo_c);
        v = (uint8_t)(v << 1 | level(DC));
        pin(SCK, 1);
        tick(hi_c);
    }
    pin(SCK, 0);
    return v;
}

static uint32_t word_of(uint8_t b, unsigned dc) { return ((uint32_t)(b >> 1) << 2) | (dc << 1) | (b & 1u); }

/* ---- 1. lcd_rx ----------------------------------------------------------------------------------------------- */
static void test_rx_basic(void)
{
    setup();
    tick(40);
    CHECK(nwords == 1 && words[0] == MARK, "the start: a marker for the CS that is high (%u words)", nwords);
    nwords = 0;

    /* SCK toggles while CS is high (the card's traffic): nothing */
    for (int i = 0; i < 100; i++) {
        pin(SCK, i & 1);
        pin(MOSI, (i >> 1) & 1);
        tick(5);
    }
    pin(SCK, 0);
    tick(20);
    CHECK(nwords == 0, "SCK with CS high made %u words", nwords);

    /* selections: lengths 1, 2, 5 and D/C both ways, CS rising with no more clocks */
    static const uint8_t a[] = {0x2C}, b[] = {0xA5, 0x5A}, c[] = {0x00, 0xFF, 0x01, 0x80, 0x7F};
    sel(a, 1, 0);
    CHECK(nwords == 2 && words[0] == word_of(0x2C, 0) && words[1] == MARK, "1 byte then a marker: %u words", nwords);
    nwords = 0;
    sel(b, 2, 1);
    CHECK(nwords == 3 && words[0] == word_of(0xA5, 1) && words[1] == word_of(0x5A, 1) && words[2] == MARK,
          "2 bytes: %u words", nwords);
    nwords = 0;
    sel(c, 5, 1);
    int ok = nwords == 6 && words[5] == MARK;
    for (unsigned i = 0; ok && i < 5; i++)
        ok = words[i] == word_of(c[i], 1);
    CHECK(ok, "5 bytes with the edge values: %u words", nwords);
    for (unsigned i = 0; i < nwords && i < 5; i++)
        CHECK(lp_word_byte(words[i]) == c[i] && lp_word_dc(words[i]), "decoded %02x", c[i]);

    /* a marker per selection, and only one: back to back */
    nwords = 0;
    for (int i = 0; i < 20; i++)
        sel(a, 1, i & 1);
    unsigned markers = 0, data = 0;
    for (unsigned i = 0; i < nwords; i++)
        words[i] == MARK ? markers++ : data++;
    CHECK(markers == 20 && data == 20, "20 selections: %u markers, %u bytes", markers, data);

    /* CS rising in the middle of a byte: the partial byte is dropped, the marker comes, the next byte is whole */
    nwords = 0;
    select_lo();
    send(0x3C, 0);
    pin(SCK, 0);
    for (int i = 0; i < 3; i++) {           /* three bits of the next byte */
        pin(MOSI, 1);
        tick(lo_c);
        pin(SCK, 1);
        tick(hi_c);
        pin(SCK, 0);
    }
    deselect();
    sel(a, 1, 0);
    CHECK(nwords == 4 && words[0] == word_of(0x3C, 0) && words[1] == MARK && words[2] == word_of(0x2C, 0) &&
              words[3] == MARK,
          "cut short: %u words (%03x %03x %03x)", nwords, nwords > 0 ? (unsigned)words[0] : 0,
          nwords > 1 ? (unsigned)(words[1] & 0xFFF) : 0, nwords > 2 ? (unsigned)words[2] : 0);

    /* CS rising while SCK idles high-to-low between two bytes of one selection is just a pause: no marker */
    nwords = 0;
    select_lo();
    send(0x11, 0);
    tick(300);                              /* a long pause, CS low */
    send(0x22, 0);
    deselect();
    CHECK(nwords == 3 && words[0] == word_of(0x11, 0) && words[1] == word_of(0x22, 0) && words[2] == MARK,
          "a pause inside a selection: %u words", nwords);
    epio_free(p);
}

/* the stream of selections at one SCK shape: true if every byte and marker comes out right */
static int rx_trial(unsigned hi, unsigned lo, unsigned gap, unsigned seed)
{
    hi_c = hi;
    lo_c = lo;
    gap_c = gap;
    setup();
    tick(40);
    nwords = 0;
    uint32_t want[256];
    unsigned nw = 0, s = seed * 2654435761u + 1;
    for (int k = 0; k < 12; k++) {
        uint8_t buf[6];
        s = s * 1664525u + 1013904223u;
        unsigned n = 1 + (s >> 24) % 6, dc = (s >> 20) & 1;
        for (unsigned i = 0; i < n; i++) {
            s = s * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(s >> 16);
            want[nw++] = word_of(buf[i], dc);
        }
        want[nw++] = MARK;
        sel(buf, n, dc);
    }
    int ok = nwords == nw && !memcmp(words, want, nw * 4);
    epio_free(p);
    return ok;
}

static void test_rx_rates(void)
{
    /* The sweep: SCK high / low for hi and lo PIO cycles. The poll takes 4 cycles, so a phase of 4 or more is always
     * seen. lcd_bus.pio's header says what the contract is; this finds where it breaks. */
    printf("lcd_rx: SCK high x low cycles (150 MHz clock), . = every byte right, X = errors\n      lo:");
    for (unsigned lo = 2; lo <= 8; lo++)
        printf(" %u", lo);
    printf("\n");
    for (unsigned hi = 2; hi <= 8; hi++) {
        printf("  hi %u:  ", hi);
        for (unsigned lo = 2; lo <= 8; lo++) {
            int ok = 1;
            for (unsigned seed = 0; seed < 4; seed++)
                for (unsigned gap = 1; gap <= 8 && ok; gap += 3)
                    ok &= rx_trial(hi, lo, gap, seed);
            printf(" %c", ok ? '.' : 'X');
            if (hi >= 5 && lo >= 5 && hi + lo >= 12)
                CHECK(ok, "lcd_rx fails at SCK high %u / low %u cycles", hi, lo);
        }
        printf("\n");
    }
    /* the contract (FMX_WRITE_HZ_MAX): 10 MHz = 15 cycles a bit, any duty from 7/8 to 8/7 and further out */
    for (unsigned hi = 6; hi <= 9; hi++)
        for (unsigned lo = 6; lo <= 9; lo++)
            if (hi + lo >= 15)
                CHECK(rx_trial(hi, lo, 4, 7), "the documented rate fails at %u/%u", hi, lo);
    hi_c = lo_c = 6;
    gap_c = 6;
}

/* the knock, through the engine */
static bool hw_idle(void *c) { (void)c; return true; }
static void hw_nop(void *c) { (void)c; }
static bool hw_false(void *c) { (void)c; return false; }

static void feed(lp_t *e)
{
    for (unsigned i = 0; i < nwords; i++) {
        if (words[i] == MARK)
            lp_deselect(e);
        else
            lp_byte(e, lp_word_dc(words[i]), lp_word_byte(words[i]));
    }
    nwords = 0;
}

static void knock(void)                    /* fmx_open's knock as fm1-base sends it: lcd_cmd, then lcd_data */
{
    uint8_t nop = 0x00;
    sel(&nop, 1, 0);
    sel((const uint8_t *)FMX_KNOCK, 4, 1);
}

static void test_knock(void)
{
    static lp_hw_t hw;                       /* (the knock touches none of it) */
    memset(&hw, 0, sizeof hw);
    hw.bus_idle = hw_idle;
    hw.mic_running = hw_false;
    hw.panel_end = hw_nop;
    lp_t e;

    /* at the documented slow clock: 10 MHz (15 cycles a bit), slower, and 12.5 MHz (12 cycles, no margin) */
    static const unsigned shapes[][2] = {{8, 7}, {7, 8}, {9, 9}, {6, 6}};
    for (unsigned k = 0; k < LEN(shapes); k++) {
        hi_c = shapes[k][0];
        lo_c = shapes[k][1];
        gap_c = lo_c;
        setup();
        tick(40);
        nwords = 0;
        lp_init(&e, &hw);
        knock();
        feed(&e);
        CHECK(e.knocked && e.st.knocks == 1, "the knock at %u/%u cycles (%.1f MHz): knocked %d", hi_c, lo_c,
              150.0 / (hi_c + lo_c), e.knocked);
        epio_free(p);
    }

    /* at the panel's 60 MHz (2.5 cycles a bit) it is garbled: no knock, nothing else harmful, and it recovers */
    unsigned fast[][2] = {{1, 1}, {2, 1}, {1, 2}, {2, 2}};
    for (unsigned k = 0; k < LEN(fast); k++) {
        hi_c = fast[k][0];
        lo_c = fast[k][1];
        gap_c = 6;
        setup();
        tick(40);
        nwords = 0;
        lp_init(&e, &hw);
        knock();
        feed(&e);
        CHECK(!e.knocked, "a knock at %u/%u cycles was understood", hi_c, lo_c);
        uint8_t px[64];
        for (unsigned i = 0; i < sizeof px; i++)
            px[i] = (uint8_t)(i * 37);
        sel(px, sizeof px, 1);               /* a stream of pixels at the fast clock */
        feed(&e);
        CHECK(!e.knocked, "pixels woke it");
        hi_c = lo_c = 7;                     /* then a slow knock: heard */
        gap_c = 7;
        knock();
        feed(&e);
        CHECK(e.knocked, "no recovery after fast traffic at %u/%u", fast[k][0], fast[k][1]);
        epio_free(p);
    }
    hi_c = lo_c = 6;
    gap_c = 6;
}

/* ---- 2. lcd_tx and lcd_cs_watch -------------------------------------------------------------------------------- */
/* a read selection as the FM-1 does it: CS low, the NOP (D/C driven), then n bytes of 0xFF clocked in with PC8 an
 * input. Returns, for each reply byte, what the FM-1 sampled. */
struct readres {
    uint8_t got[64];
    unsigned driven_in_byte1;               /* cycles GPIO22 was driven during the first byte */
    unsigned driven_before_2nd_edge;        /* ... and before the first clock of the second */
    int driven_at_bit2;                     /* driven by the second clock's fall */
    unsigned release_cycles;                /* from CS rising to GPIO22 undriven (the last bit's value was a 1 or a 0) */
    unsigned still_driven_later;            /* after 100 more cycles */
    unsigned rxw_start;
};

static unsigned nop_hi_c, nop_lo_c;          /* the NOP's own SCK phases (0: the read's): felucca's fm1_sd_open clocks it
                                             * before it sets the read's baud, i.e. at whatever SPI1 had (issue #2) */
static void read_sel(struct readres *rr, unsigned n, int arm_in_op_selection)
{
    memset(rr, 0, sizeof *rr);
    (void)arm_in_op_selection;
    select_lo();
    /* byte 1: the NOP, D/C driven by the FM-1 */
    pin(DC, 0);
    unsigned nlo = nop_lo_c ? nop_lo_c : lo_c, nhi = nop_hi_c ? nop_hi_c : hi_c;
    for (int i = 7; i >= 0; i--) {
        pin(SCK, 0);
        pin(MOSI, 0);
        for (unsigned c = 0; c < nlo; c++) {
            tick1();
            rr->driven_in_byte1 += driven(DC);
        }
        pin(SCK, 1);
        for (unsigned c = 0; c < nhi; c++) {
            tick1();
            rr->driven_in_byte1 += driven(DC);
        }
    }
    pin(SCK, 0);
    pin(DC, 1);                              /* PC8 is SPI1's input now: the pull-up */
    for (unsigned i = 0; i < n; i++) {
        rr->got[i] = read_byte();
        if (i == 0)
            rr->driven_at_bit2 = (int)driven(DC);
    }
    /* CS rises after the last clock: no more clocks */
    tick(gap_c);
    pin(CS, 1);
    unsigned c = 0;
    while (driven(DC) && c < 40) {
        tick1();
        c++;
    }
    rr->release_cycles = c;
    tick(100);
    rr->still_driven_later = driven(DC);
}

static void test_tx(void)
{
    static const uint8_t reply[] = {0xA5, 0x00, 0x01, 0x7E, 0x80, 0xFF, 0x55, 0xAA, 0x33, 0xCC};   /* FMX_SYNC first */
    struct readres rr;

    /* 1. armed while CS is high, the read comes with the shortest phases the contract allows (6 + 6 cycles) */
    hi_c = lo_c = 6;
    gap_c = 6;
    setup();
    tick(40);
    nwords = 0;
    tx_arm(reply, sizeof reply);
    tick(30);
    CHECK(!driven(DC), "armed: GPIO22 still floats");
    read_sel(&rr, sizeof reply, 0);
    CHECK(rr.driven_in_byte1 == 0, "driven for %u cycles during the first byte", rr.driven_in_byte1);
    CHECK(rr.driven_at_bit2, "driven in the second byte");
    int ok = 1;
    for (unsigned i = 0; i < sizeof reply; i++)
        ok &= rr.got[i] == reply[i];
    CHECK(ok, "the reply as the FM-1 reads it: %02x %02x %02x %02x ...", rr.got[0], rr.got[1], rr.got[2], rr.got[3]);
    CHECK(rr.release_cycles <= 4, "GPIO22 floats %u cycles after CS rises", rr.release_cycles);
    CHECK(!rr.still_driven_later, "and stays floating");

    /* lcd_rx heard it all (the FM-1's NOP, then 0xFF with D/C = the reply's bits) and the marker, with no clock after */
    CHECK(nwords == 1 + sizeof reply + 1 && words[0] == word_of(0x00, 0) && words[nwords - 1] == MARK,
          "rx during the read: %u words", nwords);
    ok = 1;
    for (unsigned i = 0; i < sizeof reply && 1 + i < nwords - 1; i++)
        ok &= lp_word_byte(words[1 + i]) == 0xFF && lp_word_dc(words[1 + i]) == (reply[i] & 1u);
    if (getenv("LCD_DEBUG"))
        for (unsigned i = 0; i < nwords; i++)
            printf("[w%u %03x]", i, (unsigned)(words[i] & 0xFFF));
    CHECK(ok, "rx's D/C at each byte's last clock is the line: the reply byte's bit 0");
    epio_free(p);

    /* 2. the read clock sweep: the reply must be right wherever the contract says */
    printf("lcd_tx: read clock, SCK high x low cycles, . = reply right, X = wrong\n      lo:");
    for (unsigned lo = 3; lo <= 8; lo++)
        printf(" %u", lo);
    printf("\n");
    for (unsigned hi = 3; hi <= 8; hi++) {
        printf("  hi %u:  ", hi);
        for (unsigned lo = 3; lo <= 8; lo++) {
            hi_c = hi;
            lo_c = lo;
            gap_c = lo;
            setup();
            tick(40);
            nwords = 0;
            tx_arm(reply, sizeof reply);
            tick(30);
            read_sel(&rr, sizeof reply, 0);
            int good = rr.driven_in_byte1 == 0 && rr.release_cycles <= 4 && !rr.still_driven_later;
            for (unsigned i = 0; i < sizeof reply; i++)
                good &= rr.got[i] == reply[i];
            if (getenv("LCD_DEBUG") && !good)
                printf("[b1 %u rel %u still %u: %02x %02x %02x %02x]", rr.driven_in_byte1, rr.release_cycles,
                       rr.still_driven_later, rr.got[0], rr.got[1], rr.got[2], rr.got[3]);
            printf(" %c", good ? '.' : 'X');
            if (hi >= 6 && lo >= 6)
                CHECK(good, "the read fails at %u/%u cycles", hi, lo);
            epio_free(p);
        }
        printf("\n");
    }

    /* 3. a one-byte selection ahead of the read (a stray command): not driven, and the next selection is the read */
    hi_c = lo_c = 6;
    gap_c = 6;
    setup();
    tick(40);
    nwords = 0;
    tx_arm(reply, sizeof reply);
    uint8_t nop = 0x00;
    sel(&nop, 1, 0);
    CHECK(!driven(DC), "driven after a one-byte selection");
    read_sel(&rr, sizeof reply, 0);
    ok = 1;
    for (unsigned i = 0; i < sizeof reply; i++)
        ok &= rr.got[i] == reply[i];
    CHECK(ok && rr.driven_in_byte1 == 0, "the read after a one-byte selection: %02x %02x", rr.got[0], rr.got[1]);
    epio_free(p);

    /* 4. armed in the op's own selection (CS low): that selection's end isn't the read's */
    setup();
    tick(40);
    nwords = 0;
    select_lo();
    send(0xF0, 0);                           /* the op: an ID, no arguments */
    tx_arm(reply, sizeof reply);             /* lcd_bus.c arms from the poll loop, CS still low */
    tick(20);
    CHECK(!driven(DC), "driven in the op's own selection");
    deselect();
    CHECK(!driven(DC), "driven after the op's selection");
    tick(50);                                /* the read comes after FMX_READ_DELAY_US */
    read_sel(&rr, sizeof reply, 0);
    ok = 1;
    for (unsigned i = 0; i < sizeof reply; i++)
        ok &= rr.got[i] == reply[i];
    CHECK(ok && rr.driven_in_byte1 == 0, "the read after the op: %02x %02x %02x", rr.got[0], rr.got[1], rr.got[2]);
    epio_free(p);

    /* 5. lcd_cs_watch alone: whatever lcd_tx does, CS rising floats the pin. Force it to drive, with CS low */
    setup();
    tick(40);
    nwords = 0;
    select_lo();
    tick(10);
    epio_force_sm_instr(p, TX_BLK, SM_TX, 0xE081);   /* set pindirs, 1 */
    epio_force_sm_instr(p, TX_BLK, SM_TX, 0xE001);   /* set pins, 1 */
    CHECK(driven(DC), "forced drive");
    tick(20);
    CHECK(driven(DC), "still driven with CS low");
    pin(CS, 1);
    unsigned c = 0;
    while (driven(DC) && c < 40) {
        tick1();
        c++;
    }
    CHECK(c <= 4, "lcd_cs_watch floats GPIO22 %u cycles after CS rises", c);
    epio_free(p);
    hi_c = lo_c = 6;
    gap_c = 6;
    /* 1b. the FM-1's read as felucca-bsp's fm1_sd_open does it (issue #2): the NOP goes out BEFORE it sets the read's
     * baud, i.e. at the panel's 60 MHz (1 + 1 or so cycles a bit), then the reply at 10 MHz. Whether lcd_tx takes
     * the fast NOP as its one byte decides the reply's first byte. mic_example.c's fm1base_read now sets the
     * read's baud first, so the NOP is at 10 MHz too: both cases checked, at a few phases */
    {
        unsigned fast_ok = 0, slow_ok = 0, n = 0;
        unsigned phase[][2] = {{1, 1}, {2, 1}, {1, 2}, {2, 2}};
        for (unsigned k = 0; k < LEN(phase); k++) {
            for (int fast = 1; fast >= 0; fast--) {
                hi_c = lo_c = 7;                 /* the reply: ~10 MHz */
                gap_c = 7;
                nop_hi_c = fast ? phase[k][0] : 0;
                nop_lo_c = fast ? phase[k][1] : 0;
                setup();
                tick(40);
                tx_arm(reply, sizeof reply);
                tick(30);
                read_sel(&rr, sizeof reply, 0);
                int good = 1;
                for (unsigned i = 0; i < sizeof reply; i++)
                    good &= rr.got[i] == reply[i];
                if (fast) fast_ok += good; else slow_ok += good;
                epio_free(p);
            }
            n++;
        }
        nop_hi_c = nop_lo_c = 0;
        hi_c = lo_c = 6;
        gap_c = 6;
        printf("the read with a 60 MHz NOP first: %u of %u phases read right; with a 10 MHz NOP: %u of %u\n", fast_ok, n,
               slow_ok, n);
        CHECK(slow_ok == n, "with the NOP at the read's 10 MHz (fm1base_read's fix), every phase reads the reply right (%u of %u)",
              slow_ok, n);
        CHECK(fast_ok < n, "(and a 60 MHz NOP does break it, as issue #2 found: %u of %u right)", fast_ok, n);
    }

}

int main(void)
{
    printf("lcd_bus.pio: lcd_rx %u instructions on PIO0, lcd_tx %u + lcd_cs_watch %u on PIO1\n", rx_len(), tx_len(),
           LEN(lcd_cs_watch_program_instructions));
    CHECK(rx_len() <= 32 && tx_len() + LEN(lcd_cs_watch_program_instructions) <= 32, "instruction memory");
    test_rx_basic();
    test_rx_rates();
    test_knock();
    test_tx();
    if (fails)
        printf("pio/lcd_bus: %d of %d checks FAILED\n", fails, checks);
    else
        printf("pio/lcd_bus: %d checks, all passed\n", checks);
    return fails != 0;
}
