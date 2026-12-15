# Addon firmware (RP2354), switching design

Firmware for the board's RP2354A (`hardware/sd-mic-board/`, [`DESIGN.md`](../../hardware/sd-mic-board/DESIGN.md)).

**By default the board is an m-card.** Two bus switches (U8: the LCD, U9: the card) start on the FM-1's side, so the
card and the panel are wired to the FM-1 as on m-card, and stock firmware never notices the addon. This firmware only
listens on the LCD's select until FM-1 firmware knocks (`../common/fmx_proto.h`). Then it answers: its ID, the mic,
the LED, and on request it takes the display (passing the FM-1's own LCD writes on, and drawing fills) or the card.
With the card, it mounts it (FatFs), or, if you turn the USB drive on (the console's `u`, off by default) and a
computer is connected, shows it to the computer as a drive. It also finds
and maps U11, the 8 MB PSRAM.

The SD-card emulator of the earlier design (the RP2354 *as* the card, CMD56, the 4-bit card driver, and their tests)
is on the `pre-switching` branch. It isn't needed here: the FM-1 reaches the card directly with LCD_CS high and the
RP2354 with LCD_CS low, so mic reads and card writes simply take turns on the bus.

**Status:** builds for the board and a Pico 2; the protocol passes its host tests, and `lcd_bus.pio` runs cycle by
cycle in epio against a model of the FM-1 (words, markers, the knock at the slow clock, a reply, the release at CS
rise). The SD driver, the storage side (FatFs, the hand-back, the USB drive's queue) and the PSRAM setup pass host
tests against models of an SD card, the QMI and the APS6404L. **Not run on hardware.**

## Layout

| Path | What |
|---|---|
| `src/lcdproto.c`, `lcdproto.h` | The protocol engine: the knock, the ops, the replies, display mode's pass-through. Plain C, hardware free, host tested |
| `src/lcd_bus.c`, `lcd_bus.h`, `lcd_bus.pio` | The FM-1's LCD bus: `lcd_rx` (PIO0) hears every byte with its D/C, and every CS rise, into a DMA ring; `lcd_tx` (PIO1) sends a reply in a read selection; `lcd_cs_watch` (PIO1) floats J12-2 at every CS rise; the switches' selects |
| `src/panel.c`, `panel.h` | The ST7789V on SPI0 (through U8), for display mode: bytes passed on, fills |
| `src/mic.c`, `i2s_rx.pio` | The ICS-43432: PIO2 is the I2S master at exactly the FM-1's 44117.647 Hz; DMA into a 32 KiB ring (~93 ms) |
| `src/main.c` | The main loop (core 0), core 1's loop, the watchdog, the LED, the debug console (output through a ring: never blocks the loop) |
| `src/sd_spi.c`, `sd_spi.h` | The SD card in SPI mode, our own: init (CMD0, 8, ACMD41 with HCS, 58, 59, 16), SDSC and SDHC/SDXC, CRC7 / CRC16 both ways, single and multi block reads and writes (CMD17/18 + CMD12, CMD24/25 + the stop token, ACMD23), the spec's timeouts, retries, the CSD's size, aborting at a block boundary, and giving the card back as the FM-1 expects it. Hardware free (`sd_hal_t`), host tested |
| `src/sd_board.c`, `sd_board.h` | `sd_spi.c`'s SPI1, CS and card detect on the board (pins.h), and the pins taken / let go |
| `src/storage.c`, `storage.h` | Who has the card on the RP2354's side (FatFs or the USB drive, one at a time), the hand-over and the hand-back, the drive's one-deep queue, FatFs jobs for the console. Runs on core 1. Hardware free, host tested |
| `src/diskio.c`, `src/ffconf.h` | FatFs's disk layer over `sd_spi.c`, and its configuration (exFAT, LFN in a static buffer, no RTC: 2026-01-01) |
| `src/usb_dev.c`, `usb_dev.h`, `tusb_config.h` | TinyUSB on core 1: a composite device, CDC (the console) + MSC (the card), its descriptors, the console's rings to core 0 |
| `src/psram.c`, `psram.h` | U11 (APS6404L) on QMI window 1: reset, ID, QPI, the timing, the window at 0x11000000; a bump allocator; the self-test in slices |
| `third_party/fatfs/` | ChaN's FatFs R0.15 (patch 1), unmodified, with its licence and a README (source, SHA-256s) |
| `third_party/tinyusb/` | TinyUSB at the SDK 2.1.1's pinned commit, fetched by `fetch_tinyusb.sh` (not committed) |
| `src/pins.h` | Pins, as `netlist.py` |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | `make -C firmware/addon/tests`: `test_lcdproto.c` (the FM-1's client and `mic_example.c` against the engine, through a bus model: the slow clock, the lease, the reply timeout, deferred switching, the card's hand-back wait), `pio/lcd_bus.c` (`lcd_bus.pio` run in epio: `lcd_rx`, `lcd_tx`, `lcd_cs_watch`), `mic/` (the I2S receiver), `test_sd.c` (`sd_spi.c` against `sdmodel.c`, an SD card in SPI mode over a RAM image), `test_storage.c` (`storage.c` + the real FatFs over the model), `test_psram.c` (`psram.c` against mocked QMI registers and a model of the chip) |
| `../common/` | The FM-1 side: `fmx_proto.h` (the protocol), `fmx_client.c` (on six hooks into the firmware's LCD driver), `examples/mic_example.c` |

## Build

```sh
sh .toolchain/fetch.sh              # once: Arm GCC, Pico SDK, picotool, pioasm, ... in .toolchain/
firmware/addon/fetch_tinyusb.sh     # once (build.sh does it if needed): TinyUSB, which the SDK's shallow clone lacks
firmware/addon/build.sh             # -> firmware/addon/build/fmx_addon.uf2 (the board)
firmware/addon/build.sh pico2       # -> firmware/addon/build-pico2/fmx_addon.uf2 (a Pico 2 wired the same way)
make -C firmware/addon/tests        # host tests
```

Without TinyUSB the SDK builds no USB at all, silently; `CMakeLists.txt` now stops with a message instead. (Builds
before this one had no USB console for that reason: `.toolchain/fetch.sh` clones the SDK without its submodules.)

Flash: on the snap-off tab, hold BOOTSEL, tap RESET, and copy the `.uf2` to the drive that appears. With the tab
snapped off, the same through the 10-way cable from J5 to J6. SWD: the tab's TP20 / TP21.

## Debug console (USB and UART)

The console runs on **USB** (CDC serial: the board shows up as a serial port) and on **UART0** (GPIO0 / GPIO1, TP16 /
TP17, 115200) at once. USB comes through the tab's cable, so it works **while the board is in the FM-1 and running**:
lead the cable out of the case. Commands: `s` status (mode, who has the display and the card, bus and protocol
counters, the mic, the card's owner, PSRAM), `t` trace protocol events as they happen, `m` mic on / off, `a` a few
samples, `f` a test fill (display mode), `r` back to m-card mode (the knock forgotten), `k` the card (who has it, its
type and size, FatFs or the drive, counters), `l` list the card's root directory (only while FatFs has the card on the
RP2354's side), `u` the USB drive on / off (off: FatFs gets the card even with a host there), `p` PSRAM (size, clock,
the allocator; starts the self-test, or reports how far it is), `h` help. `d` / `c` flip the display / card switch by
hand with no knock; they exist only in a build with `-DFMX_CONSOLE_SWITCHES=ON` (`cmake ... -DFMX_CONSOLE_SWITCHES=ON`),
off by default, because a stray byte on the UART's open pin would otherwise move the panel. (`c` back to the FM-1
waits for the storage side to let go, as `FMX_OP_CARD 0` does.) The card's key is `k` because `m` was already the mic.

The console's output goes into a 2 KiB ring that the main loop empties as fast as the UART takes it, and into
`usb_dev.c`'s 1 KiB ring for USB, which core 1 sends to the host (dropped when no host has the port open; when the
ring is full, the rest is dropped at once, as `PICO_STDIO_USB_STDOUT_TIMEOUT_US=0` did); a message that doesn't fit
the console's ring is dropped whole. Nothing the console does can hold up the bus poll. UART0 is the console's own
(the SDK's stdio is off on both UART and USB). The USB port still reboots into BOOTSEL when opened at 1200 baud,
and has picotool's reset interface (as `pico_stdio_usb` has: `usb_dev.c`'s own small class driver), so `picotool
reboot -f` and `picotool load -x -f` work on a running board.

With the cable plugged in while the FM-1 is on, the tab's regulator and the FM-1 both feed the 3.3 V rail. Q1 stops
the FM-1 feeding back into the regulator; the regulator may carry part of the FM-1's 3.3 V load meanwhile (up to its
200 mA). Fine for debugging; don't leave it that way.

## How it works

- **Pins.** GPIO19..22 are handed to PIO (`pio_gpio_init`, which also clears the RP2350's pad isolation: without it
  the pads read as frozen) and their internal pulls are off: the board has its own (R2 on J12-2), and the reset
  pull-down would fight it. GPIO22 is an input except while a reply is sent.
- **Listening.** `lcd_rx` polls (it doesn't `wait`, so CS is looked at all the time) and turns every byte the FM-1
  sends while LCD_CS is low into a 9-bit word (the byte and its D/C), and each CS rise, with or without a clock after
  the last byte, into a marker, all into a 16 KiB DMA ring. The main loop decodes them. It follows an SCK of up to
  10 MHz (15 cycles a bit at 150 MHz; 11 is where it breaks, `tests/pio/lcd_bus.c`). At the stock firmware's 60 MHz
  LCD clock it garbles what it hears, which doesn't matter: only an exact knock at the slow clock (an ST7789 NOP,
  then the data "FMX2") wakes it, so the FM-1 sends the knock and every op at <= 10 MHz (`fmx_io_t.slow`).
- **Ops** are commands F0h..F8h (no ST7789 command uses them) with fixed-size data, which may come in a separate
  selection (fm1-base's `lcd_cmd` / `lcd_data` raise CS in between).
- **Replies.** After an op that answers, `lcd_tx` is armed once the ring is drained, and only if the read hasn't
  begun (if it has, the reply is dropped and counted as late: the FM-1 reads 0xFF and asks again). In the next
  selection (CS high, then low) it lets the first byte go by (the FM-1 drives D/C for it: felucca-bsp's `fm1_sd_open`
  sends the panel's NOP there), skips the reply's first bit (the pull-up gives it), then drives J12-2. `lcd_cs_watch`
  floats the pin within 2 cycles of CS rising, in hardware, whatever `lcd_tx` is doing; the main loop then stops
  `lcd_tx` and its DMA. So the FM-1's D/C and the RP2354 never drive the line at once. The FM-1 sends 0xFF
  meanwhile, which a panel on the bus ignores. A reply not read within 3 ms (`FMX_REPLY_TIMEOUT_MS`) is dropped and
  `lcd_tx` stopped, and a new knock ends it too: the addon can't be left deaf by a missed read.
- **The lease.** A knock lasts `FMX_LEASE_MS` (1 s) after the last valid op (`FMX_OP_KEEPALIVE` is the op that does
  nothing else; clients send one at least every 250 ms). After that the RP2354 forgets the knock, stops the mic and
  gives the display and the card back, so an FM-1 that reset is an m-card again within a second. Panel traffic isn't
  a keepalive (a rebooting FM-1 would hold the lease for ever). A knock also starts from m-card.
- **Switches.** U8 and U9 change only between transfers: an op (or the lease) says which side each should be on, and
  the change happens at the next deselect marker, if LCD_CS is high then, else at the next time it is. An op that
  needs the display (`FMX_OP_FILL`) goes in a later selection than the `FMX_OP_DISPLAY` that turns it on.
- **The watchdog** (500 ms, fed from the main loop) resets the chip if the loop stops. A reset drops GPIO6 / 7 to the
  pull-downs: the board is an m-card again.
- **Display mode.** U8 gives the panel to SPI0. Commands other than the ops, and their data, are passed on as they
  come. SPI0 runs at 31.25 MHz, over the ST7789V's rated 15 MHz but well under the 60 MHz this panel runs at on
  fm1-base.

## The card on the RP2354's side

`FMX_OP_CARD 1` (after the FM-1 has unmounted) moves U9 at the next gap; then core 1 (`storage.c`) takes SPI1 and the
card's pins (only once GPIO6 is driving U9 to the RP2354's side), initialises the card again (CMD0 is fine on a card
already in SPI mode: no power cycle), turns CRC checking on, and gives it to one owner:

- **The drive is off by default** (the console's `u` turns it on and off; a reset turns it off again): a computer
  plugged in for debugging doesn't take the card from FatFs, nor write its own files (macOS's `.fseventsd`,
  `.Spotlight-V100`) to the FM-1's card.
- **One owner at a time.** If a USB host has configured the device, the drive is enabled (`u`) and the host hasn't
  ejected it, the host gets the card as a USB drive (SCSI over TinyUSB's MSC) and FatFs is **not** mounted here.
  Otherwise FatFs mounts it. Switching between them is a full unmount: FatFs lets go before the host is told the
  medium is there, and the host is told "medium not present" (with the write in hand finished) before FatFs mounts.
- **The drive** says "not ready, medium not present" (sense 02/3A) whenever it hasn't got the card, and "medium may
  have changed" (06/28) once when it gets it, so the host re-reads the card each time. Writes are one sector at a
  time (CMD24), each on the card before the host is told it is done (so SYNCHRONIZE CACHE has nothing to do); reads
  fetch 8 sectors at a time. Expect some hundreds of KB/s: this is a way to get files off the card, not a fast reader.
- **The hand-back** (`FMX_OP_CARD 0`, the lease lapsing, or a new knock): lcdproto tells the storage side at once and
  moves U9 back only when it says it has let go. Core 1 stops a multi block transfer at its next block boundary (the
  stop token or CMD12: the card is never left in a multi block write), finishes the drive's queued write, drops the
  drive ("medium not present") or unmounts FatFs, waits out the card's busy, turns CRC checking off again (CMD59 0:
  the FM-1's driver sends no CRCs), and releases the pins (function NULL); only then is U9 moved, at the next gap. This
  takes a few ms (worst case, a card's 250 ms busy). `FMX_ST_CARD` in `FMX_OP_ID`'s state stays set until U9 has
  moved; the FM-1 calls `fmx_card_wait` (`../common/fmx_client.h`) before it remounts.
- **No card in the socket**, or one that won't initialise: tried again every 500 ms while the card is the RP2354's.
  A card pulled out while in use drops the drive / FatFs at once.

## Core 1, and the watchdog

Core 0 keeps the bus loop (`lcd_bus_poll` several times a pass), the mic, the LED and the console. Core 1 runs
TinyUSB (its interrupt too) and the storage side in one loop. The card's waits (an init of up to a second, a 250 ms
busy, a USB host's long write) are core 1's alone, so the protocol and the lease are never held up by them. The two
cores share only single-writer flags, a one-sector mailbox and the console's rings (no locks, nothing waits for the
other core). FatFs is only ever called on core 1 (`FF_FS_REENTRANT` off). The watchdog (500 ms) is fed by core 0; core
0 stops feeding it if core 1 has been silent for 5 s (`STO_STALL_MS`; every wait in the SD driver counts as a sign of
life), so a hung core 1 also ends in a reset, and the reset puts the board back on the FM-1's side. The PSRAM self-test
runs on core 0 in 16 KiB slices between bus polls.

## PSRAM

`psram_init` (before core 1 starts) sets GPIO8 to XIP_CS1, and, from RAM with interrupts off (the QMI is in direct
mode, so flash can't be read meanwhile): F5h on four wires (leaves QPI, if a reset left the chip there), 66h, 99h,
then 9Fh. Only if the ID is MF 0Dh / KGD 5Dh does it send 35h (QPI) and set up window 1: reads EBh with 6 wait
cycles, writes 38h, all on four wires; `XIP_CTRL.WRITABLE_M1`. Anything else: GPIO8 goes back to no function (R60
holds CS1 high), window 1 isn't touched, `psram_size()` is 0. The window is 8 MB at `0x11000000` (cached) and
`0x15000000` (uncached).

The timing at 150 MHz (`psram_timing`, recomputed by `psram_clock_changed`): divisor 2, so **75 MHz** (the chip is
rated 109 MHz at 3.3 V for wrapped bursts, 84 MHz for linear bursts across a page; 75 is under both, and a divisor of
1 is never used above 100 MHz); RXDELAY 2 (one PSRAM clock); MAX_SELECT 18 (18 x 64 / 150 MHz = 7.68 us, under the
8 us tCEM at <= 85 C); MIN_DESELECT 2 (with the divisor's own half cycle, 20 ns >= the 18 ns tCPH); COOLDOWN 1;
PAGEBREAK 1024 (the chip's page). `psram_alloc` / `psram_reset` are a bump allocator over the window. A Pico 2 build
has no PSRAM code (stubs: size 0).

## Not done yet
- Display mode is a pass-through and fills. Anything more GPU-like (sprites, text, a frame buffer) is still to
  design.
- `lcd_bus.pio` runs in epio, against a model of the FM-1 and an ideal pad: not on silicon. Open questions for the first
  board: that PIO1's `set pindirs` from `lcd_cs_watch` overrides `lcd_tx`'s (the datasheet's per-pin merge: the higher
  SM wins a same-cycle write, a later write replaces an earlier one); that PIO0 reads GPIO22 while its function is PIO1;
  the margin of the polls against the real FM-1's 10 MHz clock and the 150R / 470R in the lines.
- Storage: FatFs has no users on the board yet besides the console's `l` (the mic recording to the card on the
  RP2354's side is the obvious next one; it must close its file between `storage_step`s, as `l` does). No DMA for the
  card's blocks (polled SPI, 12.5 MHz). The drive writes one sector per CMD24.
- The PSRAM self-test checks the whole 8 MB but not its speed; the timing's margins are the datasheet's, not measured.
- Open questions for the first board, storage: the card at 12.5 MHz through U9 and the 150R (`SD_HZ_MAX`); the
  card-detect level (`CARD_DET_PRESENT_LEVEL`); that the FM-1's driver copes with a card handed back in the state
  `sd_release` leaves it (its CRC off: as the FM-1 found it); USB enumeration while core 1 is inside a long card wait
  (the control requests wait for it); Windows' cached driver for 2E8A:0009 (bcdDevice 2.10 tells this layout apart).
  PSRAM: RXDELAY at 75 MHz (2 should centre the sampling point; try 1..3 if the self-test fails), the 38h quad write
  in QPI mode (the datasheet lists 38h under SPI mode only; QPI's 02h is the alternative), and the probe with the
  flash's XIP traffic stopped.
- A reply armed for a read that never comes (a client that breaks the "nothing between an op and its read" rule) is
  driven into the next selection of two bytes or more for up to 3 ms, until the timeout stops it.
