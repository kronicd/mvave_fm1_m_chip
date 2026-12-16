#!/bin/sh
# Fetch and set up the RP2354 build toolchain in .toolchain/ (nothing outside this folder is touched).
#   sh .toolchain/fetch.sh
# Then: firmware/addon/build.sh, and make -C firmware/addon/tests
#
# Shared by every host: pico-sdk, carlk3's library, epio (the PIO emulator the tests use).
# Per host: the Arm GCC, CMake, picotool, pioasm and the tests' Python venv.
#   macOS x86_64: in .toolchain/ itself (arm-gcc/, cmake/, picotool/), as it always was.
#   Linux x86_64: in .toolchain/linux-x86_64/ (needs cmake, a C/C++ compiler and python3-venv from the system).
# It writes env.sh (for build.sh) and env.mk (for the tests' Makefile): PATH and the tool paths for this host.
set -e
cd "$(dirname "$0")"
TC=$(pwd)

# `sh .toolchain/fetch.sh pcb`: only the PCB tools: Freerouting and a Java runtime for it (hardware/tools/pcb.sh), and
# easyeda2kicad in a venv, .toolchain/py/ (hardware/tools/fab.sh, through jlcpcb_tool's jlc_lookup.py --fetch)
if [ "${1:-}" = pcb ]; then
    FR=${FREEROUTING_URL:-https://github.com/freerouting/freerouting/releases/download/v2.6.0/freerouting-2.6.0.jar}
    case "$(uname -s)-$(uname -m)" in
    Darwin-x86_64) JRE_OS=mac; JRE_ARCH=x64 ;;
    Darwin-arm64) JRE_OS=mac; JRE_ARCH=aarch64 ;;
    Linux-x86_64) JRE_OS=linux; JRE_ARCH=x64 ;;
    *) echo "fetch.sh pcb: no setup for this host" >&2; exit 1 ;;
    esac
    mkdir -p freerouting
    echo "== freerouting"; [ -f freerouting/freerouting.jar ] || curl -sfL "$FR" -o freerouting/freerouting.jar
    echo "== java 25 (for freerouting)"
    ls -d freerouting/jre* >/dev/null 2>&1 || { curl -sfL "https://api.adoptium.net/v3/binary/latest/25/ga/$JRE_OS/$JRE_ARCH/jre/hotspot/normal/eclipse" -o jre.tgz \
        && tar xzf jre.tgz -C freerouting && rm jre.tgz && for d in freerouting/jdk-*; do mv "$d" "freerouting/jre-$(basename "$d")"; done; }
    echo "== python venv: easyeda2kicad (hardware/tools/fab.sh: LCSC's footprints, for the placement corrections)"
    [ -x py/bin/python ] || python3 -m venv py
    py/bin/python -c "import easyeda2kicad" 2>/dev/null || py/bin/pip install -q easyeda2kicad
    py/bin/python -c "import gerbonara, shapely" 2>/dev/null || py/bin/pip install -q gerbonara shapely   # (hardware/tools/gerber_hole_check.py, run by fab.sh)
    echo "DONE: hardware/tools/pcb.sh hardware/sd-mic-board, hardware/tools/fab.sh hardware/sd-mic-board"
    exit 0
fi
HOST="$(uname -s)-$(uname -m)"

case "$HOST" in
Darwin-x86_64)
    H="$TC"
    ARM_GCC=${ARM_GCC:-https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-darwin-x86_64-arm-none-eabi.tar.xz}
    CMAKE_URL=${CMAKE_URL:-https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-macos-universal.tar.gz}
    echo "== cmake"; [ -d cmake ] || { curl -sfL "$CMAKE_URL" -o cmake.tgz && mkdir cmake && tar xzf cmake.tgz -C cmake --strip-components=1 && rm cmake.tgz; }
    CM="$TC/cmake/CMake.app/Contents/bin/cmake"
    ;;
Linux-x86_64)
    H="$TC/linux-x86_64"
    mkdir -p "$H"
    ARM_GCC=${ARM_GCC:-https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-x86_64-arm-none-eabi.tar.xz}
    CM=$(command -v cmake) || { echo "fetch.sh: install cmake (e.g. apt install cmake)" >&2; exit 1; }
    ;;
*)
    echo "fetch.sh: no setup for $HOST yet (macOS x86_64 and Linux x86_64 are written)" >&2
    exit 1
    ;;
esac

echo "== arm gcc"; [ -d "$H/arm-gcc" ] || { curl -sfL "$ARM_GCC" -o gcc.txz && mkdir "$H/arm-gcc" && tar xJf gcc.txz -C "$H/arm-gcc" --strip-components=1 && rm gcc.txz; }
echo "== pico-sdk 2.1.1"; [ -d pico-sdk ] || git clone -q -b 2.1.1 --depth 1 https://github.com/raspberrypi/pico-sdk.git
echo "== carlk3's SD library"; [ -d no-OS-FatFS ] || git clone -q --depth 1 https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico.git no-OS-FatFS

# Arm's macOS x86_64 GCC 14.2 links Homebrew's libzstd (/usr/local/opt/zstd). Without Homebrew, build zstd here
# and point the compiler's binaries at it.
if [ "$HOST" = Darwin-x86_64 ] && otool -L arm-gcc/libexec/gcc/arm-none-eabi/*/cc1 2>/dev/null | grep -q /usr/local/opt/zstd && [ ! -e /usr/local/opt/zstd/lib/libzstd.1.dylib ]; then
    echo "== zstd (for the compiler)"
    [ -d zstd-1.5.6 ] || { curl -sfL https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz -o zstd.tgz && tar xzf zstd.tgz && rm zstd.tgz; }
    make -s -C zstd-1.5.6/lib -j8 lib-release >/dev/null
    mkdir -p zstd/lib && cp -L zstd-1.5.6/lib/libzstd.1.dylib zstd/lib/libzstd.1.dylib
    install_name_tool -id "$TC/zstd/lib/libzstd.1.dylib" zstd/lib/libzstd.1.dylib
    for f in arm-gcc/libexec/gcc/arm-none-eabi/*/* arm-gcc/bin/*; do
        if otool -L "$f" 2>/dev/null | grep -q /usr/local/opt/zstd; then
            install_name_tool -change /usr/local/opt/zstd/lib/libzstd.1.dylib "$TC/zstd/lib/libzstd.1.dylib" "$f" 2>/dev/null
            codesign -f -s - "$f" 2>/dev/null || true
        fi
    done
fi

echo "== picotool 2.1.1 (the SDK needs it to make RP2350 images)"
if [ ! -x "$H/picotool/picotool/picotool" ]; then
    [ -d picotool-src ] || git clone -q -b 2.1.1 --depth 1 https://github.com/raspberrypi/picotool.git picotool-src
    "$CM" -S picotool-src -B "$H/picotool-build" -DPICO_SDK_PATH="$TC/pico-sdk" -DCMAKE_INSTALL_PREFIX="$H/picotool" \
        -DPICOTOOL_FLAT_INSTALL=1 -DCMAKE_BUILD_TYPE=Release >/dev/null
    "$CM" --build "$H/picotool-build" -j8 >/dev/null
    "$CM" --install "$H/picotool-build" >/dev/null
fi

# The SDK's pioasm 2.1.1 doesn't include <cstdint>, which newer host compilers no longer pull in for it: build it
# here with the include forced, rather than let the firmware build make its own (and fail)
echo "== pioasm (the SDK's, built for this host)"
if [ ! -f "$H/pioasm/lib/cmake/pioasm/pioasmConfig.cmake" ]; then
    CXXFLAGS="-include cstdint" "$CM" -S pico-sdk/tools/pioasm -B "$H/pioasm-build" -DCMAKE_INSTALL_PREFIX="$H/pioasm" \
        -DCMAKE_BUILD_TYPE=Release >/dev/null
    "$CM" --build "$H/pioasm-build" -j8 >/dev/null
    "$CM" --install "$H/pioasm-build" >/dev/null
fi

# The tests' extras: epio runs spi_target.pio cycle by cycle (tests/pio); unicorn + capstone run core 1's code on an
# emulated Cortex-M33 (tests/timing). epio is pinned to a release tag; it fetches its own apio on first make.
echo "== epio v0.2.3 (tests/pio)"
[ -d epio ] || git clone -q -b v0.2.3 --depth 1 https://github.com/piersfinlayson/epio.git epio
[ -f "$H/epio/libepio.a" ] || {
    rm -rf epio/build                                # (a library built on another host would be reused)
    make -s -C epio lib >/dev/null
    mkdir -p "$H/epio" && cp epio/build/libepio.a "$H/epio/"
}
echo "== python venv: unicorn, capstone (tests/timing)"
[ -x "$H/venv/bin/python" ] || python3 -m venv "$H/venv"
"$H/venv/bin/python" -c 'import unicorn, capstone' 2>/dev/null || "$H/venv/bin/pip" install -q unicorn capstone

# env.sh: what build.sh and the tests' Makefile need on this host
cat > "$H/env.sh" <<EOF
# written by .toolchain/fetch.sh for $HOST
export PATH="$H/arm-gcc/bin:\$PATH"
export PICO_SDK_PATH="$TC/pico-sdk"
FMX_CMAKE="$CM"
FMX_PICOTOOL_DIR="$H/picotool/picotool"
FMX_PIOASM_DIR="$H/pioasm/lib/cmake/pioasm"
FMX_EPIO="$TC/epio"
FMX_EPIO_LIB="$H/epio/libepio.a"
FMX_PYTHON="$H/venv/bin/python"
EOF
# env.mk: the same, for the tests' Makefile
cat > "$H/env.mk" <<EOF
# written by .toolchain/fetch.sh for $HOST
ARM_GCC_BIN := $H/arm-gcc/bin
PIOASM := $H/pioasm/bin/pioasm
EPIO := $TC/epio
EPIO_LIB := $H/epio/libepio.a
PYTHON := $H/venv/bin/python
EOF
echo "DONE: firmware/addon/build.sh, make -C firmware/addon/tests"
