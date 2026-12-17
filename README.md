# FMX: an expansion board for the M-VAVE FM-1

**FMX** (FM-1 eXpansion) is a small board that goes inside an M-VAVE FM-1, between its mainboard and its screen. On
its own it's an SD card slot that works with today's m-card firmware. For FM-1 firmware written to use it, it adds a
second processor with 8 MB of memory, a microphone, and a spare-pin expansion port with a ready-to-fit line-in.

![The FMX board, rendered in KiCad: the main board (left), the expansion breakout (top right) and the USB tab (bottom right), as one panel](docs/boardshot.png)

*A 3D render of the board. The main board, left, goes in the FM-1. The expansion breakout
(top right) and the USB tab (bottom right) snap off.*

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
few ms, so don't do it while the card is being written.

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
