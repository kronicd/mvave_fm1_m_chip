/* The ST7789V on SPI0 (through U8's B side), for display mode: what the FM-1 sends is passed on, and fills are drawn
 * here. Core 0. */
#pragma once

#define PANEL_MEM_W 240u                   /* the ST7789V's frame memory, 240 x 320 (the FM-1 shows 240 x 240 of it) */
#define PANEL_MEM_H 320u
#include <stdbool.h>
#include <stdint.h>

/* SPI0's clock. The ST7789V's datasheet rates its serial write cycle at 66 ns (about 15 MHz); panels like the FM-1's
 * commonly run at 60 MHz (fm1-base drives this one at 60). 31.25 MHz: twice the FM-1's own clock in this mode, so
 * passing its bytes on keeps up. */
#ifndef PANEL_SPI_HZ
#define PANEL_SPI_HZ 31250000u
#endif

void panel_init(void);
void panel_byte(bool dc, uint8_t b);   /* a byte as the FM-1 sent it (D/C low: a command) */
void panel_end(void);                  /* the FM-1's selection ended: flush, the panel's CS high */
/* A fill: started here (clipped, CASET / RASET / RAMWR), its pixels then sent PANEL_FILL_SLICE at a time by
 * panel_fill_step from the main loop, so the FM-1's bus is drained between slices. The FM-1's own bytes (panel_byte)
 * finish a fill still in progress first */
/* The FM-1's bytes and a selection's end that come while a fill is going out are held and replayed after it (panel_busy). */
bool panel_busy(void);                 /* a fill, or bytes held behind one, still to go out */
void panel_fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t rgb565);
#define PANEL_FILL_SLICE 64u              /* pixels a step: 128 bytes, ~33 us at 31.25 MHz, inside the FM-1's 50 us
                                           * read delay */
bool panel_fill_step(void);            /* one slice of a fill in progress; false: none */
void panel_fill_finish(void);          /* the rest of a fill in progress, now (before U8 goes back to the FM-1) */
uint32_t panel_bytes(void);
uint32_t panel_hold_overflows(void);   /* times the hold of bytes behind a fill filled up and the fill was finished at once */
