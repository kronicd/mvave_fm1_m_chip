#!/bin/sh
# The FM-1's 3.3 V onto the board (DESIGN.md, "Power"): Q3 (AO3401A) from FB1's output (3V3_FB) onto 3V3, switched by
# Q4 (2N7002) from 3V3_FB, R70 holding Q3 off. A DC check in ngspice with the generic MOSFETs of pmos.lib (logic and
# polarity, not the parts' real curves), at both ends of the 2N7002's threshold range:
#   sh hardware/sd-mic-board/sim/fm1_diode.sh
# Pass: on the FM-1's supply alone, at the board's worst case (160 mA), the rail stays above the RP2350's 3.135 V
# (USB_OTP_VDD); with the FM-1 off (its rail a 33 ohm load, 100 mA) and the USB tab's 3.3 V on the board's rail, under
# 10 uA flows back out through J12-7; with both on, the rail holds.
set -e
cd "$(dirname "$0")"
W=$(mktemp -d)
cp pmos.lib "$W/"
NET="Rfb FM FB 0.05
XQ3 FB Q3G RAIL PFET
R70 Q3G RAIL 100k
Mn Q3G FB 0 0 NM
Rload RAIL 0 20.6"
fail=0
run() {   # $1: the sources, $2: what to print
    printf '* x\n.include pmos.lib\n%s\n%s\n.op\n.control\nop\nprint %s\n.endc\n.end\n' "$1" "$NET" "$2" > "$W/c.cir"
    (cd "$W" && ngspice -b c.cir 2>/dev/null | awk -v w="$2" '$1 == w {print $3}')
}
for vt in 1.0 2.5; do
    sed -i.bak "s/^.model NM .*/.model NM NMOS (LEVEL=1 VTO=$vt KP=0.05)/" "$W/pmos.lib"
    rail=$(run "Vfm FM 0 3.3" "v(rail)")
    ok=$(awk -v r="$rail" 'BEGIN {print (r >= 3.135) ? "ok" : "FAIL"}'); [ "$ok" = ok ] || fail=1
    printf "Vth %s V, FM-1 on, USB off, 160 mA:       3V3 = %.4f V  %s\n" "$vt" "$rail" "$ok"
    # (the back-feed: the current from 3V3_FB through FB1 into the switched-off FM-1's rail, its 33 ohm load)
    v=$(run "Rfm FM 0 33
Vusb USB 0 3.3
Rusb USB RAIL 0.01" "v(fm)")
    ia=$(awk -v v="$v" 'BEGIN {printf "%.3g", v / 33}')
    ok=$(awk -v i="$ia" 'BEGIN {print (i < 10e-6) ? "ok" : "FAIL"}'); [ "$ok" = ok ] || fail=1
    printf "Vth %s V, FM-1 off, USB on:              J12-7 = %s V, back-feed %s A  %s\n" "$vt" "$v" "$ia" "$ok"
    rail=$(run "Vfm FM 0 3.3
Vusb USB 0 3.3
Rusb USB RAIL 0.01" "v(rail)")
    ok=$(awk -v r="$rail" 'BEGIN {print (r >= 3.135) ? "ok" : "FAIL"}'); [ "$ok" = ok ] || fail=1
    printf "Vth %s V, both on:                       3V3 = %.4f V  %s\n" "$vt" "$rail" "$ok"
done
rm -rf "$W"
[ $fail = 0 ] && echo "fm1 diode: ok" || { echo "fm1 diode: FAILED"; exit 1; }
