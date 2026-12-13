# Host tests (switching design):
#   make -C firmware/addon/tests
#     test   the FM-1's side (fmx_client.c, examples/mic_example.c) against the RP2354's protocol engine (lcdproto.c)
#            through a model of the LCD bus, the mic, the panel and FatFs (test_lcdproto.c)
#     pio    lcd_bus.pio assembled (pioasm), so a syntax error shows here as well as in the firmware build
#     mic    the mic's I2S receiver: i2s_rx.pio as assembled, against an ICS-43432 model, then mic.c's conversion
CC ?= cc
TOOLCHAIN := $(abspath ../../../.toolchain)
ifeq ($(shell uname -s)-$(shell uname -m),Linux-x86_64)
-include $(TOOLCHAIN)/linux-x86_64/env.mk
else
-include $(TOOLCHAIN)/env.mk
endif
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
PIOASM ?= pioasm

all: test pio mic

SRC = test_lcdproto.c ../src/lcdproto.c ../../common/fmx_client.c
test_lcdproto: $(SRC) ../src/*.h ../../common/*.h ../../common/examples/mic_example.c stub/ff.h
	$(CC) $(CFLAGS) -Istub -o $@ $(SRC)

test: test_lcdproto
	./test_lcdproto

pio:
	@if command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/lcd_bus.pio /tmp/lcd_bus.pio.h && echo "pio: lcd_bus.pio assembles"; \
	else echo "pio: skipped (needs pioasm: sh .toolchain/fetch.sh, or PIOASM=)"; fi

mic:
	@if command -v $(PIOASM) >/dev/null; then \
	  $(PIOASM) -o c-sdk ../src/i2s_rx.pio mic/i2s_rx.pio.h && \
	  $(CC) -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Imic -o mic/mic_i2s mic/mic_i2s.c && \
	  ./mic/mic_i2s; \
	else echo "mic: skipped (needs pioasm: sh .toolchain/fetch.sh, or PIOASM=)"; fi

clean:
	rm -rf test_lcdproto test_lcdproto.dSYM mic/mic_i2s mic/mic_i2s.dSYM mic/i2s_rx.pio.h

.PHONY: all test pio mic clean
