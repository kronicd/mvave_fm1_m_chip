# Before ordering the boards

Only the things that need you: hands, eyes, a real FM-1 or your JLCPCB account. In order. The longer work list is
[`todo.md`](todo.md).

## 1. Finish the board in KiCad

The board is placed (and hand-edited) and routed. How it was routed, and how not to export for Freerouting, is in
[`hardware/sd-mic-board/README.md`](hardware/sd-mic-board/README.md), "PCB".

- [x] Route it (2026-12-14: Freerouting, with RUN / GPIO16-18 under U3 redone after C16 moved to make room).
- [x] DRC with the schematic check: no errors, nothing unconnected; 11 expected warnings (narrow copper between
      Raspberry Pi's paired vias, silk).
- [x] Commit the routed board.
- [ ] Look it over in KiCad: the tracks under U3's bottom edge round C16, and USB D+ / D- (they shouldn't run
      along or under L1, the regulator's switching node; crossing it is fine).
- [ ] **Fix the Q3 / Q4 ideal diode before ordering** (review, 2026-12-15): it latches on, so with the USB tab in, a
      switched-off FM-1 is fed through J12-7 (`sim/fm1_diode.sh`'s transient check fails: 3.29 V stays on J12-7).
      Q4 senses 3V3_FB, which Q3 itself holds up. DESIGN.md, "Which way to power it while programming", has the
      details and the workaround until then.
- [ ] **Finish the routing in KiCad** (2026-12-15). The schematic is final and the parts are placed; the board is
      committed with **4 connections still open** and 2 vias still in pads, all in crowded spots where KiCad's
      push-and-shove router does far better than a script. Everything else is done and DRC-clean (0 errors).

      **How to route in KiCad (first time):**
      1. Open `hardware/sd-mic-board/sd-mic-board.kicad_pcb` in KiCad's PCB Editor.
      2. Press `X` (Route Single Track). In the top toolbar's track-width box choose 0.15 mm (the board's own;
         SD_VDD can be 0.3). Check **Route > Interactive Router Settings**: mode **Shove**.
      3. Click a pad's ratsnest end (the thin white line marks an open connection), move toward the other end and
         click to place corners; the router shoves other tracks aside as you go (Ctrl to drag a segment). Press `V`
         while routing to drop a via and change layer. `Backspace` undoes the last segment, `Esc` stops.
      4. To move an existing track out of the way first: select it and press `D` (drag, with shoving).
      5. **Inspect > Design Rules Checker** after each one, and Ctrl+S. The Raspberry Pi corner's copper under U3 is
         locked on purpose: leave it alone (README, "Changing the PCB").

      **The open connections** (the ratsnest shows them):
      - [ ] **Q4_G, the latch line:** from J6 pin 10's via at (52.52, 78.55) up to Q4 / R71 at about (52.7, 56.3).
            The cable's signal: J6-10 carries Q4's gate from the USB tab's Q5. It's boxed in at J6 by USB D-'s old
            path and the bus of RP2354 lines that runs up x 51-56; route it after D- (below) has freed J6's corner.
            A slow DC line: any route, any length, vias fine.
      - [ ] **USB D- on the board side (USB_DM_PAD):** J6 pin 3 (51.79, 82.05) to R13 (50.4, 77.49). It used to take a
            21 mm, 6-via detour (now ripped up); route it short, next to D+ (J6 pin 4 -> R12: 7 mm, 2 vias) and on
            the same layers, so the pair matches. The RUN track just right of J6's pins (x ~52.9) is in the way:
            shove or re-route it (a slow line).
      - [ ] **USB D- on the tab's tongue (TAB_DM):** J4 pin 2's finger (69.76, 98.5) to U6 pin 3 (66.09, 90.5). Its
            old route ran across the front of the D+ finger, where a socket's contacts rub (issue #2); it's ripped up.
            Leave the finger from its **back** (the top end, y 94.5), never along the front. D+ (J4 pin 3 -> U6 pin
            1) crosses it, so one of them needs a via pair; shove the tab's VBUS / 3.3 V power tracks there aside.
      - [ ] **SD_VDD, the card's supply:** J1 pin 4 (44.52, 97.6) to R72 / C30 at (54.6, 106.1). Under the card
            socket on B.Cu is easiest (J1 is on the top). 0.3 mm if it fits.

      **Two vias still in pads** (solder wicks down an open via: issue #2; 12 of its 13 are moved, J5.4 is left, and
      Q1.3 is a new one from this rework): move each just off its pad, joined by a short track.
      - [ ] **J5 pin 4** (the tab's RUN, via at 66.14, 80.05), inside the cable socket's fan-out.
      - [ ] **Q1 pin 3** (TAB_3V3_USB, via at 68.73, 79.2).

      **When all are routed:** DRC (no errors, nothing unconnected, no parity issues; the 11 usual warnings), then
      `hardware/tools/fab.sh hardware/sd-mic-board`. And the two items below that weren't done: XOUT (U3 pin 22 to
      R11) is 25.6 mm, it could be ~6 (optional, it works); C50 / C51 nearer U7 (optional).

## 2. Check it against the real thing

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
      tunnel is open (blow through it), and drill the wall where it comes out. Not needed before ordering.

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
- [ ] **J3** (XUNPU FPC-0.5AS-10PWBH20, C3446068): **out of stock** at JLCPCB on 2026-12-15 (20 on 2026-12-14). Wait
      for it to come back, or pre-order it on its part page (minimum 63, about $0.14 each, into My Parts Lib; no
      extra fee, but it must arrive before the board order). A fallback if it stays out: XUNPU
      FPC-0.5AS-10PWCR-H20 (C19268197), the same family, top contact, 2.0 mm; its pads are numbered the other way
      round and sit about 0.2 mm off, so it needs J3 remapped and rerouted, and its opening checked against the
      board's edge.
- [ ] Make the files: `hardware/tools/fab.sh hardware/sd-mic-board` (Gerber zip, `bom.csv`, `cpl.csv` in
      `hardware/sd-mic-board/fab/`).
- [ ] Order settings: **4 layers, 1.6 mm, LeadFree HASL** (not OSP: it forces Standard assembly), green,
      **Economic** assembly, top side, 5 boards. If Economic is greyed out, change any setting and back.
- [ ] In the assembly preview, check each part's rotation, especially U3 (the RP2354), J1 (the card socket), J2 and
      J3 (the FPC sockets) and U5 (the mic: its pin 1 at the silkscreen's dot, the corner towards the bottom edge
      and J1, so its port sits over the board's hole). `fab.sh` already turns 9 parts for JLCPCB's footprints
      (`jlc_cpl.json`, and `jlc_cpl_fix.json` by hand): check those landed right, above all **L1: its white
      polarity dot at the 1V1 end, C11's side** (Raspberry Pi's regulator depends on it), **D1: its cathode
      mark on the GND side**, and **U6** (the SRV05-4 ESD array on the tab): `jlc_cpl.py` couldn't check its pin
      names, so check its pin 1 against the silkscreen.
- [ ] When the boards come: a 0.5 mm shim (plastic or Kapton) on the back of the USB tongue, for a snug fit in a
      socket.
- [ ] On the first board: USB enumeration with the 22 Ω R12 / R13 (fit 27 Ω if it's marginal); scope the PSRAM's
      CE# and CLK against VDD on a cold boot (CE# within 200 mV of VDD, R60); with the FM-1 off and USB in, check
      J12-7 stays at 0 V (Q3, the ideal diode, DESIGN.md "Power"); the mic: console `m`, then scope 2.82 MHz on
      GPIO9 (U5's CLK) and DATA toggling on GPIO11, and `a` a few times while talking (the samples move; silence near 0).

## Optional, any time

- [ ] Bring-up on a Pico 2 wired to an FM-1 (`firmware/addon/README.md`, "Bring-up on a Pico 2"): the cheapest real
      test of the firmware, and it doesn't need the board.
