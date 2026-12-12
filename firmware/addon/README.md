# Addon firmware (RP2354)

Firmware for the SD + mic board's RP2354A (`hardware/sd-mic-board/`). To the FM-1, the board **is** an SD card in
SPI mode. Behind it the RP2354 owns the real microSD card (4-bit SD) and the ICS-43432 mic. Firmware that knows about
the addon reads the mic, and more, over CMD56. Everything else just sees a card.

**Status:** it builds, and the protocol engine passes its host tests. It has **not run on hardware**. The first
step is a Pico 2 wired to an FM-1 (below).

## Layout

| Path | What |
|---|---|
| `src/sdemu.c`, `sdemu.h` | The SD card emulator. Two ways in: one received byte in, one byte out (for 2 bytes later), or whole commands and blocks (the buffer API). Plain C, hardware free, and tested on the host. **`sdemu.h`'s header comment is the timing contract.** |
| `src/bus_dma.c`, `dmabus.c/.h` | Core 1 with DMA (the default build): the bytes move by DMA, core 1 works per command and per block.
| `src/bus.c` | Core 1, byte by byte (`build.sh <board> bytes`, `-DFMX_BUS_DMA=OFF`): PIO0 to `sdemu_step()` and back, interrupts off, from RAM. Over core 1's budget at 20 MHz (see "Timing"); kept to compare against | `dmabus.c` is the logic, hardware free and host tested; `bus_dma.c` is the RP2354 layer |
| `src/spi_target.pio` | The SPI target (mode 0), self-aligning on CS, and a guard state machine that floats MISO whenever the LCD has the bus |
| `src/backend.c` | Core 0: serves the engine's read / write / CMD56 requests from a block device |
| `src/card.c` | The real card: carlk3's SDIO driver on PIO1, card detect, start-up, removal |
| `src/mic.c`, `i2s_rx.pio` | The ICS-43432: PIO2 is the I2S master, at exactly the FM-1's 44117.647 Hz; DMA into a 64 KiB ring, endless (RP2350's DMA mode 0xF) |
| `src/vendor.c` | The CMD56 pages: info, audio, commands |
| `src/cardinfo.c` | The CID (it names the addon), CSD 2.0 (the real card's size), SCR |
| `src/main.c` | Core 0's loop, the LED, a debug console on UART0 |
| `src/pins.h` | Pins, as `netlist.py`. Card-detect polarity setting (**check it on the real socket**) |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | Host tests: `make -C firmware/addon/tests` runs the engine's (`test_sdemu.c`, `test_sdemu_buf.c`), the DMA path's counters (`test_dmabus_stats.c`), `compat/`, `mic/`, the core 1 RAM check on the built firmware (`core1_ram.py`, `make core1`), `timing/` and `pio/` |
| `tests/compat/` | The addon against other firmwares' real SD drivers, through both bus paths (below) |
| `tests/timing/` | Core 1's cost on an emulated Cortex-M33 (unicorn), both bus paths, judged against the drivers' deadlines |
| `tests/pio/` | The assembled `spi_target.pio` run cycle by cycle in [epio](https://github.com/piersfinlayson/epio): against an FM-1 model (`pio_spi.c`), and with epio's DMA ring and the real `dmabus.c` behind it, a whole card session (`pio_dma.c`) |
| `tests/mic/` | `i2s_rx.pio` as assembled against an ICS-43432 model, then `mic.c`'s conversion |
| `../common/fmx_proto.h` | The CMD56 protocol, shared with FM-1 firmware |
| `../common/fmx_client.c/.h` | The FM-1 side of it, on four hooks into the FM-1 firmware's own SD driver |
| `../common/examples/mic_example.c` | **Sample code:** find the addon and start the mic, a live feed into a ring for the audio code, a WAV recording to the card, and fm1-base's hooks. Run by `tests/compat/test_fm1base.c` |

## Build

```sh
sh .toolchain/fetch.sh              # once (and again after an update): everything below, in .toolchain/
firmware/addon/build.sh             # -> firmware/addon/build/fmx_addon.uf2 (the board)
firmware/addon/build.sh pico2       # -> firmware/addon/build-pico2/fmx_addon.uf2 (a Pico 2 wired the same way)
firmware/addon/build.sh pico2 bytes # -> build-pico2-bytes/: the per-byte bus path (bus.c) instead of bus_dma.c
make -C firmware/addon/tests        # host tests: the engine, the other firmwares' drivers, core 1's timing, the PIO
```

`fetch.sh` sets up macOS x86_64 (in `.toolchain/`) and Linux x86_64 (in `.toolchain/linux-x86_64/`; it needs the
system's `cmake`, a C/C++ compiler and `python3-venv`): Arm GCC 14.2, Pico SDK 2.1.1, picotool, the SDK's `pioasm`,
carlk3's library, and for the tests epio and a Python venv with unicorn and capstone. `make timing` and `make pio`
skip with a message when their tools are missing, and `make core1` when there's no firmware build yet (build first);
`make` stops at `timing` (the byte path is over budget, see "Timing"), so run `make pio` on its own too.

Flash: hold BOOTSEL (the board's TP10 to GND, or the Pico 2's button) at power-up, and copy the `.uf2` to the drive.
On the board that needs USB on TP11 / TP12. SWD (TP13 / TP14) works too. Planned: the board's edge cut as a USB-A
plug, and BOOTSEL and RESET buttons, so it plugs straight into a computer (`hardware/sd-mic-board/DESIGN.md`).

## How it works

**Lockstep.** The PIO shifts a byte in and out at the same time. When byte k has arrived, the PIO has already taken
the reply for byte k + 1, so core 1's reply is for byte k + 2. Every reply is scheduled that way:
- A command's R1 comes 2 bytes after its CRC (the spec allows 1–8).
- A write's data response comes in the byte right after the block's CRC, as every FM-1 driver reads it. So the
  token is decided at the **first** CRC byte, against the CRC16 the engine computed as the data arrived. A corrupt
  block gets past that with probability 1/256, and the second byte then catches it. Then the block isn't written,
  and CMD13 reports an error.
- CMD59 is accepted (fm1-base needs it): commands are then checked against their CRC7, and blocks against their
  CRC16, as above.
- High speed (CMD6) is refused, so the FM-1 stays at 25 MHz or below. The PIO holds 20 MHz at 150 MHz (epio-tested),
  and the FM-1 drivers step their clock down on CRC errors. In practice the read line sets the speed: the card's DO
  reaches the FM-1 through R3 (150 Ω) into the LCD's D/C line, which has a capacitor on the FM-1. m-card's notes give
  8–12 MHz on an FM-1 and 16 on an SMK-37. m-apps tries 20 MHz first and steps down.

**The PIO.** Every bit runs the same instructions, 3 in each SCK phase. The byte boundary comes from the shift
counters (`PULL IFEMPTY` / `PUSH IFFULL` at 8 bits), with no loop counter and no slow path. Byte k+1's reply is pulled
in byte k's last low phase, before byte k reaches core 1, so whatever core 1 queues after seeing byte k goes out in
byte k+2, however fast it is. Core 1 has a byte less 5 PIO cycles to react.

**Deselects.** The SD card shares the LCD's bus. While the LCD is selected (its CS low), the guard state machine
floats MISO 2 PIO cycles (13 ns) after CS falls. The receiver checks CS at the start of every bit, in SCK's low phase. On CS low it
drops the byte in progress, pushes a marker word (above 0xFF) into the RX FIFO in order with the bytes, waits for CS
to come back, drops stale TX bytes and restarts itself. Core 1 only has to notice the marker and set X, so it can be
slow about it. After a reselect, the first 2 bytes are the PIO's X register: 0x00 while a write is still busy, 0xFF
otherwise.

**Two bus paths.** `bus.c` steps the engine once per byte. If a step runs long and the next byte is already in, the
reply's slot has passed: it is handed back (`sdemu_unsend`) and goes out one byte late, which the hosts' polling
takes in its stride. The console's `bus late` counts these (the byte path only; the DMA path reports its own counters,
below). `bus_dma.c` (the default) lets DMA move the bytes: an RX ring, a TX
stream, X as the idle byte. Core 1 spins on `dmabus_poll()`, and only three things have a deadline: R1 (written
straight to the TX FIFO), a block's data response (decided while the block arrives, sent by one compare at its first
CRC byte), and busy after CMD25's stop.

**Timing.** At 150 MHz core 1 has 60 cycles per byte at 20 MHz SPI (100 at 12 MHz). `make timing` measures both paths
on an emulated M33 (the firmware's `-O3`, the TRM's cycle counts, zero-wait-state SRAM):

| | `bus.c` (a step, max) | `bus.c` limit | `bus_dma.c` (to the reply queued) | `bus_dma.c` limit |
|---|---|---|---|---|
| A command's last byte (dispatch, R1) | 293 cycles | 1 byte (60) | 398 cycles (6.6 bytes) | 7 bytes: the drivers take R1 up to 8 bytes late |
| A block's first CRC byte (data response) | in "data in" | 1 byte | 50 cycles (0.8 byte) | a byte less 5 PIO cycles (55) |
| CMD25's stop token (busy) | | | 45 cycles (0.8 byte) | a byte less 5 (55): m-apps polls for busy from the byte after the stuff byte |
| A block's data | 218 (average 60) | 1 byte | 54 a byte, sustained | 60 a byte |
| Nothing going on (idle) | 212 (average 108) | 1 byte | | |

`bus.c` must finish every step that produces a reply within one byte, so its maxima fail. The DMA path decouples the
reply from the byte: only R1, the data response and busy carry deadlines, each against what the drivers tolerate.

So `bus.c` is over budget at 20 MHz and the DMA path fits. Core 1 runs only RAM code in the DMA build (checked on the
ELF), and the drivers survive core 1 away up to 9 bytes. `tests/pio/pio_dma.c` runs a whole card session through
the real PIO program, an epio DMA ring and the real `dmabus.c`. The DMA path is not the default yet: its DMA setup
hasn't run on a chip.

**Start-up.** The FM-1 and the addon power up together (J12 pin 7). The RP2354 takes about 2–8 ms to answer,
mostly the crystal wait, which the board header cuts from the SDK's 6 ms to 2 (`boards/fmx_addon.h`). `main.c` starts core 1 first and answers "still starting" from then on, which
every driver waits through for about 1 s. Before that the line floats high (R2), which the drivers read as no answer
yet. Only Optimist's SD build probes the card at boot, once, early; the others wait for a menu or an app.

**Writes are honest.** CMD24 is busy until the block is on the real card. CMD25 streams through two buffers, and
its stop token is busy until both are written. Reads use a two-block read-ahead for CMD18.

**The card's identity.** The CID says OID "FX", PNM "FMX01", PRV = firmware version, with the real card's serial
number and date. The CSD is 2.0 (block addressing) with the real card's size, so the FM-1 sees an SDHC/SDXC card
whatever is in the socket.

## Tested against the FM-1 firmwares' own SD drivers

`tests/compat/` runs other firmwares' SD code against the emulator on the host. The wire model in `emu_wire.c` copies
`bus.c` (the reply comes 2 bytes late, X is set at each deselect, the backend runs at a set pace, and line faults can
be injected), or with `EW_DMA=1` the DMA path: the real `dmabus.c` behind a model of the ring, the TX FIFO and the
stream. `make` runs all four drivers through both, with core 1 slow to look (`EW_SERVICE`) and slow to dispatch
(`EW_R1_DELAY`).

| Test | Their code | Checks |
|---|---|---|
| `test_fm1base` | fm1-base `device/sd.c` + `lib/sd_fs.c` (FatFs), **compiled unchanged** | start-up, clock tuning and DMA (it picks 20 MHz here, DMA on; the wire model has no read-line RC, so the real FM-1 may settle lower), 1- and 16-sector reads and writes, aligned and not, FAT32 mkfs, long names, f_expand, read back after a restart, `fmx_client` on fm1-base's own `sd_cmd` / `sd_data_in` / `sd_data_out`, a damaged block or command retried, a slow and a too-slow real-card start-up, card out and back in |
| `test_optimist` | Optimist `storage/sd/sd_mmc.c`, **compiled unchanged** | start-up (CRCs on), CMD17 / CMD18 by bytes and by DMA, `sd_readp`, the polled reader, CMD24, the recorder's CMD25 (deselected between blocks and while busy, the screen's bytes in between, a slow card making it wait), the clock probe, a refused block and a damaged command |
| `test_mboot` | m-bootloader `src/sdboot.c`, ported line for line (it writes the FM-1's SPI registers) | start-up with no CMD59, finds and loads `/MBOOT/MENU.BIN` from a FAT32 card built by the test (with and without an MBR), checks the trailer, slow / too-slow start-up, no card, a damaged MENU.BIN |
| `test_mapps` | m-apps `kit/card.rs` (Rust), ported to C | start-up, probe reads, CMD17 with retries, the MP3 player's CMD18 + CMD12 sent while selected, CMD24 + CMD13 (status must be 0), the USB disk's CMD25 (busy waited, the card kept selected), `finish()` (CMD59 off), a random mix, a damaged block written again |

SLOOP and Clipper have no SD driver.

What they found:
- **A bug, fixed:** CMD0 didn't clear CMD13's error flags. m-apps restarts the card after a refused block, writes it
  again, and then wants a clean CMD13. It saw the stale error and failed once more than it should have.
- **Optimist runs the addon at 15 MHz, fm1-base at 20.** Optimist keeps one step below the fastest step that passed,
  as a margin. Since the addon refuses high speed, 30 MHz is never tried, the fastest step that passes is 20 MHz, and
  Optimist keeps 15. If the addon offered high speed in CMD6, Optimist would try 30 MHz, fail, and keep 20 (its
  rule 3), at the cost of one failed step at each mount. Left as is for now.
- **Every driver gives the card about 1 s to start** (ACMD41 for ~1000 ms). The real card's start-up on the RP2354
  has to fit in that, counted from when the FM-1 first asks. fm1-base retries a later mount. m-bootloader's SD boot
  simply fails. A card that's slow to start (some take >1 s) would need the RP2354 to start it before the FM-1
  asks: it does start at power-up, but only if the FM-1 boots no faster than the card does.

## The CMD56 protocol

`../common/fmx_proto.h` has the whole of it. In short: CMD56 with argument `page << 8 | dir`, and one 512-byte block.
- Read page 0: info (version, rate, card size, stats). Read page 1: the next mic samples: up to 248 × int16 mono at
  44117.647 Hz, with a sequence number so lost samples show.
- Write page 0x10: mic start (gain shift), 0x11: mic stop, 0x20: LED.

At 44.1 kHz the FM-1 needs about 178 audio reads a second, about 92 KB/s of a ~1 MB/s link. It can mix them freely
with card reads and writes, so recording straight to the card needs no mode switch.

FM-1 side: `../common/fmx_client.c` (`fmx_detect`, `fmx_get_info`, `fmx_command`, `fmx_read_audio`) on four hooks
into the firmware's own SD driver. `tests/` runs it against the emulator. For how to use it, start with
`../common/examples/mic_example.c`.

## Bring-up on a Pico 2

1. Wire a Pico 2 like `src/pins.h`: GPIO19–22 to the FM-1's J12 lines 3, 4, 5, 2 (CS, CLK, MOSI, MISO) through the
   board's resistors (R4/R5 330 Ω in CLK/MOSI, R3 150 Ω in MISO, R1 47 kΩ CS to GND, R2 47 kΩ MISO to 3V3). A
   microSD breakout goes on GPIO12–17 (CLK, CMD, D0–D3, with 10 kΩ pull-ups), its detect on GPIO11. An ICS-43432
   breakout goes on GPIO8–10. Common ground with the FM-1; power the Pico from USB.
2. `build.sh pico2`, flash, open UART0 at 115200 (GPIO0/1).
3. On the FM-1, m-bootloader's SD item, Optimist's SD mode or fm1-base's `sd = true` should find a card. `s` on the
   console shows the command count and CRC errors, and the bus's counters: overruns, the worst lag, data responses
   sent late and R1s or responses that found the TX FIFO full. All should stay 0 (lag well under the ring).
4. Then try the CMD56 pages from an FM-1 firmware using `fmx_client.c`.

## Known gaps

- Not run on hardware. The PIO is checked cycle by cycle in epio (and with epio's DMA ring), core 1 on an emulated
  M33, the mic's I2S against a model of the mic, but not the pads, bus contention, the endless RX transfer on the
  real DMA, or the TX stream as a DREQ-paced channel. The tightest DMA-path margins are the first CRC byte (50 of
  55 cycles) and the stop token (45 of 55) at 20 MHz, and dispatch (398 of 420); the FM-1's read line probably keeps
  it to 12 MHz or less.
- The crystal wait is 2 ms on the board, down from the SDK's 6: check clean starts on real units, and raise
  `PICO_XOSC_STARTUP_DELAY_MULTIPLIER` if one hangs or runs wrong at power-up.
- Optimist's SD build probes the card once, early in boot. If that lands inside the RP2354's 2–8 ms start-up, the
  card reads as missing until the user enters PROJECT or picks SD CARD. Nobody has timed the FM-1's own start-up.
- The default build is the DMA path (`bus_dma.c`), which hasn't run on a chip; `build.sh <board> bytes` builds the
  per-byte `bus.c`, which is over core 1's budget at 20 MHz but simpler, to compare against during bring-up.
- A CS change while SCK is high is not covered by the PIO's realign (the FM-1 shouldn't do it).
- The card-detect polarity (`CARD_DET_PRESENT_LEVEL`) is a guess for the TF-01A. `CARD_DET_IGNORE=1` skips the switch.
- One block per real-card read (no multi-block SDIO yet), which may cap CMD18 below the SPI link's speed.
- No self-update from the card yet (DESIGN.md has it as planned), and no USB in the firmware (a serial console or a
  disk). Programming over USB needs none: the RP2354's bootrom does it.
- The mic's overrun detection counts on core 0 polling at least every ~180 ms. A slow card start-up (it blocks core 0
  for a few hundred ms) can lose samples silently while the mic runs.

## Licence

carlk3's library is Apache-2.0 and the Pico SDK is BSD-3-Clause. This firmware has no licence chosen yet (see
`hardware/sd-mic-board/DESIGN.md`, "Licence note").
