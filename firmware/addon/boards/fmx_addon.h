/* The SD + mic addon board: RP2354A (RP2350A + 2 MB flash in the package), 12 MHz crystal (ABM8-272-T3).
 * hardware/sd-mic-board/netlist.py. Preprocessor only: this header is also included by assembler. */

// pico_cmake_set PICO_PLATFORM=rp2350

#ifndef _BOARDS_FMX_ADDON_H
#define _BOARDS_FMX_ADDON_H

#define FMX_ADDON_BOARD 1

#define PICO_RP2350A 1

#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 0
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 1
#endif

#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 18
#endif

/* The RP2354's stacked flash (2 MB, on QSPI CS0) */
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1
#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif
// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (2 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (2 * 1024 * 1024)
#endif

#ifndef XOSC_HZ
#define XOSC_HZ 12000000u
#endif

/* The crystal's start-up wait, in ms: the SDK's default is 6. The FM-1 and the addon power up together, and the
 * sooner core 1 answers, the less chance an early CMD0 (Optimist's boot probe) goes unanswered (todo.md section 5).
 * The datasheet's 1 ms is for this very crystal and load (ABM8-272-T3, 15 pF, 1 kOhm, Raspberry Pi's design guide);
 * 2 keeps some margin. The SDK's other boards only ever raise it (16, 64) for slow crystals: if bring-up shows a
 * board that hangs or runs wrong at power-up, raise this first. */
#ifndef PICO_XOSC_STARTUP_DELAY_MULTIPLIER
#define PICO_XOSC_STARTUP_DELAY_MULTIPLIER 2
#endif

// pico_cmake_set_default PICO_RP2350_A2_SUPPORTED = 1
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif
