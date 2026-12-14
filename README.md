# FM-1 SD + mic addon

A plug-in board for the M-VAVE FM-1 that adds a microSD slot (like m-card / the Optimist SD board) and a
microphone input. Status (2026-12-13): `main` is the **switching redesign** ([`switch_plan.md`](switch_plan.md)): ERC-clean
schematic, rough unrouted placement on a rectangle with a snap-off USB tab. The earlier design, with its routed board,
is on the `pre-switching` branch. Not reviewed, not ordered. The RP2354
firmware (`firmware/addon/`, the switching design's: an m-card by default, the mic and the display on request) builds
for the board and a Pico 2 and passes its host tests (the FM-1's client and sample code against the RP2354's protocol
engine, the mic's I2S); not run on hardware. What's left is in
[`todo.md`](todo.md); what needs a person before ordering is in [`human_todo.md`](human_todo.md).

Start with [`docs/FINDINGS.md`](docs/FINDINGS.md): what is known about the FM-1's hardware, why the mic is the
hard part, and the options for it.

## !!!SLOP WARNING!!!

**This repo is 100% slop. Do not rely on it for anything. Assume everything in here is incorrect.**


## Layout

| Path | What |
|---|---|
| `todo.md` | What's done and what's left: bring-up, board changes, decisions |
| `human_todo.md` | The short list of what needs a person before ordering the boards |
| `switch_plan.md` | The switching redesign, now on `main`: bus switches put the card straight on the FM-1 and let the RP2354 take over the display; the snap-off USB tab; the expansion socket |
| `docs/FINDINGS.md` | Hardware facts relevant to this addon, mic options, open questions |
| `docs/soc-ac791n/` | JieLi AC791N / AC7911B (the FM-1's SoC) docs from JieLi's AC79 SDK (source: `refs/README.md`, CREDITS.md) |
| `docs/soc-ac791n/datasheet/` | AC7911B QFN-48 datasheet V1.3 (the FM-1's package), AC791N selection table |
| `docs/soc-ac791n/reference-schematics/` | JieLi reference designs for the AC7911B, several with mics (PDF, and Protel `.sch` where available) |
| `docs/soc-ac791n/hardware-design-guide_20220212.pdf` | JieLi layout, power and audio-ground guidance (Chinese) |
| `docs/soc-ac791n/_text/` | Text extracted from the PDFs, for grepping. Lossy: check the PDF |
| `docs/fm1-board/photos/` | FM-1 PCB photos: `ip2k_*` from ip2k/lunar-modulator, `aroum_*` from aroum/fm1-custom-fw |
| `docs/fm1-board/j12/` | J12 (LCD connector) annotated photos and case measurements, from w0ts/optimist |
| `hardware/sd-mic-board/` | The board: RP2354 as the SD card, the real card, the ICS-43432 mic. `DESIGN.md`, `netlist.py`, generated schematic, nets, BOM; `layout_pcb.py` and the generated `.kicad_pcb`; `lib/` its footprints |
| `hardware/tools/`, `hardware/symbols/` | Schematic generator (`make_schematic.py <board dir>`), KiCad ERC (`erc.sh`), PCB place / autoroute / DRC (`pcb.sh`), JLCPCB files (`fab.sh`), JLCPCB lookup / costing and placement corrections (`jlcpcb_tool/`, a submodule: github.com/kronicd/jlcpcb_tool), KiCad symbols and our own |
| `CREDITS.md` | Designs, footprints, 3D models and documents from others: Raspberry Pi's RP2350A minimal board (RPI-RP2350A-MINIMAL_R4-S1), Optimist, m-card, EasyEDA / LCSC models, and the sources of the datasheets and JieLi PDFs in `docs/` |
| `firmware/addon/` | The RP2354 firmware (switching design): m-card by default; on a knock, the mic, the display, the card switch; a USB / UART debug console. See its README |
| `firmware/common/` | The protocol (`fmx_proto.h` v2, on the LCD's select) and the FM-1 side's client (`fmx_client.c`). See its README |
| `firmware/common/examples/` | Sample code for FM-1 firmware: `mic_example.c` (mic live feed, WAV recording) |
| `.toolchain/` | `fetch.sh` sets up the build and test tools here, for macOS x86_64 and Linux x86_64: Arm GCC, Pico SDK, picotool, pioasm, epio, a Python venv (the rest is ignored by git) |
| `docs/parts/` | Datasheets: RP2350 / RP2354, ICS-43432 mic (and the ICS-43434 it replaced), PCM182x ADC, SJ3-3506x jack, XC6206, AO3401A, 2N7002; for `switch_plan.md`, the TMUX1574 switch and the ST7789V (the FM-1's LCD controller). Each file's publisher and source: `docs/parts/README.md` |
| `refs/` | Shallow copies of the community repos (no `.git`). See `refs/README.md` |

`hardware/tools/jlcpcb_tool/` is a git submodule: clone with `git clone --recursive`, or run
`git submodule update --init` in an existing clone.

The RP2354's corner of the board (the chip's footprint, its core regulator's parts and copper) is copied from
Raspberry Pi's RPI-RP2350A-MINIMAL_R4-S1 design (MIT); see [`CREDITS.md`](CREDITS.md).

No official FM-1 schematic is public. Everything about the FM-1 board here is community reverse engineering,
from photos, probing and firmware.

## Board

The board lives in `hardware/sd-mic-board/` and is generated from scripts. Don't hand-edit the generated files, or
do hand edits last, because a rerun overwrites them:

- `netlist.py` (the parts and nets) → `python3 hardware/tools/make_schematic.py hardware/sd-mic-board` writes the
  schematic, `nets.txt` and `bom.csv`; `hardware/tools/erc.sh hardware/sd-mic-board` runs KiCad's ERC.
- `layout_pcb.py` → `hardware/tools/pcb.sh hardware/sd-mic-board` places the parts, autoroutes with Freerouting, adds
  the ground pours and stitching vias, deletes copper that connects nothing (`prune_dangling.py`), and runs KiCad's DRC with the schematic-parity check (`drc.rpt`). It needs
  KiCad 10 and `sh .toolchain/fetch.sh pcb` (Freerouting and a Java runtime). A run takes 10–20 minutes.
- `hardware/tools/fab.sh hardware/sd-mic-board` writes the JLCPCB files into `hardware/sd-mic-board/fab/`: the
  Gerber and drill zip for the board order, and `bom.csv` + `cpl.csv` for assembly. It runs DRC first and stops on
  any error or unrouted connection (`FORCE=1` writes a preview anyway, not fit to order). Order at 1.6 mm with LeadFree HASL and
  Economic assembly (OSP, the quote page's default finish, forces Standard assembly).

The layout (DESIGN.md, "Board layout"):

- Optimist v7's outline, with two snap-off boards (2026-12-14, `switch_plan.md`): the USB tab (a 12 × 12 mm USB-A
  tongue, the BOOTSEL and RESET buttons, cabled to J6) and the expansion breakout (J7's pins on 2.54 mm holes). Four layers (signals
  outside, a GND plane on In1 and a 3V3 plane on In2), 1.6 mm
  thick for JLCPCB's Economic assembly (0.8–1.6 mm only), all parts on the top. A USB-A socket expects 2.0–2.4 mm,
  so the tongue needs a 0.5 mm shim (plastic or Kapton) on its back.
- J2 (the cable from J12, bottom contact, XUNPU FPC-05F-10PH15) directly below J3 (the LCD's cable, top contact,
  XUNPU FPC-0.5AS-10PWBH20), so the J12 cable runs straight over J3.
- The RP2354's corner (the chip's footprint and its core regulator's parts and copper) copied from Raspberry Pi's
  RPI-RP2350A-MINIMAL_R4-S1 design.

Known gaps before ordering (todo.md, section 6a):

- DRC has 6 errors left: RUN stops 0.6 mm short of its pin, two SDIO_D3 segments are too thin, and three tracks
  are a few hundredths of a millimetre too close to the mic's GND ring or JP1. The other 27 items are warnings,
  mostly silk overlaps. These need fixing by hand in KiCad (todo.md, section 6a).
- Stock at JLCPCB (2026-12-13): L1, the regulator's inductor (C42411119), is at 0; it can be pre-ordered (minimum
  31) into your JLCPCB parts library (human_todo.md, section 3: options). J3's socket (C3446068) has 45. J2's
  socket was down to 2, so J2 is now the same series' 1.5 mm-tall FPC-05F-10PH15 (C2856816).
- The placement is automatic: it works, but it isn't tidy.
- Not checked against real hardware: the tongue's fit in the case and tray, J4's pads against a real USB-A socket,
  and the mic's sound channel.

## Firmware

- **Addon (RP2354):** `firmware/addon/`. `sh .toolchain/fetch.sh` once, then `firmware/addon/build.sh` (the DMA
  bus path; add `bytes` for the per-byte one) and `make -C firmware/addon/tests`.
- **FM-1 side:** not written. Any firmware with an LCD driver can use `firmware/common/fmx_client.c` to find the
  addon and read the mic (see "Using the mic" below), from its LCD driver. Candidate bases: SLOOP (`refs/isod89_sloop-fm1`, GPL-3.0), Optimist (`refs/w0ts_optimist`,
  GPL-3.0, already streams samples from SD), or fm1-base / felucca-bsp (MPL-2.0).

## Using the mic from FM-1 firmware

The addon is an m-card until the firmware knocks: the card stays the FM-1's own, through its normal SD driver. A
firmware that knows about the addon knocks on the LCD's select and reads the mic there, taking turns with its card
reads and writes. Full sample code:
[`firmware/common/examples/mic_example.c`](firmware/common/examples/mic_example.c) (compiled and run against the
RP2354's protocol engine by `firmware/addon/tests/test_lcdproto.c`).

```c
#include "fmx_client.h"            /* firmware/common/: fmx_client.c, plus five hooks into your LCD driver */

static fmx_ring_t mic;             /* from mic_example.c */

/* once, after lcd_init: 0 means a plain m-card (no addon) */
if (fmx_mic_open(&io, 2 /* gain */)) { ... }

/* every main loop pass (never in the audio interrupt: the bus is the LCD's too) */
fmx_mic_pump(&io, &mic, 3);

/* in the audio callback: the mic at 44117.647 Hz, the FM-1's own rate */
out[i] += fmx_mic_sample(&mic);

/* or record straight to the card, mono 16-bit WAV */
fmx_mic_record(&io, "REC/TAKE001.WAV", 10 * 44118, still_recording);
```

`io` is five hooks around the firmware's own LCD driver: a command byte, data bytes, a read selection (PC8 as SPI1's
input), and a delay. `mic_example.c` has them for fm1-base (`device/lcd.c` and felucca-bsp's SPI1 helpers). The
protocol itself is in [`firmware/common/fmx_proto.h`](firmware/common/fmx_proto.h).

