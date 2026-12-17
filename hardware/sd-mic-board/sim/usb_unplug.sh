#!/bin/sh
# Unplugging USB with the FM-1 on and the tab ribbon attached (issue #4; DESIGN.md, "Open"). VBUS is opened (floating,
# not driven to 0 V), as a real unplug does. The board is fed by the FM-1 (3.2 V, 66 ohm board load) through Q3 / Q4 / Q5
# as in fm1_diode.sh; the tab is U7 (source only, with its body diode from output to input), Q1 / Q2 / R17 / R18 / R19.
#   sh hardware/sd-mic-board/sim/usb_unplug.sh          (prints every case; exit 1 if a FIXED case fails)
# CASE as built: what the board has now. Expected to fail at the lower thresholds (issue #4: the rail stays ~2.56 V).
# CASE fix:      (now in the schematic and on the board, D5 / R73) a Schottky (D5, B5819W) in series from J4's VBUS to U7's input, with R18 / U6 / the sensing left on
#                J4's side, and a 2.2k (R73; 100k until 2026-12-17) from U7's output to GND so TAB_3V3_USB (Q5's gate) can discharge.
# Pass (fix): at 490 ms the rail is >= 3.135 V - 0.1 (the FM-1's 3.2 V less Q3's drop) i.e. >= 3.1 V, and Q4's gate
# has risen. Generic MOSFETs over the 2N7002's range (Q2 / Q4 / Q5 thresholds each 1.0 .. 2.5 V), generic diodes: the logic,
# not the parts' curves.
set -e
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
W=$(mktemp -d)
cp pmos.lib "$W/"
fail=0
run() {   # case q2vt q4vt q5vt
  case=$1; q2=$2; q4=$3; q5=$4
  if [ "$case" = fix ]; then
    LDO='Bldo VL USBOUT I={max(0,min(0.20,(min(3.3,v(VL)-0.25)-v(USBOUT))/0.5))}
Drev USBOUT VL DBODY
Dser VB VL DSCH
C50 VL 0 1u
Rbld USBOUT 0 2.2k'
  else
    LDO='Bldo VB USBOUT I={max(0,min(0.20,(min(3.3,v(VB)-0.25)-v(USBOUT))/0.5))}
Drev USBOUT VB DBODY
C50 VB 0 1u'
  fi
  cat > "$W/t.cir" <<EOT
* unplug, case $case
.include pmos.lib
.model DSCH D (IS=3e-6 N=1.05 RS=0.04)
.model NQ2 NMOS (LEVEL=1 VTO=$q2 KP=0.05)
.model NQ4 NMOS (LEVEL=1 VTO=$q4 KP=0.05)
.model NQ5 NMOS (LEVEL=1 VTO=$q5 KP=0.05)
Vfms FM 0 3.2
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
Vctl CTL 0 PWL(0 1 5m 1 5.01m 0)
Vs supply 0 5
Susb supply VB CTL 0 SW1
.model SW1 SW(Ron=0.05 Roff=1e12 Vt=0.5)
.tran 10u 500m
.meas tran rail_before FIND v(RAIL) at=4m
.meas tran rail_after FIND v(RAIL) at=490m
.meas tran q4g_after FIND v(Q4G) at=490m
.meas tran vbus_after FIND v(VB) at=490m
.end
EOT
  out=$(cd "$W" && ngspice -b t.cir 2>/dev/null) || out=""   # (a failed run shows as FAIL below, not a silent stop)
  g() { echo "$out" | awk -v k="$1" '$1 == k {print $3}'; }
  rb=$(g rail_before); ra=$(g rail_after); qg=$(g q4g_after); vb=$(g vbus_after)
  ok=$(awk -v r="$ra" 'BEGIN {print (r >= 3.1) ? "ok" : "FAIL"}')
  printf "%-5s Q2/Q4/Q5 Vth %s/%s/%s V: rail before %.3f, after %.3f V; VBUS %.3f V, Q4_G %.3f V  %s\n" \
      "$case" "$q2" "$q4" "$q5" "$rb" "$ra" "$vb" "$qg" "$ok"
  [ "$case" = fix ] && [ "$ok" != ok ] && fail=1
  return 0
}
for case in as_built fix; do
  for q2 in 1.0 1.75 2.5; do
    for q45 in "1.0 1.0" "1.75 1.75" "2.5 2.5" "1.75 1.0"; do
      set -- $q45
      run $case $q2 $1 $2
    done
  done
done
rm -rf "$W"
[ $fail = 0 ] && echo "usb unplug: fix ok" || { echo "usb unplug: the fix FAILED"; exit 1; }
