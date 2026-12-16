/* panel.c on the host, against a recorded SPI0 (panel_stub/): a fill goes out in slices (issue #2: a 240 x 240 fill
 * in one go, ~30 ms, let the FM-1's 10 MHz traffic lap the bus's RX ring, ~3.3 ms), each slice short enough for the
 * bus loop; the slices add up to the window; and nothing the FM-1 sends, a new fill, or U8 going back interleaves
 * with a fill still in progress. */
#include <stdio.h>
#include <string.h>

#include "hardware/spi.h"
#include "panel.h"
#include "pins.h"

bool pin_level[32];

typedef struct {
    uint8_t b;
    bool cs, dc;
} sent_t;
static sent_t sent[400000];
static size_t nsent;

void spi_write_blocking(spi_inst_t *s, const uint8_t *p, size_t n)
{
    (void)s;
    for (size_t i = 0; i < n && nsent < sizeof sent / sizeof sent[0]; i++)
        sent[nsent++] = (sent_t){p[i], pin_level[PIN_LCD_CS], pin_level[PIN_LCD_DC]};
}

static int fails, checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(c)) {                                                                                                    \
            fails++;                                                                                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

/* the window's commands and arguments, at sent[at]: CASET x0 x1, RASET y0 y1, RAMWR. Returns the index after RAMWR */
static size_t check_window(size_t at, unsigned x0, unsigned y0, unsigned x1, unsigned y1, const char *what)
{
    const uint8_t want[] = {0x2A, x0 >> 8, x0 & 255, x1 >> 8, x1 & 255, 0x2B, y0 >> 8, y0 & 255, y1 >> 8, y1 & 255, 0x2C};
    const bool cmd[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bool ok = at + sizeof want <= nsent;
    for (size_t i = 0; ok && i < sizeof want; i++)
        ok = sent[at + i].b == want[i] && sent[at + i].dc == !cmd[i] && !sent[at + i].cs;
    CHECK(ok, "%s: CASET / RASET / RAMWR for (%u,%u)-(%u,%u)", what, x0, y0, x1, y1);
    return at + sizeof want;
}

/* n pixels of colour c from sent[at], as data with the panel selected */
static bool pixels_at(size_t at, uint32_t n, uint16_t c)
{
    if (at + 2u * n > nsent)
        return false;
    for (uint32_t i = 0; i < n; i++) {
        const sent_t *h = &sent[at + 2u * i], *l = h + 1;
        if (h->b != c >> 8 || l->b != (c & 255) || !h->dc || !l->dc || h->cs || l->cs)
            return false;
    }
    return true;
}

int main(void)
{
    panel_init();
    CHECK(pin_level[PIN_LCD_CS], "deselected after init");

    /* 1. A full 240 x 240 fill: started, nothing of its pixels yet; then step by step, each step short */
    nsent = 0;
    panel_fill(0, 0, 239, 239, 0xF800);
    size_t px0 = check_window(0, 0, 0, 239, 239, "full fill");
    CHECK(nsent == px0, "panel_fill only sets the window up (%zu bytes sent, want %zu)", nsent, px0);
    CHECK(!pin_level[PIN_LCD_CS], "the panel stays selected in RAMWR");
    unsigned steps = 0;
    size_t most = 0, before = nsent;
    while (panel_fill_step()) {
        size_t n = nsent - before;
        if (n > most)
            most = n;
        before = nsent;
        steps++;
        if (nsent - px0 < 240u * 240u * 2u && pin_level[PIN_LCD_CS]) {
            CHECK(0, "deselected mid-fill, after step %u", steps);
            break;
        }
    }
    CHECK(nsent - px0 == 240u * 240u * 2u, "the slices add up to the window: %zu bytes", nsent - px0);
    CHECK(pixels_at(px0, 240u * 240u, 0xF800), "every pixel red, as data, selected");
    CHECK(steps == 240u * 240u / PANEL_FILL_SLICE, "%u steps (want %u)", steps, 240u * 240u / PANEL_FILL_SLICE);
    CHECK(most <= 2u * PANEL_FILL_SLICE + 1u, "a step sends at most %u bytes (sent %zu)", 2u * PANEL_FILL_SLICE + 1u, most);
    /* a step's time at the panel's clock, against the FM-1's FMX_READ_DELAY_US (50 us) */
    double us = most * 8.0 / (PANEL_SPI_HZ / 1e6);
    CHECK(us < 50.0, "a step is %.1f us of SPI (under 50 us)", us);
    CHECK(pin_level[PIN_LCD_CS], "deselected when the fill is done");
    CHECK(!panel_fill_step(), "nothing more to step");

    /* 2. A selection ending (panel_end) mid-fill: the fill carries on, the panel stays selected */
    nsent = 0;
    panel_fill(10, 20, 19, 29, 0x07E0);
    px0 = check_window(0, 10, 20, 19, 29, "small fill");
    panel_fill_step();
    panel_end();
    CHECK(!pin_level[PIN_LCD_CS], "panel_end mid-fill leaves the panel selected");
    while (panel_fill_step())
        ;
    CHECK(nsent - px0 == 100u * 2u && pixels_at(px0, 100, 0x07E0), "the fill still completes: %zu bytes", nsent - px0);
    CHECK(pin_level[PIN_LCD_CS], "and deselects");

    /* 3. The FM-1's bytes mid-fill: the fill's pixels all go first, then the FM-1's command, nothing interleaved */
    nsent = 0;
    panel_fill(0, 0, 99, 99, 0x001F);
    px0 = check_window(0, 0, 0, 99, 99, "fill under the FM-1");
    panel_fill_step();
    panel_byte(false, 0x2A);
    panel_byte(true, 0x00);
    panel_end();
    /* the FM-1's bytes are held, not drawn at once: the call sends nothing more (issue #4: it used to finish the whole
     * fill, tens of ms, inside the bus loop) */
    CHECK(panel_busy() && nsent - px0 <= 2u * PANEL_FILL_SLICE, "bytes behind a fill are held (%zu bytes sent)", nsent - px0);
    CHECK(!pin_level[PIN_LCD_CS], "and the panel stays selected");
    {
        size_t most3 = 0, b3 = nsent;
        while (panel_fill_step()) {
            if (nsent - b3 > most3)
                most3 = nsent - b3;
            b3 = nsent;
        }
        CHECK(most3 <= 2u * PANEL_FILL_SLICE + 1u, "no step sends more than a slice (%zu)", most3);
        CHECK(!panel_busy(), "idle once everything is out");
    }
    CHECK(nsent == px0 + 100u * 100u * 2u + 2u, "the fill, then the FM-1's 2 bytes (%zu bytes)", nsent - px0);
    CHECK(pixels_at(px0, 100u * 100u, 0x001F), "the fill's pixels whole");
    size_t f = px0 + 100u * 100u * 2u;
    CHECK(nsent >= f + 2 && sent[f].b == 0x2A && !sent[f].dc && sent[f + 1].b == 0 && sent[f + 1].dc,
          "the FM-1's CASET after it");
    CHECK(f + 2 <= nsent && sent[f].cs == false, "(the FM-1's bytes with the panel selected)");
    CHECK(pin_level[PIN_LCD_CS], "deselected at the FM-1's end");
    CHECK(!panel_fill_step(), "no fill left after the FM-1's bytes");

    /* 4. A new fill mid-fill: the first finishes, then the second's window */
    nsent = 0;
    panel_fill(0, 0, 9, 9, 0x1111);
    px0 = check_window(0, 0, 0, 9, 9, "first fill");
    panel_fill(5, 5, 6, 6, 0x2222);
    CHECK(pixels_at(px0, 100, 0x1111), "the first fill's 100 pixels whole");
    size_t w2 = check_window(px0 + 200u, 5, 5, 6, 6, "second fill");
    while (panel_fill_step())
        ;
    CHECK(nsent == w2 + 8u && pixels_at(w2, 4, 0x2222), "then the second's 4 pixels");

    /* 5. U8 going back mid-fill (main.c's h_set_display): panel_fill_finish completes it now and deselects */
    nsent = 0;
    panel_fill(0, 0, 239, 239, 0xFFFF);
    px0 = check_window(0, 0, 0, 239, 239, "fill before the handback");
    for (int i = 0; i < 10; i++)
        panel_fill_step();
    panel_fill_finish();
    CHECK(nsent - px0 == 240u * 240u * 2u && pixels_at(px0, 240u * 240u, 0xFFFF), "finished whole on the handback");
    CHECK(pin_level[PIN_LCD_CS], "deselected before U8 moves");
    panel_fill_finish();
    CHECK(nsent - px0 == 240u * 240u * 2u, "a second finish sends nothing");

    /* 6. Clipping (a wild FILL) and an empty window */
    nsent = 0;
    panel_fill(230, 310, 65535, 65535, 0x0F0F);
    px0 = check_window(0, 230, 310, 239, 319, "clipped fill");
    while (panel_fill_step())
        ;
    CHECK(nsent - px0 == 10u * 10u * 2u, "clipped to the frame memory: %zu bytes", nsent - px0);
    nsent = 0;
    panel_fill(50, 50, 40, 40, 0);
    CHECK(nsent == 0 && !panel_fill_step(), "an empty window sends nothing");

    /* 7. Held bytes keep their order, a selection end behind them comes last, a full hold falls back to finishing */
    nsent = 0;
    panel_fill(0, 0, 3, 3, 0x1234);
    px0 = check_window(0, 0, 0, 3, 3, "fill with a hold behind it");
    for (unsigned i = 0; i < 50; i++)
        panel_byte(i & 1u, (uint8_t)i);
    CHECK(nsent == px0 && panel_busy(), "50 bytes held, none sent");
    while (panel_fill_step())
        ;
    CHECK(pixels_at(px0, 16, 0x1234) && nsent == px0 + 32u + 50u, "fill, then the 50 bytes (%zu)", nsent - px0);
    bool order = true;
    for (unsigned i = 0; i < 50; i++)
        order &= sent[px0 + 32u + i].b == (uint8_t)i;
    CHECK(order, "in the order sent");
    nsent = 0;
    panel_fill(0, 0, 239, 239, 0x4321);
    px0 = check_window(0, 0, 0, 239, 239, "fill under a flood");
    for (unsigned i = 0; i < 6000; i++)
        panel_byte(true, (uint8_t)i);
    CHECK(nsent >= px0 + 240u * 240u * 2u && panel_hold_overflows() == 1, "a full hold finishes the fill (the old way), counted");
    while (panel_fill_step())
        ;
    panel_end();                           /* (the last bytes sit in the panel's buffer until the selection ends) */
    CHECK(nsent == px0 + 240u * 240u * 2u + 6000u, "and nothing is lost: %zu", nsent - px0);

    printf("panel: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
