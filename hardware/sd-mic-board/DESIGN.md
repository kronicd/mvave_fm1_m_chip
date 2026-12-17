# FMX addon: design

The board that sits between the M-VAVE FM-1's mainboard and its LCD, on the LCD's connector J12. This is the
current design (the "switching design", on `main` since 2026-12-13). The one before it, where the RP2354 pretended
to be the SD card, is on the `pre-switching` branch.

**Status (2026-12-17):** schematic done and ERC-clean; the PCB is placed, hand-edited and routed, with the fixes from
issues #1-#5 (DRC on the board as saved: no errors, nothing unconnected; `fab.sh`'s checks pass). Reviewed by others in
issues #1-#5; not ordered, nothing built. Every value here is a first pass.

## Overview

The board gives the FM-1 a microSD card (as m-card does), an RP2354A with 8 MB of PSRAM, a microphone, and a way
for the RP2354 to take over the LCD and send audio back.

Two bus switches decide who talks to the card and to the LCD. At power-up both belong to the FM-1, so the board is a
plain m-card and every existing firmware works as it does. The RP2354 listens on the FM-1's bus all the time. FM-1
firmware that knows about the addon "knocks" (a sequence no other firmware sends), and can then read the mic, ask
for the LCD or the card to be handed over, and so on.

```
 FM-1 J12 ──J2──┬──────────────────────────── RP2354 GPIO19–22 (through R6, R4, R5, R3: always listening)
                │
                ├── CLK, MOSI, J12-2 (via R32), NOT LCD_CS (U10) ──A┐
                │                                                   ├─ U9 (TMUX1574) ── microSD, SPI mode
                │                         RP2354 SPI1 (GPIO24–27) ─B┘
                │
                ├── LCD_CS, D/C, CLK, MOSI ─────────────────────────A┐
                │                                                   ├─ U8 (TMUX1574) ── J3 ── the LCD (ST7789V)
                │                         RP2354 SPI0 (GPIO2–5) ───B┘
                └── J12 pins 1, 6–10: straight through to J3
```

| Mode | Card (U9) | LCD (U8) | When |
|---|---|---|---|
| m-card (power-up default) | FM-1 | FM-1 | Always, unless FM-1 firmware asks for more. The RP2354 only listens |
| Display mode | FM-1 | RP2354 | FM-1 firmware hands over the LCD: the RP2354 passes the FM-1's drawing on, and draws itself |
| RP2354 has the card | RP2354 | either | FM-1 firmware hands the card over (with it unmounted), or the board is out of the FM-1 |

The mic works in every mode, including m-card mode: the FM-1 reads it on the LCD's select.

**Why switches:** in the earlier design the RP2354 emulated an SD card for the FM-1 and passed every block through
to the real card. Every firmware then depended on that emulation keeping up with the FM-1's SPI, and a blank or
crashed RP2354 meant no card at all. With switches, the card is wired to the FM-1 the way m-card does it, and the
RP2354 is only in the path when new firmware asks.

## The FM-1 side

J2 takes the cable from J12; J3 is the LCD's own cable. Both sockets sit turned on the board, so a socket's pin n is
J12's pin 11 − n (`netlist.py` wires them by place). J12's pinout (from Optimist's probing): 1 GND, 2 PC8 (the LCD's
D/C, and the card's data out), 3 PC7 (LCD_CS), 4 PC9 (SPI clock), 5 PC10 (SPI MOSI), 6 unknown, 7 3.3 V, 8 and 9
unknown, 10 GND. Pins 6, 8 and 9 pass straight through, with test pads TP1–TP3.

| Part | Job |
|---|---|
| R1 4.7k | LCD_CS pull-down: the LCD is selected (and the card not) while the FM-1 resets. 4.7k rather than 47k because of RP2350 erratum E9 (below). It costs the FM-1's pin 0.7 mA while LCD_CS is high |
| R6 470 Ω | LCD_CS to GPIO19. GPIO19 watches the FM-1's select, and can drive audio back on PC7 (S/PDIF) without a fight if the FM-1 drives it too: 7 mA at most. m-accelerator uses 510 Ω |
| R4, R5 330 Ω | The FM-1's clock and MOSI into GPIO20, 21 (Optimist v7's values) |
| R3 150 Ω + R2 47k | GPIO22's replies onto J12-2 (m-card v1.1's 150 Ω, which reads at 12 MHz on an FM-1). R3 limits the current if both sides ever drive the line. R2 holds it high |
| R32 150 Ω | The card's data out onto J12-2, through U9 (m-card's value) |
| U10 74LVC1G04 | The card's CS = NOT LCD_CS: the card is selected while the LCD isn't, as on m-card. A gate rather than a transistor and pull-up, because the card must let go of the bus the moment the FM-1 selects the LCD, and a pull-up takes hundreds of ns |
| R34 100k | Holds the LCD's CS high (deselected) while U8 switches. 100k, not 10k: in the default mode it meets R1's 4.7k pull-down through U8, and 10k left LCD_CS at 1.06 V (undefined for the inverter and the panel) whenever the FM-1's pin floats; 100k gives 0.15 V |

**How the FM-1 reaches the RP2354** (the knock, the ops, the replies: `firmware/common/fmx_proto.h`). While LCD_CS
is low the FM-1 is talking to the LCD; the RP2354 hears it too. The knock is an ST7789 NOP followed by the data
"FMX2"; the ops are commands F0h–F9h and FBh, which no ST7789V command uses (its last commands are ECh, FAh, FCh and
FEh, from section 9.2 of the datasheet in `docs/parts/`), so the panel ignores all of it. FAh, FCh and FEh stay the
panel's: display mode still passes them on. (FMX stands for "FM-1 eXpansion".) The RP2354's
receiver polls rather than waits, so it follows an SPI clock of up to 10 MHz (15 PIO cycles a bit at 150 MHz; it
breaks below 11): the FM-1 sends the knock and every op at 10 MHz or less, not at the panel's 60 MHz (which the
RP2354 only garbles, harmlessly). A reply comes back on J12-2 in a read selection, also clocked at 10 MHz or less:
the RP2354 lets the first byte go by (the FM-1 drives D/C for it), then drives J12-2. A second PIO state machine
floats J12-2 within two PIO cycles of every LCD_CS rise, in hardware, so the two never drive it at once. With LCD_CS
high, the card answers on J12-2 instead, as on m-card.

**The knock is a lease.** It lasts 1 s after the last valid op; FM-1 firmware sends an op (a mic read, or the
no-op keepalive F8h) at least every 250 ms. If none comes (the FM-1 reset or crashed), the RP2354 gives the panel
and the card back, stops the mic and forgets the knock, so the FM-1 is an m-card again within a second. The switches
change only between transfers (LCD_CS high): an op or the lease only says which side they should be on, and the
change happens at the next gap. A reply nobody reads within 3 ms is dropped.

**Keeping m-card firmware working.** A blank, resetting or bootloader-mode RP2354 has all its pins as inputs, and
the switches' selects are pulled to the FM-1's side, so the board behaves as an m-card. Only buggy RP2354 firmware
could disturb the FM-1's bus, and the series resistors limit the current then. The firmware also runs a 500 ms
watchdog: if its main loop stops, the chip resets, the selects fall back to their pull-downs and the board is an
m-card again. It takes GPIO19–22 into PIO with their internal pulls off (GPIO22's reset pull-down would otherwise
pull J12-2 down against R2; a blank chip still has it on: measure J12-2's idle level on the first board, blank and
running, and consider R2 at 4.7–10k if it's low).

## The switches (U8, U9)

TI TMUX1574RSVR (C2673120, UQFN-16 1.8 × 2.6 mm), a 4-channel 2:1 CMOS switch: 2 Ω typical, 7.5 pF, signals 0–5.5 V
at any supply, powered-off protection, 1.2 V logic threshold. Datasheet: `docs/parts/TMUX1574_TI_datasheet.pdf`
(SCDS391C).

- **A side to the FM-1, B side to the RP2354.** With EN low, SEL low joins SxA to Dx and SEL high joins SxB
  (datasheet, table 1). So a blank or crashed RP2354 leaves the FM-1 in charge.
- **~EN tied low; only SEL switches.** EN is slow to turn on (12–35 µs), SEL quick (160 ns typical, 350 ns max).
- **SEL pull-downs, 4.7k** (R33, R35). The chip's own are 6 MΩ, too weak to rely on. And RP2350 erratum E9 (datasheet
  appendix D.5.1, A2 silicon): a floating input sits at about 2.2 V, which a pull-down weaker than 8.2k can't
  overcome. A reset RP2354 could then hold SEL above 1.2 V. JLCPCB doesn't say which silicon revision it ships.
- **Switch only between transfers** (LCD_CS high). R34 keeps the panel deselected during the up-to-350 ns change.
- **The card stays in SPI mode** for both hosts, so it needs no power cycle when it changes hands. DAT1 and DAT2
  have pull-ups.

Rejected: the TECH PUBLIC TPTMUX1574RSVR (C56302543), which despite the name has a different pinout and no ~EN, and
a datasheet that contradicts itself. 74CBTLV3257-type switches (any maker): a single FET per channel with no charge
pump stops passing a high at about 2.3–2.5 V with a 3.3 V supply, against the ST7789's VIH of 2.31 V. Audio switches
(TS3A44159 and similar): tens to hundreds of pF. 74LVC157 / 257 muxes: one direction only, so no good for the card's
data line. Fallbacks with the same function: SN74CB3Q3257 (charge-pumped) or the TSSOP TMUX1574PWR (C2673443).

## The MCU and memory

**RP2354A** (C41378174): the RP2350A in QFN-60 with 2 MB of flash inside, two Cortex-M33 cores at 150 MHz, 520 KB
SRAM, 3 PIO blocks. The support parts follow Raspberry Pi's "Hardware design with RP2350" (`docs/parts/rp2350/`), and
the chip's corner of the board (its footprint, the core regulator's parts and their copper) is copied from their
RPI-RP2350A-MINIMAL_R4-S1 board (MIT, `../../CREDITS.md`).

| Part | Job |
|---|---|
| L1 3.3 µH, Abracon AOTA-B201610S3R3-101-T | The core regulator's inductor: VREG_LX → L1 → 1V1. Raspberry Pi's part, made with a polarity dot and all the same way round on the reel: its dot must be on pin 1, 1V1. Don't swap it for another inductor (their guide) |
| C10, C11 4.7 µF; R15 33 Ω + C12 4.7 µF | Regulator input and output; VREG_AVDD's RC filter |
| 100 nF × 11 | One per power pin (C13–C23) |
| Y1 ABM8-272-T3, C24 / C25 15 pF, R11 1k | The 12 MHz crystal, exactly as the guide (it's tuned for this part) |
| R10 1k | BOOTSEL, on QSPI_SS (the button is on the USB tab) |
| R16 10k, C26 100 nF | RUN's pull-up and cap (the RESET button is on the USB tab) |

**PSRAM: U11, APS6404L-3SQR-SN** (AP Memory, 8 MB, SOP-8, C5333729), as on the Pimoroni Pico Plus 2. It shares the
QSPI lines with the internal flash (the RP2350 datasheet allows a second device on the RP2354), selected by
**GPIO8**, the QMI's chip select 1 (only GPIO0, 8, 19 or 47 can be: the SDK's `io_bank0.h`). R60 holds it
deselected until firmware sets GPIO8 up. R60 is 2.2k because GPIO8 comes out of reset with its pull-down on (36k
minimum, RP2350 datasheet), and the APS6404L wants CE# within 200 mV of VDD from power-up until 150 µs after VDD is
stable: 2.2k gives 3.11 V at worst (10k gave 2.58 V). 1.8k would give more margin but is an Extended part. Scope CE#
and CLK against VDD on a cold boot of the first board. At 3.3 V it's rated to 109 MHz. No firmware driver yet.

| GPIO | Use |
|---|---|
| 0, 1 | Debug UART (TP16, TP17) |
| 2–5 | The LCD on SPI0 through U8: SCK, MOSI, D/C (a plain output), CS |
| 6, 7 | SEL_SD (U9), SEL_LCD (U8) |
| 8 | PSRAM chip select |
| 9, 11 | The mic (PDM): CLK (PIO side-set), DATA |
| 10 | Free (the I²S mic's WS until 2026-12-15) |
| 12–17, 28 | The expansion socket J7 (28 is ADC2) |
| 18 | LED (D1) |
| 19–22 | The FM-1's bus: LCD_CS (via R6), CLK (R4), MOSI (R5), J12-2 replies (R3). Consecutive: the receiver reads CLK, MOSI and D/C with one `mov pins` (in_base = GPIO20). PIO0 is the receiver; PIO1 the reply sender and the CS watcher (GPIO22's function is PIO1) |
| 23 | Free |
| 24–27 | The card on SPI1 through U9: MISO, CS, CLK, MOSI |
| 29 | Card detect |

The firmware's copy of this map is `firmware/addon/src/pins.h`. The pins are chosen by where each signal goes: each
group leaves the side of U3 that faces its destination (the card's SPI1 on the right towards U9, the expansion lines
from the bottom-left corner towards J7, the mic's two on the left towards the mic). A Pico 2 build (for bring-up)
keeps the card on GPIO12–15 and card detect on GPIO8, because a Pico 2 has no GPIO24, 25 or 29 on its header.

## Power

3.3 V comes from J12 pin 7, through JP1 (a bridged solder jumper), FB1 and an ideal diode, Q3. Cut JP1 to feed TP4
from somewhere else.

**The ideal diode (Q3, Q4, R70, 2026-12-15),** below J2 in the head: the FM-1's 3.3 V reaches the board but nothing on
the board reaches J12-7, so the USB tab's supply can't try to power a switched-off FM-1. It's the tab's Q1 / Q2 again,
all Basic parts: Q3 (AO3401A) from FB1's output (3V3_FB, its drain) onto 3V3 (its source), its body diode pointing
FM-1 to board; Q4 (2N7002), its gate on 3V3_FB, pulls Q3's gate low whenever the FM-1's 3.3 V is there, so Q3 is
fully on (about 10 mV at 160 mA); without it R70 (100k) holds Q3 off and its body diode blocks the board's rail. A
Schottky would drop 0.3–0.45 V and leave the RP2350's USB below its 3.135 V. `sim/fm1_diode.sh` checks it in ngspice:
3.289 V at 160 mA from the FM-1, about 10 pA back into J12-7 with the FM-1 off before USB went in. **This first version latched**
(fixed by R71 and Q5, below; "Which way to power it"): switched off with USB in, the FM-1 is fed through Q3 (its transient check fails). The LCD's own 3.3 V (J3
pin 4) stays straight on J12-7.
The mic has its own bead and caps (FB2, C40, C41). There is no 5 V on the board.

**Budget (from the datasheets in `docs/parts/`, not measured):**

| Load | Current at 3.3 V | Source |
|---|---|---|
| RP2354 | about 16 mA running `hello_usb` at 150 MHz; allow 20–40 mA with both cores, PIO and DMA busy | RP2350 datasheet, table 1693 |
| PSRAM | 7 mA max reading or writing, 0.25 mA idle | APS6404L datasheet |
| Mic | 0.75 mA running (CLK 1.1–4.8 MHz), about 1 µA asleep (CLK stopped) | MSM261DDB019 datasheet |
| LED | about 1.3 mA when on | |
| Pull-ups, switches, inverter | under 1 mA | |
| The card | 30–100 mA, more while writing; the same as on an m-card | |

So the board adds about 25–50 mA to what an m-card draws, and up to about 160 mA in all with the card writing. **How
much J12-7 can supply is unknown.** Measure it before ordering (below); if it's short, cut JP1 and feed TP4 from an
LDO off the battery.

**Where J12-7's 3.3 V comes from** (no FM-1 schematic has been published; what's known, 2026-12-15):

- Most likely the AC7911's own I/O rail (IOVDD), from its internal linear regulator off the battery. The community
  wiki's teardown of two units (`DX7 MB V07`) finds no separate 3.3 V regulator: U12 (ACC3610S, with a 0.1 Ω sense
  resistor by the USB-C port) looks like the battery charger, the two power inductors fit the SoC's DC-DC and the
  speaker amp's boost, and U6 (SOT-23-6, marked `CHYu`) is unidentified
  ([fm1-dev wiki, Teardown](https://github.com/fm1-dev/wiki/blob/master/docs/Teardown.md)).
- JieLi's hardware design guide (`docs/soc-ac791n/_text/hardware-design-guide_20220212.txt`, IOVDD) has that rail
  from the internal LDO, able to power outside parts when their load is small: **about 100 mA**. The power-supply notes
  (`power-supply-notes_V1.0.txt`) rate the LDO itself at about 250 mA, and advise an external 3.3 V DC-DC for long
  running, for the heat. The datasheet's table gives IOVDD 2.1–3.5 V, tested at 200 mA.
- Its voltage: M-VAVE's firmware sets the I/O rail to 3.2 V by a reading of its code, 3.5 V by a probe of a running
  unit ([fm1-dev wiki, Clocks and Power](https://github.com/fm1-dev/wiki/blob/master/docs/Clocks-and-Power.md)).
  At 3.2 V the board's rail is about 3.18 V after FB1 and Q3: above the RP2354's USB minimum (3.135 V), not by much.
- That 100 mA or so is shared with what the FM-1 itself runs from IOVDD: the SoC's pins, the LCD, the 74HC595s,
  perhaps the key LEDs, and an m-card, which works there, writes included. This board adds 25–50 mA to that. It may
  fit; it's the design's biggest unknown.
- Near empty, an internal linear regulator can't hold 3.2 V once the battery itself falls towards it. The PSRAM and the
  card run down to about 2.7–3.0 V, but the RP2354's VREG_AVDD (and USB_OTP_VDD, and VREG_VIN here, since it shares the
  3V3 rail) needs **3.135 V minimum, USB or not** (RP2350 datasheet, section 6.1.7: VREG_AVDD 3.135–3.63 V; VREG_VIN may
  go down to 2.7 V only when it is a separate supply). So the RP2354 is the first thing to stop, and the board may stop
  before the FM-1 does if its 3.2 V sags.

**Battery life.** The FM-1 draws up to about **200 mA from its battery while playing** (measured at the battery with a
multimeter, 2026-12-15): about 10 hours on its 2,000 mAh cell. That includes the speaker amp, the DAC and the SoC's
core, which don't run from IOVDD, so it doesn't say how much of J12-7 is spare. A linear regulator draws from the
battery what it delivers, so this board's 25–50 mA comes out of the battery as 25–50 mA more: about 225–250 mA in
all, roughly 8–9 hours, less while the card writes.

**Checking J12-7's headroom** (before ordering, on a real FM-1): with an m-card in and the FM-1 writing to it (saving a
patch or a sample), scope J12-7 against GND at the FM-1 end: note the dips and their depth. Then add a resistive load
of about 60–80 mA (47–56 Ω, for what this board adds to an m-card) from J12-7 to GND while it writes again. If J12-7
stays above 3.135 V (the RP2354's minimum on VREG_AVDD, VREG_VIN here and USB_OTP_VDD, USB or not), there's headroom.
Judge it at the board's rail, C3 / C12, not J12-7: Q3 and FB1 take about 20 mV more, so J12-7 needs to be about 3.16 V.

## USB for programming

The **USB tab** snaps off the panel. It has a USB-A plug made of the board's own edge (J4: four pads on a 12 mm
tongue, no connector part), the BOOTSEL and RESET buttons, and the supply for programming. A 10-way 0.5 mm flat cable
from the tab's J5 to the board's J6 connects it again, so the board can be programmed and debugged while it's in
the FM-1 and running. J6's pins: 1 GND, 2 3V3, 3 D−, 4 D+, 5 GND, 6 BOOTSEL, 7 RUN, 8 SWCLK, 9 SWDIO, 10 Q4_G (not ground: see the latch fix below; use pins 1 and 5 for ground).

**The cable:** a straight 10-way 0.5 mm FFC with same-side contacts (type A), lying flat, contacts down at both
ends (both sockets are bottom-contact). J5 and J6 face each other in line and number their contacts from opposite
ends, so a flat cable joins J6's contact n to J5's contact 11 − n; J5 is wired by place for that (its pins: 1 Q4_G,
2 SWDIO, 3 SWCLK, 4 RUN, 5 BOOTSEL, 6 GND, 7 D+, 8 D−, 9 3V3, 10 GND; J5.1 is Q4_G, not ground; J5.6 and J5.10 are GND, as are J6.1 and J6.5), so each line meets itself. Don't use an
opposite-side (type B) cable, and don't twist it. (Until 2026-12-14 J5 was numbered like J6, which with a real cable
would have put 3V3 on SWDIO; the review caught it.) The tab also has SWD pads (TP20, TP21).

To program: hold BOOTSEL, tap RESET, copy the `.uf2` to the drive that appears.

- **The plug:** pads for VBUS, D−, D+ and GND at SparkFun's USB-A positions (`lib/usbplug.pretty`), VBUS and GND
  longer so they meet first. Not yet checked against a real socket. A USB-A socket expects a 2.0–2.4 mm thick plug;
  the board is 1.6 mm (JLCPCB's Economic assembly takes 0.8–1.6 mm only), so the tongue needs a 0.5 mm shim
  (plastic or Kapton) on its back. LeadFree HASL is fine for occasional use; ENIG if the contacts wear.
- **ESD:** U6, an SRV05-4 array on D+ and D−, by the pads. Its supply pin (5) is left open (2026-12-17, below: on VBUS
  it carried the RP2354's D+ pull-up onto VBUS); its TVS still clamps, at its breakdown rather than near the rail.
- **D+ and D−** go through R12, R13 on the main board: 22 Ω (Basic parts) where the design guide asks for 27 Ω, which only comes as an Extended part in 0402. USB full speed wants 28–44 Ω in all with the driver; check enumeration on the first board, and fit 27 Ω on the same pads if it's marginal.
- **5 V to 3.3 V:** U7, an XC6206P332MR-G (C5446, Basic), 200 mA, fed from VBUS through D5 (a B5819W Schottky: VBUS
  as Q2 senses it can't be held up from the board's side, below). Enough because USB only powers the board for
  programming and debugging: the RP2354 draws 20–40 mA then. R73 (2.2k) on U7's output lets Q5's gate discharge.
- **Not back-feeding the FM-1:** U7's output joins the board's 3.3 V through an ideal diode, Q1 (AO3401A) switched by
  Q2 (2N7002) from VBUS. With USB in, Q1 is fully on (about 1 mV lost); without it, R17 holds Q1 off and its body
  diode blocks the FM-1's 3.3 V from the regulator. `sim/usb_power.sh` checks it in ngspice. A Schottky instead would
  drop 0.3–0.45 V and leave the RP2350's USB below its 3.135 V minimum; Q2's gate straight from VBUS (not a divider)
  keeps Q1 on with a 2.5 V-threshold 2N7002 at 4.75 V USB.

**Which way to power it while programming** (JP1 bridged, as built). Q1 keeps the FM-1's 3.3 V out of U7; Q3 (see
"Power") keeps U7's out of the FM-1.

| Setup | What happens | OK? |
|---|---|---|
| Board out of the FM-1 (J2's cable unplugged), USB in | U7 powers the board alone (20–40 mA, up to about 160 mA with a card writing) | Yes: the way to flash it |
| Board in the FM-1, FM-1 **on**, USB in | Q5 holds Q3 off (below), so U7 powers the board alone and the FM-1's 3.3 V only feeds J12-7's own loads, not the board | Yes |
| Board in the FM-1, FM-1 **off**, USB in | U7 powers the board alone; Q3 is held off whatever order things happened in, so nothing reaches J12-7 (simulated: ~13 µA, the model's leakage, where it was ~100 mA) | Yes |
| USB plugged in or pulled **while the FM-1 runs** | The rail hands over between the two supplies: in, 3.06 V for 0.2 ms; out, 2.54 V for about 5 ms (simulated, `sim/power_events.sh`). Probably no reset (below), so the flash, the PSRAM and the card see under 2.7 V for those ms | Works, but avoid it during a card write |
| Tab attached, no USB host, FM-1 on | U7 stays off (U6 pin 5 open, D5) and the board runs from the FM-1 | Yes |

**The Q3 / Q4 latch, and its fix (2026-12-15; found in review, and in issue #2).** A MOSFET conducts both ways once
on, and Q4's gate used to sense 3V3_FB, Q3's own drain, so with USB on the rail Q3 held itself on after the FM-1's
supply went and fed a switched-off FM-1 through J12-7. The fix makes the two supplies mutually exclusive: Q4's gate
now comes from 3V3_FB through R71 (10k), and the USB tab's Q5 (a 2N7002, its gate on U7's output, which nothing on
the board can drive) pulls it low through the cable's J6-10 / J5-1 (it was a ground; an old tab, or a ground clip there, keeps Q3 off) whenever the tab's 3.3 V is up.
Simulated over the 2N7002's 1.0-2.5 V threshold, the FM-1 at 3.2 and 3.3 V, fast and slow plugging: the FM-1 alone
gives the rail 3.18 / 3.28 V as before; USB gives 3.22 V. The cost: plugging the tab in or out *while the FM-1 runs*
dips the rail during the hand-over (numbers below). Every fix found with the parts already on the board had a flaw, and
this was the least (the others: a half-on 2.5 V state, a 50 mV drop that left VREG_AVDD marginal, an ideal-diode IC that
only blocks above 0.5-1 A).

**A dip doesn't reset the RP2354 (probably).** Earlier versions of this page said a dip below 3 V resets it. It
doesn't, as far as the datasheet goes: the RP2350's brown-out detector watches DVDD, the core's own 1.1 V, at 0.946 V
(section 7.6.2), and its power-on reset only re-arms once VREG_AVDD has fallen below 0.87-1.26 V (7.6.3). The core
regulator is specified down to a 2.7 V input but very likely holds DVDD well below that (not specified, not measured).
So in a dip to 2.5 V the chip probably runs on while its flash, the PSRAM and the card are under their 2.7 V minimum:
reads may come back wrong and a card write may fail. Hence R73 at 2.2k (below), which keeps the worst such dip to
about 5 ms; and don't plug or pull USB while a card is being written. The 500 ms watchdog catches a hang.

**Unplugging USB with the FM-1 on (issue #4; fixed on the board, simulated, not measured).** The checks above
drive VBUS to 0 V. A real unplug leaves it floating, and U7's output-to-input body diode plus Q1/Q2 can hold VBUS near
2.1 V, Q5 on and Q3 off, so the board runs from Q3's body diode at about 2.56 V (below the RP2350's VREG_VIN and VREG_AVDD
minimum). `sim/usb_unplug.sh` reproduces the issue's numbers (2.566 V, VBUS 2.132 V) for the board as built, over the
2N7002's threshold range, and checks the fix, now on the board: (1) a Schottky (D5, B5819W, C8598, SOD-123) in series from J4's VBUS to U7's input, so Q2's divider (R18 / R19) senses only
J4's own VBUS and nothing U7 or the board can push back through U7's body diode; C50 goes behind it, on U7's input;
(2) R73 from U7's output (TAB_3V3_USB) to GND, so Q5's gate has a way to discharge (before, it had none). The simulation
passes with both (rail 3.197 V at 490 ms in all 12 threshold cases) and fails without R73 in 9 of 12. R73 was 100k at
first; with C51 that held Q5 on for about 180 ms after the unplug, the rail at 2.54 V meanwhile. It is **2.2k** since
2026-12-17 (C25879, the same part as R60): about 5 ms, for 1.5 mA more from USB.

**R18 / R19 (issue #6):** 1k / 10k, not 10k / 100k (same ratio). With D5's saturation current raised from 3 µA to 20 µA in `sim/usb_unplug.sh`, the old divider let D5's reverse leakage hold Q2 on after an unplug: 8 of 12 cases stayed at 2.565 V. At 1k / 10k all 12 recover to 3.197 V, and the four USB power tests still pass. Cost: about 0.41 mA from a 5 V host. Still to do on a real board: a warm unplug, and a host powering down slowly with the cable attached.

**Every power event, simulated (`sim/power_events.sh`, 2026-12-17; generic FETs over the 2N7002's 1.0-2.5 V range, the
FM-1 at 3.2 and 3.3 V; the FM-1's and host's impedances assumed).** VREG_AVDD's worst case each time:

| Event | VREG_AVDD | Note |
|---|---|---|
| FM-1 on / off / off 20 ms and on | normal; falls to 0 V after off | 34 mA peak (22 uC) back into J12-7 at switch-off: the rail's caps, before Q3 opens. Harmless |
| USB in, FM-1 running | 3.06 V for 0.2 ms | 2.83 V for 0.7 ms if the card is writing |
| USB out while the card writes, FM-1 running | 2.47 V for 5 ms | SD_VDD 2.25 V: the write in hand may fail. If the RP2354 is writing, `sd_spi.c` waits 20 ms, inits the card again (the same card: its CID) and rewrites from the failed block, twice at most (issue #6; tests/test_sd.c and test_storage.c with a card that resets mid-write). R73 at 1k only halves the dip's length, not its depth |
| USB out, FM-1 running | 2.54 V for 5 ms (R73 2.2k) | probably no reset (above): flash, PSRAM and card under 2.7 V for those ms. With R73 at 100k it was 180 ms |
| USB in / out, FM-1 off | normal on USB; to 0 V after out | |
| Card in (FM-1 or USB) | 3.15 V | SD_VDD dips to 2.2 V while the card's own caps charge: storage.c waits STO_SETTLE_MS (100 ms) after the socket last read empty before sd_init |
| Card writing 100 mA on the FM-1 | 3.131 V (FM-1 at 3.2 V) | 4 mV **under** 3.135 V once VREG_AVDD's 216 µA is drawn through R15 (issue #6; it was 3.139 V without). 3.143 V with a 0.10 Ω source; at 3.3 V from the FM-1, ~0.1 V of margin. See below |
| Card writing 200 mA (stress) | 3.106 V for the whole burst | SD_VDD 2.67 V |
| Card pulled mid-write | no overshoot (max 3.27 V) | |
| FM-1 switched off while the card writes | the rail falls ~2.5 V/ms | the write in hand is lost (an m-card in the FM-1 loses it too); a recording keeps what it synced, up to 1 s before |

**Where the card-write drop goes** (3.2 V FM-1, 140 mA into J12-7 at 45 ms): the FM-1's assumed 0.15 Ω 35 mV (it carries the
FM-1's own load too), the cable 11 mV, FB1 7 mV, Q3 3 mV, R15 7 mV. The board's own share is 17 mV, and none of it is worth
much: R15 at 10 Ω gives 3.136 V, and R15 at 0 Ω only 3.139 V, since the rail itself sits at 3.139 V. So R15 stays at
the reference design's 33 Ω, and the margin rests on the FM-1's supply voltage and impedance: scope J12-7, C3, C12 and
J1.4 during real writes (issue #6). `sim/power_events.sh` judges VREG_AVDD's minimum during a write and reports this case
as KNOWN until then.

Open, for the bench: the FM-1's own source impedance (assumed 0.15 ohm and 0.08 ohm of cable) decides the card-write
margin, and what the RP2354 actually does between 2.7 V and its brown-out (`human_todo.md`, section 2).

**Booting with the tab on and no USB host (the same issue).** U6's pin 5 used to be on VBUS, and its steering diode carried
the RP2354's D+ pull-up (1.5 k from the rail, enabled by TinyUSB regardless of VBUS) onto the VBUS net: ~2.1 V on VBUS and the
rail stuck at ~2.56 V. **U6 pin 5 is now left open** (the TVS inside still clamps; it just clamps at its breakdown, about 6 V,
instead of near the rail). `sim/usb_boot_nohost.sh`: as built the rail is right in 1 of 12 threshold cases, with D5 and pin 5
on VBUS 1 of 12, with pin 5 behind D5 3 of 12, with pin 5 open 12 of 12 (3.194 V). Not measured on a board: scope C3, C12,
J4 VBUS and Q4_G for a second after the unplug, and at boot with no host (a current-limited dummy host); until then, program
with J2 disconnected, take the tab ribbon off with power off before using the FM-1, and avoid USB changes during card writes.

**U7's heat.** The XC6206 in SOT-23 is rated 250 mW for the IC alone (500 mW on a 40 × 40 mm test board; this tab is
far smaller). From 5 V it drops 1.7 V: 160 mA with a card writing is 0.27 W, over the IC-only figure, and its output
limit is Pd / (Vin − Vout). Expect it hot, or its current to fold back, if the card writes for long on USB power;
fine for flashing and the console (20–40 mA, 50–70 mW).

`sim/usb_power.sh` checks the regulator side (the rail on USB, no current back into U7 without it), and
`sim/fm1_diode.sh` the FM-1 side.

## The mic

**U5, MEMSensing MSM261DDB019** (C51928210, since 2026-12-15): a PDM MEMS mic, 66 dB(A) SNR, -26 dBFS, 120 dB SPL
acoustic overload, bottom port, 3.5 × 2.65 mm LGA-5 (`../../docs/parts/MSM261DDB019_datasheet.pdf`). It replaced the
TDK ICS-43432 (C574021, an I²S mic, 65 dBA SNR, `../../docs/parts/ICS-43432_datasheet.pdf`): $0.71 against $8.48, the
board's dearest part, for a mic as quiet (66 dB(A) SNR against 65); still Extended, still Economic assembly. L/R to GND (the left channel: DATA
changes after CLK falls, the RP2354 takes it as CLK rises). Its own supply as before: FB2 and C40 (1 µF) and C41
(100 nF) by its VDD, which covers the datasheet's 0.1 µF. R40 (100k) pulls DATA down: the datasheet asks for
nothing, and the line floats while CLK is high and whenever the mic sleeps. On A2 silicon a 100k pull-down can't
hold it at 0 then (erratum E9, above: the pin sits near 2.2 V against anything weaker than 8.2k), which doesn't
matter: the RP2354 only samples DATA while the mic drives it, at the end of CLK's low half.

**PDM, and the decoding** (`firmware/addon/src/pdm_rx.pio`, `pdm.c`). The RP2354 makes CLK at 64 × the FM-1's rate,
2.8235 MHz (PIO2 at 150 MHz / 26.5625, two instructions a CLK; the mic's standard mode is 1.1–4.8 MHz), and takes
one bit a CLK into a 32 KiB DMA ring. Core 0 turns 64 bits into a sample: a sinc⁴ filter by 16 (byte tables), a
96-tap low-pass by 4 (flat to 16 kHz, −6 dB at 20 kHz, 70 dB down from 24 kHz), and a 7 Hz DC block, about 15% of
core 0 while the mic runs. Full scale is the old 24-bit word's, so the FM-1's gain shift is unchanged. The mic
needs up to 20 ms after its supply comes up (its power-up time, 6–20 ms) and up to 20 ms to wake when CLK starts
(its wake-up time; a mode change is 10 ms at most), so the first 30 ms of samples after each start are thrown away; with CLK stopped (the PIO
off, CLK low: under 50 kHz) it sleeps, at 1 µA. The pins: CLK on GPIO9, DATA on GPIO11; GPIO10 (the old WS) is free.

It sits by the card socket and hears through the case's bottom wall:

1. a 0.5 mm hole through the board under the mic's 0.325 mm port (the footprint's own), at the same place as the
   ICS-43432's: the MSM261DDB019 sits turned 180°, its port 1.04 mm from its end, on the old port;
2. a sealed sound channel in the printed tray, from the hole to the bottom wall: `../tray/sd-mic-tray.scad`,
   Optimist's tray with a tunnel cut through its 0.8 mm floor (an inlet under the hole at u 75.29, v 3.54, then a
   1.2 × 0.4 mm tunnel 0.2–0.6 mm above the tray's base, about 5.4 mm long, out of the floor's bottom end at v −1.9;
   the board goes in from above, not by sliding as on Optimist, since J6 and the widened neck would hit a right rail:
   its left edge under the left rail's lip, its right edge held by two gentle snap clips at v 0–16, short of J6; a
   pocket in the floor clears a hand-fitted C35);
3. a hole in the case's bottom wall where the tunnel comes out, beside the card slot (about 1 mm, at u 75.3);
4. a seal at each joint, or the mic hears the inside of the case and the speaker: a ring of thin double-sided tape
   (0.1 mm, with a 1 mm hole) between the board and the inlet, and a bead of non-hardening putty or silicone between
   the floor's end and the wall (a gap of about 0.2 mm, round the tunnel's mouth).

The path (the board's 1.6 mm hole and the tunnel, about 7 mm in all, closed at the mic) resonates at about
c / 4L ≈ 12 kHz: expect a treble peak there, which firmware can EQ out. Untested: print it and listen.

Inserting or ejecting the card will be loud. The speaker's position relative to the bottom wall hasn't been checked.

**A line-in** is on the expansion breakout as footprints only, not fitted (below, "The expansion port"). A proper
stereo line-in would take a codec: the likely route is an ES8311 (C962342) on the expansion pins as an add-on. The
PCM1821 ADC considered first had no stock; its symbol is kept in `../symbols/local/`.

## The expansion port

J7 brings out spare GPIOs on a 10-way 0.5 mm socket: 1 GND, 2 3V3, 3 GPIO28/ADC2, 4 GPIO17, 5 GPIO16, 6 GPIO15,
7 GPIO14, 8 GPIO13, 9 GPIO12, 10 GND (in the order the lines leave U3, so none crosses another). GPIO12 / 13 and
16 / 17 can be UART0 or I²C0, GPIO14 / 15 I²C1 or UART0, GPIO12–15 also SPI1; GPIO28 is ADC2 or UART0's TX. Enough
for a line-in ADC (I²S on any four) and MIDI in and out, as an add-on.

The **expansion breakout** snaps off the panel: J8, the same socket, takes a cable from J7, and J9 brings the pins out
on 2.54 mm holes in J7's order, labelled. The cable is the same kind as the USB tab's (straight, type A, lying flat):
J7 and J8 face each other and number from opposite ends, so J8 is wired by place, its contact m meeting J7's 11 − m.
A fold that turns the cable over needs a type B cable instead. J9 isn't assembled: solder a header or wires. Its pin
labels and the "EXP" name are on the breakout's back, mirrored, where the header's pins are soldered.

**A line-in, jack not fitted** (2026-12-15): the breakout has a mono line-in on GPIO28 / ADC2. Its five passives are
assembled (Basic parts, under a cent each; lift them off to use GPIO28 for something else); the jack, J10, isn't (out of
the BOM and the placement file, as J9): solder one on for a line-in.

| Part | What | LCSC |
|---|---|---|
| J10 | 3.5 mm TRS jack, SMD, its opening at the breakout's top edge: 1 sleeve (GND), 2 ring, 3 tip. **Not fitted** | HC-PJ-313D-B-SMT, C7501802 (order it yourself) |
| R80, R81 10k | Mix the tip and the ring to mono | C25744 |
| C80 1 µF | Couples the mix onto ADC2 (with R82 / R83: a 3.2 Hz high-pass) | C52923 |
| R82, R83 100k | Bias ADC2 at 1.65 V, half of 3.3 V | C25741 |

Line level (up to about 2 V peak to peak) swings round 1.65 V within the ADC's 0–3.3 V. The RP2350's ADC gives about
9 effective bits at up to 500 ksps: a lo-fi line-in, good for sampling, not hi-fi. R82 / R83 also bias J9's A2 (and
GPIO28) at 1.65 V through 50k, and C80 hangs off it: to use GPIO28 as anything else, lift R82, R83 and C80. No firmware
reads the line-in yet.

## Firmware

| | |
|---|---|
| RP2354 | `firmware/addon/` (its README): m-card mode, the knock (a 1 s lease) and the ops, the mic, display mode, the switches (changed between transfers only), a watchdog, a debug console on USB and UART (its switch keys are a build option); the card on the RP2354's side (our own SPI-mode driver and FatFs R0.15, or a USB drive, off by default: one owner at a time), the PSRAM on QMI window 1 (75 MHz, 8 MB at 0x11000000) |
| FM-1 side | `firmware/common/`: the protocol (`fmx_proto.h`) and a client for FM-1 firmware (`fmx_client.c`), with an example |

The card is handed back only when the RP2354 has let go of it: a multi-block transfer ended at a block boundary, the
drive's queued write finished, FatFs unmounted or the USB host told "medium not present", the card idle with CRC
checking off (as the FM-1 found it), SPI1's pins released. U9 moves after that, at the next gap in LCD_CS; until then
`FMX_OP_ID`'s state keeps `FMX_ST_CARD` set, and the FM-1 waits for it to clear (`fmx_card_wait`) before remounting.

Core 0 runs the bus loop, the mic and the console; core 1 runs the storage side and TinyUSB, so the card's waits (an
init of up to 1 s, a 250 ms busy) never hold up the protocol or the lease. USB has the console (CDC), the drive (MSC)
and picotool's reset interface.

**The card's files and the PSRAM** (FMX_OP_FS, F9h, and FMX_OP_MEM_WRITE, FBh). With the card on the RP2354's side and
FatFs owning it, FM-1 firmware can ask the RP2354 to list a directory, load a file into the PSRAM, save PSRAM to a file,
record the mic to a WAV, and edit (trim) a WAV that's in PSRAM, then read the PSRAM back over the LCD bus (256 bytes a
read, 128 a write). Op numbers are nearly gone, so FMX_OP_FS is one op with a fixed 52-byte sub-command block (paths are
32-byte NUL-padded fields). The work runs on core 1 a chunk (4 KiB) at a time and never holds up the bus; the FM-1 polls a
status reply until the job is done. One job at a time; a command that can't be taken is refused at once with an error
code. A recording goes through a ring in PSRAM (SRAM without it: 2.97 s / 0.74 s of slack for the card's latency). The
hand-back (FMX_OP_CARD 0, a new knock, the lease running out, a card pulled) ends the job first: a recording is finished
with its WAV header written, a LOAD or SAVE stops at a chunk, files are closed, then FatFs unmounts and U9 goes back as
before. The PSRAM's contents stay through a hand-back (FM-1 firmware frees them with FMX_FS_RESET at its start).

Not written yet: S/PDIF out on GPIO19, DMA for the card's blocks, WAV edits beyond trim (gain, fade, reverse: numbers
reserved), and anything measured on a real board (the storage jobs, the recorder's ring and the 261-byte reply are
host tested only).

## Board layout

The panel is 47.4 × 78.2 mm, three boards joined by mouse bites:

- **The main board**, on Optimist v7's outline (78.2 × 25.4 mm body to the right of the battery, a head under the
  FM-1's jacks, a seat round the cover's pole), widened 6 mm on the right at the neck and head. The widening is
  **estimated from a photo** of an installed Optimist board (`NECK_W` in `layout_pcb.py`): measure it on a real FM-1.
- **The USB tab**, beside the body's right edge, its tongue pointing down, joined to the body by two bridges.
- **The expansion breakout** (14 × 30 mm), above the tab (2 mm clear of it), right of the neck, joined to the neck by
  two bridges along its 30 mm side. Until 2026-12-15 it was also joined to the tab's top edge; a part held on two
  sides breaks at two angles, so each snap-off board now hangs on one straight row of bridges. Check after assembly
  that J8 (0.5 mm pitch) came out well: the breakout is now held on one side only.

The mouse-bite holes (0.5 mm, 0.8 mm pitch, on 3 mm bridges) sit on the main board's side of each joint, so its edge
breaks clean and the rough stubs stay on the snap-off boards. If the neck turns out to be a tight fit, sand its two
break points flush.

- **Four layers, 1.6 mm:** signals on top and bottom, GND on In1, 3V3 on In2 (JLCPCB's standard stackup). All parts
  on the top; only test pads, JP1 and C35 (a spare bypass at J1.4, not fitted) on the bottom. Its 100 nF 0603 comes
  fitted on the expansion breakout as C36, connected to nothing, for moving across by hand if it's wanted. The snap-off boards have planes of their own nets (2026-12-17),
  0.5 mm inside their edges and clear of the bridges: the USB tab TAB_GND on In1 and In2, the breakout BRK_GND on In1
  and BRK_3V3 on In2.
- **Fixed places:** J1 (the card) at Optimist v7's position, its opening on the bottom wall; J2 and J3 at the same x,
  13.96 mm apart, so the cable from J12 runs straight over J3 (a flat cable can't bend sideways). J3's opening is
  flush with the top edge, against the back of the jacks, as on m-card (built): the LCD's flex is bonded to the panel
  and only just reaches, so J3 sits as high as it can (Optimist v6, built, had it 0.16 mm lower; v7, never built,
  0.76 mm lower); U8 in the widened
  head beside them; the mic left of the card by the bottom wall; the crystal below XIN / XOUT.
- **The RP2354's corner** (the QFN with its thermal vias, L1, C10–C12, R15 and their copper) is copied from Raspberry
  Pi's board and locked. A fixed 1V1 ring on the bottom joins their four 1V1 vias under the chip.
- **Decoupling caps** sit just outside their pins, each with locked copper: a short track to its pin, and a via to
  the plane by each pad (`DECAP` in `layout_pcb.py`). Freerouting only knows nets, so without this it would join a
  cap and its pin through the planes, each with its own via.
- **Vias** 0.3 mm hole, 0.45 mm pad: JLCPCB's smallest at the standard price. Raspberry Pi's 18 vias keep their
  0.6 mm pads, drilled 0.3 mm (theirs are 0.25, which costs extra). **Test pads** 0.8 mm (our own footprint), the
  tab's SWD pads 1.0 mm.
- **Rules:** 0.127 mm clearance, 0.15 mm tracks (0.1 mm minimum), 0.3 mm from the board edge; 0.3 mm tracks for the
  Power netclass (GND, 3V3, 1V1, the FM-1's 3.3 V through 3V3_FB, SD_VDD, the tab's supplies). KiCad's DRC reads them
  from the `.kicad_pro`; Freerouting from the `.dsn`.

**Routing.** The board was generated by `layout_pcb.py place` and is now hand-edited, so don't rerun `place` or plain
`pcb.sh`. Route by hand, or with `../tools/pcb.sh hardware/sd-mic-board route`, which runs Freerouting on the board
as saved. The `.dsn` for Freerouting must come from `layout_pcb.py dsn`, not KiCad's own Specctra export, which
leaves out what this board needs: In1 / In2 as power layers (vias only, no tracks), keep-outs under the RP2354 and
over Raspberry Pi's copper, a band along every edge, a ring round the mic's sound hole. After routing, `finish` adds
the ground pours and stitching vias, and `prune_dangling.py` deletes copper that connects nothing.

DRC warnings that stay (13): narrow copper where Raspberry Pi's paired vias touch (same net, harmless), silkscreen
clipped by the board edge and by pads, and J10's and C35's footprints differing from the library's (their paste removed
on the board: neither is fitted).

## Ordering (JLCPCB)

`../tools/fab.sh hardware/sd-mic-board` writes `fab/`: the Gerber zip, `bom.csv` and `cpl.csv`, after its checks (the
schematic current, ERC, DRC on the board as saved, `board_checks.py`, and `gerber_hole_check.py` on the Gerbers
themselves: `README.md`, "Ordering"); a pre-push hook stops a push whose fab files are stale. Order 4 layers, 1.6 mm,
LeadFree HASL (OSP forces Standard assembly), Economic assembly, top side.

**Placement corrections.** JLCPCB places each part from LCSC's footprint, whose 0° can differ from KiCad's.
`fab.sh` compares the two pad by pad (`jlcpcb_tool`'s `jlc_cpl.py`) and turns 11 parts: Q1-Q5, U7, U10 by 180°, U6,
U8, U9, U11 by 270°. D5 needs no turn (its cathode on pad 1 in both; checked in JLCPCB's preview, 2026-12-17). `jlc_cpl_fix.json` adds what pads can't show: **L1 turned 180°**, because LCSC's footprint puts
its polarity dot at its pad 2 and Raspberry Pi needs the dot on 1V1. D1 (the LED) needs no turn: KiCad and LCSC
number its pads the other way round, which the tool pairs by pin name. Check both in JLCPCB's assembly preview.

**Parts (2026-12-15):** about $11.23 a board at 5 boards (D5 and R73, added since, are Basic parts of a cent or two); the PSRAM ($4.27), the TMUX1574s ($1.60 each) and the
RP2354A ($1.25) are most of it (the mic is $0.71; the ICS-43432 it replaced was $8.48). 10 Extended part types (about
$3 each in feeder fees, once per order): the RP2354A, the PSRAM, the mic, the
crystal, L1, the TMUX1574, the 74LVC1G04, the card socket and the two FPC socket types. Every 0402 passive is a
Basic part except 150 Ω (Preferred Extended). The 27 Ω USB resistors, the LED and the beads are 0603 (no Basic
0402). `python3 ../tools/jlcpcb_tool/jlc_lookup.py --cost bom.csv 5` prices it from the live catalogue and flags
short stock. Low stock to watch: J3's socket (C3446068) and the TMUX1574 (C2673120, 600; each board needs two).

Board price: JLCPCB's 4-layer prices step at 50 × 50 mm and 100 × 100 mm; the panel is between the two, so a small
order costs the same whatever its exact size.

## Compared with m-accelerator

jvitkauskas's m-accelerator (github.com/jvitkauskas/m-accelerator, D0.2) carries a Pimoroni Pico Plus 2 for the same
job. This board supports what his app notes ask for: the same four host lines after a handoff (J12-2 to -5),
S/PDIF back on PC7, 8 MB of PSRAM, the card and the LCD on separate SPI blocks, and the mic (on the board, where his
has a header). Differences: 2 MB of flash against 16 (he's fine with it); our RP2354 runs from J12-7 where his Pico
has its own USB supply; different GPIO numbers; and his U6, a gate that isolates his Pico from the FM-1's bus until
asked, which ours doesn't need because the RP2354 is always powered with the FM-1. The protocol and the
companion-program model are still to agree (`../../todo.md`).

## Open questions

1. How much current J12-7 can supply ("Power").
2. The neck's real width ("Board layout").
3. The FM-1's real LCD clock (reported as both about 12 MHz and 60 MHz). The addon doesn't depend on it: the knock
   and the ops go out at a slow clock the FM-1 sets for them (10 MHz or less), and the panel's own traffic is only
   garbled in the receiver. Still to check on the first board: the receiver's and the reply sender's margins at
   10 MHz through R3–R6 (the first driven reply bit comes up to 5 PIO cycles, 33 ns, after SCK falls, so each phase
   of the read clock needs 40 ns or more).
4. J12 pins 6, 8, 9: still unprobed.
5. The mic's sound channel (`../tray/sd-mic-tray.scad`): unprinted and untested.
6. The firmware's storage side, on the first board: the card at 12.5 MHz from the RP2354 through U9's B side
   (`SD_HZ_MAX`); the TF-01A's card-detect level; whether the FM-1's card driver takes the card back as the RP2354
   leaves it (idle, CRC off, no new init); the PSRAM's RXDELAY at 75 MHz and the 38h quad write in QPI mode (the
   datasheet lists 38h under SPI mode only; 02h is the fallback). Also: whether a 12.5 MHz card keeps up with a
   recording (88 KB/s plus FatFs's overhead) through a worst-case 250 ms busy (the ring is sized for it: 0.74 s in
   SRAM, 2.97 s in PSRAM); and whether core 0 copies a 256-byte MEM_READ reply out of the PSRAM within the 50 µs read
   delay (estimated at about 10 µs; a late reply is dropped and the FM-1 asks again).

## Licence

m-card is CC0. Optimist's hardware is GPL-3.0, and this board copies its footprints and outline, so the board's
hardware is GPL-3.0. Raspberry Pi's minimal-board parts are MIT. See `../../CREDITS.md`.

## Files

| File | |
|---|---|
| `netlist.py` | Parts and nets: edit this |
| `layout.py` | Where the parts go on the schematic sheet |
| `sd-mic-board.kicad_sch`, `nets.txt`, `bom.csv` | Generated by `../tools/make_schematic.py`: don't hand-edit |
| `layout_pcb.py` | The PCB: `place` (outline, parts, the copied corner, the decoupling copper), `dsn` (Freerouting's input from the board as saved), `finish` (routes in, pours, stitching). Usually run through `../tools/pcb.sh` |
| `sd-mic-board.kicad_pcb` | The board, hand-edited since placement |
| `jlc_cpl.json`, `jlc_cpl_fix.json` | Placement corrections for JLCPCB (by the tool, by hand) |
| `lib/` | Footprints: `rpi.pretty` (Raspberry Pi, MIT), `sdboard.pretty` (Optimist, GPL-3.0), `fmx.pretty` and `usbplug.pretty` (ours and EasyEDA's); `rpi_corner.json` (the copied regulator corner) |
| `sim/` | The two power paths in ngspice: the USB tab's (`usb_power.sh`) and the FM-1's ideal diode (`fm1_diode.sh`) |
| `../symbols/` | KiCad's symbols as copies (flattened where KiCad's `extends` another), and ours in `local/` |
