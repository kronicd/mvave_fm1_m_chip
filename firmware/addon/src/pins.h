/* The RP2354's pins: hardware/sd-mic-board/netlist.py (U3). A Pico 2 wired the same way runs this firmware too. */
#pragma once

#define PIN_UART_TX 0      /* debug console, 115200 */
#define PIN_UART_RX 1

/* The FM-1's J12 (SPI mode 0). GPIO19..22 are consecutive for the PIO programs (spi_target.pio has CS and SCK as
 * numbers). On the RP2354's right side, the side facing J2 / J3 on the board; all four on a Pico 2's header too
 * (GPIO23..25 aren't: the Pico 2 uses them). Were GPIO2..5 until 2026-12-12. */
#define PIN_LCD_CS 19      /* LCD's chip select: HIGH = the FM-1 is talking to "the card" */
#define PIN_SCK 20
#define PIN_MOSI 21
#define PIN_MISO 22        /* driven only while PIN_LCD_CS is high (spi_target.pio's guard) */

#define PIN_EXT_SEL 6      /* pad: a spare 74HC595 output, if ever wired. Unused */

/* The ICS-43432 (I2S). BCLK and WS consecutive: the PIO side-sets both */
#define PIN_MIC_SD 8
#define PIN_MIC_BCLK 9
#define PIN_MIC_WS 10

/* The microSD socket (4-bit SD, carlk3's layout: CLK = D0 - 2, D0..D3 consecutive) */
#define PIN_CARD_DET 11
#define PIN_SDIO_CLK 12
#define PIN_SDIO_CMD 13
#define PIN_SDIO_D0 14     /* D1..D3: 15..17 */

#define PIN_LED 18

/* The card-detect switch's sense: 0 = the pin reads low with a card in. CHECK on the TF-01A (DESIGN.md). */
#ifndef CARD_DET_PRESENT_LEVEL
#define CARD_DET_PRESENT_LEVEL 0
#endif
/* 1: ignore the switch and treat a card as always in (a socket without one, or while bringing up) */
#ifndef CARD_DET_IGNORE
#define CARD_DET_IGNORE 0
#endif
