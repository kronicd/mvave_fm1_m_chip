# Compatibility tests: the addon against the FM-1 firmwares' own SD code

These tests run the SD drivers of the FM-1 firmwares on the host and point them at the addon's card emulator
(`../../src/sdemu.c`, through either bus path) instead of a card. If one of these drivers can't use the addon, a test here should fail
before anyone flashes anything.

```sh
make -C firmware/addon/tests/compat          # these four
make -C firmware/addon/tests                 # the engine's own tests, then these
```

The drivers come from `refs/` (the shallow copies of the community repos), so the tests need `refs/` present.

## The tests

| Test | Driver | How it's used | What runs |
|---|---|---|---|
| `test_fm1base.c` | fm1-base `device/sd.c` + `lib/sd_fs.c` (FatFs) | **compiled unchanged**: the `fm1_sd_*` hooks felucca-bsp's `fm1_sd_hw.h` would give are routed to the emulator, as fm1-base's own `tests/sd_card_model.h` does | start-up, clock and DMA tuning, 1- and 16-sector reads and writes (aligned and not), FAT32 mkfs and files, `fmx_client` on fm1-base's own command functions, the mic sample code (`../../../common/examples/mic_example.c`: live feed and a WAV recording, read back), line faults, slow card start-ups, card out and in |
| `test_optimist.c` | Optimist `storage/sd/sd_mmc.c` | **compiled unchanged**: its `SD_*` macros mapped as Optimist's `tests/sd_card_model.h` maps them, with the same DMA model | start-up, CMD17 / CMD18 by bytes and DMA, `sd_readp`, the polled reader, CMD24, the recorder's CMD25 (deselected between blocks, screen bytes in between, a slow card), the clock probe, line faults |
| `test_mboot.c` | m-bootloader `src/sdboot.c` | **ported** line for line (it writes the FM-1's SPI registers, so it can't build here); only the bus, the delay and the load address swapped | start-up (no CMD59), `/MBOOT/MENU.BIN` found and loaded from a FAT32 card the test builds (with and without an MBR), its trailer checked, slow start-ups, no card, a damaged file |
| `test_mapps.c` | m-apps `kit/card.rs` (Rust) | **ported** to C, function for function (no Rust toolchain here) | start-up, probe reads, CMD17 with retries, the MP3 player's CMD18 + CMD12 while selected, CMD24 + CMD13, the USB disk's CMD25, `finish()`, a random mix, a damaged block written again |

SLOOP and Clipper have no SD driver.

## The wire

`emu_wire.c` puts the emulator and its backend (on a RAM disk) behind a small `ew_*` interface. That keeps each
driver in its own compile unit, so their names (`sd_crc7`, `sd_cmd`, ...) don't clash with the emulator's. By
default it models the wire as `bus.c` runs it on the RP2354:

- the emulator's reply to host byte k arrives at byte k + 2;
- at each deselect, X (the idle byte) is set: the first two bytes after a reselect are 0x00 while a write is busy,
  0xFF otherwise;
- bytes clocked while deselected go to the LCD, and the emulator never sees them;
- the backend (core 0, the real card) runs every `bk_every` bytes, so instant, normal and slow cards can be tried;
- time: 1 ms per 1000 bytes (`EW_BYTES_PER_MS`), which the drivers' timeouts run on;
- `ew_damage_tx(n)` flips a bit in a host byte n bytes from now (a line fault);
- the real card can start late (`init_ms`), be pulled (`ew_card_out`) and come back (`ew_card_in`);
- the mic is a mock: a ramp, 10 samples a ms.

With `EW_DMA=1` it models the DMA path (`bus_dma.c`) instead and runs the real `dmabus.c` (core 1's logic) behind it:
an RX ring the host's bytes land in (and a marker word at each deselect), a 4-deep TX FIFO the PIO pulls a byte from
at each byte boundary (X when it is empty), a TX DMA stream, and the RX channel's write address and the TX FIFO
register, which `dmabus.c` reads and writes directly, as on the board. Two knobs:

- `EW_SERVICE=n`: core 1 looks at the ring only every n bytes (or every byte while a deadline is near). The drivers
  pass up to n = 9 and fail at 10: R1 lands after they stop polling.
- `EW_R1_DELAY=n`: dispatching a command takes core 1 n byte times. The drivers pass up to 8 and fail at 9. That is
  the limit `../timing/step_cost.py --dma` judges core 1's measured dispatch time by.

- `EW_STOP_DELAY=n`: core 1 takes n bytes to see CMD25's stop token, so busy starts late. m-apps fails at n = 1: it
  polls for busy from the byte after the stuff byte. That's the stop token's real limit, which `dmabus_poll()` meets;
  `make` checks m-apps does fail at 1, so a model that stopped modelling it would show.
- `EW_BOOT_MS=n` (either path): the addon itself starts n ms late, silent until then, as if the FM-1 sent its CMD0s
  before the RP2354 was up. Every driver gives up when it misses them (see `../../../../todo.md`, the FM-1's boot).

`make` runs all four drivers through the byte path, the DMA path at n = 1, 2, 4, 8, and dispatch at 8.

The wire has no clock speed, so these tests check the protocol and the deadlines in byte times, not cycles. Core 1's
cycles are measured in `../timing/` and the PIO's in `../pio/`; the pads and the DMA hardware only on a board.

## What they found

- **Fixed:** CMD0 didn't clear CMD13's error flags. m-apps re-writes a refused block after a reset, then wants a
  clean CMD13, and failed once more than it should have.
- **Optimist runs the addon at 15 MHz, fm1-base at 20 MHz.** Optimist keeps one step below the fastest step that
  passed. The addon refuses CMD6's high speed, so 30 MHz is never tried and the fastest is 20 MHz. See
  `../../README.md` for the option of offering high speed.
- **Every driver gives the card about 1 s to start** (ACMD41 for ~1000 ms). fm1-base tries again on a later mount,
  and m-bootloader's SD boot fails. The RP2354 has to have the real card started by then.

## The filesystems on top

The addon only presents blocks: whatever the FM-1 firmware writes is what's on the card.

| Firmware | Filesystem code | What it reads |
|---|---|---|
| fm1-base | full FatFs (`lib/fatfs`), long names | FAT12/16/32. exFAT only when built with `-DFM1B_SD_EXFAT=1` (off by default) |
| Optimist | Petit FatFs (`pff.c`) by default, full FatFs in its SD build (`FELUCCA_SD_FATFS`) | Petit: FAT16/32. Full: FAT, long names, no exFAT (`FF_FS_EXFAT 0`) |
| m-bootloader | its own minimal reader (`sdboot.c`) | FAT32 only, read only, 8.3 names: just `/MBOOT/MENU.BIN` |
| m-apps | its own (`kit/fat.rs`) | FAT32 only (first partition or none), reads and writes, power-cut safe ordering |

So **FAT32** is the one format they all read. Cards over 32 GB come formatted exFAT and need reformatting to FAT32
first (m-apps' setup notes say so too).

## Licences

fm1-base (MPL-2.0) and Optimist (GPL-3.0) are compiled from `refs/` and not copied here. The m-bootloader and m-apps
code in `test_mboot.c` and `test_mapps.c` is ported from MIT-licensed sources (Julius Vitkauskas).
