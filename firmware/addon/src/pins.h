/* The RP2354's pins: hardware/sd-mic-board/netlist.py (U3), the switching design (hardware/sd-mic-board/DESIGN.md). */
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

/* The MSM261DDB019 (PDM, L/R to GND). CLK is side-set; DATA is free-standing (in_pins). GPIO10, between them, is free
 * (it was the I2S WS: 2026-12-15). Both on U3's left side, towards the mic (the data was on GPIO29 until 2026-12-14). */
#define PIN_MIC_CLK 9      /* (the same on a Pico 2: both on its header) */
#define PIN_MIC_DATA 11

/* U11, 8 MB QSPI PSRAM (APS6404L) on the QSPI lines beside the internal flash: the QMI's chip select 1, GPIO_FUNC_XIP_CS1
 * (only GPIO0, 8, 19 or 47 can be). R60 holds it high (deselected) until set up. No driver yet. */
#define PIN_PSRAM_CS 8

/* The card on SPI1, through U9's B side (when the FM-1 hands it over), and its detect switch. On the board: U3's right
 * side, towards U9 (GPIO12-15 and 11 until 2026-12-14). A Pico 2 for bring-up has no GPIO24, 25 or 29 on its header,
 * so it keeps the old pins there, and card detect on GPIO8 (no PSRAM on a Pico 2). */
#ifdef RASPBERRYPI_PICO2
#define PIN_SD_MISO 12     /* SPI1 RX */
#define PIN_SD_CS 13       /* SPI1 CSn, driven as a plain output */
#define PIN_SD_SCK 14      /* SPI1 SCK */
#define PIN_SD_MOSI 15     /* SPI1 TX */
#define PIN_CARD_DET 8
#else
#define PIN_SD_MISO 24     /* SPI1 RX */
#define PIN_SD_CS 25       /* SPI1 CSn, driven as a plain output */
#define PIN_SD_SCK 26      /* SPI1 SCK */
#define PIN_SD_MOSI 27     /* SPI1 TX */
#define PIN_CARD_DET 29
#endif

#define PIN_LED 18

/* The FM-1's bus (J12), watched always, answered after a knock. Consecutive for lcd_bus.pio (CS and SCK are numbers
 * there). */
#define PIN_FM_CS 19       /* the LCD's chip select, through R6 (470R, so GPIO19 may also drive PC7 back): LOW = the
                            * LCD's select, where the FM-1 reaches the RP2354 */
#define PIN_FM_SCK 20
#define PIN_FM_MOSI 21
#define PIN_FM_DC 22       /* J12-2 through R3: the FM-1's D/C (heard); a reply's data (driven only in a read) */

/* The expansion socket J7: GPIO12..17 and GPIO28 (ADC2). Not used by this firmware. */

/* The card-detect switch's sense: 0 = the pin reads low with a card in. CHECK on the TF-01A (DESIGN.md). */
#ifndef CARD_DET_PRESENT_LEVEL
#define CARD_DET_PRESENT_LEVEL 0
#endif
