"""The SD + mic board's PCB: writes sd-mic-board.kicad_pcb with KiCad's own Python (pcbnew), from the schematic.

    hardware/tools/pcb.sh hardware/sd-mic-board        (place, autoroute with Freerouting, pour, DRC: from scratch)
    hardware/tools/pcb.sh hardware/sd-mic-board route  (autoroute the board as saved, hand edits kept)

or step by step, with KiCad's Python (KIPY below):

    $KIPY layout_pcb.py place     # outline, parts, nets, the regulator corner -> sd-mic-board.kicad_pcb, .dsn
    $KIPY layout_pcb.py dsn       # only the .dsn, from the board as saved (NOT KiCad's own Specctra export: it
                                  # leaves out the power layers and the keep-outs, write_dsn())
    (Freerouting: sd-mic-board.dsn -> sd-mic-board.ses)
    $KIPY layout_pcb.py finish    # import the routes, ground pours, stitching -> sd-mic-board.kicad_pcb

The parts and nets come from the schematic (kicad-cli's netlist export of sd-mic-board.kicad_sch, itself generated
from netlist.py), so the board and the schematic can't drift: `kicad-cli pcb drc --schematic-parity` checks it.

Where things go (DESIGN.md, "Board layout"): Optimist v7's outline (78.2 x 25.4 mm, right of the battery; GPL-3.0,
refs/w0ts_optimist/hardware/sd-board/make_board.py) in the FM-1 board's own millimetres, u from its left edge, v up
from its bottom edge, seen from the back; T() turns them into KiCad's page. The card socket at the bottom wall, the
mic beside it, the RP2354 above, J2 and J3 in the head under the jacks as Optimist's v6, the USB-A tongue out of the
right edge. Every part on the top: the only things on the bottom are copper test pads and the solder jumper.

The RP2354's corner with its core regulator (L1, C10, C11, C12, R15, their copper) is copied from Raspberry Pi's
RP2350A minimal board (MIT, lib/rpi_corner.json; CREDITS.md), as the RP2350 hardware design guide asks.
Every other part is placed by a simple search (place_free): the nearest free spot to the pads it connects to.
"""
import json
import math
import os
import re
import subprocess
import sys

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from netlist import BOARD_ONLY                   # noqa: E402  (parts that are copper only: J4's pads, J9's holes)
NAME = os.path.basename(HERE)
PCB = os.path.join(HERE, NAME + ".kicad_pcb")
APP = os.environ.get("KICAD", "/Applications/KiCad/KiCad.app")
if sys.platform == "linux" and not os.environ.get("KICAD"):     # (as netcheck.py: the distribution's KiCad)
    KICAD_FP = "/usr/share/kicad/footprints"
    CLI = "kicad-cli"
else:
    KICAD_FP = os.path.join(APP, "Contents/SharedSupport/footprints")
    CLI = os.path.join(APP, "Contents/MacOS/kicad-cli")
MM = pcbnew.FromMM


def T(u, v):
    # (case coordinates (u right, v up) to the KiCad sheet: the board in the A4 sheet's empty top left, clear of the
    # title block. Was 100 + u, 200 - v until 2026-12-13, which put it over the title block and the frame.)
    return u - 40.0, 110.0 - v


def U(x, y):
    return x + 40.0, 110.0 - y


# ---- the outline: Optimist v7's (sd-board/make_board.py, the same names), plus the USB-A tongue -------------------
BATTERY_R = 72.6 - 3.0
POLE = (75.0, 40.0)
COLLAR_R = (6.9 + 0.4) / 2 + 1.0
POLE_R = COLLAR_R + 0.3
TRAY_RAIL = 1.2
U0 = BATTERY_R + 0.6 + TRAY_RAIL                 # 71.4: the left edge
# TRIAL (uncommitted, 2026-12-13): Optimist's outline again, the snap-off tab where the USB tongue was
U1_ = 96.76                                      # the right edge
V0, V1 = -1.5, POLE[1]                           # the bottom edge, the body's top (the pole's centre)
COL_L, HEAD_BOT, HEAD_L, HEAD_TOP = 91.5, 51.5, 82.4, 76.7
KEEP_OUT, RIGHT_END = 2.0, 24.0                  # the tray's lips: parts 2 mm inside the left edge below V1, and the
                                                 # right edge below RIGHT_END (make_board.py's check)
# The snap-off USB tab (2026-12-13): right of the board across a 2 mm slot, joined by two 3 mm bridges with mouse
# bites. Its socket J5 faces the board's J6 across the slot. Its USB-A tongue (DESIGN.md, "USB for programming"):
# 12.0 mm wide, 12 mm long, 0.5 mm chamfers at the tip, out of the tab's BOTTOM edge since 2026-12-14 (it was out of
# its right edge, 36 mm right of the board in all: the panel is 47 x 78 mm now, was 61 x 78). The tab stays where it
# was up the board's edge: J6 above the tray's right lip (RIGHT_END), the tab's top below V1, where the neck widens.
SLOT_W, BRIDGE_W, MB_D, MB_PITCH = 2.0, 3.0, 0.5, 0.8
UT0 = U1_ + SLOT_W                               # the tab's left edge
UT1 = UT0 + 20.0                                 # its right edge (22 wide until 2026-12-14)
B1A, B2B = 18.0, 38.0                            # the tab's bottom and top (= the bridges' outer edges)
B1B, B2A = B1A + BRIDGE_W, B2B - BRIDGE_W        # the slot between the bridges
TAB_REFS = {"J4", "U6", "SW1", "SW2", "J5", "TP20", "TP21",
            "U7", "C50", "C51", "Q1", "Q2", "R17", "R18", "R19", "D5", "R73"}   # (the USB power path too, since 2026-12-13)
TONGUE_W, TONGUE_L, CHAMFER = 12.0, 12.0, 0.5
TONGUE_U = (UT0 + UT1) / 2                       # (its middle, across)
TIP = B1A - TONGUE_L                             # (its tip, v: 6, inside the board's own height)
TU0, TU1 = TONGUE_U - TONGUE_W / 2, TONGUE_U + TONGUE_W / 2

SEAT_END = math.degrees(math.acos((U0 - POLE[0]) / POLE_R))


def notch(a0, a1, n=24):
    """the seat round the pole's lower half, in (u, v), angle 0 = right, 90 = down"""
    return [(POLE[0] + POLE_R * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             POLE[1] - POLE_R * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


# The neck and the head widened to the right (2026-12-13): NECK_W more than Optimist's, from the body's top (V1) to
# NECK_TOP, where the head's right edge steps back to clear the FM-1's USB-C socket. ESTIMATED from a photo of an
# installed Optimist board (the body's 25.4 mm as the scale): small SMD parts only there, the battery connector more
# than 8 mm below V1. CHECK on a real FM-1 before ordering (human_todo.md).
NECK_W, NECK_TOP = 6.0, 72.0
# The expansion breakout (2026-12-14): a second snap-off board, above the USB tab (2 mm clear of it) and right of the
# neck, joined to the neck's right edge by two bridges along its 30 mm side. (It was also joined to the tab's top edge
# until 2026-12-15: a part held on two sides breaks at two angles.) J8 takes the cable from J7 (wired by place, see
# netlist.py), J9 is a 1 x 10 2.54 mm header's holes, labelled. Its own nets (BRK_*), as the tab's.
BK0, BK1 = U1_ + NECK_W + SLOT_W, UT1           # its left edge (2 mm clear of the widened neck) and right edge
BV0, BV1 = B2B + SLOT_W, B2B + SLOT_W + 30.0     # its bottom and top
BRK_REFS = {"J8", "J9"}
_HEAD = [(U1_, V1), (U1_ + NECK_W, V1), (U1_ + NECK_W, NECK_TOP), (U1_, NECK_TOP), (U1_, HEAD_TOP), (HEAD_L, HEAD_TOP),
         (HEAD_L, HEAD_BOT), (COL_L, HEAD_BOT), (COL_L, V1), *notch(0, SEAT_END)]
OUTLINE_UV = [(U0, V0), (U1_, V0), (U1_, B1A), (TU0, B1A), (TU0, TIP + CHAMFER), (TU0 + CHAMFER, TIP),
              (TU1 - CHAMFER, TIP), (TU1, TIP + CHAMFER), (TU1, B1A), (UT1, B1A), (UT1, B2B), (U1_, B2B), (U1_, BV0),
              (UT1, BV0), (UT1, BV1), (U1_ + NECK_W, BV1), *_HEAD[2:]]
# (along the tab's top to the main board, up its edge to the neck, out along the neck's and the breakout's bottom,
# up the breakout's right edge, then from its top-left over its top bridge to the neck. Since 2026-12-15 the breakout
# and the tab aren't joined: two bridges each way would break at different angles, so the breakout hangs on the
# neck's two bridges and the tab on the main board's)
SLOT_UV = [(U1_, B1B), (UT0, B1B), (UT0, B2A), (U1_, B2A)]   # (a cut-out: the gap between the bridges)
# the neck to the breakout: the slot between its two bridges
NECK_SLOT_UV = [(U1_ + NECK_W, BV0 + BRIDGE_W), (BK0, BV0 + BRIDGE_W), (BK0, BV1 - BRIDGE_W), (U1_ + NECK_W, BV1 - BRIDGE_W)]
CUTOUTS = (SLOT_UV, NECK_SLOT_UV)
MAIN_UV = [(U0, V0), (U1_, V0), *_HEAD]

# ---- fixed parts: (u, v, rotation in KiCad degrees) ----------------------------------------------------------------
CARD_C = (74.4 + U1_) / 2                       # Optimist v7's card position (CARD_L + 5.5), its opening on the wall
FIXED = {
    "J1": (CARD_C, -3.0 - 0.5 + 9.62 + 1.0, 0),  # (WALL_OUT - CARD_PROUD + 9.62 + DY, v7)
    # J2 and J3 on one line across, 13.96 mm apart (m-card's 13.81 and Optimist v6's 13.8, both built, are near it): a
    # flat cable can't bend sideways, so the cable into J2 runs straight over J3, and J2's contact n sits under J3's
    # contact n
    "J2": (88.0, 58.5, 180),                     # (bottom contact, turned, its opening to the top edge)
    "J3": (88.0, 72.46, 180),                    # (top contact, turned: its opening flush with the top edge, against
                                                 # the jacks' back, as m-card's (built): the LCD's bonded flex is tight.
                                                 # Was v7's 71.7, never built, until 2026-12-14; v6's was 72.3)
    "U3": (85.0, 24.0, 0),
    "J4": (TONGUE_U, TIP, 270),                  # (the footprint's origin is the tongue's tip; its tongue points +x,
                                                 # turned to point down, out of the tab's bottom edge)
    # the cable across the slot after the tab is snapped off: J6 on the board's right edge, J5 on the tab's left,
    # their openings facing (a short 10-way FFC, contact n to contact n)
    "J6": (U1_ - 3.6, (B1A + B2B) / 2, 90),      # (TRIAL: as close to the edge as its body allows)
    "J5": (UT0 + 5.5, (B1A + B2B) / 2, 270),
    # the expansion breakout: J8 (its opening to the breakout's left edge) and J9's header holes up its right side,
    # pin 1 at the top
    "J8": (BK0 + 3.9, BV0 + 6.5, 270),
    "J9": (BK1 - 2.5, BV1 - 2.5, 0),
    # the expansion socket in the lower left, its opening to the right, away from the battery (2026-12-14: it faced
    # the left edge until then). Its back against the tray's left lip (KEEP_OUT), just above the card socket: 7 mm
    # lower than it was, so the RP2354's left-side pins (1-11) have room for their decoupling caps
    "J7": (U0 + 4.1, 18.7, 90),
    # U8, the LCD switch, in the widened head beside J2 / J3 (2026-12-13): its FM-1 and panel sides a few mm long, and
    # it, its pull-ups and its cap out of the crowded body. (The lines through the neck are the same either way: the
    # FM-1's four down, and the RP2354's four LCD lines plus SEL_LCD up, or U8's four panel lines up.)
    "U8": (U1_ + NECK_W / 2, 64.0, 0),
    "U5": (75.29, 2.74, 180),                    # (the mic left of the card, by the bottom wall; its port hole through,
                                                 # at u 75.29, v 3.54: the tray's inlet. The MSM261DDB019, 2026-12-15,
                                                 # took the ICS-43432's place with its port on the same spot)
    # the crystal straight below XIN / XOUT (U3 pins 21, 22, 0.8 mm left of the chip's centre), so XIN is short
    "Y1": (84.4, 15.0, 0),
    # the buttons (TS-1088) on the tab
    "SW2": (UT1 - 6.0, B1A + 4.5, 0),
    "SW1": (UT1 - 6.0, B2B - 4.5, 0),
}
# Silkscreen labels on the snap-off boards, (text, u, v), 0.8 mm: the placer keeps parts off them. The buttons' names.
LABELS = [("BOOT", FIXED["SW1"][0], FIXED["SW1"][1] + 3.6), ("RESET", FIXED["SW2"][0], FIXED["SW2"][1] - 3.6)]
# The expansion breakout's header pin by pin (J7's pinout: netlist.py), and its name: on the BACK, mirrored (since
# 2026-12-15), where the header's pins are soldered: on the front the line-in jack's footprint (J10) needs the room.
BACK_LABELS = [(name, FIXED["J9"][0] - 3.0, FIXED["J9"][1] - 2.54 * k)
               for k, name in enumerate(("GND", "3V3", "A2", "17", "16", "15", "14", "13", "12", "GND"))]
BACK_LABELS += [("EXP", (BK0 + BK1) / 2 - 1.5, BV1 - 1.2)]


def label_box(s, u, v, size=0.8):
    w = len(s) * size * 0.8 + 0.3
    return (u - w / 2, v - size / 2 - 0.2, u + w / 2, v + size / 2 + 0.2)


# The parts that only connect to GND and 3V3 (or 1V1): which pad to sit by
ANCHOR = {"C13": "U3.1", "C14": "U3.11", "C15": "U3.20", "C16": "U3.30", "C17": "U3.38", "C18": "U3.44",
          "C19": "U3.45", "C20": "U3.53", "C21": "U3.6", "C22": "U3.23", "C23": "U3.39", "C3": "J1.4",
          "C30": "FB1.2", "C31": "FB1.2", "TP5": "J2.1",
          # the USB power path by the tongue (VBUS would otherwise pull it towards the middle of its pads)
          "U7": "J4.1", "C50": "J4.1", "C51": "J4.1", "Q1": "J5.2", "Q2": "J5.2", "R17": "J5.2", "R18": "J4.1",
          "R19": "J4.1", "U6": "J4.2",
          # U8's own parts beside it in the head: the decoupling cap on VDD, SEL's pull-down, the panel CS's pull-up
          "C34": "U8.14", "R35": "U8.15", "R34": "U8.2",
          # the PSRAM's cap on its VDD, its CS pull-up on CE#
          "C60": "U11.8", "R60": "U11.1",
          # the switches' and the inverter's caps on their VDD
          "C32": "U9.14", "C33": "U10.5"}
# Decoupling caps, pre-routed (2026-12-14): Freerouting only knows nets, so it would join a cap and its pin through
# the planes, each with its own via. Each cap here is placed just outside its pin, its supply pad towards it, and
# gets fixed copper: a short track from that pad to the pin, and a via to the plane by each of its pads (GND, and
# 3V3 where the pin's net is a plane). Locked, so the placer and Freerouting go round it.
DECAP = {c: p for c, p in ANCHOR.items() if c.startswith("C") and p.split(".")[0] in ("U3", "U8", "U9", "U10", "U11")}
DECAP_OUT = 1.6                                  # (where the search for a cap's spot starts: this far out from its pin)
BIG = {"/GND", "GND", "/3V3", "3V3"}             # (nets too spread out to place by)
BOTTOM = ("TP", "JP")                            # (copper only: on the bottom, the top stays the only assembled side)

# Four layers (2026-12-11, JLCPCB's Economic assembly takes 4): signals on the top and bottom, a GND plane on In1 and
# a 3V3 plane on In2, JLCPCB's standard stackup. Freerouting sees the inner layers as power layers, so it only drops
# vias into them and never routes a track there.
LAYERS = 4
PLANES = (("In1.Cu", "GND"), ("In2.Cu", "3V3"))  # (In2 for tracks too was tried, 2026-12-13: 32 unrouted, 12 h)
SOLID_PADS = {"U5": ("3",), "C10": ("2",), "C11": ("2",), "C12": ("2",), "U6": ("2",)}
EDGE_BAND = 0.3                                  # (Freerouting keeps no edge clearance of its own: a 0.3 mm band
                                                 # of keep-out along every edge, JLCPCB's and our DRC's minimum)
MIC_RING = 0.825 + 0.4                           # (the mic's GND ring, 1.625 mm across, plus room: Freerouting gets
                                                 # its custom pad shape slightly wrong and ran tracks 0.10 mm from it,
                                                 # and holds a track's centre, not its edge, off a keep-out)
V1V_RING = 2.1495                                # (the 1V1 ring under the RP2354: through Raspberry Pi's four
                                                 # 1V1 vias, each 2.1495 mm from the chip's centre on one side)
QFN_KEEPOUT = 2.9                                # (half the keep-out's side: inside the QFN's pads, which start
                                                 # 3.0 mm from its centre)
TRACK, CLEAR, VIA_D, VIA_DRILL = 0.15, 0.127, 0.45, 0.3  # (0.127 mm gap: inside JLCPCB's minimum, so tracks
                                                          # fit between the RP2354's 0.4 mm-pitch pins)
# Board rules, inside JLCPCB's standard process (0.127 mm track and gap, 0.3 mm edge, 0.3 mm hole at least).
# Vias 0.3 mm hole / 0.45 mm pad since 2026-12-14 (were 0.6 mm pads): JLCPCB's smallest via at the standard price
# (pad at least hole + 0.10, hole + 0.15 preferred); under 0.3 mm a hole is an extra-cost option for the whole order,
# so Raspberry Pi's 0.25 mm thermal and corner vias are drilled 0.3 here too (their 0.6 mm pads unchanged). Written into the .kicad_pro, which is where KiCad's DRC
# reads them, and into the .dsn for Freerouting through the board's net classes.
# min_track_width / min_connection 0.1: JLCPCB's multilayer boards take 0.09 mm tracks (0.1 recommended for yield),
# and Freerouting necks its 0.15 mm tracks down to about 0.11 where they enter the 0.4 mm-pitch QFN and 0.5 mm FPC
# pads. min_resolved_spokes 1: a single thermal spoke is enough for the small pads a track crowds.
RULES = {"min_clearance": 0.127, "min_track_width": 0.1, "min_copper_edge_clearance": 0.3,
         "min_through_hole_diameter": 0.3, "min_hole_clearance": 0.2, "min_via_diameter": 0.45,
         "min_via_annular_width": 0.075, "min_text_height": 0.6, "min_connection": 0.1, "min_resolved_spokes": 1}
POWER_NETS = ["GND", "3V3", "1V1", "3V3_FM1", "3V3_IN", "3V3_MIC", "VREG_AVDD", "VREG_LX",
              "TAB_VBUS", "TAB_3V3", "TAB_3V3_USB", "TAB_GND"]


# ---- the schematic's parts and nets --------------------------------------------------------------------------------
def schematic():
    out = "/tmp/%s.net" % NAME
    subprocess.run([CLI, "sch", "export", "netlist", "-o", out, os.path.join(HERE, NAME + ".kicad_sch")],
                   check=True, stderr=subprocess.DEVNULL)
    t = open(out).read()
    comps = {}
    for m in re.finditer(r'\(comp\s+\(ref "([^"]+)"\)\s+\(value "([^"]*)"\)\s+\(footprint "([^"]*)"\)(.*?)\(tstamps "([^"]+)"\)', t, re.S):
        lcsc = re.search(r'\(name "LCSC"\) "([^"]*)"', m.group(4))
        comps[m.group(1)] = dict(value=m.group(2), fp=m.group(3), uuid=m.group(5), lcsc=lcsc.group(1) if lcsc else "")
    nets = {}
    for m in re.finditer(r'\(net\s+\(code "\d+"\)\s+\(name "([^"]+)"\)(.*?)\n\t\t\)', t, re.S):
        nets[m.group(1)] = re.findall(r'\(ref "([^"]+)"\)\s+\(pin "([^"]+)"\)', m.group(2))
    return comps, nets


def load_fp(fpid):
    lib, name = fpid.split(":")
    local = os.path.join(HERE, "lib", lib + ".pretty")
    fp = pcbnew.FootprintLoad(local if os.path.isdir(local) else os.path.join(KICAD_FP, lib + ".pretty"), name)
    if fp is None:
        sys.exit(f"no footprint {fpid}")
    fp.SetFPID(pcbnew.LIB_ID(lib, name))
    return fp


# ---- geometry helpers ----------------------------------------------------------------------------------------------
def inside(p, poly):
    x, y = p
    c = False
    for (x1, y1), (x2, y2) in zip(poly, poly[1:] + poly[:1]):
        if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
            c = not c
    return c


def seg_dist(p, a, b):
    (px, py), (ax, ay), (bx, by) = p, a, b
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy or 1)))
    return math.hypot(px - ax - t * dx, py - ay - t * dy)


def in_board(box, margin=0.35, ref=None):
    """box = (u0, v0, u1, v1) inside the main board, or inside the USB tab for the tab's parts, margin from the edges"""
    u0, v0, u1, v1 = box
    if ref in TAB_REFS or ref in BRK_REFS:
        r = (UT0, B1A, UT1, B2B) if ref in TAB_REFS else (BK0, BV0, BK1, BV1)
        return r[0] + margin <= u0 and u1 <= r[2] - margin and r[1] + margin <= v0 and v1 <= r[3] - margin
    if u1 > U1_ - margin and v0 < V1:           # (the body; above it the widened neck goes further: the outline decides)
        return False
    if u0 < U0 + KEEP_OUT and v0 < V1:
        return False
    if u1 > U1_ - KEEP_OUT and v0 < RIGHT_END:
        return False
    pts = []
    n = max(2, int((u1 - u0) / 0.5) + 1), max(2, int((v1 - v0) / 0.5) + 1)
    for i in range(n[0]):
        u = u0 + (u1 - u0) * i / (n[0] - 1)
        pts += [(u, v0), (u, v1)]
    for j in range(n[1]):
        v = v0 + (v1 - v0) * j / (n[1] - 1)
        pts += [(u0, v), (u1, v)]
    poly = MAIN_UV
    for p in pts:
        if not inside(p, poly) or min(seg_dist(p, a, b) for a, b in zip(poly, poly[1:] + poly[:1])) < margin:
            return False
    return True


def box_uv(fp, grow=0.0):
    b = fp.GetBoundingBox(False, False)
    x0, y0, x1, y1 = (pcbnew.ToMM(b.GetX()), pcbnew.ToMM(b.GetY()), pcbnew.ToMM(b.GetRight()),
                      pcbnew.ToMM(b.GetBottom()))
    u0, v1 = U(x0, y0)
    u1, v0 = U(x1, y1)
    return (u0 - grow, v0 - grow, u1 + grow, v1 + grow)


def overlap(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


# ---- place ---------------------------------------------------------------------------------------------------------
def place():
    comps, nets = schematic()
    board = pcbnew.BOARD()
    board.SetCopperLayerCount(LAYERS)
    ds = board.GetDesignSettings()
    ds.SetBoardThickness(MM(1.6))                # (JLCPCB's Economic assembly takes 0.8-1.6 mm; the USB-A tongue gets
                                                 # a 0.5 mm shim on its back for the socket, DESIGN.md)
    ds.m_TrackMinWidth = MM(0.127)
    ds.m_MinClearance = MM(0.127)
    ds.m_ViasMinSize = MM(0.45)
    ds.m_MinThroughDrill = MM(0.3)
    ds.m_CopperEdgeClearance = MM(0.3)
    ns = ds.m_NetSettings
    dflt = ns.GetDefaultNetclass()
    dflt.SetTrackWidth(MM(TRACK))
    dflt.SetClearance(MM(CLEAR))
    dflt.SetViaDiameter(MM(VIA_D))
    dflt.SetViaDrill(MM(VIA_DRILL))
    pw = pcbnew.NETCLASS("Power")
    pw.SetTrackWidth(MM(0.3))
    pw.SetClearance(MM(CLEAR))
    pw.SetViaDiameter(MM(VIA_D))
    pw.SetViaDrill(MM(VIA_DRILL))
    ns.SetNetclass("Power", pw)
    for n in POWER_NETS:
        for name in (n, "/" + n):
            ns.SetNetclassPatternAssignment(name, "Power")

    # outline
    for poly in (OUTLINE_UV, *CUTOUTS):
        pts = [T(*p) for p in poly]
        for a, b in zip(pts, pts[1:] + pts[:1]):
            s = pcbnew.PCB_SHAPE(board)
            s.SetShape(pcbnew.SHAPE_T_SEGMENT)
            s.SetStart(pcbnew.VECTOR2I(MM(a[0]), MM(a[1])))
            s.SetEnd(pcbnew.VECTOR2I(MM(b[0]), MM(b[1])))
            s.SetLayer(pcbnew.Edge_Cuts)
            s.SetWidth(MM(0.05))
            board.Add(s)
    mouse_bites(board)

    netinfo = {}
    for name in nets:
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        netinfo[name] = ni
    pin_net = {(r, p): n for n, nodes in nets.items() for r, p in nodes}

    fps = {}
    for ref, c in sorted(comps.items()):
        if ref.startswith("#"):
            continue
        fp = load_fp(c["fp"])
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetPath(pcbnew.KIID_PATH("/" + c["uuid"]))
        fp.SetField("LCSC", c["lcsc"])                  # (also when empty: the schematic has the field)
        if ref in BOARD_ONLY:                            # (copper, not a part: out of the BOM and the placement, as
            fp.SetAttributes(fp.GetAttributes() | pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES)
                                                         # the schematic has it)
        for f in fp.GetFields():
            if f.GetName() in ("Datasheet", "Description"):
                f.SetText("")                            # (Raspberry Pi's point at their own drive)
        for f in fp.GetFields():
            if f.GetName() == "LCSC":
                f.SetVisible(False)
        fp.Value().SetVisible(False)
        fp.Reference().SetVisible(False)
        for p in fp.Pads():
            n = pin_net.get((ref, p.GetNumber()))
            if n:
                p.SetNet(netinfo[n])
        # pads joined to the pours solid, not by thermal spokes: the mic's GND ring (a custom pad shape, which a
        # thermal relief can't reach), the regulator's caps' GND (solid on Raspberry Pi's board), the ESD array's GND
        for num in SOLID_PADS.get(ref, ()):
            fp.FindPadByNumber(num).SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
        fps[ref] = fp

    def put(fp, u, v, rot, bottom=False):
        x, y = T(u, v)
        fp.SetPosition(pcbnew.VECTOR2I(MM(x), MM(y)))
        fp.SetOrientationDegrees(rot)
        if fp.GetParent() is None:
            board.Add(fp)
        if bottom and not fp.IsFlipped():                # (Flip needs the board: it segfaults on a loose footprint)
            fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)

    placed = {}
    for ref, (u, v, rot) in FIXED.items():
        put(fps[ref], u, v, rot)
        placed[ref] = fps[ref]

    corner = json.load(open(os.path.join(HERE, "lib", "rpi_corner.json")))
    ux, uy = T(*FIXED["U3"][:2])
    for ref, p in corner["parts"].items():
        if ref == "U3":
            continue
        u, v = U(ux + p["dx"], uy + p["dy"])
        put(fps[ref], u, v, p["rot"])
        placed[ref] = fps[ref]
    copy_corner(board, corner, ux, uy, fps["U3"])

    def pad_uv(spec):
        ref, num = spec.split(".")
        for p in placed[ref].Pads():
            if p.GetNumber() == num:
                return U(pcbnew.ToMM(p.GetPosition().x), pcbnew.ToMM(p.GetPosition().y))
        raise KeyError(spec)

    def anchor(ref):
        if ref in ANCHOR and ANCHOR[ref].split(".")[0] in placed:
            return pad_uv(ANCHOR[ref])
        pts = []
        for p in fps[ref].Pads():
            n = pin_net.get((ref, p.GetNumber()))
            if not n or n.lstrip("/") in {"GND", "3V3"}:
                continue
            for r, num in nets[n]:
                if r in placed and r != ref:
                    pts.append(pad_uv(f"{r}.{num}"))
        if not pts:
            return None
        return (sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts))

    # the rest: decoupling first (closest to their pins), then anything with a placed neighbour, until all are down
    todo = [r for r in fps if r not in placed]
    first = ["R40", "FB2", "C40", "C41", "C21", "C22", "C23", "C13", "C14", "C15", "C16", "C17", "C18", "C19", "C20", "C24", "C25", "R11",
             "U11", "C60", "R60", "U6", "R12", "R13", "U7", "C50", "C51", "Q1", "Q2", "R17", "R18", "R19"]
    order = sorted(todo, key=lambda r: (first.index(r) if r in first else len(first), r))
    # 0.6 mm more round the RP2354 only (its footprint has no courtyard, so its box is just the pads): room for its
    # 0.4 mm-pitch pins to escape. (0.9 round it and 0.25 round every part, 2026-12-11, spread everything and routed
    # worse; this is the RP2354 alone.)
    QFN_GAP = 0.6
    boxes = {r: box_uv(f, 0.15 + (QFN_GAP if r == "U3" else 0)) for r, f in placed.items()}
    sides = {r: "F" for r in placed}
    for i, (s, u, v) in enumerate(LABELS):
        boxes[f"_label{i}"] = label_box(s, u, v)
        sides[f"_label{i}"] = "F"
    # Raspberry Pi's copper (locked tracks and vias, copy_corner) is in the way too: a part dropped on a 1V1 via
    # shorted it to the part's GND pad, and KiCad's connectivity then renamed the via's net to GND. Tracks block
    # their own layer, vias both.
    for i, t in enumerate(board.GetTracks()):
        if not t.IsLocked():
            continue
        is_via = t.GetClass() == "PCB_VIA"
        g = 0.15 + pcbnew.ToMM(t.GetWidth(pcbnew.F_Cu) if is_via else t.GetWidth()) / 2
        if is_via:
            u, v = U(pcbnew.ToMM(t.GetPosition().x), pcbnew.ToMM(t.GetPosition().y))
            for side in ("F", "B"):
                boxes[f"_cu{i}{side}"] = (u - g, v - g, u + g, v + g)
                sides[f"_cu{i}{side}"] = side
        else:
            (u1, v1), (u2, v2) = (U(pcbnew.ToMM(p.x), pcbnew.ToMM(p.y)) for p in (t.GetStart(), t.GetEnd()))
            boxes[f"_cu{i}"] = (min(u1, u2) - g, min(v1, v2) - g, max(u1, u2) + g, max(v1, v2) + g)
            sides[f"_cu{i}"] = "B" if t.GetLayer() == pcbnew.B_Cu else "F"
    hard_bottom = ["U3", "J1", "J4"]             # (through-board things a bottom pad must keep off: the QFN's
                                                 # thermal vias, the card socket's pegs, the tongue's top contacts)
    plane_nets = {n for _, n in PLANES}

    def axis_out(pad, ic):
        """the unit vector (board x, y) from the IC's centre out through this pad, on the nearer axis"""
        c = placed[ic].GetPosition()
        dx, dy = pad.GetPosition().x - c.x, pad.GetPosition().y - c.y
        return (1 if dx > 0 else -1, 0) if abs(dx) >= abs(dy) else (0, 1 if dy > 0 else -1)

    def half_ext(pad, d):
        bb = pad.GetBoundingBox()
        return pcbnew.ToMM(bb.GetWidth() if d[0] else bb.GetHeight()) / 2

    def decap_plan(cap, pin):
        """the fixed copper for cap at its current spot: [(kind, points or centre, net)], or None if it doesn't fit"""
        net = pin.GetNetCode()
        sup = next((p for p in cap.Pads() if p.GetNetCode() == net), None)
        gnd = next((p for p in cap.Pads() if p.GetNumber() != sup.GetNumber()), None) if sup else None
        if sup is None or gnd is None:
            return None
        here = pin.GetPosition()
        near = [p for f in list(placed.values()) + [cap] for p in f.Pads()
                if (p.GetPosition() - here).EuclideanNorm() < MM(8)]
        tracks = [t for t in board.GetTracks() if (t.GetPosition() - here).EuclideanNorm() < MM(8)]
        cl = MM(CLEAR)
        planned = []                             # (shape, net code, is_via, centre)

        def ok(shape, code, via=False, centre=None, own=None):
            mine = (own.GetParentFootprint().GetReference(), own.GetNumber()) if own is not None else None
            for p in near:
                if mine and (p.GetParentFootprint().GetReference(), p.GetNumber()) == mine:
                    continue             # (the via's own pad: SWIG gives a new wrapper each time, so not `is`)
                if p.GetNetCode() == code and code and not via:
                    continue
                for layer in ((pcbnew.F_Cu, pcbnew.B_Cu) if via else (pcbnew.F_Cu,)):
                    if p.IsOnLayer(layer) and p.GetEffectiveShape(layer).Collide(shape, cl):
                        LAST[0] = f"pad {p.GetParentFootprint().GetReference()}.{p.GetNumber()} {p.GetNetname()}"
                        return False
            for t in tracks:
                is_via = t.GetClass() == "PCB_VIA"
                if via and is_via and (t.GetPosition() - centre).EuclideanNorm() < MM(VIA_D / 2 + 0.3 + CLEAR):
                    LAST[0] = "hole " + t.GetNetname()
                    return False                 # (hole to hole, any net)
                if t.GetNetCode() == code:
                    continue
                for layer in ((pcbnew.F_Cu, pcbnew.B_Cu) if via else (pcbnew.F_Cu,)):
                    if t.IsOnLayer(layer) and t.GetEffectiveShape(layer).Collide(shape, cl):
                        LAST[0] = "copper " + t.GetNetname()
                        return False
            for s, n, v, c in planned:
                if via and v and (c - centre).EuclideanNorm() < MM(VIA_D + CLEAR):
                    LAST[0] = "planned via"
                    return False
                if n != code and s.Collide(shape, cl):
                    LAST[0] = "planned copper"
                    return False
            return True

        def seg(a, b):
            return pcbnew.SHAPE_SEGMENT(a, b, MM(TRACK))

        # the track: straight, or out of the pin first, then straight or with one bend
        d = axis_out(pin, DECAP[cap.GetReference()].split(".")[0])
        e = here + pcbnew.VECTOR2I(MM(d[0] * (half_ext(pin, d) + 0.3)), MM(d[1] * (half_ext(pin, d) + 0.3)))
        sc = sup.GetPosition()
        paths = [[here, sc], [here, e, sc], [here, e, pcbnew.VECTOR2I(e.x, sc.y), sc],
                 [here, e, pcbnew.VECTOR2I(sc.x, e.y), sc]]
        path = None
        for pts in paths:
            pts = [p for i, p in enumerate(pts) if i == 0 or p != pts[i - 1]]
            if all(ok(seg(a, b), net) for a, b in zip(pts, pts[1:])):
                path = pts
                break
        if path is None:
            WHY[cap.GetReference()] = "track: " + LAST[0]
            return None
        for a, b in zip(path, path[1:]):
            planned.append((seg(a, b), net, False, None))
        out = [("track", path, net)]
        # the vias: GND always, the supply too where its net is a plane; outward first
        names = {net: pin.GetNetname().lstrip("/"), gnd.GetNetCode(): gnd.GetNetname().lstrip("/")}
        dirs = [(1, 0), (-1, 0), (0, 1), (0, -1)]
        for pad in (gnd, sup):
            code = pad.GetNetCode()
            if names[code] not in plane_nets:
                continue
            pc = pad.GetPosition()
            ranked = sorted(dirs, key=lambda k: -((pc.x + k[0] * MM(1) - here.x) ** 2 + (pc.y + k[1] * MM(1) - here.y) ** 2))
            got = None
            for k in ranked:
                r = half_ext(pad, k) + 0.12 + VIA_D / 2
                vc = pc + pcbnew.VECTOR2I(MM(k[0] * r), MM(k[1] * r))
                u, v = U(pcbnew.ToMM(vc.x), pcbnew.ToMM(vc.y))
                g = VIA_D / 2
                if not in_board((u - g, v - g, u + g, v + g), margin=0.35):
                    continue
                vs = pcbnew.SHAPE_SEGMENT(vc, vc, MM(VIA_D))     # (a via as a dot: SWIG's SHAPE_CIRCLE only collides with a SEG)
                if ok(vs, code, via=True, centre=vc, own=pad) and ok(seg(pc, vc), code):
                    got = vc
                    break
            if got is None:
                WHY[cap.GetReference()] = "via " + names[code] + ": " + LAST[0]
                return None
            planned.append((pcbnew.SHAPE_SEGMENT(got, got, MM(VIA_D)), code, True, got))
            planned.append((seg(pc, got), code, False, None))
            out.append(("via", (pc, got), code))
        return out

    def decap_lay(plan):
        """the plan as locked copper on the board; their boxes for the placer"""
        for kind, pts, code in plan:
            ni = board.GetNetInfo().GetNetItem(code)
            segs = list(zip(pts, pts[1:])) if kind == "track" else [pts]
            for a, b in segs:
                tr = pcbnew.PCB_TRACK(board)
                tr.SetStart(a)
                tr.SetEnd(b)
                tr.SetWidth(MM(TRACK))
                tr.SetLayer(pcbnew.F_Cu)
                tr.SetNet(ni)
                tr.SetLocked(True)
                board.Add(tr)
                (u1, v1), (u2, v2) = (U(pcbnew.ToMM(p.x), pcbnew.ToMM(p.y)) for p in (a, b))
                g = 0.15 + TRACK / 2
                key = f"_dc{len(boxes)}"
                boxes[key] = (min(u1, u2) - g, min(v1, v2) - g, max(u1, u2) + g, max(v1, v2) + g)
                sides[key] = "F"
            if kind == "via":
                vi = pcbnew.PCB_VIA(board)
                vi.SetPosition(pts[1])
                vi.SetWidth(MM(VIA_D))
                vi.SetDrill(MM(VIA_DRILL))
                vi.SetNet(ni)
                vi.SetLocked(True)
                board.Add(vi)
                u, v = U(pcbnew.ToMM(pts[1].x), pcbnew.ToMM(pts[1].y))
                g = 0.15 + VIA_D / 2
                for side in ("F", "B"):
                    key = f"_dc{len(boxes)}"
                    boxes[key] = (u - g, v - g, u + g, v + g)
                    sides[key] = side

    decap_skipped = []
    WHY = {}
    LAST = [""]
    guard = 0
    while order:
        guard += 1
        if guard > 2000:
            sys.exit("placement: stuck on " + ", ".join(order))
        ref = next((r for r in order if anchor(r) is not None), order[0])
        order.remove(ref)
        a = anchor(ref) or ((U0 + U1_) / 2, (V0 + HEAD_TOP) / 2)
        pin = None
        if ref in DECAP and DECAP[ref].split(".")[0] in placed:
            ic, num = DECAP[ref].split(".")
            pin = placed[ic].FindPadByNumber(num)
            d = axis_out(pin, ic)
            a = (a[0] + d[0] * DECAP_OUT, a[1] - d[1] * DECAP_OUT)      # (board y down, v up)
        bottom = ref.startswith(BOTTOM)
        fp = fps[ref]
        if bottom:
            board.Add(fp)
            fp.Flip(fp.GetPosition(), pcbnew.FLIP_DIRECTION_LEFT_RIGHT)
        spot = None
        plan = None
        rots = (0, 90, 180, 270) if pin is not None else (0, 90)
        for rad in [x * 0.3 for x in range(0, 230)]:      # (out to 69 mm: the whole board from anywhere)
            n = max(1, int(2 * math.pi * rad / 0.3))
            for k in range(n):
                u = a[0] + rad * math.cos(2 * math.pi * k / n)
                v = a[1] + rad * math.sin(2 * math.pi * k / n)
                fits = []
                for rot in rots:
                    x, y = T(u, v)
                    fp.SetPosition(pcbnew.VECTOR2I(MM(x), MM(y)))
                    fp.SetOrientationDegrees(rot)
                    b = box_uv(fp, 0.15)
                    others = [boxes[r] for r in boxes if (sides[r] == ("B" if bottom else "F")) or
                              (bottom and r in hard_bottom)]
                    if in_board(b, ref=ref) and not any(overlap(b, o) for o in others):
                        if pin is None:
                            fits.append((0, rot, None))
                            break
                        if rad > 3.0:            # (too far for a decoupling cap: place it plain, report it)
                            fits.append((0, rot, None))
                            break
                        p = decap_plan(fp, pin)
                        if p:
                            s = next(q for q in fp.Pads() if q.GetNetCode() == pin.GetNetCode())
                            fits.append(((s.GetPosition() - pin.GetPosition()).EuclideanNorm(), rot, p))
                if fits:
                    _, rot, plan = min(fits, key=lambda f: f[0])
                    spot = (u, v, rot)
                    break
            if spot:
                break
        if not spot:
            sys.exit(f"placement: no room for {ref} near {a}")
        u, v, rot = spot
        put(fp, u, v, rot, bottom)
        placed[ref] = fp
        boxes[ref] = box_uv(fp, 0.15)
        sides[ref] = "B" if bottom else "F"
        if pin is not None:
            if plan:
                decap_lay(plan)
            else:
                decap_skipped.append(ref)
    if decap_skipped:
        print("decoupling caps placed without their fixed copper (no room near the pin):",
              ", ".join(f"{r} ({WHY.get(r, '?')})" for r in decap_skipped))

    # no vias or pours on the tongue, only the contact pads and their tracks (it goes into a socket, and gets touched)
    k = pcbnew.ZONE(board)
    k.SetIsRuleArea(True)
    k.SetDoNotAllowZoneFills(True)
    k.SetDoNotAllowTracks(False)
    k.SetDoNotAllowVias(True)
    k.SetDoNotAllowPads(False)
    k.SetDoNotAllowFootprints(False)
    k.SetLayerSet(pcbnew.LSET.AllCuMask())
    o = k.Outline()
    o.NewOutline()
    for u, v in [(TU0, B1A), (TU1, B1A), (TU1, TIP), (TU0, TIP)]:
        x, y = T(u, v)
        o.Append(MM(x), MM(y))
    board.Add(k)
    # 1V1 on the bottom under the RP2354: Raspberry Pi's board joins the 1V1 vias under the chip (one by each side,
    # from DVDD pins 6, 23, 39 and 50's copper) with bottom-layer copper that runs out to its own decoupling caps,
    # which aren't where ours are. A fixed 1V1 ring through the four vias joins them instead. (A 1V1 pour there was
    # split by Freerouting's tracks; keeping Freerouting out from under the chip on the bottom left 11 pins unrouted.)
    cx, cy = T(*FIXED["U3"][:2])
    r = V1V_RING
    ring = [(cx - r, cy - r), (cx + r, cy - r), (cx + r, cy + r), (cx - r, cy + r)]
    v1v = fps["U3"].FindPadByNumber("50").GetNet()
    for (ax, ay), (bx, by) in zip(ring, ring[1:] + ring[:1]):
        tr = pcbnew.PCB_TRACK(board)
        tr.SetStart(pcbnew.VECTOR2I(MM(ax), MM(ay)))
        tr.SetEnd(pcbnew.VECTOR2I(MM(bx), MM(by)))
        tr.SetWidth(MM(0.3))
        tr.SetLayer(pcbnew.B_Cu)
        tr.SetNet(v1v)
        tr.SetLocked(True)
        board.Add(tr)
        CORNER_NETS.append((tr, "1V1"))
    # the inner planes, before the .dsn is written: Freerouting connects their nets' pins to them with vias
    for layer, n in PLANES:
        add_pour(board, board.GetLayerID(layer), netinfo.get(n) or netinfo.get("/" + n))
    # the mic's port: the footprint's own NPTH (0.5 mm) is the hole through the board (ICS-43432 datasheet: 0.5 mm at least)
    silk(board)
    fill(board)
    # KiCad's connectivity renames a track's or via's net if it touches another net's pad: catch a short in the
    # copied corner here rather than in DRC (where it shows only as a mild "unconnected" or "clearance")
    bad = [(want, item.GetNetname()) for item, want in CORNER_NETS
           if item.GetNetCode() != CORNER_NET_CODES[want]]
    if bad:
        sys.exit(f"place: the corner's copper changed net (a part on it?): {bad[:5]}")
    pcbnew.SaveBoard(PCB, board)
    write_rules()
    write_dsn()
    print(f"placed {len(placed)} parts -> {PCB}, {NAME}.dsn")


def write_rules():
    pro = os.path.join(HERE, NAME + ".kicad_pro")
    p = json.load(open(pro))
    p["board"]["design_settings"]["rules"].update(RULES)
    ns = p["net_settings"]
    base = dict(ns["classes"][0])
    base.update(name="Default", track_width=TRACK, clearance=CLEAR, via_diameter=VIA_D, via_drill=VIA_DRILL)
    power = dict(base, name="Power", track_width=0.3, priority=0)
    ns["classes"] = [base, power]
    ns["netclass_patterns"] = [{"netclass": "Power", "pattern": pat} for n in POWER_NETS for pat in (n, "/" + n)]
    json.dump(p, open(pro, "w"), indent=2)


# The corner's nets (Raspberry Pi's names, lib/rpi_corner.json) by one of U3's pads on each, so they follow the
# schematic whatever it calls them
CORNER_PAD = {"VREG_LX": "48", "1V1": "50", "3V3": "49", "GND": "47", "VREG_AVDD": "46"}


CORNER_NETS = []                                 # (item, Raspberry Pi's net name) for every copied track and via
CORNER_NET_CODES = {}


def copy_corner(board, corner, ux, uy, u3):
    pads = {p.GetNumber(): p for p in u3.Pads()}
    for name, num in CORNER_PAD.items():
        CORNER_NET_CODES[name] = pads[num].GetNetCode()

    def net(n):
        got = pads[CORNER_PAD[n]].GetNet()
        if got is None or got.GetNetCode() == 0:
            sys.exit(f"place: the corner's {n} has no net on U3 pad {CORNER_PAD[n]}")
        return got
    for t in corner["tracks"]:
        tr = pcbnew.PCB_TRACK(board)
        tr.SetStart(pcbnew.VECTOR2I(MM(ux + t["x1"]), MM(uy + t["y1"])))
        tr.SetEnd(pcbnew.VECTOR2I(MM(ux + t["x2"]), MM(uy + t["y2"])))
        tr.SetWidth(MM(t["w"]))
        tr.SetLayer(board.GetLayerID(t["layer"]))
        tr.SetNet(net(t["net"]))
        CORNER_NETS.append((tr, t["net"]))
        tr.SetLocked(True)
        board.Add(tr)
    for v in corner["vias"]:
        vi = pcbnew.PCB_VIA(board)
        vi.SetPosition(pcbnew.VECTOR2I(MM(ux + v["x"]), MM(uy + v["y"])))
        vi.SetWidth(MM(v["d"]))
        vi.SetDrill(MM(v["drill"]))
        vi.SetNet(net(v["net"]))
        CORNER_NETS.append((vi, v["net"]))
        vi.SetLocked(True)
        board.Add(vi)
    for z in corner["zones"]:
        zo = pcbnew.ZONE(board)
        zo.SetLayer(board.GetLayerID(z["layer"]))
        zo.SetNet(net(z["net"]))
        zo.SetAssignedPriority(z["priority"] + 10)
        zo.SetLocalClearance(MM(z["clearance"]))
        zo.SetMinThickness(MM(z["min_width"]))
        zo.SetThermalReliefGap(MM(z["thermal_gap"]))
        zo.SetThermalReliefSpokeWidth(MM(z["spoke"]))
        zo.SetPadConnection(z["pad_conn"])
        zo.SetLocked(True)
        o = zo.Outline()
        for ol in z["outlines"]:
            o.NewOutline()
            for x, y in ol:
                o.Append(MM(ux + x), MM(uy + y))
        board.Add(zo)


def silk(board):
    def text(s, u, v, layer=pcbnew.F_SilkS, size=0.8, rot=0):
        t = pcbnew.PCB_TEXT(board)
        t.SetText(s)
        x, y = T(u, v)
        t.SetPosition(pcbnew.VECTOR2I(MM(x), MM(y)))
        t.SetLayer(layer)
        t.SetTextSize(pcbnew.VECTOR2I(MM(size), MM(size)))
        t.SetTextThickness(MM(size * 0.15))
        t.SetTextAngleDegrees(rot)
        if layer == pcbnew.B_SilkS:
            t.SetMirrored(True)
        board.Add(t)
    for s, u, v in LABELS:
        text(s, u, v)
    for s, u, v in BACK_LABELS:
        text(s, u, v, pcbnew.B_SilkS)
    text("FMX addon r1 (switching)", (U0 + U1_) / 2, HEAD_TOP - 1.5, pcbnew.B_SilkS, 0.8, 0)
    for fp in board.GetFootprints():
        if fp.GetReference().startswith(BOTTOM):
            v = fp.Value()
            v.SetVisible(True)
            v.SetLayer(pcbnew.B_SilkS)
            v.SetTextSize(pcbnew.VECTOR2I(MM(0.6), MM(0.6)))
            v.SetTextThickness(MM(0.1))
            v.SetPosition(fp.GetPosition() + pcbnew.VECTOR2I(0, MM(1.3)))


def add_pour(board, layer, net, outline=None):
    """a pour of net over the whole outline (or the given points, in KiCad mm) on one layer, priority 0"""
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(net)
    z.SetAssignedPriority(0)
    z.SetLocalClearance(MM(0.2))
    z.SetMinThickness(MM(0.2))
    z.SetThermalReliefGap(MM(0.25))
    z.SetThermalReliefSpokeWidth(MM(0.3))
    o = z.Outline()
    o.NewOutline()
    for x, y in outline or [T(u, v) for u, v in MAIN_UV]:        # (the main board only: none on the USB tab)
        o.Append(MM(x), MM(y))
    board.Add(z)
    return z


def mouse_bites(board):
    """the snap-off boards' break lines: a row of 0.5 mm unplated holes across each bridge, just off the edge that
    should come out clean (the main board's, everywhere), and no copper of any kind over the bridges and the
    slots"""
    off = MB_D / 2 + 0.05
    joints = [  # (holes along v at this u, or along u at this v; the two bridges' spans; the keep-out's corners)
        ("v", U1_ + off, ((B1A, B1B), (B2A, B2B)), (U1_ - 0.3, B1A, UT0 + 0.3, B2B)),
        ("v", U1_ + NECK_W + off, ((BV0, BV0 + BRIDGE_W), (BV1 - BRIDGE_W, BV1)),
         (U1_ + NECK_W - 0.3, BV0, BK0 + 0.3, BV1)),                      # (the neck's edge: holes on its side)
    ]
    n_fp = 0
    for axis, at, spans, (ka, kb, kc, kd) in joints:
        for a, b in spans:
            n_fp += 1
            fp = pcbnew.FOOTPRINT(board)
            fp.SetReference(f"MB{n_fp}")
            fp.SetValue("mouse bites")
            fp.SetAttributes(pcbnew.FP_BOARD_ONLY | pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES)
            fp.Reference().SetVisible(False)
            fp.Value().SetVisible(False)
            mid = (a + b) / 2
            x0, y0 = T(at, mid) if axis == "v" else T(mid, at)
            fp.SetPosition(pcbnew.VECTOR2I(MM(x0), MM(y0)))
            n = int((b - a - MB_D) / MB_PITCH) + 1
            start = mid - (n - 1) * MB_PITCH / 2
            for k in range(n):
                pad = pcbnew.PAD(fp)
                pad.SetAttribute(pcbnew.PAD_ATTRIB_NPTH)
                pad.SetShape(pcbnew.PAD_SHAPE_CIRCLE)
                pad.SetSize(pcbnew.VECTOR2I(MM(MB_D), MM(MB_D)))
                pad.SetDrillSize(pcbnew.VECTOR2I(MM(MB_D), MM(MB_D)))
                pad.SetLayerSet(pad.UnplatedHoleMask())
                x, y = T(at, start + k * MB_PITCH) if axis == "v" else T(start + k * MB_PITCH, at)
                pad.SetPosition(pcbnew.VECTOR2I(MM(x), MM(y)))
                fp.Add(pad)
            board.Add(fp)
        k = pcbnew.ZONE(board)
        k.SetIsRuleArea(True)
        k.SetDoNotAllowZoneFills(True)
        k.SetDoNotAllowTracks(True)
        k.SetDoNotAllowVias(True)
        k.SetDoNotAllowPads(False)                # (the mouse bites' own holes sit in it)
        k.SetDoNotAllowFootprints(False)
        k.SetLayerSet(pcbnew.LSET.AllCuMask())
        o = k.Outline()
        o.NewOutline()
        for u, v in [(ka, kb), (kc, kb), (kc, kd), (ka, kd)]:
            x, y = T(u, v)
            o.Append(MM(x), MM(y))
        board.Add(k)


def fill(board):
    board.BuildConnectivity()
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())



def write_dsn():
    """the .dsn for Freerouting from the board as saved (placed by place(), or moved and part-routed by hand since):
    KiCad's own export, plus what it leaves out. The inner layers as power layers (Freerouting only drops vias into
    them), keep-outs under the RP2354 and over Raspberry Pi's copied zones, a band along every edge, a ring round the
    mic's sound hole. KiCad's File > Export > Specctra DSN has none of these: use this, `layout_pcb.py dsn`."""
    board = pcbnew.LoadBoard(PCB)
    u3 = board.FindFootprintByReference("U3").GetPosition()
    dsn = os.path.join(HERE, NAME + ".dsn")
    pcbnew.ExportSpecctraDSN(board, dsn)
    t = open(dsn).read()
    for layer, _ in PLANES:                      # (power layers: Freerouting won't route tracks on them)
        t, k = re.subn(r"(\(layer %s\s*\(type )signal\)" % re.escape(layer), r"\1power)", t)
        if k != 1:
            sys.exit(f"dsn: {layer} not found in the .dsn")
    cx, cy = pcbnew.ToMM(u3.x), pcbnew.ToMM(u3.y)
    keep = []
    # under the RP2354, inside its pads, on the top: Freerouting's tracks there cut Raspberry Pi's copper into islands
    h = QFN_KEEPOUT
    box = [(cx - h, cy - h), (cx + h, cy - h), (cx + h, cy + h), (cx - h, cy + h)]
    keep.append(("keepout", "F.Cu", box))
    # over Raspberry Pi's copied zones (the regulator's LX, 1V1 and 3V3 copper): Freerouting doesn't treat a zone of
    # another net as an obstacle, and its tracks split the LX zone in two
    corner = json.load(open(os.path.join(HERE, "lib", "rpi_corner.json")))
    for zz in corner["zones"]:
        if zz["layer"] == "F.Cu":
            for ol in zz["outlines"]:
                keep.append(("keepout", "F.Cu", [(cx + x, cy + y) for x, y in ol]))
    # a band along every edge, both outer layers
    pts = [T(u, v) for u, v in OUTLINE_UV]
    for (ax, ay), (bx, by) in zip(pts, pts[1:] + pts[:1]):
        ln = math.hypot(bx - ax, by - ay)
        if ln < 1e-6:
            continue
        nx, ny = -(by - ay) / ln * EDGE_BAND, (bx - ax) / ln * EDGE_BAND
        band = [(ax + nx, ay + ny), (bx + nx, by + ny), (bx - nx, by - ny), (ax - nx, ay - ny)]
        keep += [("keepout", "F.Cu", band), ("keepout", "B.Cu", band)]
    # round the mic's GND ring, on the top
    hole = [p for p in board.FindFootprintByReference("U5").Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH][0].GetPosition()
    mx, my = pcbnew.ToMM(hole.x), pcbnew.ToMM(hole.y)
    keep.append(("keepout", "F.Cu", [(mx + MIC_RING * math.cos(a * math.pi / 8), my + MIC_RING * math.sin(a * math.pi / 8))
                                     for a in range(16)]))
    text = "".join(f'\n    ({kind} "" (polygon {layer} 0  ' + " ".join(f"{round(x * 1000)} {round(-y * 1000)}" for x, y in poly)
                   + "))" for kind, layer, poly in keep)
    t, k = re.subn(r"(\n    \(boundary)", lambda m: text + m.group(1), t, count=1)
    if k != 1:
        sys.exit("dsn: no boundary in the .dsn")
    open(dsn, "w").write(t)
    print(f"dsn: {dsn}")

# ---- finish: routes in, ground pours on both layers, stitching vias -----------------------------------------------
def finish():
    board = pcbnew.LoadBoard(PCB)
    ses = os.path.join(HERE, NAME + ".ses")
    if not pcbnew.ImportSpecctraSES(board, ses):
        sys.exit("finish: SES import failed")
    gnd = board.FindNet("GND") or board.FindNet("/GND")
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        add_pour(board, layer, gnd)
    fill(board)
    stitch(board, gnd)
    fill(board)
    # Last, because KiCad's Python wrappers go bad after a Remove (the next ZONE() or FindNet came back as a bare
    # SwigPyObject, even after a save and a reload); a refill still works. Freerouting doesn't see Raspberry Pi's copied zones as copper: it ran a 3V3 track straight through the
    # regulator's LX zone and split it. Its tracks of other nets inside those zones go (KiCad's DRC then shows if a
    # connection needed one). (Leaving the corner's pads out of Freerouting's list instead cost USB D+ / D-.)
    # (the regulator's zones only, priority 14 and up: under the chip, 1V1 tracks inside the 3V3 zone are DVDD's)
    corner = [z for z in board.Zones() if z.IsLocked() and z.GetLayer() == pcbnew.F_Cu and z.GetAssignedPriority() >= 14]
    gone = 0
    for t in list(board.GetTracks()):
        if t.IsLocked() or t.GetClass() != "PCB_TRACK":
            continue
        mid = pcbnew.VECTOR2I((t.GetStart().x + t.GetEnd().x) // 2, (t.GetStart().y + t.GetEnd().y) // 2)
        for z in corner:
            if (z.GetNetCode() != t.GetNetCode() and t.GetLayer() == pcbnew.F_Cu and
                    any(z.Outline().Contains(p) for p in (t.GetStart(), t.GetEnd(), mid))):
                print(f"  removed {t.GetNetname()} on F.Cu inside the corner's {z.GetNetname()} zone (priority "
                      f"{z.GetAssignedPriority()})")
                board.Remove(t)
                gone += 1
                break
    print(f"tracks removed from the copied zones: {gone}")
    fill(board)
    pcbnew.SaveBoard(PCB, board)
    print(f"finished -> {PCB}")


def stitch(board, gnd, pitch=2.5):
    """GND vias on a grid wherever both layers' GND fill covers a via's whole pad with room to spare"""
    zones = [z for z in board.Zones() if z.GetNetCode() == gnd.GetNetCode() and not z.GetIsRuleArea()]
    n = 0
    for i in range(int((U1_ - U0) / pitch) + 1):
        for j in range(int((HEAD_TOP - V0) / pitch) + 1):
            u, v = U0 + 1.0 + i * pitch, V0 + 1.0 + j * pitch
            if u > U1_ - 0.6:
                continue
            x, y = T(u, v)
            pos = pcbnew.VECTOR2I(MM(x), MM(y))
            ok = True
            r = VIA_D / 2 + 0.25
            ring = [pos] + [pcbnew.VECTOR2I(MM(x + r * math.cos(a * math.pi / 4)), MM(y + r * math.sin(a * math.pi / 4)))
                            for a in range(8)]
            for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
                polys = [z.GetFilledPolysList(layer) for z in zones if z.GetLayer() == layer]
                if not all(any(p.Contains(q) for p in polys) for q in ring):
                    ok = False
            if ok:
                vi = pcbnew.PCB_VIA(board)
                vi.SetPosition(pos)
                vi.SetWidth(MM(VIA_D))
                vi.SetDrill(MM(VIA_DRILL))
                vi.SetNet(gnd)
                board.Add(vi)
                n += 1
    print(f"stitching vias: {n}")


if __name__ == "__main__":
    {"place": place, "dsn": write_dsn, "finish": finish}[sys.argv[1] if len(sys.argv) > 1 else "place"]()
