# Before ordering the boards

Only the things that need you: hands, eyes, a real FM-1 or your JLCPCB account. In order. The full list,
with the background for each, is in [`todo.md`](todo.md) (section 6a); this is the short version.

## 0. The switching design's outline (2026-12-14)

- [ ] **Check the widened neck and head on a real FM-1.** `layout_pcb.py` widens them 6 mm to the right of Optimist's
      outline (NECK_W, from the body's top up to NECK_TOP), estimated from a photo of an installed Optimist board:
      only small SMD parts there, the battery connector more than 8 mm below, the head's top-right corner stepped back
      for the USB-C socket. Measure before ordering, and check the board's underside clears the FM-1's parts there.
- [ ] **Look over the PSRAM's placement before routing (2026-12-14).** U11 (APS6404L, SOP-8) sits just above U3's
      QSPI edge with C60 and R60 beside it; R6 (470 Ω, LCD_CS to GPIO19) went wherever the placer put it, and some
      parts round U3 moved. The board is placed, not routed: once it looks right, route with
      `PASSES=25 hardware/tools/pcb.sh hardware/sd-mic-board` (`switch_plan.md`, "PSRAM and the audio return").
      Also new since then: the 15 decoupling caps on U3, U8-U11 come with fixed copper (a short track to their pin, a
      via to the plane by each pad: `DECAP` in `layout_pcb.py`), and J7 moved 7 mm down, just above the card socket,
      to make room for them on U3's left side.

## 1. Finish the board in KiCad

Open `hardware/sd-mic-board/sd-mic-board.kicad_pcb`, run Inspect > Design Rules Checker, and fix:

- [ ] **RUN:** the track stops 0.6 mm short of U3 (the RP2354) pin 26. Join it.
- [ ] **SDIO_D3:** two short segments by U3 are 0.075 mm wide. Widen them to at least 0.1 mm.
- [ ] **The mic's VDD track:** 0.10 mm from U5's GND ring (rule 0.127). Nudge it away.
- [ ] **MIC_SCK:** 0.119 mm from U5's GND ring. Nudge it away.
- [ ] **J12_6** (bottom layer): 0.124 mm from JP1's pad 2. Nudge it away.
- [ ] Rerun DRC: no errors left. (The warnings are silk overlaps and the like; J4's unused SH pin in the schematic
      parity check is expected.) Save.

Don't run `hardware/tools/pcb.sh` after this: it rebuilds the board from scratch and loses the hand edits.

## 2. Check it against the real thing

- [ ] **USB-A tongue:** print the top copper at 1:1 (or `hardware/tools/fab.sh` with `FORCE=1` and the Gerber viewer)
      and hold it against a real USB-A socket: the four pads should line up with the socket's contacts.
- [ ] **Fit in the FM-1:** the outline is Optimist v7's (the USB tab and the expansion breakout snap off before it
      goes in); check the board in the case and the tray.
- [ ] **Have a look over the layout:** the placement is automatic. Anything that looks wrong to you (a part where a
      finger, a cable or the case would hit it) is worth fixing now.
- [ ] **The mic's sound channel:** the mic hears through a 0.5 mm hole in the board; the tray needs a sealed channel
      from it to a hole in the case's bottom wall (`hardware/sd-mic-board/DESIGN.md`, "The mic"). Not designed yet:
      decide whether this order waits for it.

## 3. Make the files and order

- [ ] Check stock: `python3 hardware/tools/jlcpcb_tool/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5`. It flags any part
      short for the run, and any part Economic assembly can't place.
- [ ] **L1** (Abracon AOTA-B201610S3R3-101-T, C42411119): back in stock, **1,362** at JLCPCB on 2026-12-14 ($0.2958;
      0 on 2026-12-13). Recheck at order time; it has run out before. If it's short again, in order:
      1. **Pre-order** it on its part page (minimum 31, $0.2849 each; a parts coupon may cover it). It goes into My
         Parts Lib and must arrive before the board order; allow a week or more.
      2. **Idle parts** (other customers' surplus, jlcpcb.com/help/article/instructions-for-reselling-idle-components):
         `jlc_lookup.py --code C42411119` shows any listings (none on 2026-12-13).
      3. Global Sourcing for L1 in the BOM step.
      4. Leave L1 off the assembly and hand-solder it (Digi-Key / Mouser), polarity dot to the silkscreen.
      Don't swap it for another inductor (Raspberry Pi's design guide).
- [ ] **J3** (XUNPU FPC-0.5AS-10PWBH20, C3446068) had 45 on 2026-12-13: enough, but could run out. Pre-order from 63
      ($0.1401 each) if it drops below what the run needs.
- [ ] Make the files: `hardware/tools/fab.sh hardware/sd-mic-board` (Gerber zip, `bom.csv`, `cpl.csv` in
      `hardware/sd-mic-board/fab/`).
- [ ] Order settings: **4 layers, 1.6 mm, LeadFree HASL** (not OSP: it forces Standard assembly), green,
      **Economic** assembly, top side, 5 boards. If Economic is greyed out, change any setting and back.
- [ ] In the assembly preview, check each part's rotation, especially U3 (the RP2354), J1 (the card socket), J2 and
      J3 (the FPC sockets) and U5 (the mic). `fab.sh` already turns 9 parts for JLCPCB's footprints
      (`jlc_cpl.json`, and `jlc_cpl_fix.json` by hand): check those landed right, above all **L1: its white
      polarity dot at the 1V1 end, C11's side** (Raspberry Pi's regulator depends on it), and **D1: its cathode
      mark on the GND side**.
- [ ] When the boards come: a 0.5 mm shim (plastic or Kapton) on the back of the USB tongue, for a snug fit in a
      socket.

## Optional, any time

- [ ] Bring-up on a Pico 2 wired to an FM-1 (`firmware/addon/README.md`, "Bring-up on a Pico 2"): the cheapest real
      test of the firmware, and it doesn't need the board.
