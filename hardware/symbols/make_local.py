"""Our own symbols, for parts KiCad's library doesn't have. Writes local/<name>.kicad_sym.

    python3 hardware/symbols/make_local.py

Pins are from the parts' datasheets in docs/parts/. Pin ends on the 2.54 mm grid.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "local")
F = "(effects (font (size 1.27 1.27)))"


def pin(kind, x, y, ang, name, number, hide=False):
    h = " (hide yes)" if hide else ""
    return (f'\t\t\t(pin {kind} line (at {x} {y} {ang}) (length 2.54){h} (name "{name}" {F}) '
            f'(number "{number}" {F}))')


def symbol(name, ref, value, desc, datasheet, half_w, half_h, pins, fp=""):
    """pins: (kind, side, slot, name, number, hidden). side L/R/T/B; slot counts from the top (L/R) or left (T/B)."""
    out = []
    for kind, side, slot, pname, number, hide in pins:
        if side == "L":
            out.append(pin(kind, -half_w - 2.54, half_h - 2.54 * (slot + 1), 0, pname, number, hide))
        elif side == "R":
            out.append(pin(kind, half_w + 2.54, half_h - 2.54 * (slot + 1), 180, pname, number, hide))
        elif side == "T":
            out.append(pin(kind, -half_w + 2.54 * (slot + 1), half_h + 2.54, 270, pname, number, hide))
        else:
            out.append(pin(kind, -half_w + 2.54 * (slot + 1), -half_h - 2.54, 90, pname, number, hide))
    body = "\n".join(out)
    return f'''(kicad_symbol_lib (version 20241209) (generator "make_local.py")
\t(symbol "{name}" (pin_names (offset 1.016)) (exclude_from_sim no) (in_bom yes) (on_board yes)
\t\t(property "Reference" "{ref}" (at {-half_w} {half_h + 1.27} 0) (effects (font (size 1.27 1.27)) (justify left)))
\t\t(property "Value" "{value}" (at {-half_w} {-half_h - 1.27} 0) (effects (font (size 1.27 1.27)) (justify left)))
\t\t(property "Footprint" "{fp}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
\t\t(property "Datasheet" "{datasheet}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
\t\t(property "Description" "{desc}" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
\t\t(symbol "{name}_0_1"
\t\t\t(rectangle (start {-half_w} {half_h}) (end {half_w} {-half_h}) (stroke (width 0.254) (type default)) (fill (type background)))
\t\t)
\t\t(symbol "{name}_1_1"
{body}
\t\t)
\t)
)
'''


os.makedirs(OUT, exist_ok=True)

# TI PCM1821 / PCM1820 (pin compatible), WQFN-20 RTE + thermal pad. docs/parts/PCM182x_datasheet.pdf, table 6-1.
pcm = [
    ("input", "L", 0, "IN1P", "1", False), ("input", "L", 1, "IN1M", "2", False),
    ("input", "L", 3, "IN2P", "3", False), ("input", "L", 4, "IN2M", "4", False),
    ("input", "L", 6, "MSZ", "13", False), ("input", "L", 7, "FMT0", "19", False),
    ("input", "L", 8, "MD0", "12", False), ("input", "L", 9, "MD1", "11", False),
    ("output", "R", 0, "SDOUT", "6", False), ("input", "R", 1, "BCLK", "7", False),
    ("input", "R", 2, "FSYNC", "8", False),
    ("passive", "R", 4, "VREF", "18", False), ("power_out", "R", 5, "AREG", "17", False),
    ("power_out", "R", 6, "DREG", "14", False),
    ("power_in", "T", 0, "AVDD", "16", False), ("power_in", "T", 2, "IOVDD", "9", False),
    ("power_in", "B", 0, "VSS", "5", False), ("passive", "B", 0, "VSS", "10", True),
    ("passive", "B", 0, "VSS", "15", True), ("passive", "B", 0, "VSS", "20", True),
    ("passive", "B", 0, "VSS", "21", True),
]
open(os.path.join(OUT, "PCM1821.kicad_sym"), "w").write(symbol(
    "PCM1821", "U", "PCM1821", "Stereo audio ADC, pin-controlled, I2S/TDM, WQFN-20 (PCM1820 pin compatible)",
    "https://www.ti.com/lit/ds/symlink/pcm1820.pdf", 10.16, 15.24, pcm,
    ""))

# Same Sky SJ3-35063AG: 3.5 mm TRS, through hole, isolated ring switch (N-O). docs/parts/SJ3-3506x_datasheet.pdf.
jack = [
    ("passive", "R", 0, "T", "3", False), ("passive", "R", 1, "R", "2", False), ("passive", "R", 2, "S", "1", False),
    ("passive", "R", 4, "ISO", "5", False), ("passive", "R", 5, "ISO_SW", "6", False),
]
open(os.path.join(OUT, "AudioJack3_IsolatedSwitch.kicad_sym"), "w").write(symbol(
    "AudioJack3_IsolatedSwitch", "J", "SJ3-35063AG",
    "3.5 mm TRS jack with an isolated switch (ISO to ISO_SW; N-O per the datasheet)",
    "https://www.sameskydevices.com/product/resource/sj3-3506x.pdf", 5.08, 7.62, jack))
# Hong Cheng HC-PJ-313D-B-SMT (LCSC C7501802): 3.5 mm TRS, SMD, no switch; each contact on two pads. Its drawing's
# "电气性能" diagram (docs/parts/HC-PJ-313D-B-SMT_datasheet.pdf): 1 the sleeve (nearest the opening), 2 the ring, 3 the
# tip (at the back). For the breakout's line-in (not fitted: a footprint for those who want it).
pj313 = [("passive", "R", 0, "T", "3", False), ("passive", "R", 1, "R", "2", False), ("passive", "R", 2, "S", "1", False)]
open(os.path.join(OUT, "AudioJack3_PJ313D.kicad_sym"), "w").write(symbol(
    "AudioJack3_PJ313D", "J", "HC-PJ-313D-B-SMT", "3.5 mm TRS jack, SMD, no switch (1 S, 2 R, 3 T)",
    "https://www.lcsc.com/product-detail/C7501802.html", 5.08, 5.08, pj313, "fmx:AUDIO-TH_HC-PJ-313D-B-SMT"))
# MEMSensing MSM261DDB019 (LCSC C51928210): PDM MEMS mic, bottom port, 3.5 x 2.65 mm, 5 pads (pin 3, GND, is the ring
# round the sound port). docs/parts/MSM261DDB019_datasheet.pdf, page 10. LR low: data on CLK's falling edge.
mic = [
    ("input", "L", 0, "LR", "2", False),
    ("input", "R", 0, "CLK", "4", False), ("output", "R", 1, "DATA", "1", False),
    ("power_in", "T", 2, "VDD", "5", False), ("power_in", "B", 2, "GND", "3", False),
]
open(os.path.join(OUT, "MSM261DDB019.kicad_sym"), "w").write(symbol(
    "MSM261DDB019", "MK", "MSM261DDB019", "MEMSensing PDM MEMS microphone, 66 dB(A) SNR, 3.5 x 2.65 mm (LR to GND: data on CLK's falling edge)",
    "https://datasheet.lcsc.com/datasheet/pdf/00c1e78cae19c9f44682e898a84a6044.pdf?productCode=C51928210", 7.62, 5.08, mic,
    "fmx:MIC-LGA-5_3.5x2.65mm_MSM261DDB019"))
# USB-A plug made of the board's own edge pads (lib/usbplug.pretty/USB_A_Plug_PCB_Edge): KiCad's USB_A with its
# shield pin (SH) left out, as a PCB-edge plug has no shell. Pin names, numbers and types as KiCad's USB_A.
usb_edge = [
    ("power_in", "R", 0, "VBUS", "1", False), ("bidirectional", "R", 2, "D+", "3", False),
    ("bidirectional", "R", 3, "D-", "2", False), ("power_in", "B", 0, "GND", "4", False),
]
open(os.path.join(OUT, "USB_A_PCB_Edge.kicad_sym"), "w").write(symbol(
    "USB_A_PCB_Edge", "J", "USB_A_PCB_Edge", "USB-A plug as PCB edge pads: no shell, so no shield pin",
    "", 5.08, 5.08, usb_edge, "usbplug:USB_A_Plug_PCB_Edge"))
print("ok", os.listdir(OUT))
