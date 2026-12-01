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
EMU = emu_wire.c ../../src/dmabus.c ../../src/sdemu.c ../../src/sd_crc.c ../../src/cardinfo.c ../../src/backend.c ../../src/vendor.c \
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
	@# the same drivers through the DMA bus model (emu_wire.c, the real dmabus.c): core 1 away up to 8 bytes between
	@# services (from 10 the drivers' R1 polling gives up), and dispatch taking up to 8 byte times (from 9 it fails):
	@# the limits tests/timing/step_cost.py --dma judges core 1's measured cost by.
	@for sv in 1 2 4 8; do echo "-- DMA model, core 1 every $$sv bytes"; \
	  EW_DMA=1 EW_SERVICE=$$sv ./test_fm1base && EW_DMA=1 EW_SERVICE=$$sv ./test_optimist && \
	  EW_DMA=1 EW_SERVICE=$$sv ./test_mboot && EW_DMA=1 EW_SERVICE=$$sv ./test_mapps || exit 1; done
	@echo "-- DMA model, dispatch taking 8 byte times"; \
	  EW_DMA=1 EW_R1_DELAY=8 ./test_fm1base && EW_DMA=1 EW_R1_DELAY=8 ./test_optimist && \
	  EW_DMA=1 EW_R1_DELAY=8 ./test_mboot && EW_DMA=1 EW_R1_DELAY=8 ./test_mapps
	@# CMD25's stop token: busy must be on by the byte after its stuff byte (m-apps polls from there). With core 1
	@# missing it by a byte (EW_STOP_DELAY=1) m-apps fails, as it should: that's the limit dmabus_poll() meets.
	@echo "-- DMA model, CMD25's stop token seen a byte late (m-apps must fail)"; \
	  if EW_DMA=1 EW_STOP_DELAY=1 ./test_mapps > /dev/null; then echo "FAIL: m-apps took busy a byte late"; exit 1; \
	  else echo "  m-apps failed, as it should"; fi

clean:
	rm -rf test_fm1base test_optimist test_mboot test_mapps *.dSYM

.PHONY: all run clean
