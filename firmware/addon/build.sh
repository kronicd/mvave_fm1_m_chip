#!/bin/sh
# Build the addon firmware with the toolchain in .toolchain/ (run .toolchain/fetch.sh first).
#   firmware/addon/build.sh            -> build/fmx_addon.uf2 for the board (RP2354A)
#   firmware/addon/build.sh pico2      -> build-pico2/fmx_addon.uf2 for a Pico 2 wired the same way
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
TC=$(cd "$HERE/../../.toolchain" && pwd)
BOARD=${1:-fmx_addon}
OUT="$HERE/build"
[ "$BOARD" = fmx_addon ] || OUT="$HERE/build-$BOARD"
CMAKE="$TC/cmake/CMake.app/Contents/bin/cmake"
export PATH="$TC/arm-gcc/bin:$PATH"
export PICO_SDK_PATH="$TC/pico-sdk"
"$CMAKE" -S "$HERE" -B "$OUT" -DPICO_BOARD="$BOARD" \
    -Dpicotool_DIR="$TC/picotool/picotool" -G "Unix Makefiles"
"$CMAKE" --build "$OUT" -j8
ls -l "$OUT"/fmx_addon.uf2 "$OUT"/fmx_addon.elf
