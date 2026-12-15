#!/bin/sh
# Build the addon firmware with the toolchain in .toolchain/ (run .toolchain/fetch.sh first).
#   firmware/addon/build.sh              -> build/fmx_addon.uf2 for the board (RP2354A)
#   firmware/addon/build.sh pico2        -> build-pico2/fmx_addon.uf2 for a Pico 2 wired the same way
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
TC=$(cd "$HERE/../../.toolchain" && pwd)
case "$(uname -s)-$(uname -m)" in
Darwin-x86_64) ENV="$TC/env.sh" ;;
Linux-x86_64) ENV="$TC/linux-x86_64/env.sh" ;;
*) echo "build.sh: no toolchain for $(uname -s)-$(uname -m) (see .toolchain/fetch.sh)" >&2; exit 1 ;;
esac
[ -f "$ENV" ] || { echo "build.sh: run sh .toolchain/fetch.sh first (again, if this checkout predates env.sh)" >&2; exit 1; }
. "$ENV"
[ -f "$PICO_SDK_PATH/lib/tinyusb/src/tusb.h" ] || sh "$HERE/fetch_tinyusb.sh"   # USB (once)

BOARD=${1:-fmx_addon}
OUT="$HERE/build"
[ "$BOARD" = fmx_addon ] || OUT="$HERE/build-$BOARD"
"$FMX_CMAKE" -S "$HERE" -B "$OUT" -DPICO_BOARD="$BOARD" \
    -Dpicotool_DIR="$FMX_PICOTOOL_DIR" -Dpioasm_DIR="$FMX_PIOASM_DIR" -G "Unix Makefiles"
"$FMX_CMAKE" --build "$OUT" -j8
ls -l "$OUT"/fmx_addon.uf2 "$OUT"/fmx_addon.elf
