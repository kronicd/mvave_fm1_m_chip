/* The RP2354's pins: hardware/sd-mic-board/netlist.py (U3), the switching design (switch_plan.md). */
#pragma once

#define PIN_UART_TX 0      /* debug console (also on USB, through the tab's cable), 115200 */
#define PIN_UART_RX 1

/* The LCD on SPI0, through U8's B side (in display mode) */
#define PIN_LCD_SCK 2      /* SPI0 SCK */
#define PIN_LCD_MOSI 3     /* SPI0 TX */
#define PIN_LCD_DC 4       /* a plain output (SPI0's RX pin, not used as one) */
#define PIN_LCD_CS 5       /* the panel's CS, a plain output (R34 holds it high while U8 switches) */

/* The switches' selects. 4.7k pull-downs: the FM-1's side (m-card mode) whenever the RP2354 isn't driving them */
#define PIN_SEL_SD 6       /* U9: the card. High = the RP2354's */
#define PIN_SEL_LCD 7      /* U8: the panel. High = the RP2354's */

/* The ICS-43432 (I2S). BCLK and WS consecutive: the PIO side-sets both */
#define PIN_MIC_SD 8
#define PIN_MIC_BCLK 9
#define PIN_MIC_WS 10

#define PIN_CARD_DET 11

/* The card on SPI1, through U9's B side (when the FM-1 hands it over) */
#define PIN_SD_MISO 12     /* SPI1 RX */
#define PIN_SD_CS 13       /* SPI1 CSn, driven as a plain output */
#define PIN_SD_SCK 14      /* SPI1 SCK */
#define PIN_SD_MOSI 15     /* SPI1 TX */

#define PIN_LED 18

/* The FM-1's bus (J12), watched always, answered after a knock. Consecutive for lcd_bus.pio (CS and SCK are numbers
 * there). */
#define PIN_FM_CS 19       /* the LCD's chip select: LOW = the LCD's select, where the FM-1 reaches the RP2354 */
#define PIN_FM_SCK 20
#define PIN_FM_MOSI 21
#define PIN_FM_DC 22       /* J12-2 through R3: the FM-1's D/C (heard); a reply's data (driven only in a read) */

/* The expansion socket J7: GPIO16, 17, 24, 25, 26..28 */

/* The card-detect switch's sense: 0 = the pin reads low with a card in. CHECK on the TF-01A (DESIGN.md). */
#ifndef CARD_DET_PRESENT_LEVEL
#define CARD_DET_PRESENT_LEVEL 0
#endif
