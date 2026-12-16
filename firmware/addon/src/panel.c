#include "panel.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pins.h"

#define PANEL_SPI spi0

static uint8_t buf[512];
static unsigned fill;
static bool cs_low;
static uint32_t total;
/* a FILL in progress: its pixels still to send, in slices from the main loop (panel_fill_step), so the bus loop keeps
 * draining between them. A 240 x 240 fill is ~30 ms of SPI; held in one go it let 10 MHz traffic lap the bus's RX ring
 * (~3.3 ms) and lose data (issue #2). The panel stays selected, in RAMWR, from slice to slice */
static uint32_t fill_left;
static uint16_t fill_rgb;
/* The FM-1's own bytes (and a selection's end) that arrive while a fill is still going out are held here and replayed,
 * in order, from panel_fill_step once it is done, so they never make the fill finish inside the bus loop (a second fill
 * after one slice of 240 x 240 took 115,083 bytes, ~37 ms, in one call: issue #4). Only a full queue falls back to finishing
 * the fill at once. */
#define PEND_MAX 4096u                     /* 8 KiB: about 4 ms of the FM-1 at its fastest, and what a fill ahead of it lets pile up */
static uint32_t hold_overflows;
static uint16_t pend[PEND_MAX];            /* D/C in bit 8 */
static unsigned pend_n, pend_rd;
static bool end_req;                       /* a selection's end came while busy */
static void pend_replay(unsigned n);
static void end_now(void);

void panel_init(void)
{
    spi_init(PANEL_SPI, PANEL_SPI_HZ);
    spi_set_format(PANEL_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(PIN_LCD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_LCD_MOSI, GPIO_FUNC_SPI);
    gpio_init(PIN_LCD_DC);
    gpio_set_dir(PIN_LCD_DC, true);
    gpio_put(PIN_LCD_DC, 1);
    gpio_init(PIN_LCD_CS);
    gpio_set_dir(PIN_LCD_CS, true);
    gpio_put(PIN_LCD_CS, 1);               /* deselected (and R34 holds it high while U8 switches) */
}

static void select(void)
{
    if (!cs_low) {
        gpio_put(PIN_LCD_CS, 0);
        cs_low = true;
    }
}

static void flush(void)
{
    if (!fill)
        return;
    select();
    gpio_put(PIN_LCD_DC, 1);
    spi_write_blocking(PANEL_SPI, buf, fill);
    total += fill;
    fill = 0;
}

static void command(uint8_t c)
{
    flush();
    select();
    gpio_put(PIN_LCD_DC, 0);
    spi_write_blocking(PANEL_SPI, &c, 1);
    gpio_put(PIN_LCD_DC, 1);
    total++;
}

static void fill_send(uint32_t pixels)
{
    for (uint32_t i = 0; i < pixels; i++) {
        buf[fill++] = (uint8_t)(fill_rgb >> 8);    /* RGB565, high byte first, as the FM-1 sends it */
        buf[fill++] = (uint8_t)fill_rgb;
        if (fill >= sizeof buf - 1u)
            flush();
    }
    fill_left -= pixels;
    flush();                           /* (a slice out now: each step one short burst, not every 4th a long one) */
}

/* whatever of a fill is left, in one go, then the panel deselected as the old one-go fill did: before the FM-1's own
 * bytes (rare: the FM-1 drawing over the RP2354's fill), a new fill, or U8 going back, so they never interleave in
 * the panel's RAMWR */
void panel_fill_finish(void)
{
    if (!panel_busy())
        return;
    if (fill_left)
        fill_send(fill_left);
    pend_replay(~0u);
    end_req = false;
    end_now();
}

static void end_now(void)
{
    flush();
    if (cs_low) {
        gpio_put(PIN_LCD_CS, 1);
        cs_low = false;
    }
}

static void byte_now(bool dc, uint8_t b)
{
    if (!dc) {
        command(b);
        return;
    }
    buf[fill++] = b;
    if (fill == sizeof buf)
        flush();
}

bool panel_busy(void) { return fill_left || pend_n > pend_rd; }

/* the held bytes, n of them (all: 0) */
static void pend_replay(unsigned n)
{
    while (pend_rd < pend_n && n--) {
        byte_now(pend[pend_rd] >> 8, (uint8_t)pend[pend_rd]);
        pend_rd++;
    }
    if (pend_rd == pend_n)
        pend_rd = pend_n = 0;
}

void panel_byte(bool dc, uint8_t b)
{
    if (panel_busy()) {
        if (pend_n < PEND_MAX) {
            pend[pend_n++] = (uint16_t)(b | (dc ? 0x100u : 0u));
            return;
        }
        hold_overflows++;              /* (the hold is full: the old way, the fill all at once. Counted; the client should have
                                        * waited for FMX_ST_BUSY) */
        panel_fill_finish();
    }
    byte_now(dc, b);
}

void panel_end(void)
{
    if (panel_busy()) {
        end_req = true;                /* (panel_fill_step ends it once the fill and what is behind it are out) */
        return;
    }
    end_now();
}

void panel_fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t c)
{
    if (x1 >= PANEL_MEM_W)                 /* clipped to the ST7789's frame memory: a wild FILL (0..65535) would hold */
        x1 = PANEL_MEM_W - 1u;             /* the bus loop for seconds and the watchdog would reset the board */
    if (y1 >= PANEL_MEM_H)
        y1 = PANEL_MEM_H - 1u;
    if (x1 < x0 || y1 < y0)
        return;
    panel_fill_finish();                   /* (a fill still in progress: its pixels before this one's window; lcdproto.c
                                            * starts one only when panel_busy is false) */
    uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    command(0x2A);                         /* CASET */
    for (unsigned i = 0; i < 4u; i++)
        byte_now(true, ca[i]);
    command(0x2B);                         /* RASET */
    for (unsigned i = 0; i < 4u; i++)
        byte_now(true, ra[i]);
    command(0x2C);                         /* RAMWR */
    fill_rgb = c;
    fill_left = (uint32_t)(x1 - x0 + 1u) * (uint32_t)(y1 - y0 + 1u);   /* (sent by panel_fill_step, in slices) */
}

bool panel_fill_step(void)
{
    if (!panel_busy())
        return false;
    if (fill_left)
        fill_send(fill_left < PANEL_FILL_SLICE ? fill_left : PANEL_FILL_SLICE);
    else
        pend_replay(PANEL_FILL_SLICE * 2u);     /* (the held bytes, a slice's worth at a time) */
    if (!panel_busy()) {
        end_req = false;                        /* a fill ends with the panel deselected, as before */
        end_now();
    }
    return true;
}

uint32_t panel_bytes(void) { return total; }
uint32_t panel_hold_overflows(void) { return hold_overflows; }
