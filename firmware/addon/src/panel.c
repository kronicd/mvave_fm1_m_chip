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
    if (!fill_left)
        return;
    fill_send(fill_left);
    panel_end();
}

void panel_byte(bool dc, uint8_t b)
{
    panel_fill_finish();
    if (!dc) {
        command(b);
        return;
    }
    buf[fill++] = b;
    if (fill == sizeof buf)
        flush();
}

void panel_end(void)
{
    if (fill_left)
        return;                        /* (a fill in progress keeps the panel selected: panel_fill_step finishes it) */
    flush();
    if (cs_low) {
        gpio_put(PIN_LCD_CS, 1);
        cs_low = false;
    }
}

static void data(const uint8_t *p, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        panel_byte(true, p[i]);
}

void panel_fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t c)
{
    if (x1 >= PANEL_MEM_W)                 /* clipped to the ST7789's frame memory: a wild FILL (0..65535) would hold */
        x1 = PANEL_MEM_W - 1u;             /* the bus loop for seconds and the watchdog would reset the board */
    if (y1 >= PANEL_MEM_H)
        y1 = PANEL_MEM_H - 1u;
    if (x1 < x0 || y1 < y0)
        return;
    panel_fill_finish();                   /* (a fill still in progress: its pixels before this one's window) */
    uint8_t ca[4] = {(uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1};
    uint8_t ra[4] = {(uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1};
    command(0x2A);                         /* CASET */
    data(ca, 4);
    command(0x2B);                         /* RASET */
    data(ra, 4);
    command(0x2C);                         /* RAMWR */
    fill_rgb = c;
    fill_left = (uint32_t)(x1 - x0 + 1u) * (uint32_t)(y1 - y0 + 1u);   /* (sent by panel_fill_step, in slices) */
}

bool panel_fill_step(void)
{
    if (!fill_left)
        return false;
    fill_send(fill_left < PANEL_FILL_SLICE ? fill_left : PANEL_FILL_SLICE);
    if (!fill_left)
        panel_end();
    return true;
}

uint32_t panel_bytes(void) { return total; }
