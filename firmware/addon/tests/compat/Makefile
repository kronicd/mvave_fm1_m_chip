# The addon against other firmwares' real SD drivers (refs/), compiled unchanged on the host:
#   test_fm1base   fm1-base device/sd.c + lib/sd_fs.c (FatFs, mkfs), and fmx_client.c on its command functions
#   test_optimist  Optimist storage/sd/sd_mmc.c (start-up, CMD17/18 by bytes and DMA, the polled reader, writes,
#                  the recorder's CMD25 writer with the screen between blocks, the clock probe)
#   test_mboot     m-bootloader src/sdboot.c's card code (ported: it writes the FM-1's SPI registers directly)
#   test_mapps     m-apps kit/card.rs (Rust, ported to C: start-up, CMD18 stream + CMD12, CMD24 + CMD13, CMD25)
#   make -C firmware/addon/tests/compat
CC ?= cc
REFS = ../../../../refs
WARN = -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable -Wno-sign-compare
CFLAGS ?= -std=gnu11 -O1 -g $(WARN) -fsanitize=address,undefined
EMU = emu_wire.c ../../src/sdemu.c ../../src/sd_crc.c ../../src/cardinfo.c ../../src/backend.c ../../src/vendor.c \
      ../../../common/fmx_client.c
DEPS = emu_wire.h $(EMU) ../../src/*.h ../../../common/*.h

all: run

test_fm1base: test_fm1base.c ../../../common/examples/mic_example.c $(DEPS)
	$(CC) $(CFLAGS) -DPLAT_HOST -DFF_USE_MKFS=1 -I$(REFS)/w0ts_fm1-base/include -I$(REFS)/w0ts_fm1-base/lib -I$(REFS)/w0ts_fm1-base/lib/fatfs \
	    -I$(REFS)/w0ts_fm1-base/tests -iquote $(REFS)/w0ts_fm1-base/tests -o $@ test_fm1base.c $(EMU)

test_optimist: test_optimist.c $(DEPS)
	$(CC) $(CFLAGS) -I$(REFS)/w0ts_optimist/firmware/src -I$(REFS)/w0ts_optimist/firmware/src/storage/sd -o $@ test_optimist.c $(EMU)

test_mboot: test_mboot.c $(DEPS)
	$(CC) $(CFLAGS) -o $@ test_mboot.c $(EMU)

test_mapps: test_mapps.c $(DEPS)
	$(CC) $(CFLAGS) -o $@ test_mapps.c $(EMU)

run: test_fm1base test_optimist test_mboot test_mapps
	./test_fm1base && ./test_optimist && ./test_mboot && ./test_mapps

clean:
	rm -rf test_fm1base test_optimist test_mboot test_mapps *.dSYM

.PHONY: all run clean
