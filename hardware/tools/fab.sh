#!/bin/sh
# JLCPCB fabrication files for a board: Gerbers and drill files zipped for the board order, and the BOM and
# placement (CPL) files for assembly.
#   hardware/tools/fab.sh hardware/sd-mic-board
# Writes <board>/fab/: <board>-gerbers.zip (upload this), bom.csv, cpl.csv, gerbers/ (the unzipped files).
# Checks first, and stops on any failure (FORCE=1 writes the files anyway, for a look in JLCPCB's viewer, never to order):
#   the schematic is current with netlist.py / layout.py (regenerated in a scratch folder and compared), KiCad's ERC has no
#   errors, netcheck.py (the drawing makes netlist.py's connections); KiCad's DRC on the board as saved (zones as saved:
#   issue #5) with no errors, nothing unrouted and no schematic mismatch; board_checks.py (drills in placed pads, the
#   BOM); after the export, gerber_hole_check.py on the Gerbers themselves.
# Order settings: 4 layers, 1.6 mm thick, JLCPCB's standard stackup (Economic assembly takes 0.8-1.6 mm), LeadFree HASL (OSP, the default, forces
# Standard assembly). The USB-A tongue needs a 0.5 mm shim on
# its back to fit a socket snugly. Check every part's rotation in JLCPCB's assembly preview.
# Placement corrections (jlcpcb_tool's jlc_cpl.py): JLCPCB places from LCSC's footprints, whose 0 degrees and origin
# can differ from ours. LCSC's footprints are fetched into <board>/lcsc/ (a cache, needs easyeda2kicad: `sh
# .toolchain/fetch.sh pcb`), compared pad by pad with the board's, and the corrections (<board>/jlc_cpl.json, kept
# in git) applied to cpl.csv, then <board>/jlc_cpl_fix.json's by-hand corrections per designator (what the pads can't
# show: a polarity dot on a part with two alike pads). A part that matches neither way stops it (FORCE=1 writes the
# files anyway).
# KICAD: the KiCad.app's folder (default /Applications/KiCad/KiCad.app); on Linux, kicad-cli from the PATH.
set -e
DIR=$(cd "$1" && pwd)
NAME=$(basename "$DIR")
PCB="$DIR/$NAME.kicad_pcb"
if [ "$(uname -s)" = Linux ] && [ -z "${KICAD:-}" ]; then
    CLI=$(command -v kicad-cli || true)
    KIPY=python3                                 # (KiCad's pcbnew module, from the system's Python)
else
    CLI="${KICAD:-/Applications/KiCad/KiCad.app}/Contents/MacOS/kicad-cli"
    KIPY="${KICAD:-/Applications/KiCad/KiCad.app}/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
fi
JLC="$(cd "$(dirname "$0")" && pwd)/jlcpcb_tool"
[ -f "$JLC/jlc_cpl.py" ] || { echo "fab: no $JLC (git submodule update --init)"; exit 2; }
[ -n "$CLI" ] && [ -x "$CLI" ] || { echo "fab: no kicad-cli (set KICAD, or install KiCad)"; exit 2; }
[ -f "$PCB" ] || { echo "fab: no $PCB"; exit 2; }
# cli <args>: run kicad-cli, discard its output (Fontconfig noise included) and keep ITS exit status. A pipe into a
# filter would return the filter's status, which hid ERC / export failures (issue #6).
cli() { "$CLI" "$@" > /dev/null 2>&1; }

# --- the schematic: up to date with netlist.py, ERC clean, and drawn as netlist.py says --------------------------------
fail() {                                         # fail <message>: stop, or with FORCE=1 go on, marked
    if [ "${FORCE:-0}" = 1 ]; then echo "fab: FORCE=1: $1. NOT FIT TO ORDER."; else echo "fab: $1"; exit 1; fi
}
TOOLS="$(cd "$(dirname "$0")" && pwd)"
CHK=$(mktemp -d)
trap 'rm -rf "$CHK"' EXIT
mkdir -p "$CHK/$NAME"
cp "$DIR/netlist.py" "$DIR/layout.py" "$CHK/$NAME/"
python3 "$TOOLS/make_schematic.py" "$CHK/$NAME" > "$CHK/make.log" 2>&1 || { tail -3 "$CHK/make.log"; fail "make_schematic.py failed on netlist.py"; }
for f in "$NAME.kicad_sch" nets.txt bom.csv; do
    cmp -s "$CHK/$NAME/$f" "$DIR/$f" || fail "$f is older than netlist.py / layout.py: run python3 hardware/tools/make_schematic.py $DIR"
done
cli sch erc --severity-error --exit-code-violations --format json -o "$CHK/erc.json" "$DIR/$NAME.kicad_sch" \
    || fail "ERC errors ($TOOLS/erc.sh $DIR for the report)"
python3 "$TOOLS/netcheck.py" "$DIR" > "$CHK/net.log" 2>&1 || { tail -5 "$CHK/net.log"; fail "the schematic's drawing doesn't make netlist.py's connections (netcheck.py)"; }
echo "fab: schematic current, ERC no errors, $(tail -1 "$CHK/net.log")"

# --- DRC: errors (not warnings) and unrouted connections stop it ----------------------------------------------------
# On the board as saved, with no --refill-zones: the Gerbers are exported from the saved copper, so a refill in
# memory would check copper that is never fabricated (issue #5: stale zones shorted 3V3 to GND at a via).
# If this fails on zone clearances, refill and save: kicad-cli pcb drc --refill-zones --save-board "$PCB"
cli pcb drc --all-track-errors --schematic-parity --severity-error --format json -o "$DIR/fab-drc.json" "$PCB"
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

# --- what DRC doesn't check: drills in placed pads, near misses at the mask, paste on unplaced parts, the BOM's LCSC numbers --
r=0
"$KIPY" "$TOOLS/board_checks.py" "$DIR" > "$CHK/board.log" 2>&1 || r=$?
grep -v 'wxApp\|Fontconfig\|Debug:\|assert' "$CHK/board.log" | grep -v '^$' || true
[ $r = 0 ] || fail "board_checks.py found errors (above)"

OUT="$DIR/fab"
rm -rf "$OUT"
mkdir -p "$OUT/gerbers"

# --- the board: Gerbers (Protel extensions, as JLCPCB expects) and Excellon drill files in mm ----------------------
# (and the inner copper layers, as many as the board has: In1.Cu, In2.Cu, ... from the board's layer table)
INNER=$(sed -n '/^\t(layers/,/^\t)/p' "$PCB" | grep -o '"In[0-9]*\.Cu"' | tr -d '"' | sed 's/^/,/' | tr -d '\n')
cli pcb export gerbers -o "$OUT/gerbers" \
    --check-zones -l "F.Cu$INNER,B.Cu,F.Mask,B.Mask,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,Edge.Cuts" "$PCB"
echo "fab: copper layers: F.Cu${INNER},B.Cu"
cli pcb export drill -o "$OUT/gerbers/" --excellon-units mm --excellon-separate-th "$PCB"
# The exported files themselves, not KiCad's view of the board (issue #5): every plated hole against the inner planes' copper
GPY="$TOOLS/../../.toolchain/py/bin/python"
if [ -x "$GPY" ] && "$GPY" -c "import gerbonara, shapely" 2>/dev/null; then
    r=0
    GOUT=$(KIPY="$KIPY" "$GPY" "$TOOLS/gerber_hole_check.py" "$DIR") || r=$?
    echo "$GOUT" | tail -4
    [ $r = 0 ] || fail "a plated hole is too close to foreign copper on an inner layer in the Gerbers (gerber_hole_check.py)"
else
    fail "gerber_hole_check.py can't run: sh .toolchain/fetch.sh pcb installs gerbonara and shapely"
fi
(cd "$OUT/gerbers" && zip -q "../$NAME-gerbers.zip" ./*)

# --- assembly: the BOM (already JLCPCB's columns) and the placement with JLCPCB's column names -------------------
cp "$DIR/bom.csv" "$OUT/bom.csv"
# JLCPCB's placement corrections: LCSC's footprints (cached in lcsc/; only new parts are fetched), against ours
(cd "$DIR" && python3 "$JLC/jlc_lookup.py" --fetch --bom bom.csv --out lcsc) > "$OUT/lcsc-fetch.log" 2>&1 \
    || { tail -5 "$OUT/lcsc-fetch.log"; echo "fab: fetching LCSC's footprints failed ($OUT/lcsc-fetch.log)"; exit 1; }
r=0
"$KIPY" "$JLC/jlc_cpl.py" "$DIR" "$DIR/lcsc" > "$OUT/jlc_cpl.log" 2>&1 || r=$?
grep -v 'wxApp\|Fontconfig' "$OUT/jlc_cpl.log" | grep -i 'does not match\|disagree\|no LCSC\|jlc_cpl:' || true
if [ $r != 0 ]; then
    if [ "${FORCE:-0}" = 1 ]; then
        echo "fab: FORCE=1: placement corrections incomplete ($OUT/jlc_cpl.log). NOT FIT TO ORDER."
    elif [ $r = 1 ]; then                        # (jlc_cpl.py: 1 = parts to check)
        echo "fab: some parts need a look ($OUT/jlc_cpl.log, the lines above): fix them, or FORCE=1 for a preview only"
        exit 1
    else
        echo "fab: jlc_cpl.py failed ($OUT/jlc_cpl.log)"
        exit 1
    fi
fi
cli pcb export pos --format csv --units mm --side both --exclude-dnp -o "$OUT/pos-kicad.csv" "$PCB"
python3 - "$OUT/pos-kicad.csv" "$OUT/cpl.csv" "$DIR/bom.csv" "$DIR/jlc_cpl.json" "$DIR/jlc_cpl_fix.json" <<'EOF'
import csv, json, math, os, sys
src, dst, bom, fixes, by_hand = sys.argv[1:]
# jlc_cpl.json, per KiCad footprint: rotation (degrees, anticlockwise) and (dx, dy) in mm in the footprint's own
# frame, y up as the placement file is. Each part: its rotation plus the correction's, its position plus (dx, dy)
# turned by its rotation (jlcpcb_tool's README.md).
fix = {k: v for k, v in json.load(open(fixes)).items() if not k.startswith("_")} if os.path.exists(fixes) else {}
# jlc_cpl_fix.json, per designator, by hand: what jlc_cpl.py can't see (a polarity dot on a part with two alike pads),
# added on top
hand = {k: v for k, v in json.load(open(by_hand)).items() if not k.startswith("_")} if os.path.exists(by_hand) else {}
in_bom = set()
for row in csv.DictReader(open(bom)):
    in_bom.update(r.strip() for r in row["Designator"].split(","))
rows = list(csv.DictReader(open(src)))
with open(dst, "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["Designator", "Mid X", "Mid Y", "Rotation", "Layer"])
    n = fixed = 0
    for r in rows:
        if r["Ref"] not in in_bom:          # (test pads, the jumper, the USB plug's pads: copper, nothing to place)
            continue
        side = "Top" if r["Side"].lower().startswith("top") else "Bottom"
        x, y, a = float(r["PosX"]), float(r["PosY"]), float(r["Rot"])
        f = fix.get(r["Package"])
        if f:
            if side == "Bottom":
                sys.exit(f"fab: {r['Ref']} is on the bottom: jlc_cpl.json's corrections are for the top only")
            t = math.radians(a)
            x += f["dx"] * math.cos(t) - f["dy"] * math.sin(t)
            y += f["dx"] * math.sin(t) + f["dy"] * math.cos(t)
            a = (a + f["rotation"]) % 360
            fixed += 1
        h = hand.pop(r["Ref"], None)
        if h:
            if side == "Bottom":
                sys.exit(f"fab: {r['Ref']} is on the bottom: jlc_cpl_fix.json's corrections are for the top only")
            a = (a + h["rotation"]) % 360
            print(f"fab: {r['Ref']} turned {h['rotation']} more by hand (jlc_cpl_fix.json)")
        w.writerow([r["Ref"], f"{x:.4f}mm", f"{y:.4f}mm", f"{a:g}", side])
        n += 1
missing = in_bom - {r["Ref"] for r in rows}
if hand:
    sys.exit(f"fab: jlc_cpl_fix.json names parts that aren't placed: {', '.join(sorted(hand))}")
print(f"fab: cpl.csv: {n} parts, {fixed} turned or shifted for JLCPCB's footprints (jlc_cpl.json)" + (f"; in the BOM but not on the board: {', '.join(sorted(missing))}" if missing else ""))
EOF
rm -f "$OUT/pos-kicad.csv"

echo "fab: $OUT/$NAME-gerbers.zip (board), bom.csv + cpl.csv (assembly)"
echo "fab: order 4 layers at 1.6 mm (standard stackup), LeadFree HASL, Economic assembly (not OSP: it forces Standard); check each part's rotation in JLCPCB's assembly preview"
echo "fab: the USB-A tongue needs a 0.5 mm shim on its back for a snug fit in a socket"
