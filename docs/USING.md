# Using FMX

Fitting the board in an FM-1, programming its RP2354 and using its debug console. Back to the [README](../README.md).

***Not tested on hardware yet:** see [`human_todo.md`](../human_todo.md).*

## What it does, in detail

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


## Fitting it

The board sits on the FM-1 mainboard's back, in a printed tray (`hardware/tray/sd-mic-tray.scad`, Optimist's tray
with a sound channel for the mic), like Optimist's SD board:

1. Unplug the screen's flex cable from the FM-1's J12 and plug it into the board's **J3** (the upper socket).
2. Join the FM-1's J12 to the board's **J2** (the lower socket) with a short 10-way 0.5 mm flat cable, as for
   m-card.
3. Put a microSD card in the board's slot.

Check the fit and the power first: the board is wider at the neck than Optimist's, and nobody has yet measured how
much current the FM-1's 3.3 V on J12 can supply. Both are in [`human_todo.md`](../human_todo.md).

## Programming the RP2354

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

## The debug console

The board shows up as a USB serial port; the same console is on UART0 at 115,200 baud, on test pads TP16 (TX) and
TP17 (RX) on the board's back. Single-key
commands: `s` status, `k` the card, `l` list the card, `u` the USB drive on or off, `p` PSRAM test, `m` the mic,
`h` help. The full list is in [`firmware/addon/README.md`](../firmware/addon/README.md).

The **USB drive** shows the card to the computer, but only once FM-1 firmware has handed the card to the RP2354, and
only after you press `u`. It's off by default, so a computer plugged in for debugging never takes the card or writes
its own files to it.

