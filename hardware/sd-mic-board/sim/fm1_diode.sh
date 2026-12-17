#!/bin/sh
# The FM-1's 3.3 V onto the board and the USB tab's, together (DESIGN.md, "The Q3 / Q4 latch, and its fix"): Q3
# (AO3401A) from FB1's output (3V3_FB) onto 3V3, switched by Q4 (2N7002), its gate from 3V3_FB through R71 and held low
# by the tab's Q5 (2N7002, gate on U7's output TAB_3V3_USB) through the cable; the tab's U7 (a regulator model: 3.3 V
# out, following VBUS - 0.25 V below that), Q1 / Q2 / R17 / R18 / R19 as built. Generic MOSFETs (pmos.lib): the logic
# and polarities, not the parts' real curves; both ends of the 2N7002's threshold range.
#   sh hardware/sd-mic-board/sim/fm1_diode.sh
# One transient per case, the FM-1 at 3.2 and 3.3 V: the FM-1 alone, then USB in, the FM-1 switched off with USB in
# (where Q3 used to latch on and feed J12-7), the FM-1 on again, USB out, USB in again. Pass: the FM-1 alone keeps the
# rail >= 3.135 V (VREG_AVDD, USB_OTP_VDD); on USB the rail is >= 3.135 V; with the FM-1 off and USB in, under 0.1 mA
# flows back out through J12-7 (into its 33 ohm load). Plugging USB in or out while the FM-1 runs dips the rail (the
# RP2354 resets): printed, not judged.
set -e
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
W=$(mktemp -d)
cp pmos.lib "$W/"
fail=0
for vt in 1.0 1.75 2.5; do
  sedi "s/^.model NM .*/.model NM NMOS (LEVEL=1 VTO=$vt KP=0.05)/" "$W/pmos.lib"
  for vfm in 3.2 3.3; do
    cat > "$W/t.cir" <<EOT
* FM-1 and USB power sequencing
.include pmos.lib
Vfms FMS 0 $vfm
Sfm FMS FM CTL 0 SW1
.model SW1 SW(Ron=0.05 Roff=1e12 Vt=0.5)
Vimeas FM FMJ 0
Rfm FM 0 33
Cfm FM 0 47u
Rfb FMJ FB 0.05
XQ3 FB Q3G RAIL PFET
Cq3 Q3G RAIL 600p
R70 Q3G RAIL 100k
R71 FB Q4G 10k
Mq4 Q3G Q4G 0 0 NM
Rload RAIL 0 20.6
Crail RAIL 0 30u
Ccab Q4G 0 30p
Bldo LDOX 0 V = { min(3.3, max(0, v(vb) - 0.25)) }
Rldo LDOX USBOUT 0.5
Cldo USBOUT 0 1u
XQ1 USBOUT Q1G RAIL PFET
Cq1 Q1G RAIL 600p
R17 Q1G RAIL 100k
Mq2 Q1G Q2G 0 0 NM
R18 VB Q2G 1k
R19 Q2G 0 10k
Mq5 Q4G USBOUT 0 0 NM
Vctl CTL 0 PWL(0 1 7m 1 7.01m 0 12m 0 12.01m 1)
Vbus VB 0 PWL(0 0 3m 0 3.2m 5 16m 5 17m 0 20m 0 21m 5 23m 5)
.tran 2u 26m
.control
run
meas tran alone FIND v(rail) AT=2.9m
meas tran usb FIND v(rail) AT=6.9m
meas tran fmoff_i FIND i(Vimeas) AT=11.9m
meas tran fmoff_rail FIND v(rail) AT=11.9m
meas tran worst_back MIN i(Vimeas) FROM=7.5m TO=12m
meas tran min_plug MIN v(rail) FROM=2.9m TO=7m
meas tran min_unplug MIN v(rail) FROM=16m TO=20m
.endc
.end
EOT
    out=$(cd "$W" && ngspice -b t.cir 2>/dev/null) || out=""   # (a failed run shows as FAIL below, not a silent stop)
    g() { echo "$out" | awk -v k="$1" '$1 == k {print $3}'; }
    alone=$(g alone); usb=$(g usb); back=$(g worst_back); fmrail=$(g fmoff_rail); mp=$(g min_plug); mu=$(g min_unplug)
    ok=$(awk -v a="$alone" -v u="$usb" -v r="$fmrail" -v b="$back" \
        'BEGIN {print (a >= 3.135 && u >= 3.135 && r >= 3.135 && b > -1e-4) ? "ok" : "FAIL"}')
    [ "$ok" = ok ] || fail=1
    printf "Vth %s V, FM-1 %s V: alone %.3f V, USB %.3f V, FM-1 off w/ USB: rail %.3f V back-feed %.2g A; plug dip to %.2f V, unplug to %.2f V  %s\n" \
        "$vt" "$vfm" "$alone" "$usb" "$fmrail" "$(awk -v b="$back" 'BEGIN {printf "%.2g", (b < 0 ? -b : b)}')" "$mp" "$mu" "$ok"
  done
done
rm -rf "$W"
[ $fail = 0 ] && echo "fm1 diode: ok" || { echo "fm1 diode: FAILED"; exit 1; }
