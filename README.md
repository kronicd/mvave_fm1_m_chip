<div align="center">

# FMX

### A coprocessor, 8 MB of RAM and a microphone, inside the M-VAVE FM-1

![Status: prototype, not yet built](https://img.shields.io/badge/status-prototype%2C_not_yet_built-orange)
![PCB: 4 layers](https://img.shields.io/badge/PCB-4_layers%2C_1.6_mm-blue)
![Assembly: JLCPCB PCBA ready](https://img.shields.io/badge/assembly-JLCPCB_PCBA_ready-blue)
![MCU: RP2354](https://img.shields.io/badge/MCU-RP2354-c51a4a)
![Hardware licence: GPL-3.0](https://img.shields.io/badge/hardware-GPL--3.0-green)

![The FMX board, rendered in KiCad: the main board (left), the expansion breakout (top right) and the USB tab (bottom right), as one panel](docs/boardshot.png)

*FMX as it's ordered: one panel. The main board (left) goes inside the FM-1; the expansion breakout and the USB tab
snap off.*

</div>

The **M-VAVE FM-1** is a pocket FM synthesizer with a colour screen, knobs and touch keys, and a community writing
its own firmware for it. It has no audio input of its own: every pin of its SoC that could take a microphone is
already in use ([`docs/FINDINGS.md`](docs/FINDINGS.md)).

<p align="center">
  <img src="docs/fm1.jpg" width="560" alt="The M-VAVE FM-1 synthesizer, seen from above">
  <br><em>The M-VAVE FM-1 (product photo: <a href="https://www.m-vave.com/">M-VAVE</a>).</em>
</p>

**FMX** is an open-source board that goes inside it, between the FM-1's mainboard and its screen. With today's
firmware it's a microSD slot. With firmware that knows about it, the FM-1 gains:

| | |
|---|---|
| 🧠 **A second processor** | An RP2354 (dual-core RP2350, 150 MHz, 2 MB flash) running alongside the FM-1 |
| 💾 **8 MB of PSRAM** | Room for samples, loops and effects |
| 🎙️ **A microphone** | Sample, record and loop straight into the FM-1, at its own 44.1 kHz rate |
| 📂 **Card storage handled for it** | The RP2354 lists, loads, saves, records and trims audio on the card while the FM-1 plays |
| 🖥️ **A shared screen** | The RP2354 can draw on the FM-1's display alongside the FM-1's own graphics |
| 🔌 **Line-in and spare pins** | A snap-off breakout with a 3.5 mm mono input and 7 GPIOs (ADC, UART, I2C, SPI) |
| 🛠️ **USB in the box** | A snap-off USB tab: drag-and-drop firmware, a serial console, SWD; reprogram it inside a running FM-1 |

Nothing is soldered to the FM-1: FMX plugs in with flat cables. Like other FM-1 SD mods, the case needs a slot for
the card (and a small hole for the mic).

<p align="center">
  <img src="docs/fm1-board/photos/ip2k_3-top.jpg" width="640" alt="The FM-1's mainboard (DX7 MB V07); FMX connects at J12, the screen's flat-cable socket">
  <br><em>The FM-1's mainboard. FMX connects at J12, the screen's flat-cable socket in the middle
  (photo: <a href="https://github.com/ip2k/lunar-modulator">ip2k/lunar-modulator</a>).</em>
</p>

## How it works

FMX sits on the FM-1's screen bus. Two bus switches keep the screen and the card wired straight to the FM-1, so by
default the board is just an SD card and the RP2354 only listens. FM-1 firmware that wants more sends a short
"knock" on that bus. From then on it can ask the RP2354 to take the card, the screen or the mic, over the same
wires it already uses for its display. If the FM-1 resets or goes quiet, the board hands everything back within a
second and is an SD card again.

## Built to be manufactured

The board is designed for JLCPCB's assembly service from the start, and every step from the design to the order
files is scripted and checked:

- **4 layers, 1.6 mm, LeadFree HASL, Economic PCBA, parts on one side.** 94 placements from 36 BOM lines, each with
  its LCSC part number, Basic parts wherever one fits.
- **One panel, three boards:** the main board, a USB tab and an expansion breakout, joined by mouse bites.
- **Order files generated, not hand-made:** `hardware/tools/fab.sh` checks the schematic against its source, runs
  ERC and DRC, checks every plated hole in the exported Gerbers against the inner planes, fixes part rotations for
  JLCPCB's footprints, and writes the Gerber zip, BOM and CPL.
- **Simulated before it's built:** the power path's events (FM-1 on and off, USB in and out, card writes) in
  ngspice, and 2,839 host-side checks of the firmware against models of the bus, the card, the mic and the PSRAM.

Details: [the hardware README](hardware/sd-mic-board/README.md) (building and ordering) and
[`DESIGN.md`](hardware/sd-mic-board/DESIGN.md) (every circuit and why).

## Status

> [!WARNING]
> **Not built yet.** The board is designed, routed and simulated, but it hasn't been made or tested, and none of the
> firmware has run on real hardware. Expect the first boards to need fixes. Don't order boards unless you accept
> that risk.

The first boards are for bring-up: checking the fit in the case, the power the FM-1 can supply, the USB tab, the card
and mic, and the RP2354 firmware on real hardware. The list is in [`human_todo.md`](human_todo.md); the longer work
list is in [`todo.md`](todo.md).

## Read more

| | |
|---|---|
| [Using FMX](docs/USING.md) | What it does in detail, fitting it, programming the RP2354, the debug console |
| [Developing for FMX](docs/DEVELOPERS.md) | Using it from FM-1 firmware, building the RP2354 firmware, what's where in the repo |
| [Hardware README](hardware/sd-mic-board/README.md) | The schematic, the PCB, routing, DRC and the JLCPCB order |
| [`DESIGN.md`](hardware/sd-mic-board/DESIGN.md) | How every part of the board works, and why |
| [`docs/FINDINGS.md`](docs/FINDINGS.md) | What's known about the FM-1's hardware, from community reverse engineering |
| [`CREDITS.md`](CREDITS.md) | Work by others that FMX uses, and the licences |

## Credits

FMX builds on [m-card](https://github.com/jvitkauskas/m-card) (jvitkauskas) and [Optimist](https://github.com/w0ts/optimist)
(w0ts), and its RP2354 corner is copied from Raspberry Pi's RP2350A minimal design. The board's hardware is GPL-3.0;
see [`CREDITS.md`](CREDITS.md) for everyone's work and licences.
