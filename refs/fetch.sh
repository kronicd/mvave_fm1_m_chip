#!/bin/sh
# Re-fetch the reference repositories listed in README.md (shallow clones, as they were taken).
# Reading only: nothing builds from here now (the compatibility tests, tests/compat, were removed in 64de708).
#   sh refs/fetch.sh
set -e
cd "$(dirname "$0")"
export GIT_TERMINAL_PROMPT=0                    # (a repo that's gone asks for a login: fail instead, and carry on)
get() { [ -d "$1" ] || { git clone -q --depth 1 "$2" "$1" && rm -rf "$1/.git" && echo "fetched $1"; } || echo "FAILED $1 ($2)"; }
get jvitkauskas_m-card https://github.com/jvitkauskas/m-card
get w0ts_optimist https://github.com/w0ts/optimist
get w0ts_fm1-base https://github.com/w0ts/fm1-base
get w0ts_felucca-bsp https://github.com/w0ts/felucca-bsp
get jvitkauskas_m-bootloader https://github.com/jvitkauskas/m-bootloader   # (w0ts/m-bootloader is gone, 2026-12-15)
get jvitkauskas_m-apps https://github.com/jvitkauskas/m-apps
get jvitkauskas_clean-flash https://github.com/jvitkauskas/clean-flash
get isod89_sloop-fm1 https://github.com/isod89/sloop-fm1
get isod89_clipper-fm1 https://github.com/isod89/clipper-fm1
get aroum_fm1-custom-fw https://github.com/aroum/fm1-custom-fw
get AL-255_FM-1-RE https://github.com/AL-255/FM-1-RE
get ip2k_lunar-modulator https://github.com/ip2k/lunar-modulator
get joakimeriksson_fm1-emu https://github.com/joakimeriksson/fm1-emu
get kagaimiq_jielie https://github.com/kagaimiq/jielie
get cicloid_awesome-fm-1 https://github.com/cicloid/awesome-fm-1
get maxfridbe_mvave-fm1 https://github.com/maxfridbe/mvave-fm1
get fm1-dev_wiki https://github.com/fm1-dev/wiki
