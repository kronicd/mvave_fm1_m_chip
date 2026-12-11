#!/bin/sh
# JLCPCB fabrication files for a board: Gerbers and drill files zipped for the board order, and the BOM and
# placement (CPL) files for assembly.
#   hardware/tools/fab.sh hardware/sd-mic-board
# Writes <board>/fab/: <board>-gerbers.zip (upload this), bom.csv, cpl.csv, gerbers/ (the unzipped files).
# Runs KiCad's DRC first and stops on any error or unrouted connection; FORCE=1 writes the files anyway (for a look
# in JLCPCB's viewer, never to order).
# Order settings: 4 layers, 1.6 mm thick, JLCPCB's standard stackup (Economic assembly takes 0.8-1.6 mm), LeadFree HASL (OSP, the default, forces
# Standard assembly). The USB-A tongue needs a 0.5 mm shim on
# its back to fit a socket snugly. Check every part's rotation in JLCPCB's assembly preview.
# KICAD: the KiCad.app's folder (default /Applications/KiCad/KiCad.app); on Linux, kicad-cli from the PATH.
set -e
DIR=$(cd "$1" && pwd)
NAME=$(basename "$DIR")
PCB="$DIR/$NAME.kicad_pcb"
if [ "$(uname -s)" = Linux ] && [ -z "${KICAD:-}" ]; then
    CLI=$(command -v kicad-cli || true)
else
    CLI="${KICAD:-/Applications/KiCad/KiCad.app}/Contents/MacOS/kicad-cli"
fi
[ -n "$CLI" ] && [ -x "$CLI" ] || { echo "fab: no kicad-cli (set KICAD, or install KiCad)"; exit 2; }
[ -f "$PCB" ] || { echo "fab: no $PCB"; exit 2; }
quiet() { grep -v 'Fontconfig' || true; }

# --- DRC: errors (not warnings) and unrouted connections stop it ----------------------------------------------------
"$CLI" pcb drc --schematic-parity --severity-error --refill-zones --format json -o "$DIR/fab-drc.json" "$PCB" 2>&1 \
    | quiet > /dev/null
COUNTS=$(python3 - "$DIR/fab-drc.json" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
print(len(d.get("violations", [])), len(d.get("unconnected_items", [])), len(d.get("schematic_parity", [])))
EOF
)
rm -f "$DIR/fab-drc.json"
set -- $COUNTS
echo "fab: DRC errors $1, unrouted $2, schematic mismatches $3"
if [ "$1$2$3" != 000 ]; then
    if [ "${FORCE:-0}" = 1 ]; then
        echo "fab: FORCE=1: writing the files anyway. NOT FIT TO ORDER."
    else
        echo "fab: fix these first (hardware/tools/pcb.sh's drc.rpt, or KiCad's DRC), or FORCE=1 for a preview only"
        exit 1
    fi
fi

OUT="$DIR/fab"
rm -rf "$OUT"
mkdir -p "$OUT/gerbers"

# --- the board: Gerbers (Protel extensions, as JLCPCB expects) and Excellon drill files in mm ----------------------
# (and the inner copper layers, as many as the board has: In1.Cu, In2.Cu, ... from the board's layer table)
INNER=$(sed -n '/^\t(layers/,/^\t)/p' "$PCB" | grep -o '"In[0-9]*\.Cu"' | tr -d '"' | sed 's/^/,/' | tr -d '\n')
"$CLI" pcb export gerbers -o "$OUT/gerbers" \
    -l "F.Cu$INNER,B.Cu,F.Mask,B.Mask,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,Edge.Cuts" "$PCB" 2>&1 \
    | quiet > /dev/null
echo "fab: copper layers: F.Cu${INNER},B.Cu"
"$CLI" pcb export drill -o "$OUT/gerbers/" --excellon-units mm --excellon-separate-th "$PCB" 2>&1 | quiet > /dev/null
(cd "$OUT/gerbers" && zip -q "../$NAME-gerbers.zip" ./*)

# --- assembly: the BOM (already JLCPCB's columns) and the placement with JLCPCB's column names -------------------
cp "$DIR/bom.csv" "$OUT/bom.csv"
"$CLI" pcb export pos --format csv --units mm --side both --exclude-dnp -o "$OUT/pos-kicad.csv" "$PCB" 2>&1 \
    | quiet > /dev/null
python3 - "$OUT/pos-kicad.csv" "$OUT/cpl.csv" "$DIR/bom.csv" <<'EOF'
import csv, sys
src, dst, bom = sys.argv[1:]
in_bom = set()
for row in csv.DictReader(open(bom)):
    in_bom.update(r.strip() for r in row["Designator"].split(","))
rows = list(csv.DictReader(open(src)))
with open(dst, "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Designator", "Mid X", "Mid Y", "Rotation", "Layer"])
    n = 0
    for r in rows:
        if r["Ref"] not in in_bom:          # (test pads, the jumper, the USB plug's pads: copper, nothing to place)
            continue
        side = "Top" if r["Side"].lower().startswith("top") else "Bottom"
        w.writerow([r["Ref"], r["PosX"] + "mm", r["PosY"] + "mm", r["Rot"], side])
        n += 1
missing = in_bom - {r["Ref"] for r in rows}
print(f"fab: cpl.csv: {n} parts" + (f"; in the BOM but not on the board: {', '.join(sorted(missing))}" if missing else ""))
EOF
rm -f "$OUT/pos-kicad.csv"

echo "fab: $OUT/$NAME-gerbers.zip (board), bom.csv + cpl.csv (assembly)"
echo "fab: order 4 layers at 1.6 mm (standard stackup), LeadFree HASL, Economic assembly (not OSP: it forces Standard); check each part's rotation in JLCPCB's assembly preview"
echo "fab: the USB-A tongue needs a 0.5 mm shim on its back for a snug fit in a socket"
