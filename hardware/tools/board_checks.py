"""Checks on the board and the files that go with it that KiCad's DRC doesn't make. Run with KiCad's Python (fab.sh does):

    $KIPY hardware/tools/board_checks.py hardware/sd-mic-board

ERRORS (exit status 1):
  - a via or a plated hole whose drill touches an SMD pad of a part that is placed (BOM): KiCad doesn't flag it on the same
    net, and the solder runs down the hole (issue #2: 13 of them)
  - a BOM row with no LCSC number, or a BOM designator that isn't on the board
WARNINGS (printed, not fatal):
  - a via's drill within NEAR (0.06 mm) of a placed part's pad edge (the mask opening: with no mask expansion it is the pad), where
    a mask that lands a little off lets solder wick into the hole (issue #4: J8.9, 0.054 mm)
  - stencil (paste) apertures on pads of parts that are not placed: they print solder paste onto bare pads (issue #4: J10)
"""
import csv
import math
import os
import sys

import pcbnew

mm = pcbnew.ToMM
NEAR = 0.06                 # (mm, drill edge to a placed pad: J8.9 was 0.054; JLCPCB holds the mask to about +-0.05)
d = os.path.abspath(sys.argv[1])
name = os.path.basename(d)
b = pcbnew.LoadBoard(os.path.join(d, name + ".kicad_pcb"))
bom = list(csv.DictReader(open(os.path.join(d, "bom.csv"))))
placed = set()
errors, warns = [], []
for row in bom:
    refs = [r.strip() for r in row["Designator"].split(",") if r.strip()]
    placed.update(refs)
    if not (row.get("LCSC") or "").strip():
        errors.append(f"BOM row {row['Designator']} has no LCSC number")
fps = {f.GetReference(): f for f in b.GetFootprints()}
for r in sorted(placed - set(fps)):
    errors.append(f"{r} is in the BOM but not on the board")
# the holes: vias and plated pad holes (pos, drill diameter mm, what)
holes = []
for t in b.GetTracks():
    if t.GetClass() == "PCB_VIA":
        holes.append((t.GetPosition(), mm(t.GetDrillValue()), "via on " + t.GetNetname(), None))
for f in b.GetFootprints():
    for p in f.Pads():
        if p.GetDrillSize().x > 0 and p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH:
            holes.append((p.GetPosition(), mm(p.GetDrillSize().x), f.GetReference() + "." + p.GetNumber(), f.GetReference()))
F = b.GetLayerID("F.Cu")
for pos, dr, what, own in holes:
    for ref in placed:
        f = fps.get(ref)
        if f is None:
            continue
        for p in f.Pads():
            if p.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            if own == ref:
                continue                    # (a footprint's own holes in its own pad: thermal vias, as U3's, by design)
            if not (p.IsOnLayer(F) or p.IsOnLayer(b.GetLayerID("B.Cu"))):
                continue
            lid = F if p.IsOnLayer(F) else b.GetLayerID("B.Cu")
            c = p.GetPosition()
            if math.hypot(mm(c.x - pos.x), mm(c.y - pos.y)) > 4:
                continue
            shape = p.GetEffectiveShape(lid)
            overlap = shape.Collide(pcbnew.SHAPE_CIRCLE(pos, int(dr / 2 * 1e6)), 0)
            near = shape.Collide(pcbnew.SHAPE_CIRCLE(pos, int((dr / 2 + NEAR) * 1e6)), 0)
            where = f"{ref}.{p.GetNumber()} at ({mm(c.x):.2f}, {mm(c.y):.2f})"
            if overlap:
                errors.append(f"{what} at ({mm(pos.x):.2f}, {mm(pos.y):.2f}): its drill is in the pad of {where}")
            elif near and what.startswith("via"):
                warns.append(f"{what} at ({mm(pos.x):.2f}, {mm(pos.y):.2f}): drill within {NEAR:.2f} mm of the mask opening of {where}")
# paste on parts that aren't placed
FP = b.GetLayerID("F.Paste")
BP = b.GetLayerID("B.Paste")
for ref, f in sorted(fps.items()):
    if ref in placed:
        continue
    n = sum(1 for p in f.Pads() if p.IsOnLayer(FP) or p.IsOnLayer(BP))
    if n:
        warns.append(f"{ref} is not placed but has {n} paste aperture(s)")
for w in warns:
    print("warning:", w)
for e in errors:
    print("ERROR:", e)
print(f"board checks: {len(errors)} errors, {len(warns)} warnings")
sys.exit(1 if errors else 0)
