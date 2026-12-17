# Before ordering the boards

Only the things that need you: hands, eyes, a real FM-1 or your JLCPCB account. In order. The longer work list is
[`todo.md`](todo.md).

## 1. Finish the board in KiCad

The board is placed (and hand-edited) and routed. How it was routed, and how not to export for Freerouting, is in
[`hardware/sd-mic-board/README.md`](hardware/sd-mic-board/README.md), "PCB".

- [x] Route it (2026-12-14: Freerouting, with RUN / GPIO16-18 under U3 redone after C16 moved to make room).
- [x] DRC with the schematic check: no errors, nothing unconnected; 12 expected warnings (narrow copper between
      Raspberry Pi's paired vias, silk, J10's footprint without paste: `hardware/sd-mic-board/README.md`).
- [x] Commit the routed board.
- [ ] Look it over in KiCad: the tracks under U3's bottom edge round C16, and USB D+ / D- (they shouldn't run
      along or under L1, the regulator's switching node; crossing it is fine).
- [x] **Fix the Q3 / Q4 ideal diode** (review and issue #2, 2026-12-15): it latched on and fed a switched-off FM-1
      through J12-7. Fixed with the USB tab's Q5 and R71 (DESIGN.md, "The Q3 / Q4 latch, and its fix");
      `sim/fm1_diode.sh` checks it. Plugging the tab in or out while the FM-1 runs dips the rail; it probably does not reset the RP2354 (DESIGN.md, sim/power_events.sh).
- [x] **Finish the routing in KiCad** (2026-12-16): the latch line, USB D- (the board side short beside D+; on the
      tongue from the finger's back), SD_VDD, and the last two vias off their pads. DRC: no errors, nothing
      unconnected, no parity issues, the 11 usual warnings; no vias in populated pads; USB D+ / D- within 1.7 mm of
      each other on all three sections; the RP corner's 114 locked items untouched. Fab files regenerated.
- [x] **USB unplug with the FM-1 on** (issue #4): D5 (Schottky, J4's VBUS to U7's input, net TAB_VBUS_IN with C50 and U7.3),
      R73 (U7's output to GND; 2.2k since 2026-12-17) and U6 pin 5 open, routed 2026-12-17. Simulated (`sim/usb_unplug.sh`,
      `sim/usb_boot_nohost.sh`, `sim/power_events.sh`); the bench check is in section 2.
- [x] **Reroute the widened supply runs** (issue #4, done 2026-12-17): `3V3_FB`, `SD_VDD` and `TAB_VBUS_IN` are now in the board's Power netclass
      (0.3 mm), and the narrow (0.15 mm) tracks on `3V3_FB`, `TAB_VBUS_IN`, `TAB_3V3_USB` and `TAB_GND` are deleted (the vias are
      kept as anchors): 24 ratsnest lines. `SD_VDD` was widened by hand to 0.28 mm with a 0.15 mm neck at J1's pads and kept.
      Then DRC and `hardware/tools/fab.sh`.
- [x] **R73 is 2.2k** (2026-12-17, `sim/power_events.sh`): USB pulled with the FM-1 running dips the rail for ~5 ms, was ~180 ms at 100k.
- [x] **Inner planes on the snap-off boards** (2026-12-17): TAB_GND on the tab's In1 and In2, BRK_GND / BRK_3V3 on the
      breakout's, clear of the bridges; the tab's ground pads on vias to them.
- [x] **J8.9's via** moved off the mask edge (2026-12-17; `board_checks.py` warns of any via within 0.06 mm of a placed pad).
- [x] **XOUT shortened** (2026-12-17): U3 pin 22 to R11 is 11.0 mm with 2 vias (was 25.6 mm); XTAL_OUT (Y1.3, C25, R11)
      6.3 mm, C25's GND on its own via. SD_VDD is 0.3 mm all the way into J1.4.
- [x] **C50 / C51 nearer U7** (2026-12-17): 2.5 mm and 1.6 mm of track from U7's pins (were 11.4 and 8.8 mm).
- [x] **A spare bypass place at J1.4** (issue #4): C35, an 0603 on the bottom under the card's supply track, ~3 mm from
      J1.4, **not fitted** (out of the BOM and the placement, no paste). If the J1.4 scope check (section 2) shows deep
      fast dips during card writes, solder a 100 nF 0603 there by hand: the spare is **C36**, fitted on the expansion
      breakout and connected to nothing (C14663); lift it off and move it.

## 2. Check it against the real thing

- [ ] **Power events** (`sim/power_events.sh` has the simulated numbers; these two are what it had to assume): scope C12
      while the card writes on the FM-1's power alone (simulated: 3.131 V at 100 mA, 4 mV **under** 3.135 V once
      VREG_AVDD's own 216 uA is counted, issue #6; all on an assumed FM-1 source impedance). If it reads under 3.135 V,
      a 0 ohm 0603 in FB1's place gains ~7 mV (FB1's DCR; same pads), and pull the USB tab while the FM-1 runs: does the RP2354 reset, or carry on (DESIGN.md,
      "A dip doesn't reset the RP2354 (probably)")? Scope C3, C12, J4 VBUS and Q4_G for a second after the unplug, and at
      boot with the tab attached and no host. Issue #6's two more: a **warm** unplug (the board warm, the tab on, the
      FM-1 running; D5's leakage rises with heat, the reason R18 / R19 went to 1k / 10k), and a host that **powers
      down slowly** with the cable still in. Each time, the rail should come back on the FM-1 (3.2 V or so at C3).
- [ ] **A card put in while it runs** (issue #3): the card's own supply now comes through R72 (2.2 ohm) with C30 as
      its reservoir; simulated, a 4.7 uF card dips the RP2354's rail ~0.2 V (it was ~0.9 V), but real cards differ.
      On the FM-1's power alone (USB tab off), card unmounted: scope C3 (the rail) and C12 (VREG_AVDD, the one with
      the least headroom: 3.135 V minimum), trigger on a falling edge, and insert several cards, at a full and a low
      battery. Record the minimum and how long it lasts, and watch for resets, display or audio glitches and PSRAM
      errors; check each card still initialises. If it's still too deep, more reservoir on SD_VDD (22 uF 0603,
      C59461) or a larger R72 (3.3 ohm leaves the card ~2.8 V writing) are the next steps.
- [ ] **Scope J1.4** as well as C3 and C12 when the card writes (issue #4): 2.2 ohm leaves 2.96 V at 100 mA and 2.74 V at
      200 mA before trace drops; C30 is ~15 mm of track from J1.4. Measure before changing R72.
- [ ] **USB-A tongue:** print the top copper at 1:1 (or `hardware/tools/fab.sh` with `FORCE=1` and the Gerber viewer)
      and hold it against a real USB-A socket: the four pads should line up with the socket's contacts.
- [ ] **Fit in the FM-1:** the outline is Optimist v7's (the USB tab and the expansion breakout snap off before it
      goes in); check the board in the case and the tray.
- [ ] **The widened neck and head:** 6 mm wider than Optimist's on the right (`NECK_W` in `layout_pcb.py`), from
      the body's top up to the head, estimated from a photo of an installed Optimist board. Measure on a real FM-1,
      and check the board's underside clears the FM-1's parts there.
- [ ] **Power from J12-7:** measure what the FM-1's 3.3 V on J12 pin 7 can supply. The board may draw up to about
      160 mA with the card writing (`hardware/sd-mic-board/DESIGN.md`, "Power", which has the procedure: scope
      J12-7 while an m-card writes, then again with about 60–80 mA of extra load). If it can't, cut JP1 and feed
      TP4 from an LDO off the battery.
- [ ] **The two FFC cables** (tab J5 to J6, breakout J8 to J7): buy straight 10-way 0.5 mm cables with same-side
      contacts (type A). Before plugging one in, check with a meter that J6 pin 2 (3V3) beeps to J5 pin 9 and J6
      pin 9 (SWDIO) to J5 pin 2.
- [ ] **The mic's sound channel:** the mic hears through a 0.5 mm hole in the board; the tray carries it on to a hole
      in the case's bottom wall (`hardware/sd-mic-board/DESIGN.md`, "The mic"). Print `hardware/tray/sd-mic-tray.stl`
      (`openscad -o hardware/tray/sd-mic-tray.stl hardware/tray/sd-mic-tray.scad`) at 0.1 mm layers, check the
      tunnel is open (blow through it), and drill the wall where it comes out. Not needed before ordering. The board
      no longer slides in (2026-12-17: J6 and the widened neck would hit the right rail): tilt it, push its left edge
      under the left rail's lip, and press the right side down past two gentle snap clips (0.5 mm hooks on 7 mm beams).
      Print a test first and check the clips click without forcing, and hold; PETG if PLA cracks. A pocket in the floor
      clears a hand-fitted C35. Issue #6's checks for the trial print: **regenerate the STL first** (the SCAD has the fix
      for its non-manifold edges, the STL in the repo doesn't yet), then the insertion path (with the left edge as a
      fixed pivot the collar clears by +0.04 mm at 7 degrees but hits at 9: the board has to slide a little as it
      tilts), the 0.30 mm gap along each beam, the hook overhang printing cleanly, the beams not cracking (pressing on
      the hook's inner edge shortens the beam to ~5 mm: ~2.4 % strain, not 1.2 %), and, with C35 fitted, that it
      clears the FM-1's mainboard through the 0.8 mm floor.

## 3. Make the files and order

- [ ] Check stock: `python3 hardware/tools/jlcpcb_tool/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5`. It flags any part
      short for the run, and any part Economic assembly can't place.
- [ ] **L1** (Abracon AOTA-B201610S3R3-101-T, C42411119): **74** at JLCPCB on 2026-12-15 (4 earlier that day,
      1,362 on 2026-12-14, 0 on 2026-12-13): it comes and goes. Recheck at order time. If it's short, in order:
      1. **Pre-order** it on its part page (minimum 31, $0.2849 each; a parts coupon may cover it). It goes into My
         Parts Lib and must arrive before the board order; allow a week or more.
      2. **Idle parts** (other customers' surplus, jlcpcb.com/help/article/instructions-for-reselling-idle-components):
         `jlc_lookup.py --code C42411119` shows any listings (none on 2026-12-13).
      3. Global Sourcing for L1 in the BOM step.
      4. Leave L1 off the assembly and hand-solder it (Digi-Key / Mouser), polarity dot to the silkscreen.
      Don't swap it for another inductor (Raspberry Pi's design guide).
- [ ] **J3** (XUNPU FPC-0.5AS-10PWBH20, C3446068): **out of stock** at JLCPCB on 2026-12-15 and again at issue #6's
      review (2026-12-17; L1 had 3 then). Issue #6's candidate: **C2911753** (HDGC 0.5K-AS-10PWB, 1,680 in stock then):
      all 12 pads within 0.004 mm of J3's at the same CPL position and 180 degrees, but its library numbers its pins
      the other way round. Before swapping, check on its datasheet (or a sample) that it is top contact like J3, that
      its cable opening faces the board's edge, and that it fits the head; then remap its pins and rerun fab.sh. Wait
      for it to come back, or pre-order it on its part page (minimum 63, about $0.14 each, into My Parts Lib; no
      extra fee, but it must arrive before the board order). A fallback if it stays out: XUNPU
      FPC-0.5AS-10PWCR-H20 (C19268197), the same family, top contact, 2.0 mm; its pads are numbered the other way
      round and sit about 0.2 mm off, so it needs J3 remapped and rerouted, and its opening checked against the
      board's edge.
- [ ] Make the files: `hardware/tools/fab.sh hardware/sd-mic-board` (Gerber zip, `bom.csv`, `cpl.csv` in
      `hardware/sd-mic-board/fab/`; it runs every check first). Commit them: the pre-push hook (`git config
      core.hooksPath .githooks` once per clone) refuses a push whose fab files are stale.
- [ ] Order settings: **4 layers, 1.6 mm, LeadFree HASL** (not OSP: it forces Standard assembly), green,
      **Economic** assembly, top side, 5 boards. If Economic is greyed out, change any setting and back.
- [ ] In the assembly preview, check each part's rotation, especially U3 (the RP2354), J1 (the card socket), J2 and
      J3 (the FPC sockets) and U5 (the mic: its pin 1 at the silkscreen's dot, the corner towards the bottom edge
      and J1, so its port sits over the board's hole). `fab.sh` already turns 12 parts for JLCPCB's footprints
      (`jlc_cpl.json`, and `jlc_cpl_fix.json` by hand): check those landed right, above all **L1: its white
      polarity dot at the 1V1 end, C11's side** (Raspberry Pi's regulator depends on it), **D1: its cathode
      mark on the GND side**, and **U6** (the SRV05-4 ESD array on the tab): `jlc_cpl.py` couldn't check its pin
      names, so check its pin 1 against the silkscreen. (D5, Q1 and Q5 checked in the preview on 2026-12-17.)
- [ ] When the boards come: a 0.5 mm shim (plastic or Kapton) on the back of the USB tongue, for a snug fit in a
      socket.
- [ ] On the first board: USB enumeration with the 22 Ω R12 / R13 (fit 27 Ω if it's marginal); scope the PSRAM's
      CE# and CLK against VDD on a cold boot (CE# within 200 mV of VDD, R60); with the FM-1 off and USB in, check
      J12-7 stays at 0 V (Q3, the ideal diode, DESIGN.md "Power"); the mic: console `m`, then scope 2.82 MHz on
      GPIO9 (U5's CLK) and DATA toggling on GPIO11, and `a` a few times while talking (the samples move; silence near 0).

## Optional, any time

- [ ] Bring-up on a Pico 2 wired to an FM-1 (`firmware/addon/build.sh pico2`; the pins are in
      `firmware/addon/src/pins.h`): the cheapest real test of the firmware, and it doesn't need the board.
