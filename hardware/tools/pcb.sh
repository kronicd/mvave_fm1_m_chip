#!/bin/sh
# Build a board's PCB: place (layout_pcb.py place), autoroute (Freerouting), finish (pours, stitching), prune
# (prune_dangling.py: copper that connects nothing), then DRC with the schematic-parity check.
#   hardware/tools/pcb.sh hardware/sd-mic-board          the whole board from scratch: REPLACES any hand edits
#   hardware/tools/pcb.sh hardware/sd-mic-board route    route the board as saved (moved / part-routed by hand): no
#                                                        placing, the .dsn from layout_pcb.py dsn. Save and close it
#                                                        in KiCad first. Lock (KiCad: U) any hand routes to keep:
#                                                        Freerouting may rip up unlocked ones.
# Needs KiCad (KICAD: the KiCad.app, default /Applications/KiCad/KiCad.app) and Freerouting with a Java runtime
# (FREEROUTING: the .jar, JAVA: java 25+; `sh .toolchain/fetch.sh pcb` puts both in .toolchain/).
set -e
DIR=$(cd "$1" && pwd)
NAME=$(basename "$DIR")
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
if [ "$(uname -s)" = Linux ] && [ -z "${KICAD:-}" ]; then   # (as fab.sh: the distribution's KiCad)
    CLI=$(command -v kicad-cli || true)
    KIPY=python3                                 # (KiCad's pcbnew module, from the system's Python)
else
    APP=${KICAD:-/Applications/KiCad/KiCad.app}
    KIPY="$APP/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
    CLI="$APP/Contents/MacOS/kicad-cli"
fi
FREEROUTING=${FREEROUTING:-$ROOT/.toolchain/freerouting/freerouting.jar}
JAVA=${JAVA:-$(ls -d "$ROOT"/.toolchain/freerouting/jre*/Contents/Home/bin/java "$ROOT"/.toolchain/freerouting/jre*/bin/java 2>/dev/null | head -1)}
command -v "$KIPY" >/dev/null || { echo "pcb: no KiCad Python at $KIPY (set KICAD)"; exit 2; }
[ -f "$FREEROUTING" ] && [ -x "$JAVA" ] || { echo "pcb: no Freerouting / java (sh .toolchain/fetch.sh pcb, or set FREEROUTING and JAVA)"; exit 2; }
quiet() { grep -v 'wxApp\|Fontconfig' || true; }
step() { r=0; (cd "$DIR" && "$KIPY" layout_pcb.py "$1" > "$DIR/.pcb_$1.log" 2>&1) || r=$?; quiet < "$DIR/.pcb_$1.log"; rm -f "$DIR/.pcb_$1.log"; [ $r = 0 ] || { echo "pcb: $1 failed"; exit 1; }; }
rm -f "$DIR/$NAME.dsn"
if [ "${2:-}" = route ]; then
    cp "$DIR/$NAME.kicad_pcb" "$DIR/$NAME.kicad_pcb.before-route"    # (a copy of the hand-edited board)
    echo "pcb: routing the board as saved (a copy in $NAME.kicad_pcb.before-route)"
    step dsn
else
    step place
fi
rm -f "$DIR/$NAME.ses"
"$JAVA" -jar "$FREEROUTING" -de "$DIR/$NAME.dsn" -do "$DIR/$NAME.ses" -mp ${PASSES:-40} --gui.enabled=false 2>&1 \
    | grep -i 'auto-rout\|completed\|unrouted\|error' | tail -5 || true
[ -f "$DIR/$NAME.ses" ] || { echo "pcb: Freerouting wrote no session"; exit 1; }
step finish
# leftover copper that connects nothing: the copied corner's cut-off tracks, vias orphaned by finish's cleanup, slivers
"$KIPY" "$ROOT/hardware/tools/prune_dangling.py" "$DIR" 2>&1 | grep -v 'wxApp\|Fontconfig\|memory leak' || true
"$CLI" pcb drc --schematic-parity --severity-all --refill-zones --format report -o "$DIR/drc.rpt" "$DIR/$NAME.kicad_pcb" 2>&1 | quiet
grep -E '^\*\* (Found|ERC|DRC)|^\*\*' "$DIR/drc.rpt" | head -10
