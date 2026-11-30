#!/bin/sh
# KiCad's electrical rules check on a generated schematic, with KiCad's own libraries: every symbol checked against
# the library, every footprint found, every pin's electrical type checked. Fails on any violation.
#   hardware/tools/erc.sh hardware/sd-mic-board
# KICAD: the KiCad.app's folder (default /Applications/KiCad/KiCad.app).
set -e
DIR=$(cd "$1" && pwd)
NAME=$(basename "$DIR")
APP=${KICAD:-/Applications/KiCad/KiCad.app}
CLI="$APP/Contents/MacOS/kicad-cli"
SHARE="$APP/Contents/SharedSupport"
[ -x "$CLI" ] || { echo "erc: no kicad-cli at $CLI (set KICAD)"; exit 2; }
python3 - "$DIR/$NAME.kicad_sch" "$SHARE" "$DIR" <<'EOF'
import re, sys
sch, share, out = sys.argv[1:]
t = open(sch).read()
libs = sorted(set(re.findall(r'\(lib_id "([^:"]+):', t)) - {"local"})
fps = sorted(set(re.findall(r'\(property "Footprint" "([^:"]+):', t)) - {"sdboard"})
ent = lambda n, u, d="": f'  (lib (name "{n}")(type "KiCad")(uri "{u}")(options "")(descr "{d}"))\n'
open(f"{out}/sym-lib-table", "w").write("(sym_lib_table\n  (version 7)\n" + "".join(ent(l, f"{share}/symbols/{l}.kicad_sym") for l in libs)
    + ent("local", "${KIPRJMOD}/../symbols/local") + ")\n")
open(f"{out}/fp-lib-table", "w").write("(fp_lib_table\n  (version 7)\n" + "".join(ent(l, f"{share}/footprints/{l}.pretty") for l in fps)
    + ent("sdboard", "${KIPRJMOD}/../../refs/w0ts_optimist/hardware/sd-board/lib/sdboard.pretty", "Optimist (GPL-3.0), from refs/") + ")\n")
EOF
"$CLI" sch erc --severity-all --exit-code-violations --format report -o "$DIR/erc.rpt" "$DIR/$NAME.kicad_sch" 2>&1 | grep -v Fontconfig
echo "erc: $(grep -c '^\[' "$DIR/erc.rpt" || true) violations ($DIR/erc.rpt)"
