`SENSOR-SMD_ICS-43432`: JLCPCB / EasyEDA's footprint for the ICS-43432 (LCSC C574021), converted by easyeda2kicad.
Checked against the datasheet's land pattern (figure 15): six 0.4 x 0.6 mm pads at 0.65 mm pitch, rows 2.15 mm apart,
pad 4 (GND) a ring (1.05 mm inside, 1.65 mm outside) round the sound hole, 1.275 mm from pads 3 and 5. Changed: the
0.5 mm sound hole made unplated (it was a plated hole with no net).

`FPC-SMD_10P-P0.50_XUNPU_FPC-05F-10PH15`: JLCPCB / EasyEDA's footprint for J2's socket (XUNPU FPC-05F-10PH15, LCSC
C2856816, 10-pin 0.5 mm, bottom contact, 1.5 mm tall), converted by easyeda2kicad. Contacts at the same places as
Optimist's FPC-05F-10PH20 footprint (pin 1 at x = -2.25, pitch 0.5, the same row), so J2 still sits under J3 contact
for contact. Changed: the two mounting tabs (pads 11, 12) are named `MP`, the schematic symbol's pin.

`TestPoint_Pad_D0.8mm`: KiCad's `TestPoint_Pad_D1.0mm` with a 0.8 mm pad (and its silk and courtyard to
match), for the board's test pads. KiCad's library stops at 1.0 mm.

`AUDIO-TH_HC-PJ-313D-B-SMT`: JLCPCB / EasyEDA's footprint for the HC-PJ-313D-B-SMT 3.5 mm jack (LCSC C7501802),
converted by easyeda2kicad: six SMD pads (each of the three contacts on two, on opposite sides of the body, 6.75 mm apart) and two
1.3 mm locating holes, as the datasheet's recommended layout. The plug's opening is at the footprint's -x end. Changed:
the two locating holes made unplated (they were plated holes with no net and no ring), and the 3D model's
path, to `${KIPRJMOD}/lib/fmx.3dshapes/`.
