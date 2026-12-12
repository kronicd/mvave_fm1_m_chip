/* The DMA bus path at the PIO level: the real spi_target.pio in epio, its RX FIFO drained by epio's DMA into an SRAM
 * ring (as bus_dma.c's RX channel: 32-bit words, ring wrap on the write address), and the real dmabus.c + sdemu.c
 * reading that ring through head_reg, as on the board. The host side clocks SD commands bit by bit at a real SPI
 * clock, 20 MHz included.
 *
 * What it covers that tests/compat can't: the PIO's byte framing and its deselect marker arriving through a real DMA
 * ring, dmabus.c's head_now() extending the wrapping write address, the ring wrapping under a long transfer, and the
 * lockstep holding with core 1 spinning on dmabus_poll() at a real PIO-cycle pace.
 * What it doesn't: epio has no memory-to-FIFO DMA, so the TX stream is copied into the TX FIFO here as the PIO pulls
 * (one word whenever there's room: what a DREQ-paced channel does), not by an emulated channel.
 *
 *   make -C firmware/addon/tests pio
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "epio.h"

#define PICO_NO_HARDWARE 1
typedef unsigned int uint;
#include SPI_TARGET_HEADER

#include "../../src/backend.h"
#include "../../src/cardinfo.h"
#include "../../src/dmabus.h"
#include "../../src/sd_crc.h"
#include "../../src/sdemu.h"

#define CS 19                /* (pins.h: GPIO19..22) */
#define SCK 20
#define MOSI 21
#define MISO 22
#define SM_RX 0
#define SM_GUARD 1
#define TARGET_LEN ((unsigned)(sizeof sd_spi_target_program_instructions / sizeof(uint16_t)))
#define GUARD_BASE TARGET_LEN
#define DMA_RX 0
#define RING_BITS 10                 /* 1 KiB: 256 words, so a block's 515+ bytes wrap it twice */
#define RING_WORDS (1u << (RING_BITS - 2))
#define RING_ADDR 0x20010000u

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

/* --- the engine and its backend on a RAM disk -------------------------------------------------------------------- */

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

/* --- the board around dmabus.c: epio's registers ----------------------------------------------------------------- */

static epio_t *p;
static uint8_t *sram;                 /* epio's SRAM, as the host sees it */
static uint8_t **cap_slot;            /* the RX channel's write position, a host pointer into sram */
static volatile uint32_t wa_reg;      /* that position as the board's WRITE_ADDR would read, translated to the host */
static volatile uint32_t txf_reg = 0xFFFFFFFFu;   /* the TX FIFO register (a store is an entry) */
static uint32_t stream[520];
static unsigned s_pos, s_len;         /* the TX stream: words left to feed the FIFO */
static uint32_t overflow, misuse;

static void h_push(void *c, uint8_t b) { (void)c; (void)b; }   /* (dmabus writes txf directly: see bus.txf) */
static void h_stream(void *c, unsigned n)
{
    (void)c;
    if (s_len != s_pos)
        misuse++;
    memcpy(stream, bus.txw, n * sizeof stream[0]);
    s_pos = 0;
    s_len = n;
}
static bool h_busy(void *c) { (void)c; return s_pos != s_len; }
static void h_cut(void *c) { (void)c; s_pos = s_len; }
static void h_idle(void *c, uint8_t v)
{
    (void)c;
    epio_force_sm_instr(p, 0, SM_RX, v ? 0xA02B : 0xA023);   /* mov x, ~null / mov x, null */
}
static uint32_t h_head(void *c) { (void)c; return 0; }       /* (unused: head_reg is set) */
static const dmabus_hal_t hal = {0, h_head, h_push, h_stream, h_busy, h_cut, h_idle};

/* The TX side, every PIO cycle: a CPU store to the FIFO register goes in first, then the stream tops it up (DREQ). */
static void tx_feed(void)
{
    if (txf_reg != 0xFFFFFFFFu) {
        if (epio_tx_fifo_depth(p, 0, SM_RX) < 4)
            epio_push_tx_fifo(p, 0, SM_RX, txf_reg);
        else
            overflow++;
        txf_reg = 0xFFFFFFFFu;
    }
    while (s_pos < s_len && epio_tx_fifo_depth(p, 0, SM_RX) < 4)
        epio_push_tx_fifo(p, 0, SM_RX, stream[s_pos++]);
}

static unsigned spin = 8;             /* core 1 gets a look every `spin` PIO cycles (its loop, plus bus wait states) */
static unsigned long cyc;
static unsigned bk;

static void tick(unsigned n)
{
    while (n--) {
        epio_step_cycles(p, 1);
        cyc++;
        wa_reg = (uint32_t)(uintptr_t)*cap_slot;    /* the RX channel's write address, as core 1 reads it */
        tx_feed();
        if (cyc % spin == 0) {
            dmabus_poll(&bus);
            tx_feed();                               /* (what it just queued: the FIFO takes it at once) */
        }
        if (++bk >= 200) {                           /* core 0's backend */
            bk = 0;
            backend_service(&sh, &bd);
        }
    }
}

/* --- the host: SPI mode 0, bit by bit --------------------------------------------------------------------------- */

static unsigned lo_c = 4, hi_c = 4;

static uint8_t level(unsigned pin) { return (epio_read_pin_states(p) >> pin) & 1u; }

static uint8_t x(uint8_t tx)
{
    uint8_t rx = 0;
    for (int b = 7; b >= 0; b--) {
        epio_set_gpio_input_level(p, SCK, 0);
        epio_set_gpio_input_level(p, MOSI, (tx >> b) & 1u);
        tick(lo_c);
        rx = (uint8_t)(rx << 1 | level(MISO));
        epio_set_gpio_input_level(p, SCK, 1);
        tick(hi_c);
    }
    epio_set_gpio_input_level(p, SCK, 0);
    return rx;
}

static void cs(int on)
{
    epio_set_gpio_input_level(p, CS, on);
    tick(20);
}

static uint8_t cmd(uint8_t c, uint32_t a)
{
    cs(0);
    x(0xFF);                                         /* (an LCD byte between commands) */
    cs(1);
    x(0xFF);
    uint8_t f[6] = {(uint8_t)(0x40 | c), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, 0};
    f[5] = (uint8_t)(sd_crc7(f, 5) << 1 | 1);
    for (int i = 0; i < 6; i++)
        x(f[i]);
    uint8_t r = 0xFF;
    for (int i = 0; i < 8 && ((r = x(0xFF)) & 0x80); i++)
        ;                                            /* NCR: the spec's 8 bytes */
    return r;
}

static int rx_block(uint8_t *d)
{
    uint8_t t;
    unsigned w = 20000;
    while ((t = x(0xFF)) == 0xFF && --w)
        ;
    if (t != 0xFE)
        return 0;
    for (int i = 0; i < 512; i++)
        d[i] = x(0xFF);
    uint16_t c = (uint16_t)(x(0xFF) << 8);
    c |= x(0xFF);
    return c == sd_crc16(d, 512);
}

static uint8_t tx_block(const uint8_t *d)
{
    x(0xFF);
    x(0xFE);
    for (int i = 0; i < 512; i++)
        x(d[i]);
    uint16_t c = sd_crc16(d, 512);
    x((uint8_t)(c >> 8));
    x((uint8_t)c);
    uint8_t r = x(0xFF) & 0x1F;                      /* the data response: the byte right after the CRC */
    for (unsigned w = 0; w < 20000 && x(0xFF) != 0xFF; w++)
        ;                                            /* busy */
    return r;
}

/* --- set-up, as bus_dma.c ------------------------------------------------------------------------------------- */

static void setup(void)
{
    p = epio_init();
    for (unsigned i = 0; i < TARGET_LEN; i++)
        epio_set_instr(p, 0, (uint8_t)i, sd_spi_target_program_instructions[i]);
    for (unsigned i = 0; i < 4; i++)
        epio_set_instr(p, 0, (uint8_t)(GUARD_BASE + i), sd_spi_guard_program_instructions[i]);
    epio_sm_reg_t r = {0};
    r.clkdiv = 1u << 16;
    r.execctrl = 1u | (uint32_t)sd_spi_target_wrap_target << 7 | (uint32_t)sd_spi_target_wrap << 12 | (uint32_t)CS << 24;
    r.shiftctrl = (8u << 20) | (8u << 25);
    r.pinctrl = MISO | (MISO << 5) | (MOSI << 15) | (1u << 20) | (1u << 26);
    epio_set_sm_reg(p, 0, SM_RX, &r);
    epio_sm_reg_t g = {0};
    g.clkdiv = 1u << 16;
    g.execctrl = (uint32_t)GUARD_BASE << 7 | (uint32_t)(GUARD_BASE + 3) << 12;
    g.pinctrl = (MISO << 5) | (1u << 26);
    epio_set_sm_reg(p, 0, SM_GUARD, &g);
    for (unsigned pin = CS; pin <= MOSI; pin++)
        epio_set_gpio_input(p, pin);
    epio_set_gpio_input_level(p, CS, 0);
    epio_set_gpio_input_level(p, SCK, 0);
    epio_set_gpio_output_control(p, MISO, 0);
    epio_set_gpio_pull_up(p, MISO, 1);
    epio_force_sm_instr(p, 0, SM_RX, 0xE001);        /* set pins, 1 */
    epio_force_sm_instr(p, 0, SM_RX, 0xA02B);        /* X = 0xFF */
    epio_force_sm_instr(p, 0, SM_RX, 0x0000);        /* jmp entry */
    epio_force_sm_instr(p, 0, SM_GUARD, (uint16_t)GUARD_BASE);

    epio_dma_setup_capture_pio_ring(p, DMA_RX, 0, SM_RX, 2, RING_ADDR, RING_BITS, 32);
    cap_slot = epio_dma_capture_write_slot(p, DMA_RX);
    sram = epio_get_sram_ptr(p);

    sd_crc_init();
    memset(&sh, 0, sizeof sh);
    sdemu_init(&eng, &sh);
    cardinfo_fill(&sh, SECTORS * 2, 0, 0, 1);
    sh.sectors = SECTORS;
    sh.card = CARD_READY;
    uint32_t *ring = (uint32_t *)(void *)(sram + (RING_ADDR - 0x20000000u));
    dmabus_init(&bus, &eng, &hal, ring, RING_WORDS);
    wa_reg = (uint32_t)(uintptr_t)ring;
    bus.head_reg = &wa_reg;
    bus.txf = &txf_reg;
    s_pos = s_len = 0;
    txf_reg = 0xFFFFFFFFu;
    overflow = misuse = 0;
    cyc = bk = 0;

    epio_enable_sm(p, 0, SM_GUARD);
    epio_enable_sm(p, 0, SM_RX);
    tick(40);
}

static void session(const char *what)
{
    setup();
    for (int i = 0; i < 12; i++)                     /* the host's 74+ clocks with the card deselected */
        x(0xFF);
    CHECK(cmd(0, 0) == 0x01, "%s: CMD0 -> idle", what);
    CHECK(cmd(8, 0x1AA) == 0x01, "%s: CMD8", what);
    uint8_t r7[4];
    for (int i = 0; i < 4; i++)
        r7[i] = x(0xFF);
    CHECK(r7[2] == 0x01 && r7[3] == 0xAA, "%s: R7 echoes the check pattern (%02X %02X)", what, r7[2], r7[3]);
    int n = 0;
    while (cmd(55, 0) <= 1 && cmd(41, 1u << 30) != 0 && ++n < 50)
        ;
    CHECK(n < 50, "%s: ACMD41 leaves idle", what);
    CHECK(cmd(58, 0) == 0x00, "%s: CMD58", what);
    uint8_t ocr = x(0xFF);
    for (int i = 0; i < 3; i++)
        x(0xFF);
    CHECK((ocr & 0xC0) == 0xC0, "%s: OCR: powered up, block addressed (%02X)", what, ocr);
    CHECK(cmd(59, 1) == 0x00, "%s: CMD59: CRCs on", what);

    for (unsigned i = 0; i < sizeof disk; i++)
        disk[i] = (uint8_t)(i * 13u + (i >> 9));
    static uint8_t b[512];
    for (uint32_t s = 0; s < 3; s++) {
        uint8_t r = cmd(17, s);
        int ok = r == 0 && rx_block(b);
        CHECK(ok && !memcmp(b, disk + s * 512, 512), "%s: CMD17 sector %u (R1 %02X)", what, (unsigned)s, r);
    }
    for (int i = 0; i < 512; i++)
        b[i] = (uint8_t)(i ^ 0xA5);
    uint8_t r = cmd(24, 9);
    uint8_t tok = r == 0 ? tx_block(b) : 0xEE;
    for (int i = 0; i < 4000; i++)
        tick(1);
    backend_service(&sh, &bd);
    CHECK(r == 0 && tok == 0x05, "%s: CMD24: R1 %02X, data response %02X", what, r, tok);
    CHECK(!memcmp(disk + 9 * 512, b, 512), "%s: CMD24: the block is on the disk", what);
    CHECK(cmd(13, 0) == 0x00 && x(0xFF) == 0x00, "%s: CMD13 after: no error", what);
    CHECK(overflow == 0 && misuse == 0, "%s: TX FIFO overflows %u, overlapping streams %u", what, overflow, misuse);
    epio_free(p);
}

int main(void)
{
    struct { unsigned lo, hi, spin; const char *name; } runs[] = {
        {4, 4, 8, "18.75 MHz, core 1 every 8 PIO cycles"},
        {4, 3, 8, "20 MHz (4+3), core 1 every 8"},
        {3, 4, 8, "20 MHz (3+4), core 1 every 8"},
        {6, 6, 8, "12.5 MHz, core 1 every 8"},
        {4, 3, 40, "20 MHz, core 1 every 40 (well behind)"},
        {6, 6, 90, "12.5 MHz, core 1 every 90 (most of a byte)"},
    };
    for (unsigned k = 0; k < sizeof runs / sizeof runs[0]; k++) {
        lo_c = runs[k].lo;
        hi_c = runs[k].hi;
        spin = runs[k].spin;
        session(runs[k].name);
    }
    printf("the DMA bus path through spi_target.pio and an epio DMA ring: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
