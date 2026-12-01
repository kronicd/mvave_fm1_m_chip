# The SD + mic addon's RP2354 firmware.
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

# carlk3's no-OS-FatFS-SD-SDIO-SPI-RPi-Pico (Apache-2.0): only its SD driver is used, not its FatFs
set(FATFS_SD_PATH ${CMAKE_CURRENT_LIST_DIR}/../../.toolchain/no-OS-FatFS CACHE PATH "carlk3's library")
add_subdirectory(${FATFS_SD_PATH}/src no-OS-FatFS)

# The bus: bus_dma.c (the default: DMA moves the bytes, core 1 works per command and per block: dmabus.c), or, with
# -DFMX_BUS_DMA=OFF, bus.c (core 1 steps every byte). The DMA path is the one that fits core 1's budget at 20 MHz
# (todo.md, section 1); bus.c is kept to compare against during bring-up.
option(FMX_BUS_DMA "SPI bus by DMA (bus_dma.c) instead of per byte (bus.c)" ON)
if(FMX_BUS_DMA)
    set(BUS_SRC src/bus_dma.c src/dmabus.c)
else()
    set(BUS_SRC src/bus.c)
endif()

add_executable(fmx_addon
    src/main.c
    ${BUS_SRC}
    src/card.c
    src/mic.c
    src/sdemu.c
    src/sd_crc.c
    src/cardinfo.c
    src/backend.c
    src/vendor.c
)
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/spi_target.pio)
pico_generate_pio_header(fmx_addon ${CMAKE_CURRENT_LIST_DIR}/src/i2s_rx.pio)

target_compile_options(fmx_addon PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(fmx_addon
    pico_stdlib
    pico_multicore
    hardware_pio
    hardware_dma
    hardware_clocks
    no-OS-FatFS-SD-SDIO-SPI-RPi-Pico
)

pico_set_program_name(fmx_addon "fmx_addon")
pico_set_program_version(fmx_addon "0.1")
pico_enable_stdio_uart(fmx_addon 1)
pico_enable_stdio_usb(fmx_addon 0)
pico_add_extra_outputs(fmx_addon)
