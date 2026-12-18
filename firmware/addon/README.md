# Addon firmware (RP2354), switching design

FMX (FM-1 eXpansion) is the protocol between the FM-1 and this firmware.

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
tests against models of an SD card, the QMI and the APS6404L, and the mic's PDM receiver and decimator against a
model of the mic. **Not run on hardware.**

## Layout

| Path | What |
|---|---|
| `src/lcdproto.c`, `lcdproto.h` | The protocol engine: the knock, the ops, the replies, display mode's pass-through. Plain C, hardware free, host tested |
| `src/lcd_bus.c`, `lcd_bus.h`, `lcd_bus.pio` | The FM-1's LCD bus: `lcd_rx` (PIO0) hears every byte with its D/C, and every CS rise, into a DMA ring; `lcd_tx` (PIO1) sends a reply in a read selection; `lcd_cs_watch` (PIO1) floats J12-2 at every CS rise; the switches' selects |
| `src/panel.c`, `panel.h` | The ST7789V on SPI0 (through U8), for display mode: bytes passed on, fills in 64-pixel slices, the FM-1's bytes that come behind a fill held (8 KiB) and drawn after it |
| `src/mic.c`, `pdm_rx.pio` | The MSM261DDB019 (PDM): PIO2 makes its 2.8235 MHz clock (64 x the FM-1's 44117.647 Hz, exactly) and takes its bits in; DMA into a 32 KiB ring (~93 ms); `mic_poll` decodes 4 samples a call (8 when behind), and throws away the first 30 ms (the mic's wake-up) |
| `src/pdm.c`, `pdm.h` | The PDM decimator: sinc^4 by 16 (byte tables), a 96-tap low-pass by 4 (SMLAD), a DC block, the decoded ring (~93 ms). About 15% of core 0 while the mic runs. Hardware free, host tested |
| `src/main.c` | The main loop (core 0), core 1's loop, the watchdog, the LED, the debug console (output through a ring: never blocks the loop) |
| `src/sd_spi.c`, `sd_spi.h` | The SD card in SPI mode, our own: init (CMD0, 8, ACMD41 with HCS, 58, 59, 16), SDSC and SDHC/SDXC, CRC7 / CRC16 both ways, single and multi block reads and writes (CMD17/18 + CMD12, CMD24/25 + the stop token, ACMD23), the spec's timeouts, retries, the CSD's size, aborting at a block boundary, and giving the card back as the FM-1 expects it. Hardware free (`sd_hal_t`), host tested |
| `src/sd_board.c`, `sd_board.h` | `sd_spi.c`'s SPI1, CS and card detect on the board (pins.h), and the pins taken / let go |
| `src/storage.c`, `storage.h` | Who has the card on the RP2354's side (FatFs or the USB drive, one at a time), the hand-over and the hand-back, the drive's one-deep queue, FatFs jobs for the console, and the FM-1's jobs (LIST, LOAD, SAVE, REC, EDIT: a chunk per `storage_step`; the recorder's ring). Runs on core 1. Hardware free, host tested |
| `src/diskio.c`, `src/ffconf.h` | FatFs's disk layer over `sd_spi.c`, and its configuration (exFAT, LFN in a static buffer, no RTC: 2026-01-01) |
| `src/usb_dev.c`, `usb_dev.h`, `tusb_config.h` | TinyUSB on core 1: a composite device, CDC (the console) + MSC (the card), its descriptors, the console's rings to core 0 |
| `src/psram.c`, `psram.h` | U11 (APS6404L) on QMI window 1: reset, ID, QPI, the timing, the window at 0x11000000; a bump allocator (`psram_trim` gives the last allocations back, `psram_at` / `psram_off` turn the FM-1's handles into addresses and back); the self-test in slices |
| `src/wav.c`, `wav.h` | RIFF / WAVE: the parser behind `FMX_FS_EDIT` (16-bit PCM mono or stereo, any rate, chunks before the data skipped) and the recorder's 44-byte header. Plain C, host tested |
| `third_party/fatfs/` | ChaN's FatFs R0.15 (patch 1), unmodified, with its licence and a README (source, SHA-256s) |
| `third_party/tinyusb/` | TinyUSB at the SDK 2.1.1's pinned commit, fetched by `fetch_tinyusb.sh` (not committed) |
| `src/pins.h` | Pins, as `netlist.py` |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | `make -C firmware/addon/tests`: `test_lcdproto.c` (the FM-1's client and `mic_example.c` against the engine, through a bus model: the slow clock, the lease, the reply timeout, deferred switching, the fill queue, the card's hand-back wait, the receive ring's overrun count), `pio/lcd_bus.c` (`lcd_bus.pio` run in epio: `lcd_rx`, `lcd_tx`, `lcd_cs_watch`), `mic/` (`pdm_rx.pio` against a sigma-delta model of the mic, then `pdm.c`: level, frequency, SNR, the band, DC, the start-up, overruns), `test_sd.c` (`sd_spi.c` against `sdmodel.c`, an SD card in SPI mode over a RAM image), `test_storage.c` (`storage.c` + the real FatFs over the model), `test_psram.c` (`psram.c` against mocked QMI registers and a model of the chip), `test_wav.c` (the RIFF parser), `test_panel.c` (`panel.c` against a recorded SPI0: a fill in short slices, whole, never interleaved with the FM-1's bytes, which are held and drawn after it), `test_fmx.c` (the FM-1's client and both card examples against `lcdproto.c`, `storage.c` and FatFs, over models of the bus, the card, the mic and the PSRAM) |
| `../common/` | The FM-1 side: `fmx_proto.h` (the protocol), `fmx_client.c` (on five hooks into the firmware's LCD driver), `examples/mic_example.c`, `card_example.c`, `edit_example.c` |

## Build and test

Run everything from the repository root. There are two separate things: the **firmware build** (cross-compiles for the
RP2354 and makes the `.uf2`) and the **host tests** (compile the hardware-free C files with your computer's own `cc`
and run them against models of the card, bus, mic and PSRAM). The tests do not build the firmware, and a passing
build does not run the tests. Run both before a PR.

**Supported hosts:** macOS x86_64 and Linux x86_64. `fetch.sh` stops with a message on anything else (for example
Apple Silicon or Linux arm64). Linux needs `cmake`, a C/C++ compiler and `python3-venv` from the system.

### 1. Set up the toolchain (once)

```sh
sh .toolchain/fetch.sh     # Arm GCC 14.2, CMake, Pico SDK 2.1.1, picotool, pioasm, epio, a Python venv
```

Everything goes into `.toolchain/` (not committed). It also writes `env.sh` (used by `build.sh`) and `env.mk` (used by
the tests' Makefile). Re-run it if a checkout predates those files.

### 2. Build the firmware

```sh
firmware/addon/build.sh            # -> firmware/addon/build/fmx_addon.uf2 and .elf (the board, RP2354A)
firmware/addon/build.sh pico2      # -> firmware/addon/build-pico2/ (a Pico 2 wired the same way)
```

`build.sh` fetches TinyUSB on first use (`firmware/addon/fetch_tinyusb.sh`; it isn't committed). Without TinyUSB the
SDK would build no USB at all, so `CMakeLists.txt` stops with a message instead.

### 3. Run the host tests

```sh
make -C firmware/addon/tests check           # all suites; FAILS if any suite fails or is skipped. Use this one.
make -C firmware/addon/tests                 # all suites, but exits 0 even if some were skipped
make -C firmware/addon/tests storage         # one suite: test pio mic sd storage psram wav fmx panel
make -C firmware/addon/tests clean           # remove the test binaries
```

Each suite prints `N checks, all passed` (or `0 failed`). `make check` ends with `check: all suites ran, none
skipped` when everything ran. The suites are built with `-Wall -Wextra -Werror` and AddressSanitizer + UBSan. A
healthy run has no `FAIL` lines and a non-zero check count for every suite; the counts change as tests are added, so
they aren't listed here.

**Why `check`:** `pio`, `mic` and `psram` print `skipped (...)` and still exit 0 when the toolchain isn't found, so a
plain `make` can look green while missing a large share of the checks.

If `psram` is skipped, the Pico SDK's register headers weren't found: run `sh .toolchain/fetch.sh`, or point at them
with `PICO_SDK_PATH=/path/to/pico-sdk make -C firmware/addon/tests`. If `pio` or `mic` is skipped, `pioasm` is
missing: run `fetch.sh`. In a `git worktree`, `.toolchain/` isn't shared, so either run `fetch.sh` there or copy
`env.sh` and `env.mk` from the main checkout and set `PICO_SDK_PATH`.

What each suite covers is in the `tests/` row of the table above and the header of `tests/Makefile`.

These are host-model results. Card behavior on real hardware and hand-back timing need bench testing.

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

With the cable plugged in while the FM-1 is on, the board runs from the tab alone: Q5 holds Q3 off, so the FM-1's 3.3 V
feeds only its own loads (`hardware/sd-mic-board/DESIGN.md`, "Which way to power it while programming"). Plugging or
pulling the tab while the FM-1 runs dips the board's rail for a few ms (simulated: `sim/power_events.sh`), probably
without a reset; don't do it while the card is being written.

## How it works

- **Pins.** GPIO19..22 are handed to PIO (`pio_gpio_init`, which also clears the RP2350's pad isolation: without it
  the pads read as frozen) and their internal pulls are off: the board has its own (R2 on J12-2), and the reset
  pull-down would fight it. GPIO22 is an input except while a reply is sent.
- **Listening.** `lcd_rx` polls (it doesn't `wait`, so CS is looked at all the time) and turns every byte the FM-1
  sends while LCD_CS is low into a 9-bit word (the byte and its D/C), and each CS rise, with or without a clock after
  the last byte, into a marker, all into a 16 KiB DMA ring. The main loop decodes them. The DMA restarts itself every
half ring and raises an interrupt that counts the halves, so the main loop knows how many words came in however late it
polls: a whole lap of the ring (bytes lost) is counted as an overrun (the console's `s`), and the protocol resyncs. It follows an SCK of up to
  10 MHz (15 cycles a bit at 150 MHz; 11 is where it breaks, `tests/pio/lcd_bus.c`). At the stock firmware's 60 MHz
  LCD clock it garbles what it hears, which doesn't matter: only an exact knock at the slow clock (an ST7789 NOP,
  then the data "FMX2") wakes it, so the FM-1 sends the knock and every op at <= 10 MHz (`fmx_io_t.slow`).
- **Ops** are commands F0h..F9h and FBh (no ST7789V command uses them: its last are EC, FAh, FCh, FEh; FAh is skipped by
  `FMX_OP_ARGS` and still passed to the panel) with fixed-size data (up to 136 bytes), which may come in a separate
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
  the change happens at the next deselect marker, if LCD_CS is high then, else at the next time it is.
  `FMX_ST_DISPLAY` says where U8 is now, not where it was asked to go.
- **The watchdog** (500 ms, fed from the main loop) resets the chip if the loop stops. A reset drops GPIO6 / 7 to the
  pull-downs: the board is an m-card again.
- **Display mode.** U8 gives the panel to SPI0. Commands other than the ops, and their data, are passed on as they
  come. SPI0 runs at 31.25 MHz, over the ST7789V's rated 15 MHz but well under the 60 MHz this panel runs at on
  fm1-base. `FMX_OP_FILL` is queued (4 deep, more dropped and counted) and started only when U8 is on the RP2354's side
  and the fill before it is done; its pixels go out 64 at a time from the main loop. The FM-1's own bytes that come
  while a fill is going out are held (8 KiB) and drawn after it, in order; only a full hold finishes the fill at once
  (counted: `s`). `FMX_ST_BUSY` is set meanwhile, and `FMX_OP_DISPLAY 0` moves U8 back only once it is clear.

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
  A card just put in is left 100 ms (`STO_SETTLE_MS`) after the socket last read empty, for its contacts and its
  supply to settle. A card pulled out while in use drops the drive / FatFs at once.

## The FM-1's storage jobs and the PSRAM

`FMX_OP_FS` (F9h) carries a sub-command (`../common/fmx_proto.h`, `fmx_fs_cmd_t`), `FMX_OP_MEM_WRITE` (FBh) PSRAM bytes. Core
0 (`lcdproto.c`) decodes them and calls `storage.h`'s core 0 side, which never waits:

- **Jobs** (`storage_job_start`): LIST (a directory into a 128 entry table, 40 bytes each, read back 6 a page), LOAD (a file
  into PSRAM, 64-byte aligned, at most the caller's limit and what is free), SAVE (PSRAM to a file, created or overwritten),
  REC_START (below) and EDIT. One at a time; a second is refused (`FMX_E_BUSY`). Core 1 posts the job's state last, after its
  results (`fmx_fs_status_t`: state IDLE / BUSY / DONE / ERROR, `err`, the handle and size, bytes done, entries, the card's owner,
  PSRAM size and free; `rej` is lcdproto's: why the last command wasn't taken). Each `storage_step` moves at most `STO_CHUNK`
  (4 KiB, a few ms) or 16 directory entries, so TinyUSB on the same core is never starved and a hand-back waits for a chunk
  at most.
- **What they need.** LIST / LOAD / SAVE / REC need FatFs to own the card (state `STO_FATFS`): `FMX_E_NOT_OURS` before U9
  is on the RP2354's side (lcdproto checks the switch, storage the owner), `FMX_E_NO_CARD` while it is attaching or no card is
  in, `FMX_E_USB` if the drive has it, `FMX_E_NO_FS` for a card FatFs can't mount. EDIT, FREE, RESET and MEM_READ / WRITE need
  only the PSRAM (`FMX_E_NO_PSRAM` without it) and no job running. A Pico 2 build has no PSRAM: LOAD, SAVE of PSRAM, EDIT and
  MEM are refused; recording still works (SRAM ring).
- **The PSRAM arena** belongs to the running job: LOAD allocates on core 1, a recording's ring is allocated at the post and
  given back (`psram_trim`) when it ends, and core 0 touches the arena (MEM ops, FREE, RESET) only while no job runs. A handle is
  an offset in the window; ops reject anything outside what is allocated. The console's PSRAM self-test is skipped while the
  arena is in use (it overwrites the whole window).
- **Recording** (`REC_START`): lcdproto starts the mic at the gain given and, every `lp_tick` while the recording wants
  samples (`storage_rec_active`), moves what the mic has into storage's ring (`storage_rec_space` / `storage_rec_push`): 128 Ki
  samples in PSRAM (2.97 s), 32 Ki in SRAM without it (0.74 s). A gap in the mic's sequence is padded with silence where
  the ring has room and counted as lost, so the file keeps its time. Core 1 writes the ring out in up to 4 KiB writes (once
  1024 samples wait) to a WAV with a header of zeros, and at the end writes the sizes into the header and closes. `REC_STOP`
  stops the feed and the mic (after one last drain of the mic), core 1 writes what is left; the job is DONE when the file is
  closed. A samples limit (`a`) stops it by itself. The mic belongs to the recorder meanwhile (`MIC_START` / `MIC_STOP` are
  ignored, `MIC_READ` answers none, flag `FMX_AUDIO_RECORDING`), and goes off when the recording ends for any reason.
- **EDIT** parses the WAV in PSRAM (`wav.c`) and answers a window on its PCM (the trim moves the start and cuts the length: no
  copy, so it takes no time and no PSRAM); the format comes back in the status. It is a core 1 job like the others, runs without
  the card, and leaves room for in-place edits (gain, fade, reverse: `FMX_E_UNSUPPORTED` today).
- **The hand-back** (`FMX_OP_CARD 0`, a new knock, the lease, a card pulled, the USB drive taking over) runs `job_abort` before
  FatFs is unmounted: a recording is finished (up to `FMX_REC_FLUSH_MAX` / 2 samples of its ring written, the rest dropped and
  counted as lost, then the header and the close), a LOAD stops at its chunk and gives its PSRAM back, a SAVE closes its file
  as far as it got, a LIST closes its directory; the job ends ERROR (`FMX_E_ABORTED`, `FMX_E_NO_CARD` or `FMX_E_USB`).
  While a FatFs job is busy `storage_hold(false)` does not set the SD driver's abort flag (that would fail the very writes
  that close the files); the chunk in hand is a few ms. A card that is gone is not written to. The PSRAM keeps its contents.

## Core 1, and the watchdog

Core 0 keeps the bus loop (`lcd_bus_poll` several times a pass), the mic (its decoding a few samples a pass, so a reply
is still ready inside the FM-1's 50 us read delay), the LED and the console. Core 1 runs
TinyUSB (its interrupt too) and the storage side in one loop. The card's waits (an init of up to a second, a 250 ms
busy, a USB host's long write) are core 1's alone, so the protocol and the lease are never held up by them. The two
cores share only single-writer flags, a one-sector mailbox and the console's rings (no locks, nothing waits for the
other core). FatFs is only ever called on core 1 (`FF_FS_REENTRANT` off). The watchdog (500 ms) is fed by core 0; core
0 stops feeding it if core 1 has been silent for 5 s (`STO_STALL_MS`; every wait in the SD driver counts as a sign of
life), so a hung core 1 also ends in a reset, and the reset puts the board back on the FM-1's side. The PSRAM self-test
runs on core 0 in 256-byte slices between bus polls (`PSRAM_TEST_SLICE`).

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
- Storage: the FM-1's jobs are new and host tested only. No DMA for the card's blocks (polled SPI, 12.5 MHz), so a recording
  competes with nothing but the SD's own speed; whether a 12.5 MHz SPI card keeps up with 88 KB/s plus FatFs's overhead in
  the worst case (a 250 ms busy) is what the ring's 0.74 s / 2.97 s is for, and is not measured. The drive writes one sector
  per CMD24. A recording's header holds zeros until it is finished: power lost mid-recording leaves a WAV with no sizes.
  The PSRAM's contents are the FM-1's after a re-knock (it must reset it itself); nothing frees them if the FM-1 never does.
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
