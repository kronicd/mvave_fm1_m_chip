#!/bin/sh
# Build the addon firmware with the toolchain in .toolchain/ (run .toolchain/fetch.sh first).
#   firmware/addon/build.sh              -> build/fmx_addon.uf2 for the board (RP2354A)
#   firmware/addon/build.sh pico2        -> build-pico2/fmx_addon.uf2 for a Pico 2 wired the same way
#   firmware/addon/build.sh fmx_addon bytes (or pico2 bytes) -> the per-byte bus path (bus.c), in build[-pico2]-bytes/
#     (the default is the DMA bus path, bus_dma.c; "dma" is accepted too, and is the same as nothing)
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

BOARD=${1:-fmx_addon}
BUS=${2:-}
OUT="$HERE/build"
[ "$BOARD" = fmx_addon ] || OUT="$HERE/build-$BOARD"
case "$BUS" in
"" | dma) DMA=ON ;;
bytes) DMA=OFF; OUT="$OUT-bytes" ;;
*) echo "build.sh: the bus is dma (the default) or bytes, not '$BUS'" >&2; exit 1 ;;
esac
"$FMX_CMAKE" -S "$HERE" -B "$OUT" -DPICO_BOARD="$BOARD" -DFMX_BUS_DMA="$DMA" \
    -Dpicotool_DIR="$FMX_PICOTOOL_DIR" -Dpioasm_DIR="$FMX_PIOASM_DIR" -G "Unix Makefiles"
"$FMX_CMAKE" --build "$OUT" -j8
ls -l "$OUT"/fmx_addon.uf2 "$OUT"/fmx_addon.elf
