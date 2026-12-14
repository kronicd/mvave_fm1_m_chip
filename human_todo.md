# Before ordering the boards

Only the things that need you: hands, eyes, a real FM-1 or your JLCPCB account. In order. The longer work list is
[`todo.md`](todo.md).

## 1. Finish the board in KiCad

The board is placed (and hand-edited); it isn't routed yet. How to route it, and how not to export for
Freerouting, is in [`README.md`](README.md), "PCB".

- [ ] Route it: by hand, or `hardware/tools/pcb.sh hardware/sd-mic-board route` (Freerouting on the board as saved;
      lock any hand routes to keep first). Not plain `pcb.sh`: that rebuilds the board from scratch.
- [ ] Leave the locked copper alone (the decoupling caps' short tracks and vias, Raspberry Pi's regulator corner), or
      move it with its parts.
- [ ] DRC (Inspect > Design Rules Checker, with the schematic check): no errors and nothing unrouted. The warnings
      that stay are expected: narrow copper between Raspberry Pi's paired vias, silk on the bottom test pads.
- [ ] Commit the routed board.

## 2. Check it against the real thing

- [ ] **USB-A tongue:** print the top copper at 1:1 (or `hardware/tools/fab.sh` with `FORCE=1` and the Gerber viewer)
      and hold it against a real USB-A socket: the four pads should line up with the socket's contacts.
- [ ] **Fit in the FM-1:** the outline is Optimist v7's (the USB tab and the expansion breakout snap off before it
      goes in); check the board in the case and the tray.
- [ ] **The widened neck and head:** 6 mm wider than Optimist's on the right (`NECK_W` in `layout_pcb.py`), from
      the body's top up to the head, estimated from a photo of an installed Optimist board. Measure on a real FM-1,
      and check the board's underside clears the FM-1's parts there.
- [ ] **Power from J12-7:** measure what the FM-1's 3.3 V on J12 pin 7 can supply. The board may draw up to about
      160 mA with the card writing (`hardware/sd-mic-board/DESIGN.md`, "Power"). If it can't, cut JP1 and feed TP4
      from an LDO off the battery.
- [ ] **The mic's sound channel:** the mic hears through a 0.5 mm hole in the board; the tray carries it on to a hole
      in the case's bottom wall (`hardware/sd-mic-board/DESIGN.md`, "The mic"). Print `hardware/tray/sd-mic-tray.stl`
      (`openscad -o hardware/tray/sd-mic-tray.stl hardware/tray/sd-mic-tray.scad`) at 0.1 mm layers, check the
      tunnel is open (blow through it), and drill the wall where it comes out. Not needed before ordering.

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
- [ ] **J3** (XUNPU FPC-0.5AS-10PWBH20, C3446068): **20** at JLCPCB on 2026-12-14 (45 the day before): enough
      for 5 boards, but running out. Pre-order from 63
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
