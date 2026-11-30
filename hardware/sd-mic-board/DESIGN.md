# SD + mic board: design (draft 0, schematic only)

**Status:** schematic generated from `netlist.py`, net-checked by `make_schematic.py` and parsed by kiutils.
It has **not** been opened in KiCad, ERC'd, laid out, reviewed or built. Treat every value as a first pass.

## The idea

An RP2354A (RP2350 with 2 MB flash in the package) sits behind the FM-1's LCD connector J12, where m-card puts its card. To the FM-1 it **is** an SD card in
SPI mode. Behind it, the MCU owns the real microSD card (4-bit SD bus) and an I2S MEMS mic, which sits by the card
socket and hears through the case's bottom wall.

- **Old firmware** (m-bootloader, m-apps, Optimist, fm1-base, SLOOP with SD) sees a normal SD card. The MCU passes
  each block read and write through to the real card.
- **New firmware** spots the addon by its card ID (CID) and uses `CMD56` (GEN_CMD, the SD spec's vendor command) to
  read mic audio and control the addon. These are interleaved with normal block reads and writes, so recording to
  the card needs no mode switch.

```
 FM-1 J12 ──J2──┬──────────────────────────────J3── LCD cable
                │ LCD_CS ───────────► RP2354 GPIO2 (PIO: "card selected" while HIGH; 47k pull-down)
                │ CLK  ─► 330R ─► GPIO3
                │ MOSI ─► 330R ─► GPIO4
                │ MISO/DC ◄─ 150R ◄─ GPIO5 (driven only while LCD_CS is high; 47k pull-up)
                │ 3V3 (pin 7) ─► JP1 ─► FB1 ─► 3V3
                                   RP2354 ── 4-bit SD ── microSD (J1)
                                           ── I2S ─────── ICS-43434 mic (U5)
```

## The FM-1 side

Copied from m-card (CC0) and the Optimist v6/v7 board, with the card replaced by the MCU:

| Part | Job |
|---|---|
| J2, J3 | 10-pin 0.5 mm FPC sockets: J2 from J12, J3 the LCD's own cable. All 10 lines pass straight through. The physical pin mirroring between the two sockets is the layout's job (see Optimist's `J3_AT`) |
| R1 47k pull-down on LCD_CS | LCD_CS goes straight to GPIO2. High means the FM-1 is talking to "the card". The pull-down holds it low (MCU idle) while the FM-1 resets |
| R2 47k pull-up | The MCU's reply idles high (0xFF), as an absent card does, while it boots |
| R3 150 Ω | GPIO5 into J12-2 (the LCD's D/C, shared as MISO). m-card v1.1's value, which reads at 12 MHz on an FM-1. It also limits the current to about 22 mA if the MCU and the FM-1 ever drive the line at once |
| R4, R5 330 Ω | Series resistors into the MCU's CLK and MOSI inputs (Optimist v7's values). They isolate the MCU's pin capacitance from the LCD's bus |
| TP1–TP3 | J12 pins 6, 8, 9 (unprobed), for probing and for later use |

Truth table:

| LCD_CS (J12-3) | LCD | MCU ("card") | J12-2 driven by |
|---|---|---|---|
| low | selected | idle, GPIO5 floating | FM-1 (D/C) |
| high | deselected | selected | MCU (GPIO5 via R3) |

**No gates (since 2026-11-30).** An earlier draft had a 74LVC1G04 inverter and a 74LVC1G125 buffer, which kept
the MCU off J12-2 in hardware. They were taken out to save two Extended part types (about $6 per JLCPCB order).
The guard is now firmware: a PIO state machine floats GPIO5 (pindirs) whenever GPIO2 is low, within a few PIO
cycles. At power-up and in reset the RP2354's pins float, so the risk is only a firmware bug. That would garble the
screen, not damage anything, because R3 limits the current. Use the input synchronizer bypass on GPIO2 for the
fastest reaction. The FM-1's firmware switches between the LCD and the card in software, which takes far longer
than that.

## The MCU

RP2354A, the RP2350A (QFN-60) with 2 MB of flash stacked inside, so there's no external flash chip. Its 520 KB of
SRAM leaves room for read-ahead and audio buffers, and 3 PIO blocks (12 state machines) leave spare capacity. The
support parts follow Raspberry Pi's "Hardware design with RP2350" (`docs/parts/rp2350/`):

| Part | Job |
|---|---|
| L1 3.3 µH, Abracon AOTA-B201610S3R3-101-T (0806) | Core switching regulator: VREG_LX → L1 → 1V1, VREG_FB senses 1V1 |
| C10, C11 4.7 µF | Regulator input (VREG_VIN, against VREG_PGND) and output |
| R15 33 Ω + C12 4.7 µF | RC filter for VREG_AVDD, the regulator's noise-sensitive analog supply (about 200 µA) |
| 100 nF × 11 | One per power pin: IOVDD × 6, DVDD × 3, ADC_AVDD, and one shared by USB_OTP_VDD and QSPI_IOVDD |
| Y1 ABM8-272-T3, C24/C25 15 pF, R11 1 kΩ | 12 MHz crystal, exactly as the guide (it's tuned for this crystal at 3.3 V IOVDD) |
| R10 1 kΩ + TP10 | BOOTSEL: short TP10 to GND at reset for the USB bootloader. It stays on QSPI_SS with the flash inside |

QSPI_SD0–3 and QSPI_SCLK stay open: the internal flash uses them. Programming and debug pads: SWD, USB D+/D-
(27 Ω series), UART, RUN.

**The regulator's layout is critical.** The guide says to copy its layout closely, or not to count on the
regulator. That covers the input cap's ground return to VREG_PGND, the output cap's placement, and the
inductor's orientation: the AOTA part has a polarity dot and comes on reels all the same way round. Copy the
Pico 2 / minimal-board layout for this corner.

| GPIO | Net | PIO use |
|---|---|---|
| 0, 1 | UART_TX, UART_RX | debug console |
| 2 | LCD_CS | SPI target: chip select (active HIGH: the card is selected when the LCD isn't) |
| 3 | MCU_CLK | SPI target: clock |
| 4 | MCU_MOSI | SPI target: data in |
| 5 | MCU_MISO | SPI target: data out via R3, floated whenever GPIO2 is low |
| 6 | EXT_SEL | pad for a wire to a spare 74HC595 output (U3 Q4–Q7 reported unused). Not needed by the plan; kept in case |
| 8 | MIC_SD | I2S data in from the mic |
| 9, 10 | MIC_SCK, MIC_WS | I2S clocks (side-set, consecutive) |
| 11 | CARD_DET | card switch (47 kΩ pull-up) |
| 12 | SDIO_CLK_MCU | SD clock (22 Ω series) |
| 13 | SDIO_CMD | SD command |
| 14–17 | SDIO_D0–D3 | SD data (10 kΩ pull-ups). The layout matches carlk3's no-OS-FatFS-SD-SDIO-SPI-RPi-Pico (CLK = D0 − 2) |
| 18 | LED | status LED |
| 26 | SPARE_ADC0 | pad: future line-in level, knob etc. |

The RP2354's 3 PIO blocks have 12 state machines. The SPI target takes one or two, the SD bus two or three, and
I2S one or two, which leaves room for more.

## Power

3.3 V comes from J12 pin 7 through JP1 (bridged; cut it to feed TP4 from an outside regulator) and FB1. The mic
gets its own bead and caps (FB2, C40, C41).

**Unchecked budget:** RP2354 about 20–40 mA (its switching core regulator is more efficient than the RP2040's LDO), the card 30–100 mA (writes peak higher), the mic about 0.5 mA. That is
up to about 150 mA on top of the FM-1's own 3.3 V load. If J12-7 comes from the AC7911B's IOVDD regulator (rated
200 mA in its datasheet), this may be too much. Measure what the rail can give before ordering. If it's short,
add an LDO fed from the battery (the battery leads are near the board, `MEASUREMENTS.md`) into TP4.

## The mic

The mic is on this board, next to the card socket. It hears through the case's bottom wall, the same wall the card
slot is cut in, so there's no cable and no second board.

| Part | LCSC | Job |
|---|---|---|
| U5 TDK ICS-43434 | C5656610 | I2S MEMS mic, 24-bit, 65 dBA SNR, bottom port. LR tied low: left slot |
| FB2 + C40 1 µF + C41 100 nF | C14709, C15849, C14663 | Its own filtered supply, 3V3_MIC |
| R40 100 kΩ | C25803 | MIC_SD pull-down, as the datasheet shows (the SD line tri-states between slots) |

GPIO8–10 drive it directly (data, BCLK, WS); the traces are short, so no series resistors. GPIO7 is now free.

**Getting sound to it.** The ICS-43434's port is on its underside. So:
1. A port hole through this board under the mic (size from the datasheet's footprint notes, `docs/parts/ICS-43434_datasheet_v1.2.pdf`).
2. A sound channel in the printed tray, from under that hole to the bottom wall.
3. A hole in the case's bottom wall at the channel's end, beside the card slot.
4. A gasket (foam or silicone) at each joint, so the channel is sealed. Otherwise the mic hears the inside of the
   case, and the speaker through it.

Things to watch:
- **Card noise:** the mic sits by the card slot, so inserting and ejecting the card will be loud. Fine; just don't
  record while doing it.
- **The speaker:** where it sits relative to the bottom wall hasn't been checked. If it's close, feedback when
  monitoring is more likely.
- **Placement on the board:** keep U5 and its supply away from L1 (the RP2354's switching regulator) and from the
  SD bus's clock line.

### Line-in jack: later revision

This board has no jack. This is what was found for one, so the next revision starts from here.

**Rev 0 idea (dropped):** an SJ3-35063AG jack (isolated switch) and a PCM1821 ADC on the mic's clocks, with plug
detect by moving the mic to the right I2S slot. The PCM1821 / PCM1820 had **no stock** at JLCPCB (2026-11-30), and
the SJ3-35063AG only 86, through hole. No other in-stock ADC found runs with neither MCLK nor I2C, which a 6-line cable needed. With everything on this
board that limit is gone: the RP2354 can give any ADC or codec an MCLK and I2C (GPIO7 and GPIO19–25 are free). The symbols
stay in `../symbols/local/` (PCM1821, AudioJack3_IsolatedSwitch), with the datasheets in `docs/parts/`.

**The likely next revision:** an Everest ES8311 codec (C962342, about $0.43, 57k in stock) with an analog MEMS mic
(ZTS6216 C481302, $0.61, 65 dB SNR; or LMA2718T421 C56200073, $0.09, 55 dB) and an SMD PJ-313D jack (C7501802,
$0.07). The jack's tip switch cuts the mic out when a plug goes in. It would cost about $1.90 rather than the ICS-43434's $4.26. On this board it
would also need the analog mic and jack placed at the bottom wall, or a cable back to the top. Checks before choosing it:
- MCLK: from an RP2354 clock output or PIO, now that there's no cable limiting the lines;
- plug detect for firmware gain switching, from the PJ-313D's normal contacts;
- the I2C codec driver (ESP32 projects have ES8311 drivers to borrow from);
- a line input brings a ground-loop risk (hum with the FM-1 charging over USB) and needs ESD protection;
- a jack needs a hole about 6 mm across in the case, and a board fixed firmly enough to take plug forces.

## Firmware

**The RP2354 side is written:** `firmware/addon/` (builds; host-tested; not run on hardware). Its README has the
details, and `firmware/common/fmx_proto.h` replaces the CMD56 draft below. The notes here were the plan.

### On the RP2354
1. **SPI target, SD-card protocol**, in PIO + a dedicated core. Answer each command's R1 within 8 bytes. Optimist
   gives up after 10 polls, about 7 µs at 12 MHz. Hold the data line low (busy) while a write commits.
   Wait up to 100 ms before sending a read's data token.
   **Hard requirement:** float GPIO5 whenever GPIO2 (LCD_CS) is low, in PIO, so the reply line never fights the
   LCD's D/C. There's no hardware guard any more (see "No gates").
2. **Card driver**: 4-bit SD on PIO (carlk3's library is a starting point), read-ahead into RAM for streaming.
3. **Identity**: synthesize a CID that marks the addon (proposal: OEM ID `FX`, product name `FMX01`, revision =
   addon firmware version). Return the real card's CSD, so the capacity is right.
4. **CMD56** handler: a draft protocol below.
5. **I2S capture** into a ring buffer.
6. **Self-update**: a firmware file on the card, applied at boot. Then the FM-1 never needs opening to update it.

Start-up: answer `CMD0` at once. Return "still idle" to `ACMD41` until the real card is ready. The drivers allow
1 s. With no card in, stay silent (reply line high), as an empty slot behaves.

### On the FM-1 (SLOOP / Optimist / fm1-base)
- Detect: read the CID (`CMD10`) after mounting; `FX`/`FMX01` means the addon is there.
- Use: `CMD56` reads for audio blocks, writes for control.

### CMD56 draft
`CMD56` argument bit 0: 1 = read a block from the addon, 0 = write a block to it. One 512-byte data block each.

- Write: `"FMX1"`, command (u8), length, payload. Commands: `MIC_START(rate, channels)`, `MIC_STOP`, `GET_INFO`.
- Read: `"FMX1"`, status, sample count, sample format, then samples (16-bit mono at 44.1 kHz is 88 KB/s, about 175
  blocks/s).

## To check before layout

1. Open in KiCad 9/10, run ERC, assign footprints properly (the Optimist `sdboard:` footprints need copying from
   `refs/w0ts_optimist/hardware/sd-board/lib`; GPL-3.0, see licence note).
2. The 3.3 V budget (above).
3. J12 pins 6, 8, 9: still unprobed. They only pass through here, so the answer doesn't change this schematic.
4. Parts: every line has a JLCPCB / LCSC number (`bom.csv`, see "Parts and cost" below). Watch the 10-pin FPC
   socket's stock (C3446068: 154 left on 2026-11-30, and the board uses 2).
5. L1's footprint: KiCad has no 0806 (2016 metric) inductor. Draw it from Abracon's land pattern, or copy it from
   Raspberry Pi's minimal-board KiCad files.
6. Board outline and tray: start from Optimist's v7 outline (78.2 × 25.4 mm, right of the battery). The RP2354, its
   regulator and crystal need about 12 × 12 mm more than the SD board's parts. The mic goes by the card socket at the
   bottom edge, with its port hole through the board, and the tray needs a sealed sound channel to a hole in the
   bottom wall (see "The mic").
7. A prototype of the SD emulation on a Pico 2 (RP2350) wired to an m-card-style tap. That tests the hard part (reply time at
   12 MHz) before any board is ordered.

## Parts and cost (JLCPCB catalog, 2026-11-30)

`python3 hardware/tools/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5 10` re-prices it from the live catalog.

- **Parts: about $7.03 per board** at 5 boards ($35.14), $6.43 at 10. The ICS-43434 ($4.26) and the RP2354A ($1.25)
  are most of it.
- **Basic parts** for every passive, the bead and the LED. The 27 Ω USB resistors are Preferred Extended, which
  has no fee.
- **6 Extended part types**: RP2354A, the crystal, L1, the card socket, the 10-pin FPC socket, and the ICS-43434.
  None has a Basic or Preferred Extended equivalent: JLCPCB's Basic list (351 parts) and Preferred Extended list
  (1,235) were checked in full on 2026-11-30. JLCPCB charges a feeder fee for each type, about $3, once per order: roughly $18, whatever the
  quantity.
- Choices made against "Basic first":
  - the crystal: Raspberry Pi says to use the ABM8-272-T3 (C20625731). The only Basic 12 MHz part (C9002) has a
    20 pF load and 80 Ω ESR, outside their tuning;
  - L1: Raspberry Pi's recommended part (C42411119);
- The beads changed from 600 Ω / 200 mA to **BLM18PG121SN1D, 120 Ω, 2 A, 50 mΩ** (C14709, Basic). FB1 carries the
  whole board's current, up to about 150 mA, so the 200 mA part was too close to its rating.
- The regulator's 4.7 µF capacitors and the 33 Ω filter resistor are 0402, as in Raspberry Pi's layout.
- Not counted: PCB, assembly and shipping fees, JLCPCB's attrition extras, the cables.

## Licence note

m-card is CC0. Optimist's hardware (footprints, outline, tray) is GPL-3.0, so a board that reuses those files
inherits it. Decide the licence for this project before copying them in.

## Files

| File | |
|---|---|
| `netlist.py` | Parts and nets: edit this |
| `../tools/jlc_lookup.py` | JLCPCB catalog lookups and `--cost` for a BOM |
| `../tools/make_schematic.py` | `python3 hardware/tools/make_schematic.py hardware/sd-mic-board` writes the schematic, `nets.txt` and `bom.csv`. It stops if a pin is unassigned, a net has one pin, or a net has two power drivers |
| `sd-mic-board.kicad_sch` / `.kicad_pro` | Generated. Don't hand-edit (rerun the script) |
| `nets.txt`, `bom.csv` | Generated |
| `../symbols/` | KiCad's own symbols (CC-BY-SA 4.0 with the KiCad library exception), fetched from gitlab.com/kicad/libraries/kicad-symbols; `local/` has ours, written by `make_local.py` |
