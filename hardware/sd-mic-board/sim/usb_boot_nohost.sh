#!/bin/sh
# Booting on the FM-1's power with the USB tab attached and no USB host (issue #4, second case). J4's VBUS is open. The
# RP2354's USB, as TinyUSB initialises it, pulls D+ up (1.5 k from the rail), and U6's steering diode (D+ to pin 5) then
# feeds whatever pin 5 is on. Checks the rail 490 ms after the FM-1's supply comes on: it should be ~3.2 V (the FM-1's
# 3.2 V less Q3), not stuck near 2.56 V on Q3's body diode with Q5 holding Q3 off.
#   sh hardware/sd-mic-board/sim/usb_boot_nohost.sh
# CASES (U6 pin 5 and D5):
#   as_built   no D5, pin 5 on VBUS (the board before 2026-12-16)
#   d5_j4      D5 and R73 fitted, pin 5 still on J4's VBUS (the board as drawn now)
#   d5_behind  D5 and R73, pin 5 moved behind D5 (onto U7's input)
#   d5_nc      D5 and R73, pin 5 unconnected
# Generic MOSFETs and diodes over the 2N7002's threshold range (Q2 / Q4 / Q5 each 1.0 .. 2.5 V): logic, not curves.
# Pass (d5_nc): rail >= 3.1 V at 490 ms in every threshold combination. The other cases are printed for comparison.
set -e
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
W=$(mktemp -d)
cp pmos.lib "$W/"
fail=0
run() {
  case=$1; q2=$2; q4=$3; q5=$4
  case $case in
    as_built)  LDO='Bldo VB USBOUT I={max(0,min(0.20,(min(3.3,v(VB)-0.25)-v(USBOUT))/0.5))}
Drev USBOUT VB DBODY
C50 VB 0 1u
Rvp VP VB 0.001' ;;
    d5_j4|d5_behind|d5_nc)  LDO='Bldo VL USBOUT I={max(0,min(0.20,(min(3.3,v(VL)-0.25)-v(USBOUT))/0.5))}
Drev USBOUT VL DBODY
Dser VB VL DSCH
C50 VL 0 1u
Rbld USBOUT 0 2.2k' ;;
  esac
  case $case in
    as_built|d5_j4) PIN5='Rvp VP VB 0.001' ;;
    d5_behind)      PIN5='Rvp VP VL 0.001' ;;
    d5_nc)          PIN5='Cvp VP 0 20p
Rvp VP 0 1e9' ;;                                  # (a floating pin: its leakage to the internal TVS)
  esac
  [ "$case" = as_built ] && LDO=$(echo "$LDO" | grep -v '^Rvp')
  cat > "$W/t.cir" <<EOT
* boot, no host, case $case
.include pmos.lib
.model DSCH D (IS=3e-6 N=1.05 RS=0.04)
.model DSTEER D (IS=1e-14 N=1.0 RS=1)
.model NQ2 NMOS (LEVEL=1 VTO=$q2 KP=0.05)
.model NQ4 NMOS (LEVEL=1 VTO=$q4 KP=0.05)
.model NQ5 NMOS (LEVEL=1 VTO=$q5 KP=0.05)
Vfms FMS 0 3.2
Sfm FMS FM CTL 0 SW1
.model SW1 SW(Ron=0.05 Roff=1e12 Vt=0.5)
Vctl CTL 0 PWL(0 0 5m 0 5.01m 1)
Cfm FM 0 47u
Rfb FM FB 0.05
XQ3 FB Q3G RAIL PFET
Cq3 Q3G RAIL 600p
R70 Q3G RAIL 100k
R71 FB Q4G 10k
Mq4 Q3G Q4G 0 0 NQ4
Rload RAIL 0 66
Crail RAIL 0 20u
Ccab Q4G 0 30p
$LDO
C51 USBOUT 0 1u
Cvb VB 0 100p
XQ1 USBOUT Q1G RAIL PFET
Cq1 Q1G RAIL 600p
R17 Q1G RAIL 100k
Mq2 Q1G Q2G 0 0 NQ2
R18 VB Q2G 1k
R19 Q2G 0 10k
Mq5 Q4G USBOUT 0 0 NQ5
* the RP2354's D+ pull-up (powered from the rail) and U6's steering diode into pin 5
Rpu RAIL DP 1.5k
Cdp DP 0 50p
Dst DP VP DSTEER
$PIN5
.tran 10u 500m
.meas tran rail_after FIND v(RAIL) at=490m
.meas tran vbus_after FIND v(VB) at=490m
.meas tran vp_after FIND v(VP) at=490m
.meas tran q4g_after FIND v(Q4G) at=490m
.meas tran usbout_after FIND v(USBOUT) at=490m
.end
EOT
  out=$(cd "$W" && ngspice -b t.cir 2>/dev/null) || out=""   # (a failed run shows as FAIL below, not a silent stop)
  g() { echo "$out" | awk -v k="$1" '$1 == k {print $3}'; }
  ra=$(g rail_after); vb=$(g vbus_after); vp=$(g vp_after); qg=$(g q4g_after); uo=$(g usbout_after)
  ok=$(awk -v r="$ra" 'BEGIN {print (r >= 3.1) ? "ok" : "FAIL"}')
  printf "%-9s Q2/Q4/Q5 Vth %s/%s/%s: rail %.3f V, VBUS %.3f, pin 5 %.3f, U7 out %.3f, Q4_G %.3f  %s\n" \
      "$case" "$q2" "$q4" "$q5" "$ra" "$vb" "$vp" "$uo" "$qg" "$ok"
  [ "$case" = d5_nc ] && [ "$ok" != ok ] && fail=1
  return 0
}
for case in as_built d5_j4 d5_behind d5_nc; do
  for q2 in 1.0 1.75 2.5; do
    for q45 in "1.0 1.0" "1.75 1.75" "2.5 2.5" "1.75 1.0"; do
      set -- $q45
      run $case $q2 $1 $2
    done
  done
done
rm -rf "$W"
[ $fail = 0 ] && echo "usb boot, no host: d5_nc ok" || { echo "usb boot, no host: d5_nc FAILED"; exit 1; }
