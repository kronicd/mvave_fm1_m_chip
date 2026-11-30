#!/bin/sh
# Fetch and set up the RP2354 build toolchain in .toolchain/ (nothing outside this folder is touched).
#   sh .toolchain/fetch.sh
# Then: firmware/addon/build.sh
# macOS x86_64 as written (the Arm GCC, CMake download URLs). On another host, change ARM_GCC / CMAKE_URL.
set -e
cd "$(dirname "$0")"
TC=$(pwd)
ARM_GCC=${ARM_GCC:-https://developer.arm.com/-/media/Files/downloads/gnu/14.2.rel1/binrel/arm-gnu-toolchain-14.2.rel1-darwin-x86_64-arm-none-eabi.tar.xz}
CMAKE_URL=${CMAKE_URL:-https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-macos-universal.tar.gz}

echo "== cmake"; [ -d cmake ] || { curl -sfL "$CMAKE_URL" -o cmake.tgz && mkdir cmake && tar xzf cmake.tgz -C cmake --strip-components=1 && rm cmake.tgz; }
CM="$TC/cmake/CMake.app/Contents/bin/cmake"
echo "== arm gcc"; [ -d arm-gcc ] || { curl -sfL "$ARM_GCC" -o gcc.txz && mkdir arm-gcc && tar xJf gcc.txz -C arm-gcc --strip-components=1 && rm gcc.txz; }
echo "== pico-sdk 2.1.1"; [ -d pico-sdk ] || git clone -q -b 2.1.1 --depth 1 https://github.com/raspberrypi/pico-sdk.git
echo "== carlk3's SD library"; [ -d no-OS-FatFS ] || git clone -q --depth 1 https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico.git no-OS-FatFS

# Arm's macOS x86_64 GCC 14.2 links Homebrew's libzstd (/usr/local/opt/zstd). Without Homebrew, build zstd here
# and point the compiler's binaries at it.
if otool -L arm-gcc/libexec/gcc/arm-none-eabi/*/cc1 2>/dev/null | grep -q /usr/local/opt/zstd && [ ! -e /usr/local/opt/zstd/lib/libzstd.1.dylib ]; then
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
if [ ! -x picotool/picotool/picotool ]; then
    [ -d picotool-src ] || git clone -q -b 2.1.1 --depth 1 https://github.com/raspberrypi/picotool.git picotool-src
    "$CM" -S picotool-src -B picotool-build -DPICO_SDK_PATH="$TC/pico-sdk" -DCMAKE_INSTALL_PREFIX="$TC/picotool" \
        -DPICOTOOL_FLAT_INSTALL=1 -DCMAKE_BUILD_TYPE=Release >/dev/null
    "$CM" --build picotool-build -j8 >/dev/null
    "$CM" --install picotool-build >/dev/null
fi
echo "DONE: firmware/addon/build.sh"
