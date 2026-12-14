# Switch plan: the switching redesign (2026-12-13)

**Status: in progress on `main`.** The schematic (`hardware/sd-mic-board/netlist.py`) is the switching design, ERC
clean, and the PCB has a rough placement, not routed. The design before it (the RP2354 as the SD card, routed) is on
the **`pre-switching`** branch. The firmware is this design's too (2026-12-13): `firmware/addon/` (the RP2354) and
`firmware/common/` (the FM-1 side, `fmx_proto.h` v2), host tested, not run on hardware.

Bus switches decide what talks to what, so the RP2354 no longer has to pretend to be the SD card, and it can take
over the display.

## As built on main (2026-12-13)

What the schematic has now, where it differs from or adds to the plan below:

- **U8** (the LCD switch) and **U9** (the card switch): TMUX1574RSVR (C2673120, UQFN-16 1.8 × 2.6 mm, 600 in
  stock), ~EN tied low, SEL pulled down by 4.7k (R35, R33), a 100 nF each. (The TSSOP TMUX1574PWR, C2673443, until
  2026-12-13: 32 mm² against 4.7. Not the TECH PUBLIC TPTMUX1574RSVR, C56302543: despite its name its pinout is
  different, with no ~EN and no SEL pull-down, and its datasheet contradicts itself.) A side = the FM-1, B side = the RP2354, D = the panel (J3) or the card (J1).
- **The card's CS** comes from **U10, a 74LVC1G04** (UMW's SN74LVC1G04DBVR, C434067; JSM's, C49365647, until 2026-12-14: EasyEDA has no
  footprint for it, which JLCPCB's placement corrections need), not a 2N7002 and a pull-up:
  the card has to let go of the shared bus as soon as the FM-1 selects the LCD, and a pull-up rises in hundreds of
  ns. One more Extended part type (about $3 an order).
- **The card's DO** reaches J12-2 through **R32**, 150 Ω (m-card v1.1's value). R34 (10k) holds the panel's CS high
  while U8 switches.
- **Pins:** the LCD on SPI0 (GPIO2 SCK, 3 TX, 4 D/C, 5 CSn); the card on SPI1 (GPIO12 RX, 13 CSn, 14 SCK, 15 TX);
  SEL_SD GPIO6, SEL_LCD GPIO7; the FM-1's bus still watched on GPIO19-22 (GPIO19 through R6, 470 Ω); the mic on GPIO9-10 with its data
  on GPIO29; the PSRAM's select on GPIO8; CARD_DET 11, LED 18.
  Hardware SPI blocks for both, so the LCD can run at the ST7789's full rate without PIO.
- **The snap-off USB tab:** the USB-A edge plug (J4), its ESD array (U6) and the BOOTSEL / RESET buttons on a tab
  joined by two 3 mm bridges with mouse bites (0.5 mm holes, 0.8 mm pitch) and a copper keep-out over them. Its
  10-way socket **J5** faces the board's **J6** across the 2 mm slot: a short 0.5 mm FFC, contact n to contact n,
  programs the board after the tab is off (1 GND, 2 3V3, 3 D-, 4 D+, 5 GND, 6 BOOTSEL, 7 RUN, 8 SWCLK, 9 SWDIO,
  10 GND). The tab's nets are its own (TAB_*), so DRC doesn't ask for copper across the break. The USB power path is
  on the tab too (2026-12-13): the XC6206 (U7), the ideal diode Q1 / Q2 and their parts. The cable carries the
  board's 3.3 V (Q1's far side), and the main board has no 5 V at all. Check the cable type (same-side or opposite-side contacts) against the two
  sockets' orientation before ordering one.
- **The expansion socket J7** (10-way FPC): 1 GND, 2 3V3, 3 GPIO16, 4 GPIO17, 5 GPIO24, 6 GPIO25, 7 GPIO26/ADC0,
  8 GPIO27/ADC1, 9 GPIO28/ADC2, 10 GND. GPIO16/17: I2C0, UART0, or SPI0's RX/CSn; GPIO26/27: I2C1.
- All three new sockets are the J2 part (XUNPU FPC-05F-10PH15, C2856816, 14,595 in stock): no new part type.
- **The PCB:** a 60 × 40 mm rectangle plus the tab, four layers as before, parts placed by `layout_pcb.py place`
  (the card's opening on the bottom edge, J2 / J3 at the left as before, J7 at the top, the RP2354's copied corner).
  Not routed.

## The firmware (2026-12-13)

- **Default: an m-card.** Both switches on the FM-1's side; the RP2354 only listens on the LCD's select.
- **The knock** wakes it: an ST7789 NOP, then the data "FMX2". Ops are commands F0h..F7h (no ST7789 command uses
  them), so all of this is harmless with the panel on the bus. Replies come back on J12-2 in a read selection, after
  a byte the RP2354 lets go by (felucca-bsp's `fm1_sd_open` NOP), so the FM-1's D/C and the RP2354 never drive it at
  once.
- **The mic and the card at once:** no SD emulation needed. The FM-1 reaches the card with LCD_CS high and the
  RP2354 with LCD_CS low; a recording is mic reads and card writes taking turns, as screen and card already do.
- **Display mode:** the panel to SPI0, the FM-1's LCD writes passed on, fills drawn by the RP2354.
- **Debug:** a console on USB (through the tab's cable, also while the board is in the FM-1 and running) and on the
  UART (TP16 / TP17).
- This differs from the plan below in one way: the mic works in the default (m-card) mode too, without taking the
  display, because the reads go out on J12-2 with the panel ignoring them.

## Why

Today the RP2354 sits between the FM-1 and the card. To the FM-1 it **is** an SD card in SPI mode, and it passes every
block through to the real card over 4-bit SD (DESIGN.md, "The idea"). That works, but:

- every firmware, stock ones included, depends on the RP2354's SD emulation keeping up with the FM-1's SPI (the
  riskiest firmware in the repo: the `timing` test still fails on the byte path);
- a blank or crashed RP2354 means no card at all.

With switches, the card is wired to the FM-1 the way m-card and Optimist do it, and the RP2354 is only in the path when
new FM-1 firmware asks for it.

## How it works

Two 4-channel 2:1 switches (TMUX1574) and an inverter. Each switch joins its common side (the card, or the LCD) to
either the FM-1 or the RP2354; its select line comes from the RP2354.

```
 FM-1 J12 ──J2──┬─────────────────────────────────── (RP2354 watches CS, CLK, MOSI on GPIO19–21, always)
                │
                ├── CLK, MOSI, MISO(J12-2, 150R), NOT LCD_CS ──A┐
                │                                               ├─ U_SD (TMUX1574) ── microSD in SPI mode (CLK, CMD, D0, D3=CS)
                │                    RP2354 SPI host pins ─────B┘
                │
                ├── LCD_CS, D/C, CLK, MOSI ─────────────────────A┐
                │                                               ├─ U_LCD (TMUX1574) ── J3 ── LCD (ST7789V)
                │                    RP2354 LCD pins (PIO) ─────B┘
                └── J12 pins 6, 7 (3V3), 8, 9, GND: straight through to J3, as now
```

| Mode | U_SD | U_LCD | Who needs it |
|---|---|---|---|
| Passthrough (power-up default) | FM-1 ↔ card | FM-1 ↔ LCD | Stock firmware. The board is a plain SD board, like m-card. The RP2354 only watches |
| GPU mode | FM-1 ↔ card | RP2354 ↔ LCD | New firmware. The FM-1 sends drawing commands and reads the mic on the LCD's chip select; the RP2354 drives the LCD |
| RP2354 owns the card | RP2354 ↔ card | either | USB card reader (board out of the FM-1), or new FM-1 firmware handing the card over |

- **Default is passthrough.** TMUX1574 datasheet (SCDS391C, Table 1): EN low and SEL low connect SxA to Dx; EN low,
  SEL high connect SxB; EN high turns every switch off. So wire the **A side to the FM-1** and the B side to the
  RP2354. A blank or crashed RP2354 then leaves a working SD board.
- **Tie EN to GND; drive only SEL.** EN is slow to turn on (tON(EN) 12–35 µs), SEL is quick (tTRAN 160 ns typical,
  350 ns max). The switch is off for 20–60 µs after power-up (tON(VDD)), long before the FM-1 talks to anything.
- **External pull-downs on SEL_SD and SEL_LCD: 4.7k (C25900, Basic).** The chip's own logic pull-downs are 6 MΩ, too
  weak to rely on. And RP2350 erratum E9 (datasheet appendix D.5.1, A2 revision; fixed in A3): an input pad left
  floating sits at about 2.2 V, which the internal pull-down can't overcome; it takes 8.2k or less. A reset RP2354 can
  then hold SEL above the TMUX1574's VIH (1.2 V) and select the RP2354 side. JLCPCB's listing doesn't say which
  revision it ships, so fit the 4.7k either way.
- **Card CS.** The card is selected whenever the LCD isn't: card CS = NOT LCD_CS, m-card's inverter. A 2N7002 (C8545,
  Basic, already on the board) with a pull-up does it with no new part type; a 74LVC1G04 is the logic-gate option.
- **Glitches.** A 10k pull-up on the LCD side of LCD_CS keeps the ST7789 deselected while U_LCD switches (the
  switch opens before it closes, tOPEN(BBM) 0.5 ns minimum, and a change takes up to 350 ns). Flip a switch only while
  LCD_CS is high (between LCD transfers).
- **The card stays in SPI mode.** The RP2354 talks to it in SPI mode too, so no card power cycle is needed when the
  card changes hands (a card leaves SPI mode only by a power cycle). USB full speed is about 1 MB/s, well within SPI
  mode. D1 and D2 get pull-ups.

### Entering GPU mode

New firmware sends the LCD a "magic knock": an ST7789 command the controller ignores, with a payload the RP2354 looks
for. The RP2354 sees it on GPIO19–21 (it watches the FM-1's bus in every mode) and flips U_LCD. Stock firmware never
sends it, so it never leaves passthrough.

### The mic in GPU mode

The FM-1 reads the RP2354 on J12-2 (PC8) while LCD_CS is **low** (today: while it's high, as the card). PC8 is the
LCD's D/C output in stock firmware, so new firmware has to switch it to SPI1's MISO input for those transfers. The
card answers on the same line while LCD_CS is high, as it does on m-card; the RP2354's PIO guard floats its pin then.
Recording: the FM-1 reads the mic from the RP2354 and writes the card itself, on the same bus.

### The display

The ST7789V is 240×240 RGB565 (115 KB a frame). Its 4-line SPI is rated for a 66 ns minimum write clock cycle, about
15 MHz (Sitronix datasheet, section 7.4.3), with input rise and fall times of 15 ns or less, and VIH = 0.7 × VDDI
(2.31 V at 3.3 V). A frame at 15 MHz takes about 61 ms. The FM-1's own LCD clock is reported as about 12 MHz
(lunar-modulator, FM-1_010's `BAUD 4`) and 60 MHz (Optimist's bench notes): unresolved, and 60 MHz would be four times
the rating, which ST7789 panels commonly tolerate. The RP2354 could run its LCD as fast, but that is overclocking the
controller, not a spec. The gain from GPU mode is less a faster screen than a freed FM-1: no pixel pushing on its
CPU, and its SPI bus left to the card and short commands. Two framebuffers fit in the RP2354's 520 KB SRAM.

Overlays on stock firmware (capturing its LCD traffic and redrawing) would need the RP2354 to keep up with the FM-1's
LCD clock as an SPI target: fine at 12 MHz, not reliable at 60 MHz.

## Parts (JLCPCB, checked 2026-12-13; 2 switches per board)

| Job | Part | LCSC | Package | Stock | Each at 10 | Notes |
|---|---|---|---|---|---|---|
| **U_SD, U_LCD** | **TI TMUX1574PWR** | C2673443 | TSSOP-16 | 18,769 | $0.67 | **Pick.** CMOS, signals 0 V to 5.5 V at any supply, 2 Ω typ (4.5 Ω max), 7.5 pF, 95 ps delay (TSSOP), 1.5–5.5 V supply, powered-off protection, 1.2 V logic threshold. Datasheet: `docs/parts/TMUX1574_TI_datasheet.pdf` (SCDS391C). TI: pinout compatible with SN74CBTLV3257 |
| (smaller) | TI TMUX1574RSVR | C2673120 | UQFN-16 1.8×2.6 | 600 | $1.32 | Same chip; 0.4 mm pitch |
| (fallback, same footprint) | Nexperia 74CB3Q3257PWJ | C546424 | TSSOP-16 | 955 | $0.37 | Charge-pumped FET switch: passes a full 3.3 V high |
| (fallback, same footprint) | TI SN74CB3Q3257PWR | C397142 | TSSOP-16 | 1,322 | $0.96 | Gemini's suggestion. Datasheet: charge pump, "rail-to-rail switching"; OE low and S low connect B1, so the same A-to-FM-1 wiring works. Also SSOP C7138 (2,562) |
| (alternative) | TI TS3A5018DR | C2651910 | SOIC-16 | 3,304 | $0.52 | CMOS, 7 Ω, 16 pF; large package (its TSSOP has 90 in stock) |
| Card CS inverter | 2N7002 + pull-up | C8545 | SOT-23 | 4.9 M | $0.015 | Basic, already in the BOM: no new part type |
| (alternative) | SN74LVC1G04DBVR-JSM | C49365647 | SOT-23-5 | 56,850 | $0.04 | One more Extended type |

Rejected:

- **74CBTLV3257, any maker** (plenty of stock): a single N-channel FET per channel with no charge pump. TI's
  datasheet (SCDS040N) specifies on-resistance only up to a 2.4 V input (10–15 Ω there, 5 Ω at 0 V); such switches
  stop passing a high at about VCC minus a FET threshold, around 2.3–2.5 V at 3.3 V. The ST7789's VIH is
  0.7 × VDDI = 2.31 V: no margin.
- **TS3A44159, DG2788, RS2105, SGM3005**: low resistance but tens to hundreds of pF; audio switches, too slow for SPI.
- **74LVC157 / 74LVC257** (logic muxes): one direction only, so they can't switch the card's D0 back to two hosts.
  The '157 (C6068) would do for U_LCD alone.
- **16-channel parts** (TS3L501E, SN74CBTLV16211): out of stock or nearly, 42–56 pins. The plan needs 8 channels.
- **CD74HC4067**: a 1-of-16 analog mux (one channel), not a 16-wide switch.
- **Basic or Preferred Extended**: no fast 2:1 switch exists in either tier. The nearest is the 74HC245 (C5625,
  Preferred Extended) used as an output-enabled buffer for U_LCD, and only if the LCD runs near 12 MHz (74HC at 3.3 V
  is good to about 20–30 MHz; not checked against its datasheet, which didn't download).

Cost: the TMUX1574 is one new Extended part type (about $3 per order); about $1.35 a board for the two. If L1 is
hand-soldered or comes pre-ordered, the order's Extended count stays at 7.

## Pins

Keep the FM-1 bus watcher on GPIO19–22 (moved there from GPIO2–5 on 2026-12-12: the left side of the QFN, away from
J2/J3, left nets unrouted), and the UART on GPIO0–1, the mic's clocks on GPIO9–10 (its data on GPIO29 since 2026-12-14), CARD_DET on GPIO11.
GPIO8 is the PSRAM's select (below).

| Use | GPIO (candidates) | Notes |
|---|---|---|
| Card, SPI host via U_SD B side: CLK, MOSI, MISO, CS | 12–15 | Freed by dropping the 4-bit SD bus; the card stays in the same corner |
| LCD via U_LCD B side: SCK, MOSI, D/C, CS | 16, 17, 23, 24 (or others near J3) | PIO, so any pins. GPIO23–25 aren't usable on a Pico 2 for bring-up |
| SEL_SD, SEL_LCD | 6, 7 | GPIO6 is the unused EXT_SEL pad today |
| Spare | 2–5, 25–29 | GPIO26 stays SPARE_ADC0 |

## What changes

- **Board:** add U_SD, U_LCD, a 100 nF on each VDD (the datasheet asks for 0.1–10 µF), the inverter, the LCD_CS
  pull-up and two 4.7k SEL pull-downs. Remove the 4-bit SD link's
  22 Ω and most of its 10k pull-ups. Full re-place and reroute: the current routed board, its DRC fixes and most of
  `human_todo.md` go.
- **RP2354 firmware:** remove the SD-card emulation (SPI target as a card, CMD56 server, read-ahead, the PIO and DMA
  bus paths, their tests). Add: the magic-knock watcher, switch control, an ST7789 driver and renderer, a command and
  mic protocol on the LCD's chip select, the card as an SPI host (USB card reader).
- **FM-1 side:** `firmware/common/fmx_client.c` hooks the FM-1's LCD driver instead of its SD driver. Stock firmware
  needs nothing.

## Open questions

1. **The FM-1's LCD clock** (J12 pin 4, scope). 12 MHz or 60 MHz decides how much stock-firmware LCD work the RP2354
   can capture, and whether a 74HC part would ever do.
2. **Can the FM-1 read PC8 as SPI1 MISO while PC7 (LCD CS) is low?** The mic in GPU mode depends on it. Today's design
   only assumes MISO while the card is selected.
3. **U_SD stays (decided 2026-12-13).** The second TMUX1574 is the same part type, so it adds no feeder fee, only
   about $0.67 a board. Without it, the RP2354 could still reach the card when the board is out of the FM-1, through
   GPIO19–22 (GPIO19 drives the inverter; CLK and MOSI through the 330 Ω). With it, the RP2354 gets full-speed
   access, and access while in the FM-1. Sharing the card inside the FM-1 needs new firmware on both sides: only one
   may have the FAT mounted, and stock firmware never expects the card to go away.
4. **J12 pins 6, 8, 9** are still unprobed. A spare one would make a cleaner GPU-mode request line than the knock.

## Datasheets checked (2026-12-13)

- TMUX1574: `docs/parts/TMUX1574_TI_datasheet.pdf` (TI SCDS391C). Truth table, pin functions, 6 MΩ logic
  pull-downs, VIH 1.2 V, RON, timing.
- ST7789V: `docs/parts/ST7789V_Sitronix_datasheet.pdf`. VIH 0.7 × VDDI, 4-line SPI write cycle 66 ns minimum.
- SN74CB3Q3257 (TI SCDS135F): rail-to-rail by charge pump; function table. SN74CBTLV3257 (TI SCDS040N): RON only
  specified to a 2.4 V input. Neither saved here.
- RP2350 datasheet appendix D.5.1, erratum RP2350-E9 (in `docs/parts/rp2350/`).

Side note for the **current** board: R1, the 47k pull-down on LCD_CS (GPIO19), is weaker than E9's 8.2k. If the chip
is an A2 and the FM-1 ever floats LCD_CS (in its own reset), GPIO19 can sit at about 2.2 V and read as "card
selected", so the RP2354 drives J12-2 through R3's 150 Ω. Harmless (R3 limits the current, and the FM-1 isn't using
the line then). **Done 2026-12-13:** R1 is now 4.7k (C25900) on the current board.

## Compared with Gemini's version (2026-12-13)

Same core (card on the FM-1 by default, m-card's inverter, LCD switch, always-on bus watching, LCD_CS pull-up,
select lines defaulting to the FM-1). Differences taken here:

- TMUX1574 or SN74CB3Q3257, not 74CBTLV3257 (the 3.3 V high problem above).
- Switching takes up to 350 ns (TMUX1574 tTRAN), not "~3 ns"; the LCD_CS pull-up covers it.
- 4.7k SEL pull-downs, not 10k (RP2350-E9 needs 8.2k or less).
- The watcher stays on GPIO19–22, not GPIO0–3/5 (wrong side of the QFN; takes the UART).
- Its snap-off expansion tab was left out at first: more board area in a tight tray, and Economic assembly was
  thought to take one board, not a panel. Spare GPIOs went to J7 instead. (2026-12-14: JLCPCB's Economic PCBA does
  take "a panel with mouse bites", and J7's cable now goes to a snap-off breakout, below.)

## PSRAM and the audio return (2026-12-14)

For sampling (record, edit and play back samples, as on an OP-1), the board gets 8 MB of PSRAM beside the RP2354A's
internal 2 MB flash:

- **U11, APS6404L-3SQR-SN** (AP Memory, SOP-8, LCSC C5333729, Extended, about $4.27; 1,406 in stock on 2026-12-14), the
  Pico Plus 2's PSRAM. It shares U3's QSPI lines (SD0-3, SCLK) with the internal flash, as the RP2350 datasheet allows
  for the RP2354, with its own select: **GPIO8**, the QMI's chip select 1 (`GPIO_FUNC_XIP_CS1`; only GPIO0, 8, 19 or
  47 can take it, per the SDK's `io_bank0.h`). R60 (10k to 3V3) keeps it deselected until firmware sets GPIO8 up;
  C60 (100 nF) on its VDD. QSPI_IOVDD is already 3.3 V. No firmware driver yet.
- **MIC_SD moved from GPIO8 to GPIO29.** The I2S receiver takes its data pin on its own (`in_pins`); BCLK and WS
  stay on GPIO9-10. A Pico 2 build keeps the data on GPIO8 (GPIO29 isn't on its header).
- **R6, 470 Ω, between LCD_CS (J12-3, the FM-1's PC7) and GPIO19**, so GPIO19 can drive audio back to the FM-1 on
  PC7 (S/PDIF, as m-accelerator does through 510 Ω) without a fight if the FM-1 drives the pin too: 7 mA at most.
  GPIO19 still watches LCD_CS as before; R1 (the 4.7k pull-down) stays on the FM-1's side of R6.

Not routed yet: placed for inspection first.

## A tighter panel and the expansion breakout (2026-12-14)

- **The USB tab's tongue points down,** out of the tab's bottom edge, rather than out of its right edge: the whole
  panel is 47.4 x 78.2 mm, was 61.4 x 78.2 (23% less area). The tab is 20 x 20 mm (was 22 x 20) at the same height
  up the board's right edge, so J6 stays above the tray's right lip.
- **The expansion breakout:** a 14 x 30 mm snap-off board above the USB tab, right of the neck (2 mm clear),
  joined to the tab's top edge by two mouse-bite bridges (the holes on the breakout's side, so its edge breaks
  clean) and to the neck's right edge by two more (the holes on the neck's side, so the main board's edge breaks
  clean, as the tab's joint on the body: sand the two spots flush if the neck is a tight fit). Held on two sides, not
  hung off the tab: J8's 0.5 mm pitch needs the breakout flat through printing, placement and reflow, and a 30 mm
  piece on two thin webs could flex or snap in handling. J8 (the same 10-way 0.5 mm socket as J7) takes J7's cable, contact n to contact n; J9 is a 1 x 10 2.54 mm
  header's holes, pin n on contact n, labelled GND, 3V3, 16, 17, 24, 25, A0, A1, A2, GND. J9 isn't assembled: solder
  a header or wires. Its nets are its own (BRK_*), like the tab's.
- Price: JLCPCB's 4-layer prices step at 50 x 50 mm and 100 x 100 mm; the board is over 50 mm tall either way, so a
  small order costs about the same; the smaller panel helps where the price goes by area (bigger runs).

