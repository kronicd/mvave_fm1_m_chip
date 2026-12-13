# Credits

Work by others that this repository uses or copies. The `refs/` README lists the community repositories that are
only read for reference.

## Raspberry Pi: RP2350A minimal design (RPI-RP2350A-MINIMAL_R4-S1)

The board's RP2354 corner is copied from Raspberry Pi's **RPI-RP2350A-MINIMAL_R4-S1** KiCad design
(https://datasheets.raspberrypi.com/rp2350/Minimal-KiCAD.zip, from "Hardware design with RP2350"). Copyright (c) Raspberry Pi Ltd, MIT licence
(`hardware/sd-mic-board/lib/rpi.pretty/LICENSE.txt`). What we took:

- the footprints in `hardware/sd-mic-board/lib/rpi.pretty/`: the QFN-60 with its thermal vias, the AOTA-B201610S
  inductor, and the 0402 capacitor and resistor footprints;
- the 3D models of those parts (`hardware/sd-mic-board/lib/rpi.3dshapes/`: the RP2350A, the inductor, the 0402
  capacitor and resistor), embedded in their board file, extracted and stored gzip-compressed (`.stpZ`);
- the core regulator's placement and copper (L1, the VREG_VIN, 1V1 and VREG_AVDD capacitors, the 33 ohm filter
  resistor, their tracks, vias and zones, and the zones under the chip), extracted into
  `hardware/sd-mic-board/lib/rpi_corner.json` and placed by `hardware/sd-mic-board/layout_pcb.py`.

Changes: our reference designators (U1 → U3, C6 → C10, C7 → C11, C9 → C12, R3 → R15). The copied vias keep
Raspberry Pi's 0.25 mm drill. Ours, not theirs: the 1V1 ring on the bottom under the chip that joins its four 1V1
vias (their board does that with copper running to their own decoupling caps, which aren't where ours are).

## 3D models from EasyEDA / LCSC

`hardware/sd-mic-board/lib/fmx.3dshapes/` and `lib/sdboard.3dshapes/`: the XUNPU FPC-05F-10PH15 (C2856816) and
FPC-0.5AS-10PWBH20 (C3446068) sockets, the ICS-43432 mic (C574021), the TF-01A card socket (C91145) and the
TMUX1574RSVR's UQFN-16 (C2673120), from LCSC's part library via easyeda2kicad (2026-12-13), stored gzip-compressed.
The UQFN-16 footprint itself (`lib/fmx.pretty/UQFN-16_1.8x2.6mm_P0.4mm`) is KiCad's, copied to carry that model.

## Optimist (w0ts)

https://github.com/w0ts/optimist, GPL-3.0. The board's outline, the card socket's and the J2 / J3 sockets' positions,
the tray's keep-outs, and the footprints in `hardware/sd-mic-board/lib/sdboard.pretty/` (the TF-01A card socket and
the two XUNPU 10-pin FPC sockets; their pads renamed, see that folder's README). The J12 pin map and the FM-1's case
measurements come from Optimist's hardware notes as well.

## m-card (jvitkauskas)

https://github.com/jvitkauskas/m-card, CC0-1.0: the original SD add-on and its J12 tap circuit.

## JLCPCB / EasyEDA: the ICS-43432 and J2 footprints

`hardware/sd-mic-board/lib/fmx.pretty/SENSOR-SMD_ICS-43432.kicad_mod` is EasyEDA's footprint for LCSC part C574021,
converted with easyeda2kicad (https://github.com/uPesy/easyeda2kicad.py). Its sound hole was made unplated. J2's,
`FPC-SMD_10P-P0.50_XUNPU_FPC-05F-10PH15.kicad_mod` (LCSC C2856816), came the same way; its tabs are renamed `MP`.
See that folder's README.
