# Addon firmware (RP2354)

Firmware for the SD + mic board's RP2354A (`hardware/sd-mic-board/`). To the FM-1, the board **is** an SD card in
SPI mode. Behind it the RP2354 owns the real microSD card (4-bit SD) and the ICS-43434 mic. Firmware that knows about
the addon reads the mic, and more, over CMD56. Everything else just sees a card.

**Status:** it builds, and the protocol engine passes its host tests. It has **not run on hardware**. The first
step is a Pico 2 wired to an FM-1 (below).

## Layout

| Path | What |
|---|---|
| `src/sdemu.c`, `sdemu.h` | The SD card emulator: one received byte in, one byte out (for 2 bytes later). Plain C, hardware free, and tested on the host. **`sdemu.h`'s header comment is the timing contract.** |
| `src/bus.c` | Core 1: PIO0 to `sdemu_step()` and back, interrupts off, from RAM. Restarts the shifter on every deselect. Drops a reply rather than send it late |
| `src/spi_target.pio` | The SPI target (mode 0), and a guard state machine that floats MISO whenever the LCD has the bus |
| `src/backend.c` | Core 0: serves the engine's read / write / CMD56 requests from a block device |
| `src/card.c` | The real card: carlk3's SDIO driver on PIO1, card detect, start-up, removal |
| `src/mic.c`, `i2s_rx.pio` | The ICS-43434: PIO2 is the I2S master, at exactly the FM-1's 44117.647 Hz; DMA into a 64 KiB ring, endless (RP2350's DMA mode 0xF) |
| `src/vendor.c` | The CMD56 pages: info, audio, commands |
| `src/cardinfo.c` | The CID (it names the addon), CSD 2.0 (the real card's size), SCR |
| `src/main.c` | Core 0's loop, the LED, a debug console on UART0 |
| `src/pins.h` | Pins, as `netlist.py`. Card-detect polarity setting (**check it on the real socket**) |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | Host tests of the engine: `make -C firmware/addon/tests` (also runs `tests/compat/`) |
| `tests/compat/` | The addon against other firmwares' real SD drivers (below) |
| `../common/fmx_proto.h` | The CMD56 protocol, shared with FM-1 firmware |
| `../common/fmx_client.c/.h` | The FM-1 side of it, on four hooks into the FM-1 firmware's own SD driver |
| `../common/examples/mic_example.c` | **Sample code:** find the addon and start the mic, a live feed into a ring for the audio code, a WAV recording to the card, and fm1-base's hooks. Run by `tests/compat/test_fm1base.c` |

## Build

```sh
sh .toolchain/fetch.sh            # once: CMake, Arm GCC 14.2, Pico SDK 2.1.1, picotool, carlk3's library, all in .toolchain/
firmware/addon/build.sh           # -> firmware/addon/build/fmx_addon.uf2 (the board)
firmware/addon/build.sh pico2     # -> firmware/addon/build-pico2/fmx_addon.uf2 (a Pico 2 wired the same way)
make -C firmware/addon/tests      # host tests: the engine, then the other firmwares' drivers against it
```

Flash: hold BOOTSEL (the board's TP10 to GND, or the Pico 2's button) at power-up, and copy the `.uf2` to the drive.
On the board that needs USB on TP11 / TP12. SWD (TP13 / TP14) works too.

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
- High speed (CMD6) is refused, so the FM-1 stays at 25 MHz or below. The PIO is timed for up to ~20 MHz at 150 MHz.
  The FM-1 drivers step their clock down on CRC errors.

**Deselects.** The SD card shares the LCD's bus. While the LCD is selected (its CS low), the guard state machine
floats MISO within a few cycles. The receiver waits at a `wait 1 gpio CS` before each bit, so it takes at most one
stray LCD bit, and core 1 restarts it at the next falling edge of CS. After a reselect, the first 2 bytes are the
PIO's X register: 0x00 while a write is still busy, 0xFF otherwise.

**Late.** Core 1 has about 100 cycles per byte at 12 MHz SPI (60 at 20 MHz). If a step runs long and the next byte
is already in, that byte's reply slot has passed: it goes out as X, and the reply is dropped. The alignment of
everything after it is kept. The console's `bus late` counts these. If it climbs, the slow path in `sdemu_step()` is
the place to look (or raise the clock: `set_sys_clock_khz` in `main.c`; the mic's divider follows it).

**Writes are honest.** CMD24 is busy until the block is on the real card. CMD25 streams through two buffers, and
its stop token is busy until both are written. Reads use a two-block read-ahead for CMD18.

**The card's identity.** The CID says OID "FX", PNM "FMX01", PRV = firmware version, with the real card's serial
number and date. The CSD is 2.0 (block addressing) with the real card's size, so the FM-1 sees an SDHC/SDXC card
whatever is in the socket.

## Tested against the FM-1 firmwares' own SD drivers

`tests/compat/` runs other firmwares' SD code against the emulator on the host. The wire model in `emu_wire.c` copies
`bus.c`: the reply comes 2 bytes late, X is set at each deselect, the backend runs at a set pace, and line faults can
be injected.

| Test | Their code | Checks |
|---|---|---|
| `test_fm1base` | fm1-base `device/sd.c` + `lib/sd_fs.c` (FatFs), **compiled unchanged** | start-up, clock tuning and DMA (it picks 20 MHz, DMA on), 1- and 16-sector reads and writes, aligned and not, FAT32 mkfs, long names, f_expand, read back after a restart, `fmx_client` on fm1-base's own `sd_cmd` / `sd_data_in` / `sd_data_out`, a damaged block or command retried, a slow and a too-slow real-card start-up, card out and back in |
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

1. Wire a Pico 2 like `src/pins.h`: GPIO2–5 to the FM-1's J12 lines 3, 4, 5, 2 (CS, CLK, MOSI, MISO) through the
   board's resistors (R4/R5 330 Ω in CLK/MOSI, R3 150 Ω in MISO, R1 47 kΩ CS to GND, R2 47 kΩ MISO to 3V3). A
   microSD breakout goes on GPIO12–17 (CLK, CMD, D0–D3, with 10 kΩ pull-ups), its detect on GPIO11. An ICS-43434
   breakout goes on GPIO8–10. Common ground with the FM-1; power the Pico from USB.
2. `build.sh pico2`, flash, open UART0 at 115200 (GPIO0/1).
3. On the FM-1, m-bootloader's SD item, Optimist's SD mode or fm1-base's `sd = true` should find a card. `s` on the
   console shows the command count, CRC errors and `bus late`.
4. Then try the CMD56 pages from an FM-1 firmware using `fmx_client.c`.

## Known gaps

- Not run on hardware. The PIO timing and core 1's worst-case step (command dispatch) are estimates. The compat tests
  check the protocol, not the timing.
- The card-detect polarity (`CARD_DET_PRESENT_LEVEL`) is a guess for the TF-01A. `CARD_DET_IGNORE=1` skips the switch.
- One block per real-card read (no multi-block SDIO yet), which may cap CMD18 below the SPI link's speed.
- No self-update from the card yet (DESIGN.md has it as planned), and no USB.
- The mic's overrun detection counts on core 0 polling at least every ~180 ms. A slow card start-up (it blocks core 0
  for a few hundred ms) can lose samples silently while the mic runs.

## Licence

carlk3's library is Apache-2.0 and the Pico SDK is BSD-3-Clause. This firmware has no licence chosen yet (see
`hardware/sd-mic-board/DESIGN.md`, "Licence note").
