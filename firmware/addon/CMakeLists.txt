# The SD + mic addon's RP2354 firmware (switching design).
#
#   cmake -S firmware/addon -B firmware/addon/build -DPICO_SDK_PATH=... -DFATFS_SD_PATH=...
#   cmake --build firmware/addon/build
#
# firmware/addon/build.sh does this with the toolchain in .toolchain/ (fetched by .toolchain/fetch.sh).
# PICO_BOARD: fmx_addon (the board, RP2354A) or pico2 (a Pico 2 wired the same way, for bring-up).
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD fmx_addon CACHE STRING "Board: fmx_addon or pico2")
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(pico_sdk_import.cmake)
project(fmx_addon C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

# The switching design (hardware/sd-mic-board/DESIGN.md): the RP2354 only listens on the FM-1's LCD bus until FM-1 firmware knocks.
# (The SD card emulator, the 4-bit card driver and carlk3's library are the pre-switching design's: that branch.)
add_executable(fmx_addon
    src/main.c
    src/lcd_bus.c
    src/lcdproto.c
    src/panel.c
    src/mic.c
)
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/lcd_bus.pio)
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/i2s_rx.pio)

target_compile_options(fmx_addon PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(fmx_addon
    pico_stdlib
    hardware_pio
    hardware_dma
    hardware_spi
    hardware_clocks
    hardware_uart
    hardware_watchdog
)

pico_set_program_name(fmx_addon "fmx_addon")
pico_set_program_version(fmx_addon "2.0")
pico_enable_stdio_uart(fmx_addon 0)  # UART0 is the console's own (main.c: its output must never block the bus)
pico_enable_stdio_usb(fmx_addon 1)   # the debug console on USB too (through the tab's cable)
# a USB host that isn't reading drops the output at once instead of holding the main loop for 500 ms
target_compile_definitions(fmx_addon PRIVATE PICO_STDIO_USB_STDOUT_TIMEOUT_US=0)
# the console's 'd' / 'c' keys flip the switches by hand, with no knock: bring-up only, so off unless asked for
option(FMX_CONSOLE_SWITCHES "console keys d / c flip the switches without a knock" OFF)
if(FMX_CONSOLE_SWITCHES)
    target_compile_definitions(fmx_addon PRIVATE FMX_CONSOLE_SWITCHES=1)
endif()
pico_add_extra_outputs(fmx_addon)
