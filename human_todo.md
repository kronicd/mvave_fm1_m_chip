# Before ordering the boards

Only the things that need you: hands, eyes, a real FM-1 or your JLCPCB / EasyEDA account. In order. The full list,
with the background for each, is in [`todo.md`](todo.md) (section 6a); this is the short version.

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
- [ ] **Fit in the FM-1:** the outline is Optimist v7's; check that the USB tongue on the right edge has room in the
      case and the tray.
- [ ] **Have a look over the layout:** the placement is automatic. Anything that looks wrong to you (a part where a
      finger, a cable or the case would hit it) is worth fixing now.
- [ ] **The mic's sound channel:** the mic hears through a 0.5 mm hole in the board; the tray needs a sealed channel
      from it to a hole in the case's bottom wall (`hardware/sd-mic-board/DESIGN.md`, "The mic"). Not designed yet:
      decide whether this order waits for it.

## 3. Make the files and order

- [ ] Check stock: `python3 hardware/tools/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5`. It flags any part
      short for the run, and any part Economic assembly can't place.
- [ ] **L1** (Abracon AOTA-B201610S3R3-101-T, C42411119) had 4 at JLCPCB on 2026-12-12. If it's still short: choose
      Global Sourcing for L1 in the BOM step, or consign a strip from Digi-Key, or order 4 boards. Don't swap it for
      another inductor (Raspberry Pi's design guide).
- [ ] Make the files:
      - JLCPCB directly: `hardware/tools/fab.sh hardware/sd-mic-board` (Gerber zip, `bom.csv`, `cpl.csv` in
        `hardware/sd-mic-board/fab/`).
      - Through EasyEDA Pro (the discount): `python3 hardware/tools/easyeda_pack.py hardware/sd-mic-board`, then in
        EasyEDA Pro File > Import > KiCad. It rebuilds the copper pours: check them, and run its DRC.
- [ ] Order settings: **4 layers, 1.6 mm, LeadFree HASL** (not OSP: it forces Standard assembly), green,
      **Economic** assembly, top side, 5 boards. If Economic is greyed out, change any setting and back.
- [ ] In the assembly preview, check each part's rotation, especially U3 (the RP2354), J1 (the card socket), J2 and
      J3 (the FPC sockets) and U5 (the mic).
- [ ] When the boards come: a 0.5 mm shim (plastic or Kapton) on the back of the USB tongue, for a snug fit in a
      socket.

## Optional, any time

- [ ] Bring-up on a Pico 2 wired to an FM-1 (`firmware/addon/README.md`, "Bring-up on a Pico 2"): the cheapest real
      test of the firmware, and it doesn't need the board.
