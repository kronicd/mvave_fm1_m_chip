#!/bin/sh
# Every power simulation in this folder, one after the other (ngspice; about 5 minutes). Exit 1 if any fails.
#   sh hardware/sd-mic-board/sim/run_all.sh
#   usb_power.sh       USB alone: the rail on U7 through Q1, no back-feed into U7
#   fm1_diode.sh       the FM-1 and USB together, in every order (the Q3 latch of issue #2)
#   usb_unplug.sh      USB pulled with the FM-1 on and the tab attached (issue #4: D5 and R73)
#   usb_boot_nohost.sh booting with the tab attached and no USB host (issue #4: U6 pin 5 open)
#   power_events.sh    the whole power path through every event: the FM-1 on / off / quick cycle, USB in / out in every
#                      state, the card in / out / writing on each supply
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
echo "sim: $SED_FLAVOUR sed, $AWK_FLAVOUR awk"
command -v ngspice >/dev/null || { echo "sim: no ngspice (brew / apt / port install ngspice)"; exit 2; }
fail=0
for s in usb_power fm1_diode usb_unplug usb_boot_nohost power_events; do
    printf '== %s\n' "$s"
    if out=$(sh "$s.sh" 2>&1); then echo "$out" | tail -1; else echo "$out" | grep -i 'fail' | head -8; echo "$out" | tail -1; fail=1; fi
done
[ $fail = 0 ] && echo "sims: all ok" || { echo "sims: FAILED"; exit 1; }
