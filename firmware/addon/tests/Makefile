# Host tests: the SD emulator, its registers, the backend and the CMD56 pages, against a simulated FM-1 driver.
#   make -C firmware/addon/tests
CC ?= cc
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
SRC = test_sdemu.c ../src/sdemu.c ../src/sd_crc.c ../src/cardinfo.c ../src/backend.c ../src/vendor.c ../../common/fmx_client.c

all: test compat

test: test_sdemu
	./test_sdemu

compat:                       # the addon against fm1-base's, Optimist's and m-bootloader's real SD code (refs/)
	$(MAKE) -C compat

test_sdemu: $(SRC) ../src/*.h ../../common/*.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

clean:
	rm -rf test_sdemu test_sdemu.dSYM
	$(MAKE) -C compat clean

.PHONY: all test compat clean
