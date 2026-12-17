#!/bin/sh
# USB power path (DESIGN.md, "USB for programming"): Q1 (AO3401A) from the LDO's output onto 3V3, switched by Q2
# (2N7002) from VBUS. A DC check in ngspice (apt install ngspice), with generic LEVEL 1 MOSFETs (pmos.lib): it checks
# the circuit's logic and polarities, not the parts' real curves. Each case prints the 3V3 rail and the back-feed.
#   sh hardware/sd-mic-board/sim/usb_power.sh
# Pass: on USB the rail stays above the RP2350's 3.135 V minimum for USB_OTP_VDD / VREG_AVDD; with USB off and the
# FM-1's 3.3 V on the rail, no current flows back into the LDO.
set -e
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
W=$(mktemp -d)
cp pmos.lib "$W/"
NET="XQ1 USBOUT Q1G RAIL PFET
R17 Q1G RAIL 100k
Mn Q1G Q2G 0 0 NM
R18 VBUS Q2G 1k
R19 Q2G 0 10k"
fail=0
for vt in 1.0 2.5; do                        # the 2N7002's threshold, its datasheet's range
    sedi "s/^.model NM .*/.model NM NMOS (LEVEL=1 VTO=$vt KP=0.05)/" "$W/pmos.lib"
    for vbus in 4.75 5.0 5.25; do            # USB's VBUS range
        printf '* x\n.include pmos.lib\nVbus VBUS 0 %s\nVldo LDOIN 0 3.3\nRldo LDOIN USBOUT 0.01\nRload RAIL 0 82.5\n%s\n.op\n.control\nop\nprint v(rail)\n.endc\n.end\n' "$vbus" "$NET" > "$W/c.cir"
        rail=$(cd "$W" && ngspice -b c.cir 2>/dev/null | awk '/^v\(rail\)/ {print $3}')
        ok=$(awk -v r="$rail" 'BEGIN {print (r >= 3.135) ? "ok" : "FAIL"}')
        [ "$ok" = ok ] || fail=1
        printf "Vth %s V, USB on at %s V, 40 mA:    3V3 = %.4f V  %s\n" "$vt" "$vbus" "$rail" "$ok"
    done
    printf '* x\n.include pmos.lib\nVfm FMIN 0 3.3\nRfm FMIN RAIL 0.1\nRdead USBOUT 0 1k\nRbus VBUS 0 100k\n%s\n.op\n.control\nop\nprint v(usbout)\n.endc\n.end\n' "$NET" > "$W/c.cir"
    dead=$(cd "$W" && ngspice -b c.cir 2>/dev/null | awk '/^v\(usbout\)/ {print $3}')
    ok=$(awk -v v="$dead" 'BEGIN {print (v < 0.01) ? "ok" : "FAIL"}')
    [ "$ok" = ok ] || fail=1
    printf "Vth %s V, USB off, FM-1's 3.3 V on:  LDO output = %s V (back-feed %s A)  %s\n" "$vt" "$dead" \
        "$(awk -v v="$dead" 'BEGIN {printf "%.2g", v / 1000}')" "$ok"
done
rm -rf "$W"
[ $fail = 0 ] && echo "usb power: ok" || { echo "usb power: FAILED"; exit 1; }
