<div align="center">

# FMX

### A coprocessor, 8 MB of RAM and a microphone, inside the M-VAVE FM-1

![Status: prototype, not yet built](https://img.shields.io/badge/status-prototype%2C_not_yet_built-orange)
![PCB: 4 layers](https://img.shields.io/badge/PCB-4_layers%2C_1.6_mm-blue)
![Assembly: JLCPCB PCBA ready](https://img.shields.io/badge/assembly-JLCPCB_PCBA_ready-blue)
![MCU: RP2354](https://img.shields.io/badge/MCU-RP2354-c51a4a)
![Hardware licence: GPL-3.0](https://img.shields.io/badge/hardware-GPL--3.0-green)

<table>
  <tr>
    <td align="center"><img src="docs/fm1.jpg" height="320" alt="The M-VAVE FM-1 synthesizer, seen from above"></td>
    <td align="center"><img src="docs/boardshot.png" height="320" alt="The FMX board, rendered in KiCad: the main board, the expansion breakout and the USB tab, as one panel"></td>
  </tr>
  <tr>
    <td align="center"><em>The M-VAVE FM-1 (product photo: <a href="https://www.m-vave.com/">M-VAVE</a>)</em></td>
    <td align="center"><em>FMX as ordered: one panel. The main board goes inside the FM-1; the breakout and USB tab snap off</em></td>
  </tr>
</table>

</div>

The **M-VAVE FM-1** is a pocket FM synthesizer with a colour screen, knobs and touch keys, and a community writing
its own firmware for it.

**FMX** is an open-source board that goes inside the FM-1, between its mainboard and its screen. With today's
firmware it works as a microSD card slot. Firmware written for it can also use:

| Feature | What it gives the FM-1 |
|---|---|
| Coprocessor | An RP2354 (RP2350, two cores at 150 MHz, 2 MB flash) |
| Memory | 8 MB of PSRAM, for samples, loops and effects |
| Microphone | A PDM mic, read by the RP2354 at the FM-1's own 44.1 kHz rate, for sampling and recording |
| Card access | The RP2354 lists, loads, saves and records files on the card, and trims audio in PSRAM |
| Screen | The RP2354 can draw on the FM-1's display as well as the FM-1 |
| Expansion | A snap-off breakout with a 3.5 mm mono line-in and 7 GPIOs (ADC, UART, I2C, SPI) |
| USB | A snap-off tab for UF2 programming, a serial console and SWD, usable with the board inside a running FM-1 |

FMX connects with flat cables, so nothing is soldered to the FM-1. As with other FM-1 SD mods, the case needs a slot
cut for the card, and FMX also needs a small hole for the mic.

<p align="center">
  <img src="docs/fm1-board/photos/ip2k_3-top.jpg" width="420" alt="The FM-1's mainboard (DX7 MB V07); FMX connects at J12, the screen's flat-cable socket">
  <br><em>The FM-1's mainboard. FMX connects at J12, the screen's flat-cable socket in the middle
  (photo: <a href="https://github.com/ip2k/lunar-modulator">ip2k/lunar-modulator</a>).</em>
</p>

## How it works

FMX sits on the FM-1's screen bus. Two bus switches keep the screen and the card wired straight to the FM-1, so by
default the board is just an [m-card](https://github.com/jvitkauskas/m-card) compatible SD card and the RP2354
only listens. FM-1 firmware that wants more sends a short
"knock" on that bus. From then on it can ask the RP2354 to take the card, the screen or the mic, over the same
wires it already uses for its display. If the FM-1 resets or stops talking to it, the board gives everything back
within a second.

## Manufacturing

The board is designed for JLCPCB's PCB assembly service:

- 4 layers, 1.6 mm, LeadFree HASL, Economic assembly, every assembled part on the top side.
- 94 placements from 36 BOM lines, each with its LCSC part number, using Basic parts where one is available.
- One panel holding three boards (the main board, the USB tab and the expansion breakout), joined by mouse bites.
- `hardware/tools/fab.sh` makes the order files: it checks the schematic against its source, runs ERC and DRC,
  checks every plated hole in the exported Gerbers against the inner planes, corrects part rotations for JLCPCB's
  footprints, and writes the Gerber zip, BOM and CPL.
- The power path is simulated in ngspice (FM-1 on and off, USB in and out, card writes), and the firmware has more than 2,800
  host-side test checks against models of the bus, the card, the mic and the PSRAM.

Building and ordering are covered in [the hardware README](hardware/sd-mic-board/README.md), and each circuit in
[`DESIGN.md`](hardware/sd-mic-board/DESIGN.md).

## Status

> [!WARNING]
> **Not built yet.** The board is designed, routed and simulated, but it hasn't been made or tested, and none of the
> firmware has run on real hardware. Expect the first boards to need fixes. Don't order boards unless you accept
> that risk.

The first boards will be used to check the fit in the case, how much power the FM-1 can supply, the USB tab, the card
and the mic, and to run the RP2354 firmware on real hardware. The list is in [`human_todo.md`](human_todo.md); the longer work
list is in [`todo.md`](todo.md).

## Read more

| Document | What's in it |
|---|---|
| [Using FMX](docs/USING.md) | What it does in detail, fitting it, programming the RP2354, the debug console |
| [Developing for FMX](docs/DEVELOPERS.md) | Using it from FM-1 firmware, building the RP2354 firmware, what's where in the repo |
| [Build and test the firmware](firmware/addon/README.md#build-and-test) | Toolchain setup, building the `.uf2`, running the host tests, and checking none were skipped |
| [Hardware README](hardware/sd-mic-board/README.md) | The schematic, the PCB, routing, DRC and the JLCPCB order |
| [`DESIGN.md`](hardware/sd-mic-board/DESIGN.md) | How each circuit on the board works, and why it was chosen |
| [`docs/FINDINGS.md`](docs/FINDINGS.md) | What's known about the FM-1's hardware, from community reverse engineering |
| [`CREDITS.md`](CREDITS.md) | Work by others that FMX uses, and the licences |

## Credits

FMX builds on [m-card](https://github.com/jvitkauskas/m-card) (jvitkauskas) and [Optimist](https://github.com/w0ts/optimist)
(w0ts), and its RP2354 corner is copied from Raspberry Pi's RP2350A minimal design. The board's hardware is GPL-3.0;
see [`CREDITS.md`](CREDITS.md) for everyone's work and licences.
