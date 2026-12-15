#!/bin/sh
# TinyUSB for the addon's USB (the console's CDC port and the card's drive): the commit the Pico SDK 2.1.1 pins as its
# lib/tinyusb submodule, which .toolchain/fetch.sh doesn't initialise (its clone is --depth 1, no submodules).
# Into firmware/addon/third_party/tinyusb (not committed: .gitignore). CMakeLists.txt uses the SDK's own copy instead
# if that has been initialised. build.sh runs this when neither is there.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DST="$HERE/third_party/tinyusb"
REV=86ad6e56c1700e85f1c5678607a762cfe3aa2f47      # pico-sdk 2.1.1's lib/tinyusb (TinyUSB 0.18.0)
[ -f "$DST/src/tusb.h" ] && { echo "TinyUSB: $DST is there"; exit 0; }
rm -rf "$DST.tmp"
git init -q "$DST.tmp"
git -C "$DST.tmp" remote add origin https://github.com/hathach/tinyusb.git
git -C "$DST.tmp" fetch -q --depth 1 origin "$REV"
git -C "$DST.tmp" checkout -q FETCH_HEAD
mv "$DST.tmp" "$DST"
echo "TinyUSB $REV in $DST"
