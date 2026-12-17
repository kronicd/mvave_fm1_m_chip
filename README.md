# FMX: an expansion board for the M-VAVE FM-1

**FMX** (FM-1 eXpansion) is an open-source board that fits inside the **M-VAVE FM-1**, a pocket FM synthesizer
built around a JieLi AC7911B, with a small colour screen, knobs and touch keys. It plugs in between the FM-1's
mainboard and its screen with flat cables, so nothing is soldered to the FM-1. Like other FM-1 SD mods, it needs a
slot cut in the case for the card (and a small hole for the mic).

Out of the box it's a microSD card slot that works with today's community firmware. For firmware written to use it,
it turns the FM-1 into a much bigger instrument:

- **A second processor:** an RP2354 (dual-core 150 MHz RP2350 with 2 MB flash) and **8 MB of PSRAM**, for samples,
  loops and effects.
- **A microphone**, so the FM-1 can sample, record and loop sound. Its SoC's mic pins are all used for other jobs,
  so it has no audio input of its own ([`docs/FINDINGS.md`](docs/FINDINGS.md)).
- **Card storage done for it:** the RP2354 lists, loads, saves and records files on the card, and edits and serves
  audio from PSRAM, while the FM-1 keeps playing.
- **The screen, shared:** the RP2354 can draw on the FM-1's display alongside the FM-1's own graphics.
- **A line-in and an expansion port** on a snap-off breakout: seven spare GPIOs (ADC, UART, I2C, SPI) and a
  3.5 mm mono input.
- **USB programming and debugging** on a snap-off tab with BOOTSEL/RESET buttons and a debug console. The board can
  be reprogrammed while it is inside a running FM-1.

All of it is open: the KiCad design, the Gerbers and JLCPCB assembly files, the RP2354 firmware, the FM-1 client
library, a printable tray and the power simulations are in this repository.

<!-- TODO: a photo of the FM-1 itself (the outside of the synth), e.g. docs/fm1.jpg, here -->

![The FM-1's mainboard (DX7 MB V07). FMX connects at J12, the screen's 10-way connector in the middle](docs/fm1-board/photos/ip2k_3-top.jpg)

*The FM-1's mainboard (photo: [ip2k/lunar-modulator](https://github.com/ip2k/lunar-modulator)). FMX connects at
J12, the screen's flat-cable socket in the middle: the screen plugs into FMX, and FMX plugs into J12.*

![The FMX board, rendered in KiCad: the main board (left), the expansion breakout (top right) and the USB tab (bottom right), as one panel](docs/boardshot.png)

*A 3D render of FMX. The main board, left, goes in the FM-1. The expansion breakout (top right) and the USB tab
(bottom right) snap off.*

### At a glance

| | |
|---|---|
| Fits | M-VAVE FM-1, between its mainboard (J12) and its screen, in a printed tray |
| Processor | RP2354A: RP2350, 2 x Cortex-M33 at 150 MHz, 2 MB flash in package |
| Memory | 8 MB QSPI PSRAM (APS6404L) |
| Storage | microSD, shared with the FM-1 through bus switches; works as a plain m-card with stock or m-card firmware |
| Audio in | PDM MEMS microphone (MSM261DDB019) at 44.1 kHz, the FM-1's own rate; mono line-in on the breakout |
| Expansion | 7 GPIOs (ADC2, UART, I2C, SPI), 3.3 V and GND on 2.54 mm holes, by a 10-way 0.5 mm FFC |
| USB | USB-A edge plug on a snap-off tab: UF2 drag-and-drop, serial console, SWD pads |
| Power | From the FM-1's 3.3 V, or from USB alone; an ideal-diode power path, simulated in ngspice |
| PCB | 4 layers, 1.6 mm, all parts on top, assembled by JLCPCB (Basic parts where possible) |
| Licence | Hardware GPL-3.0 (see [`CREDITS.md`](CREDITS.md)) |

## Warning

***The hardware and corresponding firmware has not yet been tested. Do not order PCBs at the moment unless you understand the associated risks.***

## Status

**Not built yet.** The board is designed and routed but hasn't been ordered or tested, and none of the firmware
has run on real hardware. Expect the first boards to need fixes. What still has to be checked is in
[`human_todo.md`](human_todo.md).

## What it does

- **An m-card, by default.** With stock or m-card firmware, the FM-1 sees an ordinary microSD card on its screen's
  bus, as with jvitkauskas's [m-card](https://github.com/jvitkauskas/m-card). Nothing else on the board gets in the
  way: two bus switches keep the card and the screen wired to the FM-1, and the extra processor only listens.
- **More, for firmware that asks for it.** FM-1 firmware that knows about FMX sends a short "knock" on the screen's
  bus. After that it can use:
  - **An RP2354 coprocessor** (an RP2350 with 2 MB flash, 150 MHz, two cores) with **8 MB of PSRAM**.
  - **A microphone** (MEMSensing MSM261DDB019, PDM, decoded to 16-bit by the RP2354), recorded to the card or streamed
    to the FM-1.
  - **The card on the RP2354's side:** the FM-1 hands it over, and the RP2354 lists, loads, saves and records files
    on it, and can load audio into PSRAM, edit it (for now, trimming), and serve it back to the FM-1 to play.
  - **The screen:** the RP2354 can take it over and draw on it, while the FM-1's own drawing still gets through.
- **An expansion port** on a snap-off breakout board: seven spare RP2354 pins (GPIO12–17 and GPIO28/ADC2), 3.3 V and
  ground on labelled 2.54 mm holes, joined to the main board by a short flat cable. The breakout also has a
  **3.5 mm line-in** ready but for the jack: its passives come fitted and wired to the ADC, so solder on the jack
  (HC-PJ-313D, LCSC C7501802) for a mono, lo-fi input, or lift them off and build something else there.
- **A USB tab** for programming and debugging: it snaps off, and a flat cable joins it to the board inside the
  FM-1. A USB-A plug made of the board's own edge, BOOTSEL and RESET buttons, a debug console, and an optional USB
  drive view of the card (off unless you turn it on).

## Using the board

### Fitting it

The board sits on the FM-1 mainboard's back, in a printed tray (`hardware/tray/sd-mic-tray.scad`, Optimist's tray
with a sound channel for the mic), like Optimist's SD board:

1. Unplug the screen's flex cable from the FM-1's J12 and plug it into the board's **J3** (the upper socket).
2. Join the FM-1's J12 to the board's **J2** (the lower socket) with a short 10-way 0.5 mm flat cable, as for
   m-card.
3. Put a microSD card in the board's slot.

Check the fit and the power first: the board is wider at the neck than Optimist's, and nobody has yet measured how
much current the FM-1's 3.3 V on J12 can supply. Both are in [`human_todo.md`](human_todo.md).

### Programming the RP2354

1. Snap off the USB tab. Join its socket J5 to the board's J6 with a short, straight 10-way 0.5 mm flat cable:
   same-side contacts (type A), lying flat. A twisted or opposite-side cable swaps the pins.
2. Plug the tab into a computer's USB-A port. The plug needs a 0.5 mm shim (plastic or Kapton) on its back to sit
   snugly.
3. Hold **BOOT**, tap **RESET**, and copy `fmx_addon.uf2` to the drive that appears. On a running board,
   `picotool load -x -f fmx_addon.uf2` does the same without the buttons.

It works with the FM-1 on or off, or with the board out of the FM-1: with USB in, the board runs from the tab alone
and nothing reaches the FM-1's supply. Plugging or pulling the tab while the FM-1 runs dips the board's supply for a
few ms. If the RP2354 is writing the card then, its SD driver waits for the supply, initialises the card again and
rewrites from the block that failed (`SD_RECOVER_TRIES`, `firmware/addon/src/sd_spi.h`), but it's still better not to.

### The debug console

The board shows up as a USB serial port; the same console is on UART0 at 115,200 baud, on test pads TP16 (TX) and
TP17 (RX) on the board's back. Single-key
commands: `s` status, `k` the card, `l` list the card, `u` the USB drive on or off, `p` PSRAM test, `m` the mic,
`h` help. The full list is in [`firmware/addon/README.md`](firmware/addon/README.md).

The **USB drive** shows the card to the computer, but only once FM-1 firmware has handed the card to the RP2354, and
only after you press `u`. It's off by default, so a computer plugged in for debugging never takes the card or writes
its own files to it.

## For FM-1 firmware developers

Your firmware talks to FMX over the FM-1's existing screen bus, with the screen driver it already has. You don't
need any other wiring. The client library is plain C99 with no dependencies:

| File | What |
|---|---|
| [`firmware/common/fmx_proto.h`](firmware/common/fmx_proto.h) | The protocol: the knock, the ops, the reply formats |
| [`firmware/common/fmx_client.h`](firmware/common/fmx_client.h) / `.c` | The calls your firmware makes, over five small hooks into your screen driver |
| [`firmware/common/examples/`](firmware/common/examples/) | Worked examples: the mic (`mic_example.c`), the card hand-over and files (`card_example.c`), and loading, trimming and playing audio from PSRAM (`edit_example.c`) |

[`firmware/common/README.md`](firmware/common/README.md) explains the hooks and the rules. The ones that matter most:

- **Detect it first.** `fmx_open` knocks and checks the reply. If it returns 0, you have a plain m-card (or nothing):
  carry on as before.
- **Keep the lease.** The knock lasts 1 s from the last call. Send any call, or `fmx_keepalive`, at least every
  250 ms. If your firmware resets or goes quiet, the board quietly becomes an m-card again.
- **Talk slowly.** The knock and every call go at 10 MHz or less, not the screen's usual 60 MHz. The client does this
  through a `slow` hook you supply.
- **Hand the card over cleanly.** Unmount your own filesystem, call `fmx_card(1)`, use the RP2354's file calls, then
  `fmx_card(0)` and `fmx_card_wait()` before you mount again. The RP2354 never hands the card back mid-write.
- **Main loop only.** These are screen-bus transfers: never call them from an interrupt.
- **Wait for the display.** After `fmx_display(1)` or `(0)`, call `fmx_display_wait()` before your own drawing: the
  screen's switch only moves between transfers, and after the RP2354's fills are out.
- **Free PSRAM at start-up.** The RP2354 keeps PSRAM through your firmware's reset: call `fmx_psram_reset` after
  `fmx_open`. Your `data` hook must also take up to 136 bytes in one call (the largest op).

Any FM-1 firmware with a screen driver can use FMX. `mic_example.c` has the hooks for fm1-base (with felucca-bsp's
SPI helpers). No released FM-1 firmware uses FMX yet.

## For RP2354 firmware developers

The board's own firmware is in [`firmware/addon/`](firmware/addon/README.md): the bus listener and protocol, the
mic, the screen, our own SD card driver with FatFs, the PSRAM driver, and USB (console, drive and picotool's reset).

```sh
git clone --recursive https://github.com/kronicd/mvave_fm1_m_chip.git
cd mvave_fm1_m_chip
sh .toolchain/fetch.sh             # Arm GCC, the Pico SDK, picotool, ... into .toolchain/
firmware/addon/build.sh            # -> firmware/addon/build/fmx_addon.uf2
firmware/addon/build.sh pico2      # the same for a Pico 2 wired up for bring-up (no PSRAM)
make -C firmware/addon/tests       # host tests: the protocol, PIO, mic, SD card, FatFs, PSRAM
```

The pins are in [`firmware/addon/src/pins.h`](firmware/addon/src/pins.h). The expansion port's pins are free for
your own use.

## The hardware

- **How it works and why:** [`hardware/sd-mic-board/DESIGN.md`](hardware/sd-mic-board/DESIGN.md): the circuits, the
  parts, the pin map, power, USB, the mic, the expansion port, and the open questions.
- **Building and ordering it:** [`hardware/sd-mic-board/README.md`](hardware/sd-mic-board/README.md): the generated
  schematic, the hand-edited PCB, routing, DRC, and the JLCPCB order (about $11 a board in parts, for 5).
- **Before ordering:** [`human_todo.md`](human_todo.md). The longer work list is [`todo.md`](todo.md).

## The rest of the repo

| Path | What |
|---|---|
| [`docs/FINDINGS.md`](docs/FINDINGS.md) | What's known about the FM-1's hardware, from community reverse engineering. There's no public FM-1 schematic. |
| [`docs/fm1_to_rp2350_offload_considerations.md`](docs/fm1_to_rp2350_offload_considerations.md) | A design note, not built: FM-1 firmware sending the RP2354 code to run, and keeping it contained |
| `docs/fm1-board/` | Photos of the FM-1's board, J12's pinout and the case measurements |
| `docs/soc-ac791n/` | Documents for the FM-1's SoC, the JieLi AC7911B |
| [`docs/parts/`](docs/parts/README.md) | Datasheets for the board's parts, each with its source |
| `hardware/tray/` | The printed tray, with the mic's sound channel (OpenSCAD; not yet printed) |
| `refs/` | Copies of the community FM-1 projects this builds on ([`refs/README.md`](refs/README.md); fetch them with `sh refs/fetch.sh`) |
| [`CREDITS.md`](CREDITS.md) | Designs, footprints, 3D models and documents from others, and their licences |

FMX builds on [m-card](https://github.com/jvitkauskas/m-card) (jvitkauskas) and [Optimist](https://github.com/w0ts/optimist)
(w0ts), and its RP2354 corner is copied from Raspberry Pi's RP2350A minimal design. The board's hardware is GPL-3.0;
see [`CREDITS.md`](CREDITS.md) for everyone's work and licences.
