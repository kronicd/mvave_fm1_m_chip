# Host tests: the SD emulator, its registers, the backend and the CMD56 pages, against a simulated FM-1 driver.
#   make -C firmware/addon/tests
CC ?= cc
# the toolchain .toolchain/fetch.sh set up for this host (ARM_GCC_BIN, PIOASM, EPIO, EPIO_LIB, PYTHON); each can be
# overridden on the command line, and each test that needs one skips with a message when it is missing
TOOLCHAIN := $(abspath ../../../.toolchain)
ifeq ($(shell uname -s)-$(shell uname -m),Linux-x86_64)
-include $(TOOLCHAIN)/linux-x86_64/env.mk
else
-include $(TOOLCHAIN)/env.mk
endif
ARM_GCC_BIN ?=
ARMCC := $(if $(ARM_GCC_BIN),$(ARM_GCC_BIN)/arm-none-eabi-gcc,arm-none-eabi-gcc)
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
SRC = test_sdemu.c ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c ../../common/fmx_client.c

all: test compat mic core1 timing pio

test: test_sdemu test_sdemu_buf test_dmabus_stats
	./test_sdemu
	./test_sdemu_buf
	./test_dmabus_stats

compat:                       # the addon against fm1-base's, Optimist's and m-bootloader's real SD code (refs/)
	$(MAKE) -C compat

test_sdemu: $(SRC) ../src/*.h ../../common/*.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

BSRC = test_sdemu_buf.c ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c
test_sdemu_buf: $(BSRC) ../src/*.h
	$(CC) $(CFLAGS) -o $@ $(BSRC)

# dmabus.c's bring-up counters: each fires on its fault and only then, and an overrun leaves the bus working
DSRC = test_dmabus_stats.c ../src/dmabus.c ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c
test_dmabus_stats: $(DSRC) ../src/*.h
	$(CC) $(CFLAGS) -o $@ $(DSRC)

# Everything core 1 can reach is in RAM (a flash cache miss would stall it past the bus's deadlines), checked on the
# built firmware: firmware/addon/build.sh first. Skipped with a message if there's no build.
FW_ELF ?= ../build/fmx_addon.elf
core1:
	@if [ -f $(FW_ELF) ]; then \
	  $(PYTHON) core1_ram.py $(FW_ELF) $(if $(ARM_GCC_BIN),$(ARM_GCC_BIN)/arm-none-eabi-objdump,arm-none-eabi-objdump); \
	else echo "core1: skipped (no firmware build: firmware/addon/build.sh)"; fi

# core 1's cycles per byte on an emulated Cortex-M33 (needs arm-none-eabi-gcc and python with unicorn + capstone;
# PYTHON=... picks the interpreter). Skipped with a message when they are missing. Built as the firmware is (-O3).
# The byte path (bus.c) FAILS its budget at 20 MHz: that is why the DMA path exists.
PYTHON ?= python3
TSRC = timing/m33_harness.c ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c
timing:
	@if command -v $(ARMCC) >/dev/null && $(PYTHON) -c 'import unicorn, capstone' 2>/dev/null; then \
	  F="-mcpu=cortex-m33 -mthumb -O3 -ffreestanding -nostdlib -fno-builtin -Wall -Wextra -Wl,--no-warn-rwx-segments -T timing/m33.ld"; \
	  $(ARMCC) $$F -o timing/m33.elf $(TSRC) -lgcc && \
	  echo "-- the byte path (bus.c)" && $(PYTHON) timing/step_cost.py timing/m33.elf; r=$$?; \
	  $(ARMCC) $$F -DM33_DMA -DBURST=8 -o timing/m33_dma.elf $(TSRC) ../src/dmabus.c -lgcc && \
	  echo "-- the DMA path (dmabus.c)" && $(PYTHON) timing/step_cost.py timing/m33_dma.elf --dma || r=1; exit $$r; \
	else echo "timing: skipped (needs arm-none-eabi-gcc and python unicorn + capstone: sh .toolchain/fetch.sh)"; fi

# the real spi_target.pio, run cycle by cycle in epio (github.com/piersfinlayson/epio) against an FM-1 model
# (pio_spi.c), and with epio's DMA ring and the real dmabus.c + sdemu.c behind it, a whole card session (pio_dma.c).
# The program's words come from pioasm (the SDK's, as the firmware build uses), assembled here into pio/spi_target.pio.h.
EPIO ?=
EPIO_LIB ?= $(EPIO)/build/libepio.a
PIOASM ?= pioasm
PSRC = ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c
pio:
	@if [ -n "$(EPIO)" ] && [ -f $(EPIO_LIB) ] && command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/spi_target.pio pio/spi_target.pio.h && \
	  $(CC) -std=gnu11 -O1 -Wall -I$(EPIO)/include -I$(EPIO)/apio/include -DAPIO_EMULATION=1 \
	    -DSPI_TARGET_HEADER='"spi_target.pio.h"' -o pio/pio_spi pio/pio_spi.c $(EPIO_LIB) && ./pio/pio_spi && \
	  $(CC) -std=gnu11 -O1 -g -Wall -Wno-unused-function -fsanitize=address,undefined -I$(EPIO)/include \
	    -I$(EPIO)/apio/include -Ipio -DAPIO_EMULATION=1 -DSPI_TARGET_HEADER='"spi_target.pio.h"' -o pio/pio_dma \
	    pio/pio_dma.c ../src/dmabus.c $(PSRC) $(EPIO_LIB) && ./pio/pio_dma; \
	else echo "pio: skipped (needs epio and pioasm: sh .toolchain/fetch.sh, or EPIO= EPIO_LIB= PIOASM=)"; fi

# the mic's I2S receiver: i2s_rx.pio as assembled, run against an ICS-43434 model, then mic.c's conversion (a small
# interpreter of its own: epio doesn't emulate side-set, which makes the clocks). Needs pioasm.
mic:
	@if command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/i2s_rx.pio mic/i2s_rx.pio.h && \
	  $(CC) -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Imic -o mic/mic_i2s mic/mic_i2s.c && \
	  ./mic/mic_i2s; \
	else echo "mic: skipped (needs pioasm: sh .toolchain/fetch.sh, or PIOASM=)"; fi

clean:
	rm -f pio/pio_spi pio/pio_dma pio/spi_target.pio.h mic/mic_i2s mic/i2s_rx.pio.h
	rm -f test_sdemu_buf test_dmabus_stats timing/m33.elf
	rm -rf test_sdemu test_sdemu.dSYM
	$(MAKE) -C compat clean

.PHONY: all test compat mic core1 timing pio clean
