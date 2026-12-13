"""Delete leftover copper that connects nothing, as KiCad's DRC finds it ("Track has unconnected end", "Via is not
connected or connected on only one layer"). Run with KiCad's Python:

    <KiCad.app>/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \\
        hardware/tools/prune_dangling.py hardware/sd-mic-board

pcb.sh runs it after `finish`. Where the leftovers come from (2026-12-13):
- Raspberry Pi's copied corner (lib/rpi_corner.json): its tracks are cut off at the corner's edge, so a track that ran
  on to a part outside the corner in Raspberry Pi's board now ends in nothing (3V3 from U3 pin 30, 0.84 mm).
- `finish` deletes Freerouting's tracks inside the corner's zones, but not the vias they went through.
- Freerouting itself leaves slivers (a 0.04 mm 1V1 track).

What goes, if DRC flags it as dangling: any via; a track locked by the corner copy; a track shorter than 0.1 mm.
Unlocked tracks longer than that stay (they may be a route waiting to be finished by hand), and so does anything on
a net with an unconnected item (RUN, for one). It repeats until nothing is left to delete, then checks that DRC's
unconnected count hasn't gone up; if it has, the board is left untouched.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

import pcbnew

CLI = os.path.join(os.environ.get("KICAD", "/Applications/KiCad/KiCad.app"), "Contents/MacOS/kicad-cli")
SLIVER = 0.1                                        # mm


def drc(pcb):
    out = tempfile.mktemp(suffix=".json")
    subprocess.run([CLI, "pcb", "drc", "--severity-all", "--refill-zones", "--format", "json", "-o", out, pcb],
                   check=True, capture_output=True)
    d = json.load(open(out))
    os.remove(out)
    return d


def net_of(desc):
    """'Track [3V3] on F.Cu, ...' -> '3V3'"""
    return desc[desc.find("[") + 1:desc.find("]")] if "[" in desc else None


def main(board_dir):
    name = os.path.basename(os.path.abspath(board_dir))
    pcb = os.path.join(board_dir, name + ".kicad_pcb")
    work = tempfile.mktemp(suffix=".kicad_pcb")
    shutil.copy(pcb, work)
    first = drc(work)
    unconnected0 = len(first["unconnected_items"])
    busy = {net_of(i["description"]) for u in first["unconnected_items"] for i in u["items"]}
    report, total = first, 0
    for _ in range(6):
        flagged = {}
        for v in report["violations"]:
            if v["type"] in ("track_dangling", "via_dangling"):
                for i in v["items"]:
                    if net_of(i["description"]) not in busy:
                        flagged[i["uuid"]] = i["description"]
        if not flagged:
            break
        board = pcbnew.LoadBoard(work)
        gone = []
        for t in list(board.GetTracks()):
            u = t.m_Uuid.AsString()
            if u not in flagged:
                continue
            via = t.GetClass() == "PCB_VIA"
            if via or t.IsLocked() or pcbnew.ToMM(t.GetLength()) < SLIVER:
                gone.append(t)
                print(f"  delete: {flagged[u]}{' (from the copied corner)' if t.IsLocked() else ''} at "
                      f"({pcbnew.ToMM(t.GetPosition().x):.3f}, {pcbnew.ToMM(t.GetPosition().y):.3f})")
            else:
                print(f"  keep:   {flagged[u]} (an unlocked track: finish it or delete it by hand)")
        if not gone:
            break
        for t in gone:
            board.Remove(t)
        pcbnew.SaveBoard(work, board)
        total += len(gone)
        report = drc(work)
    if not total:
        print("prune: nothing to delete")
        os.remove(work)
        return
    if len(report["unconnected_items"]) > unconnected0:
        print(f"prune: unconnected items went from {unconnected0} to {len(report['unconnected_items'])}; "
              f"board left as it was")
        os.remove(work)
        sys.exit(1)
    shutil.move(work, pcb)
    print(f"prune: deleted {total} item(s); unconnected items still {len(report['unconnected_items'])} -> {pcb}")


if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.argv[1] in ("-h", "--help"):
        print(__doc__.strip())
        sys.exit(0 if len(sys.argv) == 2 else 2)
    main(sys.argv[1])
