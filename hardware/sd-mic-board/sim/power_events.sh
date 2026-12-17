#!/bin/sh
# Every power event the board sees, as one model of the whole power path as built (2026-12-17), in ngspice:
#   the FM-1's 3.3 V (an LDO with its own output caps) through J12 / the cable, JP1, FB1, Q3 / Q4 / R70 / R71 onto 3V3;
#   3V3's capacitors (C3, C10, the 100 nF set) and VREG_AVDD's R15 / C12; the card's supply R72 / C30 and a card;
#   the USB tab: J4's VBUS from a host, D5, U7 (source only, with its body diode), C50 / C51, R73, Q1 / Q2 / R17-R19, Q5.
# Each event is a transient from a settled state, over the 2N7002's threshold range (Q2 / Q4 / Q5 1.0, 1.75, 2.5 V) and
# the FM-1 at 3.2 and 3.3 V. Generic MOSFETs and diodes (pmos.lib): the logic and the margins, not the parts' curves.
#   sh hardware/sd-mic-board/sim/power_events.sh            (exit 1 if any judged limit fails)
#   ONLY='USB out' R73=10k sh ...                           (only the events named so; R73's value for a what-if)
# Limits (RP2350 datasheet, section 6.1.7 / table 1688; SD and APS6404L: 2.7 V): VREG_AVDD (C12) >= 3.135 V and <= 3.63 V
# in every steady state; during an event the depth and the time under 3.135 V are printed; SD_VDD >= 2.7 V while the card
# writes (and through a USB handover while it writes; failures expected and named are printed KNOWN, not counted); no current back into a switched-off FM-1 (< 0.1 mA); after the event the rail settles where it should.
# Assumed, not measured (DESIGN.md): the FM-1's LDO 0.15 ohm with 22 uF after it, the cable 0.08 ohm / 40 nH, the host's
# VBUS 0.3 ohm / 0.5 uH, the board's own draw 40 mA (falling off below 1.5 V; 216 uA of it VREG_AVDD's, behind R15), a card of 4.7 uF drawing 100 mA writing
# (200 mA as a stress case), FB1 as 0.25 uH / 0.05 ohm damped by 120 ohm.
set -e
cd "$(dirname "$0")"
. ./portable.sh                 # (GNU or BSD sed / awk: sedi, calc)
W=$(mktemp -d)
cp pmos.lib "$W/"
fail=0
net() {   # $1 vfm, $2 q2, $3 q4, $4 q5, $5 FM-1 switch PWL, $6 USB switch PWL, $7 card-in PWL, $8 card current PWL, $9 tstop,
          # ${10} the host's VBUS (a PWL: plugging in, it rises over 0.5 ms)
cat <<EOT
* power events
.include pmos.lib
.model DSCH D (IS=3e-6 N=1.05 RS=0.04)
.model NQ2 NMOS (LEVEL=1 VTO=$2 KP=0.05)
.model NQ4 NMOS (LEVEL=1 VTO=$3 KP=0.05)
.model NQ5 NMOS (LEVEL=1 VTO=$4 KP=0.05)
.model SW1 SW(Ron=0.02 Roff=1e12 Vt=0.5)
* the FM-1: its LDO (switched), its output caps and its own load
Vfm FMS 0 $1
Rsrc FMS FMO 0.15
Sfm FMO FM CFM 0 SW1
Vcfm CFM 0 PWL($5)
Cfm FM 0 22u
Rfml FM 0 33
* J12-7 and the cable, a current probe (positive: into the board), JP1, FB1
Vprobe FM J12 0
Rcab J12 CA 0.08
Lcab CA JP 40n
Lfb JP FBM 0.25u
Rfbp JP FBM 120
Rfb FBM FB 0.05
* Q3 / Q4 / R70 / R71 (Q4's gate held low by the tab's Q5 through the cable)
XQ3 FB Q3G RAIL PFET
Cq3 Q3G RAIL 600p
R70 Q3G RAIL 100k
R71 FB Q4G 10k
Mq4 Q3G Q4G 0 0 NQ4
Ccab Q4G 0 30p
* 3V3: C3 10u, C10 4.7u, 13 x 100n; VREG_AVDD R15 / C12; the board's draw
C3 RAIL C3E 10u
Rc3 C3E 0 0.01
C10 RAIL 0 4.7u
Cdec RAIL 0 1.3u
R15 RAIL AVDD 33
C12 AVDD 0 4.7u
* VREG_AVDD's own draw (RP2350 datasheet Table 1693: 216 uA, hello_usb), through R15; the rest of the 40 mA is on RAIL
Bavdd AVDD 0 I={0.000216*min(1, max(v(AVDD),0)/1.5)}
Bld RAIL 0 I={0.039784*min(1, max(v(RAIL),0)/1.5)}
Rlk RAIL 0 1meg
* the card: R72 / C30, then the card itself through the socket (its caps and its draw)
R72 RAIL SDV 2.2
C30 SDV 0 10u
Sci SDV CARD CIN 0 SW1
Vcin CIN 0 PWL($7)
Ccard CARD CRE 4.7u
Rcre CRE 0 0.05
Bcard CARD 0 I={(v(CARD) > 1.0 ? 1 : max(v(CARD),0)) * v(ICARD)}
Vicard ICARD 0 PWL($8)
* the USB tab: a host's VBUS (switched, opened = floating), D5, U7, Q1 / Q2, Q5
Vhost HS 0 PWL(${10})
Rhost HS HSR 0.3
Lhost HSR HSL 0.5u
Shost HSL VB CUSB 0 SW1
Vcusb CUSB 0 PWL($6)
Cvb VB 0 100p
R18 VB Q2G 1k
R19 Q2G 0 10k
Dser VB VL DSCH
C50 VL 0 1u
Bldo VL USBOUT I={max(0,min(0.20,(min(3.3,v(VL)-0.25)-v(USBOUT))/0.5))}
Drev USBOUT VL DBODY
C51 USBOUT 0 1u
R73 USBOUT 0 ${R73:-2.2k}
XQ1 USBOUT Q1G RAIL PFET
Cq1 Q1G RAIL 600p
R17 Q1G RAIL 100k
Mq2 Q1G Q2G 0 0 NQ2
Mq5 Q4G USBOUT 0 0 NQ5
.options method=gear reltol=1e-4
.tran 5u $9
EOT
}
# ---- the events: name, FM-1 switch, USB switch, card in, card current, stop, then "window" times for the judging -------
# (PWL: a 1 is on / in; card current in A. Each starts settled: the first 20 ms are set-up, judged at the end of them)
ON="0 1"; OFF="0 0"
run() {   # name fmpwl usbpwl cinpwl icpwl tstop t_event t_end what_is_expected [known]
  # known: why a failure here is expected (a stress case, or one left to the bench), then the measurements it covers,
  # each with the floor it must still reach: "why|sd=2.2,avdd=3.09,settle=3.12" (sd: the SD_VDD minimum, avdd: the AVDD
  # minimum during a write, settle: AVDD after the event). Only those, only above their floors, print KNOWN; any other
  # failed check, or one of these below its floor, is a FAIL (issue #7: a waiver once masked a rail stuck at 2.464 V).
  name=$1; fm=$2; usb=$3; cin=$4; ic=$5; ts=$6; te=$7; tend=$8; expect=$9; known=${10:-}
  case "$name" in *"${ONLY:-}"*) ;; *) return 0 ;; esac
  case "$usb" in
    "0 0 "*) host="0 0 $te 0 $(calc "$te + 0.0005") 5" ;;   # (plugged in at te: VBUS rises over 0.5 ms)
    *) host="0 5" ;;
  esac
  worst=""
  for vfm in 3.2 3.3; do for q in "1.0 1.0 1.0" "1.75 1.75 1.75" "2.5 2.5 2.5" "2.5 1.75 1.0" "1.0 2.5 2.5"; do
    set -- $q
    net "$vfm" "$1" "$2" "$3" "$fm" "$usb" "$cin" "$ic" "$ts" "$host" > "$W/t.cir"
    cat >> "$W/t.cir" <<EOT
.control
run
meas tran pre_avdd FIND v(avdd) AT=$(awk -v t="$te" 'BEGIN{print t-0.0001}')
meas tran ev_min MIN v(avdd) FROM=$te TO=$tend
meas tran ev_max MAX v(avdd) FROM=$te TO=$tend
meas tran rail_min MIN v(rail) FROM=$te TO=$tend
meas tran sd_min MIN v(sdv) FROM=$te TO=$tend
meas tran end_avdd FIND v(avdd) AT=$tend
meas tran end_rail FIND v(rail) AT=$tend
meas tran end_vb FIND v(vb) AT=$tend
meas tran end_ifm FIND i(vprobe) AT=$tend
meas tran min_ifm MIN i(vprobe) FROM=$te TO=$tend
let back = -i(vprobe) * (i(vprobe) lt 0)
meas tran q_back INTEG back FROM=$te TO=$tend
let below = (v(avdd) lt 3.135) * (time gt $te) * (time lt $tend)
meas tran t_below INTEG below FROM=$te TO=$tend
.endc
.end
EOT
    out=$(cd "$W" && ngspice -b t.cir 2>/dev/null) || out=""   # (a failed run: counted below as "no numbers", not set -e quietly ending the script)
    g() { echo "$out" | awk -v k="$1" '$1 == k {print $3; exit}'; }
    line="$vfm $1/$2/$3 $(g pre_avdd) $(g ev_min) $(g ev_max) $(g rail_min) $(g sd_min) $(g end_avdd) $(g end_rail) $(g end_vb) $(g end_ifm) $(g min_ifm) $(g t_below) $(g q_back)"
    worst="$worst
$line"
  done; done
  echo "$worst" | awk -v name="$name" -v expected="$expect" -v known="$known" '
    NF >= 14 {
      n++; pre=$3; mn=$4; mx=$5; rmin=$6; sd=$7; ea=$8; er=$9; ev=$10; ei=$11; mi=$12; tb=$13; qb=$14
      if (n == 1 || mn < wmn) { wmn = mn; wmnc = $1 " V, Vth " $2 }
      if (n == 1 || mx > wmx) wmx = mx
      if (n == 1 || sd < wsd) wsd = sd
      if (n == 1 || tb > wtb) wtb = tb
      if (n == 1 || ea < wea) { wea = ea; weac = $1 " V, Vth " $2 }
      if (n == 1 || ea > wex) wex = ea
      if (n == 1 || mi < wmi) wmi = mi
      if (n == 1 || ev > wev) wev = ev
      if (n == 1 || ei < wei) wei = ei
      if (n == 1 || qb > wqb) wqb = qb
    }
    function judge(tag, val, msg) {
      if (tag in floor && val >= floor[tag]) kwhy = kwhy msg
      else { ok = 0; why = why msg }
    }
    END {
      if (n < 10) { printf "%-44s the simulation gave no numbers (%d of 10 runs)  FAIL\n", name, n; exit 1 }
      ok = 1; why = ""; kwhy = ""
      split(known, kp, "|"); nw = split(kp[2], kv, ",")
      for (i = 1; i <= nw; i++) { split(kv[i], kq, "="); floor[kq[1]] = kq[2] + 0 }
      # a failed check: waived only if known names it and the value is still above its floor
      # (the state after the event)
      if (expected == "on" && wea < 3.135) judge("settle", wea, " settles low (" sprintf("%.3f", wea) " V at " weac ")")
      if (expected == "off" && wex > 0.87) { ok = 0; why = why " still " sprintf("%.2f", wex) " V: above the POR re-arm (0.87 V)" }
      if (wmx > 3.63) { ok = 0; why = why " overshoot " sprintf("%.3f", wmx) " V" }
      if (expected == "write" && wsd < 2.7) judge("sd", wsd, " SD_VDD " sprintf("%.3f", wsd) " V")
      if (expected == "write" && wea < 3.135) judge("settle", wea, " settles low")
      # during the write itself, not only after it (issue #6): the minimum of VREG_AVDD over the burst
      if (expected == "write" && wmn < 3.135) judge("avdd", wmn, " AVDD " sprintf("%.4f", wmn) " V during the write")
      # a supply handover while the card writes (on, with a card current): the minimum of SD_VDD is judged too
      if (expected == "handover" && wea < 3.135) judge("settle", wea, " settles low (" sprintf("%.3f", wea) " V at " weac ")")
      if (expected == "handover" && wsd < 2.7) judge("sd", wsd, " SD_VDD " sprintf("%.3f", wsd) " V")
      # into J12-7: a lasting current back into the FM-1 fails; a brief one (the rail caps, before Q3 opens) is printed
      if (wei < -1e-4) { ok = 0; why = why " lasting back-feed " sprintf("%.2g", -wei) " A into J12-7" }
      bf = (wmi < -1e-4) ? sprintf("; back into J12-7 %.0f mA peak, %.1f uC", -wmi * 1000, wqb * 1e6) : ""
      printf "%-42s AVDD min %.3f V (%s), max %.3f, %.1f ms < 3.135 V; SD_VDD min %.3f; after %.3f%s  %s%s\n", \
        name, wmn, wmnc, wmx, wtb * 1000, wsd, wea, bf, ok ? (kwhy != "" ? "KNOWN (" kp[1] "):" : "ok") : "FAIL:", ok ? kwhy : why kwhy
      exit ok ? 0 : 1
    }' || fail=1
}
T=0.02
run "FM-1 switched on (no USB)"                 "0 0 $T 0 $(calc "$T + 1e-5") 1" "$OFF" "$OFF" "$OFF" 0.08 $T 0.08 on
run "FM-1 switched off (no USB)"                "$ON $T 1 $(calc "$T + 1e-5") 0" "$OFF" "$OFF" "$OFF" 0.5 $T 0.5 off
run "FM-1 off 20 ms, then on again (no USB)"    "$ON $T 1 $(calc "$T + 1e-5") 0 0.04 0 0.04001 1" "$OFF" "$OFF" "$OFF" 0.12 $T 0.12 on
run "USB in, FM-1 running"                      "$ON" "0 0 $T 0 $(calc "$T + 1e-5") 1" "$OFF" "$OFF" 0.1 $T 0.1 on
run "USB out, FM-1 running"                     "$ON" "$ON $T 1 $(calc "$T + 1e-5") 0" "$OFF" "$OFF" 0.5 $T 0.5 on
run "FM-1 on, USB already in"                   "0 0 $T 0 $(calc "$T + 1e-5") 1" "$ON" "$OFF" "$OFF" 0.08 $T 0.08 on
run "FM-1 off, USB in (board stays on USB)"     "$ON $T 1 $(calc "$T + 1e-5") 0" "$ON" "$OFF" "$OFF" 0.1 $T 0.1 on
run "USB in, FM-1 off (USB alone)"              "$OFF" "0 0 $T 0 $(calc "$T + 1e-5") 1" "$OFF" "$OFF" 0.08 $T 0.08 on
run "USB out, FM-1 off"                         "$OFF" "$ON $T 1 $(calc "$T + 1e-5") 0" "$OFF" "$OFF" 0.5 $T 0.5 off
run "card in, on the FM-1"                      "$ON" "$OFF" "0 0 $T 0 $(calc "$T + 1e-5") 1" "0 0.001" 0.06 $T 0.06 on
run "card in, on USB"                           "$OFF" "$ON" "0 0 $T 0 $(calc "$T + 1e-5") 1" "0 0.001" 0.06 $T 0.06 on
run "card writes 100 mA, on the FM-1"           "$ON" "$OFF" "$ON" "0 0.001 $T 0.001 $(calc "$T + 1e-5") 0.1 0.05 0.1 0.05001 0.001" 0.07 $T 0.07 write "bench: the FM-1's source impedance, issue #6|avdd=3.12"
run "card writes 200 mA (stress), on the FM-1"  "$ON" "$OFF" "$ON" "0 0.001 $T 0.001 $(calc "$T + 1e-5") 0.2 0.05 0.2 0.05001 0.001" 0.07 $T 0.07 write "stress|sd=2.6,avdd=3.08"
run "card writes 100 mA, on USB"                "$OFF" "$ON" "$ON" "0 0.001 $T 0.001 $(calc "$T + 1e-5") 0.1 0.05 0.1 0.05001 0.001" 0.07 $T 0.07 write
run "card pulled out mid-write, on the FM-1"    "$ON" "$OFF" "$ON $T 1 $(calc "$T + 1e-5") 0" "0 0.1" 0.06 $T 0.06 on
run "card pulled out mid-write, on USB"         "$OFF" "$ON" "$ON $T 1 $(calc "$T + 1e-5") 0" "0 0.1" 0.06 $T 0.06 on
run "USB in while the card writes (FM-1 on)"    "$ON" "0 0 $T 0 $(calc "$T + 1e-5") 1" "$ON" "0 0.1" 0.1 $T 0.1 handover "the handover dip, DESIGN.md|sd=2.4"
run "USB out while the card writes (FM-1 on)"   "$ON" "$ON $T 1 $(calc "$T + 1e-5") 0" "$ON" "0 0.1" 0.5 $T 0.5 handover "the handover dip, DESIGN.md|sd=2.2,settle=3.12"
rm -rf "$W"
[ $fail = 0 ] && echo "power events: ok" || { echo "power events: FAILED (above)"; exit 1; }
