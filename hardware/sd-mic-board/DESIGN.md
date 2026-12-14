# SD + mic board: design (draft: schematic and a generated layout, not reviewed)

> **2026-12-13: `main` is now the switching redesign** (bus switches, a snap-off USB tab, an expansion socket):
> see [`switch_plan.md`](../../switch_plan.md), "As built on main". Much of this file describes the design before it,
> which is on the `pre-switching` branch: the RP2354 as the SD card, the 4-bit SD link, Optimist's outline.

**Status (2026-12-02):** schematic generated from `netlist.py`, net-checked by `make_schematic.py`, and ERC'd by
KiCad 10 (`hardware/tools/erc.sh`): clean apart from J4's footprint library, which doesn't exist until J4's footprint
is drawn. It has **not** been laid out (there is no `.kicad_pcb`), reviewed or built. Treat every value as a first
pass.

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
                │ LCD_CS ───────────► RP2354 GPIO19 (PIO: "card selected" while HIGH; 4.7k pull-down)
                │ CLK  ─► 330R ─► GPIO20
                │ MOSI ─► 330R ─► GPIO21
                │ MISO/DC ◄─ 150R ◄─ GPIO22 (driven only while LCD_CS is high; 47k pull-up)
                │ 3V3 (pin 7) ─► JP1 ─► FB1 ─► 3V3
                                   RP2354 ── 4-bit SD ── microSD (J1)
                                           ── I2S ─────── ICS-43432 mic (U5)
```

## The FM-1 side

Copied from m-card (CC0) and the Optimist v6/v7 board, with the card replaced by the MCU:

| Part | Job |
|---|---|
| J2, J3 | 10-pin 0.5 mm FPC sockets: J2 from J12, J3 the LCD's own cable. All 10 lines pass straight through. The physical pin mirroring between the two sockets is the layout's job (see Optimist's `J3_AT`) |
| R1 4.7k pull-down on LCD_CS | LCD_CS goes straight to GPIO19. High means the FM-1 is talking to "the card". The pull-down holds it low (MCU idle) while the FM-1 resets. 4.7k, not 47k (2026-12-13): RP2350 erratum E9 (A2 chips; datasheet appendix D.5.1) holds a floating input at about 2.2 V against any pull-down weaker than 8.2k. It costs the FM-1's pin 0.7 mA while LCD_CS is high |
| R2 47k pull-up | The MCU's reply idles high (0xFF), as an absent card does, while it boots |
| R3 150 Ω | GPIO22 into J12-2 (the LCD's D/C, shared as MISO). m-card v1.1's value, which reads at 12 MHz on an FM-1. It also limits the current to about 22 mA if the MCU and the FM-1 ever drive the line at once |
| R4, R5 330 Ω | Series resistors into the MCU's CLK and MOSI inputs (Optimist v7's values). They isolate the MCU's pin capacitance from the LCD's bus |
| TP1–TP3 | J12 pins 6, 8, 9 (unprobed), for probing and for later use |

Truth table:

| LCD_CS (J12-3) | LCD | MCU ("card") | J12-2 driven by |
|---|---|---|---|
| low | selected | idle, GPIO22 floating | FM-1 (D/C) |
| high | deselected | selected | MCU (GPIO22 via R3) |

**No gates (since 2026-11-30).** An earlier draft had a 74LVC1G04 inverter and a 74LVC1G125 buffer, which kept
the MCU off J12-2 in hardware. They were taken out to save two Extended part types (about $6 per JLCPCB order).
The guard is now firmware: a PIO state machine floats GPIO22 (pindirs) whenever GPIO19 is low, within a few PIO
cycles. At power-up and in reset the RP2354's pins float, so the risk is only a firmware bug. That would garble the
screen, not damage anything, because R3 limits the current. Use the input synchronizer bypass on GPIO19 for the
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
| R10 1 kΩ, SW1, TP10 | BOOTSEL: SW1 (or TP10 to GND) held at reset starts the USB bootloader. It stays on QSPI_SS with the flash inside |
| R16 10 kΩ, C26 100 nF, SW2 | RUN's pull-up and cap, as on the Pico; SW2 is RESET |

QSPI_SD0–3 and QSPI_SCLK stay open: the internal flash uses them. Programming: the board's edge is a USB-A plug,
with BOOTSEL and RESET buttons (see "USB for programming"). Debug pads: SWD, USB D+/D- (27 Ω series), UART, RUN.

**The regulator's layout is critical.** The guide says to copy its layout closely, or not to count on the
regulator. That covers the input cap's ground return to VREG_PGND, the output cap's placement, and the
inductor's orientation: the AOTA part has a polarity dot and comes on reels all the same way round. Copy the
Pico 2 / minimal-board layout for this corner.

The FM-1's SPI is on GPIO19–22, on the RP2354's right side, which faces the column up to J2 and J3. It was on
GPIO2–5 until 2026-12-12, on the left: those tracks crossed the whole chip, and the router left two of them unrouted.

| GPIO | Net | PIO use |
|---|---|---|
| 0, 1 | UART_TX, UART_RX | debug console |
| 6 | EXT_SEL | pad for a wire to a spare 74HC595 output (U3 Q4–Q7 reported unused). Not needed by the plan; kept in case |
| 8 | PSRAM_CS | U11's select, the QMI's chip select 1 (2026-12-14; was MIC_SD) |
| 9, 10 | MIC_SCK, MIC_WS | I2S clocks (side-set, consecutive) |
| 11 | CARD_DET | card switch (47 kΩ pull-up) |
| 12 | SDIO_CLK_MCU | SD clock (22 Ω series) |
| 13 | SDIO_CMD | SD command |
| 14–17 | SDIO_D0–D3 | SD data (10 kΩ pull-ups). The layout matches carlk3's no-OS-FatFS-SD-SDIO-SPI-RPi-Pico (CLK = D0 − 2) |
| 18 | LED | status LED |
| 19 | LCD_CS | SPI target: chip select (active HIGH: the card is selected when the LCD isn't) |
| 20 | MCU_CLK | SPI target: clock |
| 21 | MCU_MOSI | SPI target: data in |
| 22 | MCU_MISO | SPI target: data out via R3, floated whenever GPIO19 is low |
| 26 | SPARE_ADC0 | pad: future line-in level, knob etc. |
| 29 | MIC_SD | I2S data in from the mic (2026-12-14; was GPIO8) |

The RP2354's 3 PIO blocks have 12 state machines. The SPI target takes one or two, the SD bus two or three, and
I2S one or two, which leaves room for more.

## Power

3.3 V comes from J12 pin 7 through JP1 (bridged; cut it to feed TP4 from an outside regulator) and FB1. The mic
gets its own bead and caps (FB2, C40, C41).

**Unchecked budget** (2026-12-14, the switching design with the PSRAM), from the datasheets in `docs/parts/`:

| Load | Current at 3.3 V | Source |
|---|---|---|
| RP2354 | about 16 mA running `hello_usb` at 150 MHz (52.7 mW); 20–40 mA allowed for both cores, PIO and DMA busy, or a higher clock | RP2350 datasheet, table 1693 |
| U11, the PSRAM | 7 mA max reading or writing (5.5 typical at 133 MHz), 0.25 mA max idle | APS6404L datasheet, ICC / ISB |
| U5, the mic | 1.1 mA typical, 1.5 max | ICS-43432 datasheet |
| D1, the LED | about 1.3 mA when on (1k) | |
| Pull-ups, U8 / U9 / U10 | under 1 mA (R1 takes 0.7 mA from the FM-1's PC7 while it's high) | |
| The card | 30–100 mA (writes peak higher); the same load an m-card puts on the rail | |

So the board adds about 25–50 mA to what an m-card draws, and up to about 160 mA in all with the card writing. That
is on top of the FM-1's own 3.3 V load. If J12-7 comes from the AC7911B's IOVDD regulator (rated
200 mA in its datasheet), this may be too much. Measure what the rail can give before ordering. If it's short,
add an LDO fed from the battery (the battery leads are near the board, `MEASUREMENTS.md`) into TP4.

## USB for programming (in the schematic, 2026-12-02)

The board plugs straight into a computer's USB-A socket for programming, taken out of the FM-1 (it's never
programmed in place, so the plug needn't line up with anything on the case). No connector part: four USB-A
contact pads on the PCB's edge, and the outline cut so that end of the board is a USB-A plug (as on PCB-plug USB
sticks). Two buttons, BOOTSEL and RESET, put it into the bootloader: hold BOOTSEL, tap RESET (or plug in with
BOOTSEL held), and the RP2354's bootrom shows up as a drive; copy the `.uf2` onto it. USB D+ / D- go through the
27 Ω series resistors (R12, R13) the design guide asks for, and stay on pads TP11 / TP12 too.

**The plug** (laid out: `lib/usbplug.pretty`, "Board layout" below).

- Four pads on one side of a tongue at the board's edge, in USB-A order: VBUS, D-, D+, GND, at the standard
  pitch and length. Copy a proven PCB-plug footprint (several open designs and KiCad footprints exist) rather than
  drawing it from the spec. GND and VBUS are the long outer pads so they meet first.
- The tongue's width is the plug's (about 12 mm), cut by the board outline, with chamfered corners at the tip so it
  slides in.
- **Thickness.** A USB-A socket expects about 2.0–2.4 mm at the contacts; a standard 1.6 mm board is loose and
  makes poor contact. The board is 1.6 mm anyway, because JLCPCB's Economic assembly only takes 0.8–1.6 mm (2.0 mm
  would need Standard assembly, with its 70 x 70 mm minimum and a panel). So the tongue gets a 0.5 mm shim
  (plastic or Kapton) on its back. Finish: LeadFree HASL (2026-12-11: cheaper, and Economic assembly allows it; OSP forces Standard). HASL wears
  and is uneven, which is fine for occasional programming; ENIG if the contacts wear (SWD pads TP13/TP14 as a fallback).
- The tongue is part of the board, so it still has to fit inside the tray when the board is installed (the outline
  starts from Optimist's v7, 78.2 × 25.4 mm): put it where there's room.

**In `netlist.py`:**

| Ref | Part | LCSC | Library | Job |
|---|---|---|---|---|
| J4 | the USB-A plug, PCB edge pads | (none: copper) | | VBUS, D-, D+, GND. Footprint `usbplug:USB_A_Plug_PCB_Edge` (`lib/usbplug.pretty`, drawn from SparkFun's pad positions; not yet checked against a real socket) |
| U6 | SRV05-4, SOT-23-6 | C7420376 | Preferred Extended | ESD: IO1 = D+, IO2 = D-, VP = VBUS (IO3, IO4 unused) |
| U7 | XC6206P332MR-G, SOT-23-3 | C5446 | Basic | 5 V to 3.3 V (pin 1 GND, 2 VOUT, 3 VIN: checked against Torex's datasheet, `docs/parts/XC6206_Torex_datasheet.pdf`; 1 µF ceramic in and out is the datasheet's circuit, VIN up to 6.0 V) |
| C50, C51 | 1 µF 0402 | C52923 | Basic | U7's input and output |
| Q1 | AO3401A, SOT-23 | C15127 | Basic | U7's output onto 3V3: an ideal diode (about 1 mV lost), so USB never back-feeds the FM-1 |
| Q2, R17, R18, R19 | 2N7002, SOT-23; 100 kΩ, 10 kΩ, 100 kΩ | C8545, C25803, C25804 | Basic | Q1's gate, switched by VBUS |
| SW1, SW2 | XUNPU TS-1088-AR02016, 3.9 × 3.0 mm, 2 mm tall | C720477 | Basic | BOOTSEL, RESET (to GND). Was the 5.1 × 5.1 mm TS-1187A (C318884); the TS-1088 is the smallest Basic or Preferred switch at JLCPCB (2026-12-12) |
| R16, C26 | 10 kΩ, 100 nF 0402 | C25744, C1525 | Basic | RUN's pull-up and cap |

J4 is in `BOARD_ONLY`: on the schematic, not in the BOM. SW1 and SW2 are one part with different values (their
labels on the silkscreen), so the BOM lists them on two lines with the same LCSC number. The ERC is clean apart from
J4's footprint library, which doesn't exist until the footprint is drawn.

**The buttons.** Two small tactile switches, both to GND:

- **BOOTSEL** (SW1) on the BOOTSEL net (TP10, through R10's 1 kΩ to QSPI_SS, as the guide has it).
- **RESET** (SW2) on RUN (TP15), with R16 (10 kΩ to 3.3 V) and C26 (100 nF to GND), as on the Pico.
- The pads stay, for test clips.

**5 V to 3.3 V.** USB gives 5 V (VBUS) and the board has no 5 V rail: everything runs from J12 pin 7's 3.3 V. So it
needs its own regulator, 5 V in, 3.3 V out. The RP2350's own switching regulator only makes the 1.1 V core from 3.3 V.

The part: **XC6206P332MR-G, Torex, SOT-23-3, LCSC C5446, a Basic part** (no feeder fee; 681k in stock, $0.13,
2026-12-02). 200 mA, 6 V max input, low dropout (about 0.25 V at 100 mA, so 5 V USB has plenty of headroom), 1 µF
ceramic in and out (check Torex's datasheet for the exact values and layout). Chosen from JLCPCB's catalog
(`hardware/tools/jlcpcb_tool/jlc_lookup.py`): of about 800 regulators searched, only three 3.3 V ones are Basic, and none is
Preferred Extended:

| LCSC | Part | Package | Current | Why not |
|---|---|---|---|---|
| C5446 | XC6206P332MR-G | SOT-23-3 | 200 mA | **chosen** |
| C6186 | AMS1117-3.3 | SOT-223 | 1 A | big, 1.1 V dropout, 5 mA quiescent; the fallback if USB has to power more |
| C14289 | HT7533-1 | SOT-89-3 | 100 mA | too small |
| C3034127 | RT9013-33GU5 (what was used before) | SC-70-5 | 500 mA | Extended, and only 2 in stock; the SOT-23-5 RT9013-33GB clones are Extended too |

200 mA is enough because **USB only powers the board for programming**: it's out of the FM-1, so the bootrom and the
RP2354 draw about 20–40 mA and the card isn't being written. The 150 mA budget (above) is for normal use, from J12
pin 7. If USB ever has to run the card as well (a USB disk mode, say), 200 mA is too tight and too hot for SOT-23
(about 0.26 W at 150 mA): use the AMS1117 then.

**Not back-feeding the FM-1.** Plugged into a computer, the board is out of the FM-1, so the two 3.3 V sources never
meet in normal use. As insurance against a board on USB while still cabled to a powered FM-1 on the bench, U7 joins
the rail through **an ideal diode made of two Basic parts**, and a silkscreen note says to unplug J12 first:

- **Q1, AO3401A (C15127, Basic, $0.08)**, a P-MOSFET: drain on the LDO's output (3V3_USB), source on 3V3. With USB
  present its gate is low and it's fully on: about 1 mV lost at 40 mA (60–85 mΩ). Without USB, **R17 (100 kΩ)**
  holds its gate at the rail, so it's off, and its body diode (drain = anode, on the LDO side) blocks the FM-1's 3.3 V.
- **Q2, 2N7002 (C8545, Basic, $0.015)** switches Q1's gate: drain on Q1's gate, source to GND, gate from VBUS through
  **R18 (10 kΩ)**, with **R19 (100 kΩ)** to GND for when VBUS floats.

Why not the simpler versions (all tried and simulated, `sim/usb_power.sh`):

| Version | On USB | USB off, FM-1 on |
|---|---|---|
| A Schottky (B5819W) | 2.9–3.0 V: **below the USB PHY's 3.135 V minimum** | blocked |
| Q1 with its gate grounded | 3.3 V | **back-feeds** (the channel is on either way: it's a wire) |
| Q1 + Q2, Q2's gate through a 10k/10k divider | **2.67 V** with a 2.5 V-threshold 2N7002 at 4.75 V USB | blocked |
| **Q1 + Q2, Q2's gate from VBUS (chosen)** | **3.299 V** over Vth 1.0–2.5 V, VBUS 4.75–5.25 V | **blocked** (pA) |

The RP2350's operating range (`docs/parts/rp2350/`): IOVDD 1.62–3.63 V and VREG_VIN 2.7–5.5 V, but USB_OTP_VDD (the
USB PHY) and VREG_AVDD need 3.135 V minimum, and both are on 3V3. `sim/usb_power.sh` (ngspice, generic MOSFET models)
checks the rail and the back-feed at each corner; it fails on Q1 swapped, Q1's gate grounded, or the divider.

**Also:**

- **ESD:** U6, an SRV05-4 TVS array on D+, D- and VBUS at the pads: a plug with bare pads gets touched.
- **VBUS sense (optional):** VBUS through a divider to a spare GPIO tells the firmware a computer is there.
- **Firmware:** none for programming: the bootrom does USB itself. The firmware has no USB yet
  (`firmware/addon/README.md`, "Known gaps"); a USB serial console or disk would be new work.

## The mic

The mic is on this board, next to the card socket. It hears through the case's bottom wall, the same wall the card
slot is cut in, so there's no cable and no second board.

| Part | LCSC | Job |
|---|---|---|
| U5 TDK ICS-43432 | C574021 | I2S MEMS mic, 24-bit, 65 dBA SNR, bottom port, 3 x 4 mm. LR and CONFIG tied low: left slot. Was the ICS-43434 (C5656610), which JLCPCB only places with Standard assembly (LGA, X-ray); the ICS-43432 is Economic too, at $8.50 against $4.25, and Economic saves about $100 on 5 boards (2026-12-11). The same I2S format, so the firmware doesn't change |
| FB2 + C40 1 µF + C41 100 nF | C14709, C15849, C14663 | Its own filtered supply, 3V3_MIC |
| R40 100 kΩ | C25803 | MIC_SD pull-down, as the datasheet shows (the SD line tri-states between slots) |

GPIO29 (data) and GPIO9–10 (BCLK, WS) drive it directly; the traces are short, so no series resistors. GPIO7 is now free.

**Getting sound to it.** The ICS-43432's port is on its underside. So:
1. A port hole through this board under the mic (0.5 mm, the datasheet's minimum: `docs/parts/ICS-43432_datasheet.pdf`, figure 15).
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
board that limit is gone: the RP2354 can give any ADC or codec an MCLK and I2C (GPIO2–5, GPIO7 and GPIO23–25 are free). The symbols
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
details, and `firmware/common/fmx_proto.h` replaces the CMD56 draft below. The notes here were the plan; where the
build differs, the README and `todo.md` are current. Two that changed: the bus moves its bytes by DMA
(`bus_dma.c`), as a per-byte core 1 can't keep up at 20 MHz; and the real R1 limit, measured against the four
drivers, is 8 bytes late (they fail at 9), not the 7 µs guessed below.

### On the RP2354
1. **SPI target, SD-card protocol**, in PIO + a dedicated core. Answer each command's R1 within 8 bytes. Optimist
   gives up after 10 polls, about 7 µs at 12 MHz. Hold the data line low (busy) while a write commits.
   Wait up to 100 ms before sending a read's data token.
   **Hard requirement:** float GPIO22 (MISO) whenever GPIO19 (LCD_CS) is low, in PIO, so the reply line never fights the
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

## Checked before layout (kept for the record)

1. ERC: clean (KiCad 10, `hardware/tools/erc.sh`). The Optimist `sdboard:` footprints are copied into
   `lib/sdboard.pretty` (GPL-3.0, see the licence note).
2. The 3.3 V budget (above): still not measured.
2a. USB for programming (above): J4's footprint is drawn (`lib/usbplug.pretty`); order at 1.6 mm with LeadFree HASL
   and shim the tongue; room for the tongue in the tray is still unchecked. U7, Q1 and Q2 are checked against their
   datasheets (`docs/parts/`): U7's pinout and caps match; Q1 (AO3401A, AOS) has Vgs(th) -0.5 to -1.3 V and Rds(on)
   under 85 mohm at Vgs -2.5 V, so about -3.3 V of gate drive is ample; Q2 (2N7002, JSCJ) has Vth 1.0 to 1.6 V,
   inside the 1.0-2.5 V the ngspice run covers, and Rds(on) at most 7 ohm at 5 V and 50 mA, against a load of about
   33 uA (R17).
3. J12 pins 6, 8, 9: still unprobed. They only pass through here, so the answer doesn't change this schematic.
4. Parts: every line has a JLCPCB / LCSC number (`bom.csv`); stock in "Parts and cost" below.
5. L1's footprint: Raspberry Pi's (`lib/rpi.pretty`).
6. Board outline and tray: Optimist's v7 outline, laid out ("Board layout" below). The tray needs a sealed sound
   channel from the mic's port to a hole in the bottom wall (see "The mic"): not designed yet.
7. A prototype of the SD emulation on a Pico 2 wired to an m-card-style tap: not done yet (the `pre-switching` branch's `todo.md`, section 6).

## Parts and cost (JLCPCB catalog, 2026-12-12)

`python3 hardware/tools/jlcpcb_tool/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5 10` re-prices it from the live catalog.

- **Parts: about $11.50 per board** at 5 boards ($57.48), $10.34 at 10. The ICS-43432 ($8.49) and the RP2354A ($1.25)
  are most of it. (The ICS-43434, $4.25, is Standard assembly only at JLCPCB: Economic assembly saves far more.)
- **Basic parts** for every 0402 passive (150 ohm: Preferred Extended), the beads, the LED, the USB LDO (U7), its
  ideal diode (Q1, Q2) and the buttons (SW1, SW2). The 27 ohm USB resistors and the USB ESD array (U6) are Preferred
  Extended, which has no fee.
- **7 Extended part types**: RP2354A, the crystal, L1, the card socket, the two FPC sockets (J2 and J3 are different
  parts now), and the ICS-43432. JLCPCB charges a feeder fee for each type, about $3, once per order: roughly $21,
  whatever the quantity.
- **Stock (2026-12-12):** L1 (C42411119) 4 (short for 5 boards then; 1,362 on 2026-12-14), J3's socket
  (C3446068) 45. J2's socket was the XUNPU FPC-05F-10PH20
  (C2856798), down to 2; it's now the same series' FPC-05F-10PH15 (C2856816, 14,600), 1.5 mm tall rather than 2,
  with its contacts in the same places.
- Choices made against "Basic first":
  - the crystal: Raspberry Pi says to use the ABM8-272-T3 (C20625731). The only Basic 12 MHz part (C9002) has a
    20 pF load and 80 Ω ESR, outside their tuning;
  - L1: Raspberry Pi's recommended part (C42411119);
- The beads changed from 600 Ω / 200 mA to **BLM18PG121SN1D, 120 Ω, 2 A, 50 mΩ** (C14709, Basic). FB1 carries the
  whole board's current, up to about 150 mA, so the 200 mA part was too close to its rating.
- The regulator's 4.7 µF capacitors and the 33 Ω filter resistor are 0402, as in Raspberry Pi's layout.
- Not counted: PCB, assembly and shipping fees, JLCPCB's attrition extras, the cables.

## Passives in 0402 (2026-12-12)

Every resistor and capacitor is 0402 (the smallest size JLCPCB's Economic assembly places), all Basic but 150 ohm
(Preferred Extended): 100 nF C1525, 15 pF C1548, 1 uF C52923, 10 uF C15525, 4.7k C25900, 47k C25792, 1k C11702, 10k C25744, 100k
C25741, 22 C25092, 150 C25082, 330 C25104. Still 0603, because JLCPCB has no Basic or Preferred 0402 part: R12 and R13
(27 ohm, USB), D1 (the LED), and FB1 / FB2 (the beads). The 10 uF bulk caps (C3, C30) are 6.3 V X5R in 0402, which keep
roughly a third of their capacitance at 3.3 V; go back to 0805 (C15850) if the card's start-up current dips the rail.

## Board layout (2026-12-12)

`layout_pcb.py` writes `sd-mic-board.kicad_pcb` from the schematic, and `../tools/pcb.sh` runs the whole flow: place,
autoroute with Freerouting, ground pours and stitching vias, then KiCad's DRC with the schematic-parity check
(`drc.rpt`). Nothing about it has been reviewed or checked against a real FM-1. What DRC still finds is in
`../../human_todo.md`, section 1.

- **Outline:** Optimist v7's (78.2 x 25.4 mm body, the head under the jacks, the seat round the cover's pole), with
  the USB-A tongue (12 x 12 mm) out of the right edge. **Unchecked:** whether the tongue fits in the case and tray.
- **Four layers, 1.6 mm thick,** JLCPCB's standard stackup (Economic assembly takes 4 layers and 0.8–1.6 mm). Signals
  on the top and bottom, a GND plane on In1 and a 3V3 plane on In2. All parts on the top; only copper test pads and
  JP1 are on the bottom. (On two layers Freerouting left 7 to 17 connections unrouted.)
- **J1** (card) at Optimist v7's place, its opening on the bottom wall. **J2** (from J12, bottom contact) and **J3**
  (the LCD's cable, top contact) are both turned with their openings to the top edge. They sit one above the other
  at the same x (u = 88.0, as v7), so the J12 cable runs straight over J3 (a flat cable can't bend sideways) and
  J2's contact n is under J3's contact n. Both are wired by place: socket pin n is J12 pin 11 - n (`netlist.py`).
- **The RP2354 corner** (the QFN with its thermal vias, L1, C10, C11, C12, R15 and their copper) is copied from
  Raspberry Pi's RPI-RP2350A-MINIMAL_R4-S1 board (`lib/rpi_corner.json`, CREDITS.md), as the design guide asks.
  L1's pin 1 (its dot) is on 1V1, as on that board. The copy takes each net from one of U3's pads (the schematic
  calls the regulator's switch node `Net-(U3-VREG_LX)`, so a name lookup once left it with no net). A fixed 1V1 ring
  on the bottom joins Raspberry Pi's four 1V1 vias under the chip. Placement keeps parts off the copied copper (a
  part on a 1V1 via shorted it to GND once) and stops if any of it changes net.
- **The FM-1's SPI** is on GPIO19–22, the RP2354's right side, which faces the column up to J2 / J3.
- **The crystal** sits straight below XIN / XOUT. **The buttons** (TS-1088) are against the tray's lip on the left.
  **The mic** (U5) sits left of the card socket by the bottom wall; its footprint's 0.5 mm hole is the port.
- **Passives are 0402** where JLCPCB has a Basic or Preferred part ("Passives in 0402" above).
- **Placement** of everything else is a nearest-free-spot search around the pads each part connects to, so it is
  functional, not tidy. Decoupling caps go first, by their pins; the RP2354 gets 0.6 mm more room for its pins.
- **Guiding Freerouting** (`layout_pcb.py`; all in the `.dsn` only, so KiCad's own rules don't change): a 0.3 mm
  keep-out band along every edge (Freerouting keeps none of its own); keep-outs under the RP2354 on the top and over
  Raspberry Pi's copied zones (it doesn't treat another net's zone as copper); a keep-out round the mic's GND ring.
  After routing, `finish` deletes any of its tracks of another net inside the copied zones (one split the LX copper).
  Then `hardware/tools/prune_dangling.py` deletes copper DRC finds connected to nothing (2026-12-13): the copied
  corner's tracks cut off at its edge (3V3 from U3 pin 30 ran on to a part outside the corner in Raspberry Pi's board),
  vias left behind by `finish`'s cleanup, and Freerouting's slivers.
- **The mic's GND ring** (U5 pad 4, two half-ring custom pads in `lib/fmx.pretty/SENSOR-SMD_ICS-43432`, from
  EasyEDA's footprint): its polygons had a 0.1 mm outline, which grew the copper 0.05 mm all round (1.805 mm across,
  0.995 mm hole). Outline 0 since 2026-12-13 (1.705 / 1.095 mm, the polygons' own size): it was 0.10–0.12 mm from
  the U5 VDD and MIC_SCK tracks. The datasheet asks for the land pattern 1:1 with the mic's pads (its Figure 15).
- **Rules:** 0.127 mm clearance, 0.1 mm minimum track (JLCPCB's multilayer limit is 0.09; Freerouting necks tracks
  to about 0.11 at the 0.4 mm-pitch QFN pads), one thermal spoke enough. C10–C12, U6 and U5's GND pads join the pours
  solid.
- **J2** was swapped from the PH20 to the PH15 footprint on the routed board (2026-12-12): their contacts are within
  0.06 mm of each other, so the tracks still land on them, and the reroute after the swap left 4 signals unrouted
  where this board has 1. `layout_pcb.py` places the PH15 from now on.
- **Freerouting's result moves from run to run** (1 to 11 unconnected over the last few runs): finish by hand, and
  don't rerun `pcb.sh` after hand edits.
- **J4's footprint** (`lib/usbplug.pretty`) is drawn for this board from SparkFun's USB-A pad positions (contacts
  at ±1.0 and ±3.5 mm, VBUS and GND longer). It is not yet checked against a real socket.

## Licence note

m-card is CC0. Optimist's hardware (footprints, outline, tray) is GPL-3.0, and this board copies its footprints and
outline, so the board's hardware is GPL-3.0 (the owner's call, 2026-12-11). Raspberry Pi's minimal-board parts are
MIT. See `../../CREDITS.md`.

## Files

| File | |
|---|---|
| `netlist.py` | Parts and nets: edit this |
| `../tools/jlcpcb_tool/` | JLCPCB catalog lookups and `--cost` for a BOM (`jlc_lookup.py`), placement corrections (`jlc_cpl.py`): a submodule, github.com/kronicd/jlcpcb_tool |
| `../tools/make_schematic.py` | `python3 hardware/tools/make_schematic.py hardware/sd-mic-board` writes the schematic, `nets.txt` and `bom.csv`. It stops if a pin is unassigned, a net has one pin, or a net has two power drivers |
| `sd-mic-board.kicad_sch` / `.kicad_pro` | Generated. Don't hand-edit (rerun the script) |
| `nets.txt`, `bom.csv` | Generated |
| `layout_pcb.py` | The PCB: `place` (outline, parts, nets, the regulator corner, `.dsn` for Freerouting) and `finish` (routes in, pours, stitching). Run through `../tools/pcb.sh` |
| `sd-mic-board.kicad_pcb`, `drc.rpt` | Generated by `pcb.sh` |
| `lib/` | The board's footprints: `rpi.pretty` (Raspberry Pi, MIT), `sdboard.pretty` (Optimist, GPL-3.0), `usbplug.pretty` (ours); `rpi_corner.json` (the copied regulator corner) |
| `../tools/erc.sh` | KiCad's ERC on the generated schematic (macOS KiCad.app, or KiCad from apt on Linux) |
| `sim/usb_power.sh`, `sim/pmos.lib` | The USB power path's ideal diode in ngspice: the rail on USB and the back-feed, at each corner |
| `../symbols/` | KiCad's own symbols (CC-BY-SA 4.0 with the KiCad library exception), fetched from gitlab.com/kicad/libraries/kicad-symbols; a symbol that `extends` another in KiCad's library is stored flattened (the parent's body, the child's properties), as `make_schematic.py` needs; `local/` has ours, written by `make_local.py` |
