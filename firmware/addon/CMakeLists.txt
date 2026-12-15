# The SD + mic addon's RP2354 firmware (switching design).
#
#   cmake -S firmware/addon -B firmware/addon/build -DPICO_SDK_PATH=... -DFATFS_SD_PATH=...
#   cmake --build firmware/addon/build
#
# firmware/addon/build.sh does this with the toolchain in .toolchain/ (fetched by .toolchain/fetch.sh), and TinyUSB
# (fetch_tinyusb.sh: the SDK's own lib/tinyusb if it has been initialised, else third_party/tinyusb).
# PICO_BOARD: fmx_addon (the board, RP2354A) or pico2 (a Pico 2 wired the same way, for bring-up).
cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD fmx_addon CACHE STRING "Board: fmx_addon or pico2")
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(pico_sdk_import.cmake)
# TinyUSB: the SDK's submodule if initialised, else ours (fetch_tinyusb.sh). Without it the SDK quietly builds no USB.
if(NOT PICO_TINYUSB_PATH)
    if(EXISTS ${PICO_SDK_PATH}/lib/tinyusb/src/portable/raspberrypi/rp2040)
        set(PICO_TINYUSB_PATH ${PICO_SDK_PATH}/lib/tinyusb)
    elseif(EXISTS ${CMAKE_CURRENT_LIST_DIR}/third_party/tinyusb/src/portable/raspberrypi/rp2040)
        set(PICO_TINYUSB_PATH ${CMAKE_CURRENT_LIST_DIR}/third_party/tinyusb)
    else()
        message(FATAL_ERROR "No TinyUSB: run firmware/addon/fetch_tinyusb.sh (or git submodule update --init lib/tinyusb in the SDK)")
    endif()
endif()
project(fmx_addon C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

# The switching design (hardware/sd-mic-board/DESIGN.md): the RP2354 only listens on the FM-1's LCD bus until FM-1 firmware knocks.
# (The SD card emulator, the 4-bit card driver and carlk3's library are the pre-switching design's: that branch.)
# Core 1: the card when the FM-1 hands it over (sd_spi.c, storage.c, FatFs) and TinyUSB (usb_dev.c: console + drive).
set(FATFS_DIR ${CMAKE_CURRENT_LIST_DIR}/third_party/fatfs)   # ChaN's FatFs R0.15, unmodified (its README.md)
add_executable(fmx_addon
    src/main.c
    src/lcd_bus.c
    src/lcdproto.c
    src/panel.c
    src/mic.c
    src/pdm.c
    src/sd_spi.c
    src/sd_board.c
    src/storage.c
    src/diskio.c
    src/psram.c
    src/wav.c
    src/usb_dev.c
    ${FATFS_DIR}/ff.c
    ${FATFS_DIR}/ffunicode.c
)
target_include_directories(fmx_addon PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src ${FATFS_DIR})
# FatFs as ChaN wrote it: our warnings aren't its style (it is checked by its own tests, not ours)
set_source_files_properties(${FATFS_DIR}/ff.c ${FATFS_DIR}/ffunicode.c PROPERTIES COMPILE_OPTIONS "-w")
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/lcd_bus.pio)
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/pdm_rx.pio)

target_compile_options(fmx_addon PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(fmx_addon
    pico_stdlib
    hardware_pio
    hardware_dma
    hardware_spi
    hardware_clocks
    hardware_uart
    hardware_watchdog
    hardware_xip_cache
    pico_multicore
    pico_unique_id
    tinyusb_device
)

pico_set_program_name(fmx_addon "fmx_addon")
pico_set_program_version(fmx_addon "2.0")
pico_enable_stdio_uart(fmx_addon 0)  # UART0 is the console's own (main.c: its output must never block the bus)
# USB isn't the SDK's stdio either: usb_dev.c runs TinyUSB on core 1 (a CDC port for the console, the card as a drive),
# and the console reaches it through a ring that never blocks (what doesn't fit is dropped, as
# PICO_STDIO_USB_STDOUT_TIMEOUT_US=0 did). The 1200 baud reboot into BOOTSEL is kept, and usb_dev.c has picotool's reset interface too.
pico_enable_stdio_usb(fmx_addon 0)
# the console's 'd' / 'c' keys flip the switches by hand, with no knock: bring-up only, so off unless asked for
option(FMX_CONSOLE_SWITCHES "console keys d / c flip the switches without a knock" OFF)
if(FMX_CONSOLE_SWITCHES)
    target_compile_definitions(fmx_addon PRIVATE FMX_CONSOLE_SWITCHES=1)
endif()
pico_add_extra_outputs(fmx_addon)
