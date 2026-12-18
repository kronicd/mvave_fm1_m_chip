# Host tests (switching design):
#   make -C firmware/addon/tests
#     test   the FM-1's side (fmx_client.c, examples/mic_example.c) against the RP2354's protocol engine (lcdproto.c)
#            through a model of the LCD bus, the mic, the panel and FatFs (test_lcdproto.c)
#     pio    lcd_bus.pio assembled (pioasm), then run cycle by cycle in epio against a model of the FM-1 on the LCD bus
#            (pio/lcd_bus.c): lcd_rx's words and markers, the knock at the slow clock, lcd_tx's reply, lcd_cs_watch
#     mic    the mic's PDM receiver: pdm_rx.pio as assembled, against an MSM261DDB019 model (a sigma-delta), through a
#            model of the DMA's ring into pdm.c, the decimator: level, frequency, SNR, the band, DC, the start-up, overruns
#     sd     sd_spi.c against a model of an SD card in SPI mode (sdmodel.c): init, SDSC / SDHC, reads, writes, CRCs, faults
#     storage  storage.c + diskio.c + the real FatFs (third_party/fatfs) over the same model: files, the hand-over and
#            the hand-back rule, the USB drive's queue, one owner at a time, the FM-1's jobs (list, load, save, record, edit)
#     psram  psram.c's init sequence against a mocked QMI (and a model of the APS6404L), the timing for 150 MHz
#     wav    wav.c: the RIFF parser the RP2354 runs on a loaded file (FMX_FS_EDIT), the recorder's header
#     panel  panel.c against a recorded SPI0: a fill goes out in short slices, whole, never interleaved with the FM-1's bytes
#     fmx    the storage ops end to end: fmx_client.c and the card / edit examples against lcdproto.c, storage.c, FatFs, the SD model, a mic and a PSRAM model
CC ?= cc
TOOLCHAIN := $(abspath ../../../.toolchain)
ifeq ($(shell uname -s)-$(shell uname -m),Linux-x86_64)
-include $(TOOLCHAIN)/linux-x86_64/env.mk
else
-include $(TOOLCHAIN)/env.mk
endif
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
PIOASM ?= pioasm
EPIO ?=
EPIO_LIB ?= $(EPIO)/libepio.a

all: test pio mic sd storage psram wav fmx panel

SRC = test_lcdproto.c ../src/lcdproto.c ../../common/fmx_client.c
test_lcdproto: $(SRC) ../src/*.h ../../common/*.h ../../common/examples/mic_example.c stub/ff.h
	$(CC) $(CFLAGS) -Istub -o $@ $(SRC)

test: test_lcdproto
	./test_lcdproto

pio:
	@if command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/lcd_bus.pio pio/lcd_bus.pio.h && echo "pio: lcd_bus.pio assembles" && \
	  if [ -n "$(EPIO)" ] && [ -f "$(EPIO_LIB)" ]; then \
	    $(CC) -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined -I$(EPIO)/include \
	      -I$(EPIO)/apio/include -Ipio -DAPIO_EMULATION=1 -o pio/lcd_bus pio/lcd_bus.c $(EPIO_LIB) && ./pio/lcd_bus; \
	  else echo "pio: epio simulation skipped (needs epio: sh .toolchain/fetch.sh, or EPIO= EPIO_LIB=)"; fi; \
	else echo "pio: skipped (needs pioasm: sh .toolchain/fetch.sh, or PIOASM=)"; fi

mic:
	@if command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/pdm_rx.pio mic/pdm_rx.pio.h && \
	  $(CC) -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Imic -I../src -o mic/mic_pdm \
	    mic/mic_pdm.c -lm && \
	  ./mic/mic_pdm; \
	else echo "mic: skipped (needs pioasm: sh .toolchain/fetch.sh, or PIOASM=)"; fi

# FatFs (ChaN's, unmodified) built with its own, quiet flags and FF_USE_MKFS for the tests' formatting
FATFS = ../third_party/fatfs
FFINC = -I../src -I$(FATFS)
ff.o: $(FATFS)/ff.c $(FATFS)/ff.h ../src/ffconf.h
	$(CC) -std=c11 -O1 -w -DFF_USE_MKFS=1 $(FFINC) -c -o $@ $<
ffunicode.o: $(FATFS)/ffunicode.c $(FATFS)/ff.h ../src/ffconf.h
	$(CC) -std=c11 -O1 -w $(FFINC) -c -o $@ $<

test_sd: test_sd.c sdmodel.c sdmodel.h ../src/sd_spi.c ../src/sd_spi.h
	$(CC) $(CFLAGS) -o $@ test_sd.c sdmodel.c ../src/sd_spi.c

sd: test_sd
	./test_sd

STORAGE_SRC = test_storage.c sdmodel.c ../src/sd_spi.c ../src/storage.c ../src/diskio.c ../src/wav.c
test_storage: $(STORAGE_SRC) test_hooks.h psram_mock.h sdmodel.h ../src/storage.h ../src/sd_spi.h ../src/wav.h ../src/psram.h ../../common/fmx_proto.h ff.o ffunicode.o
	$(CC) $(CFLAGS) $(FFINC) '-DSTO_TEST_BETWEEN(w)=sto_test_between(w)' -include test_hooks.h -o $@ $(STORAGE_SRC) ff.o ffunicode.o

storage: test_storage
	./test_storage

# wav.c: the RIFF parser (FMX_FS_EDIT) and the recorder's header
test_wav: test_wav.c ../src/wav.c ../src/wav.h
	$(CC) $(CFLAGS) -o $@ test_wav.c ../src/wav.c

wav: test_wav
	./test_wav

# the FM-1's side (fmx_client.c, the examples) against lcdproto.c, storage.c and FatFs, over models of the bus, the card, the mic and the PSRAM
FMX_SRC = test_fmx.c sdmodel.c ../src/sd_spi.c ../src/storage.c ../src/diskio.c ../src/wav.c ../src/lcdproto.c ../../common/fmx_client.c
test_fmx: $(FMX_SRC) sdmodel.h psram_mock.h ../src/*.h ../../common/*.h ../../common/examples/*.c ff.o ffunicode.o
	$(CC) $(CFLAGS) $(FFINC) -o $@ $(FMX_SRC) ff.o ffunicode.o

fmx: test_fmx
	./test_fmx

# psram.c's QMI sequence on the host: needs the SDK's register headers (PICO_SDK_PATH, or .toolchain/pico-sdk)
PICO_SDK_PATH ?= $(TOOLCHAIN)/pico-sdk
SDK_REGS = $(PICO_SDK_PATH)/src/rp2350/hardware_regs/include
SDK_STRUCTS = $(PICO_SDK_PATH)/src/rp2350/hardware_structs/include
test_psram: test_psram.c ../src/psram.c ../src/psram.h stub/hardware/address_mapped.h
	$(CC) $(CFLAGS) -DPSRAM_HOST_TEST=1 -Istub -I../src -I$(SDK_STRUCTS) -I$(SDK_REGS) -o $@ test_psram.c ../src/psram.c

psram:
	@if [ -f $(SDK_REGS)/hardware/regs/qmi.h ]; then $(MAKE) -s test_psram && ./test_psram; \
	else echo "psram: skipped (needs the Pico SDK's register headers: sh .toolchain/fetch.sh, or PICO_SDK_PATH=)"; fi

# panel.c against a recorded SPI0 (panel_stub/): the fill's slices
test_panel: test_panel.c ../src/panel.c ../src/panel.h ../src/pins.h panel_stub/hardware/gpio.h panel_stub/hardware/spi.h
	$(CC) $(CFLAGS) -Ipanel_stub -I../src -o $@ test_panel.c ../src/panel.c

panel: test_panel
	./test_panel

clean:
	rm -rf test_sd test_sd.dSYM test_storage test_storage.dSYM test_psram test_psram.dSYM ff.o ffunicode.o
	rm -rf test_panel test_panel.dSYM test_wav test_wav.dSYM test_fmx test_fmx.dSYM test_lcdproto test_lcdproto.dSYM mic/mic_pdm mic/mic_pdm.dSYM mic/pdm_rx.pio.h pio/lcd_bus pio/lcd_bus.dSYM pio/lcd_bus.pio.h

# `make check`: all, but fails if a suite was skipped for want of the toolchain (a plain `make` exits 0 then)
check:
	@$(MAKE) all > check.log 2>&1; s=$$?; cat check.log; \
	skipped=$$(grep -c '^[a-z]*: .*skipped' check.log); rm -f check.log; \
	if [ $$s -ne 0 ]; then echo "check: FAILED (a suite failed)"; exit $$s; fi; \
	if [ $$skipped -ne 0 ]; then echo "check: FAILED ($$skipped suite(s) skipped: run sh .toolchain/fetch.sh)"; exit 1; fi; \
	echo "check: all suites ran, none skipped"

.PHONY: check all test pio mic sd storage psram wav fmx panel clean
