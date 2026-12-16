#!/usr/bin/env python3
"""Check the exported Gerbers, not KiCad's DRC: every plated hole against the copper regions of the inner layers.

Issue #5: the Gerbers were exported from zone fills older than the saved board, so a via's 0.30 mm drill sat inside both the
GND and the 3V3 plane, and KiCad's DRC (which refills zones in memory) said nothing. This reads the files that go to the
fabricator. Each inner layer's copper is split into its separate pieces (the main board's planes, and the snap-off boards' own);
a piece belongs to the net of the holes that sit in it (a hole in two pieces of different nets is the short of issue #5). Every
plated hole must keep MIN (0.20 mm, the board's hole clearance rule) from its drill's edge to every piece of another net. A piece
no hole sits in has no known net and counts as another net to all.

    python3 gerber_hole_check.py hardware/sd-mic-board [gerbers_dir]      # needs: pip install gerbonara shapely
The holes' nets come from the board file, read with KiCad's Python (run this under it, or set KIPY); the Gerbers are
read in a second process with this interpreter. Exits 1 if any hole fails.
"""
import json
import os
import subprocess
import sys

MIN = 0.20
LAYERS = {"In1.Cu": "-In1_Cu.g1", "In2.Cu": "-In2_Cu.g2"}

DUMP = r'''
import json, sys, pcbnew
mm = pcbnew.ToMM
b = pcbnew.LoadBoard(sys.argv[1])
out = []
for t in b.GetTracks():
    if t.GetClass() == "PCB_VIA":
        p = t.GetPosition()
        out.append({"x": mm(p.x), "y": -mm(p.y), "d": mm(t.GetDrillValue()), "net": t.GetNetname(), "what": "via"})
for f in b.GetFootprints():
    for p in f.Pads():
        if p.GetDrillSize().x > 0 and p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH,):
            q = p.GetPosition()
            out.append({"x": mm(q.x), "y": -mm(q.y), "d": mm(p.GetDrillSize().x), "net": p.GetNetname(),
                        "what": f.GetReference() + "." + p.GetNumber()})
json.dump(out, sys.stdout)
'''


def holes(pcb):
    kipy = os.environ.get("KIPY") or "/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
    r = subprocess.run([kipy, "-c", DUMP, pcb], capture_output=True, text=True)
    return json.loads(r.stdout[r.stdout.index("["):])


def main():
    d = os.path.abspath(sys.argv[1])
    name = os.path.basename(d)
    gdir = sys.argv[2] if len(sys.argv) > 2 else os.path.join(d, "fab", "gerbers")
    from gerbonara import GerberFile
    from gerbonara.graphic_objects import Region
    from shapely.geometry import Point, Polygon
    from shapely.ops import unary_union
    hs = holes(os.path.join(d, name + ".kicad_pcb"))
    bad = 0
    for layer, suffix in LAYERS.items():
        g = GerberFile.open(os.path.join(gdir, name + suffix))
        dark, clear = [], []
        for o in g.objects:
            if isinstance(o, Region):
                (dark if o.polarity_dark else clear).append(Polygon([(p[0], p[1]) for p in o.outline]).buffer(0))
        cu = unary_union(dark)
        if clear:
            cu = cu.difference(unary_union(clear))
        pieces = list(cu.geoms) if hasattr(cu, "geoms") else [cu]
        owner = [set() for _ in pieces]
        for h in hs:
            pt = Point(h["x"], h["y"])
            for k, pc in enumerate(pieces):
                if pc.distance(pt) < h["d"] / 2.0:
                    owner[k].add(h["net"])
        for k, nets in enumerate(owner):
            if len(nets) > 1:
                bad += 1
                print(f"FAIL {layer}: one copper piece joins nets {sorted(nets)}")
        worst = None
        for h in hs:
            pt = Point(h["x"], h["y"])
            for k, pc in enumerate(pieces):
                if owner[k] == {h["net"]}:
                    continue
                gap = pc.distance(pt) - h["d"] / 2.0
                if worst is None or gap < worst[0]:
                    worst = (gap, h, sorted(owner[k]) or ["(no net)"])
                if gap < MIN - 1e-3:
                    bad += 1
                    print(f"FAIL {layer}: {h['what']} on {h['net']} at X{h['x']:.3f} Y{h['y']:.3f}: drill edge {gap:.4f} mm "
                          f"from copper of {sorted(owner[k]) or 'no known net'} (need {MIN})")
        if worst:
            print(f"{layer}: {len(pieces)} copper pieces ({', '.join('/'.join(sorted(o)) or '?' for o in owner)}); "
                  f"closest hole to foreign copper {worst[0]:.4f} mm ({worst[1]['what']} {worst[1]['net']} to {worst[2][0]})")
    print("gerber holes: " + ("ok" if not bad else f"{bad} FAILED"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
