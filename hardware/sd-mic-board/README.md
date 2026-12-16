# Building and ordering the FMX board

This folder is the FMX board's hardware: its schematic, its PCB and the files for a JLCPCB order. This page is for
anyone changing the board or ordering one.

- What the board is and how to use it: the [top-level README](../../README.md).
- How each circuit works, and why: [`DESIGN.md`](DESIGN.md).
- What to check before you order: [`human_todo.md`](../../human_todo.md).

Commands below run from the repo's top folder.

## Setting up

```sh
git clone --recursive https://github.com/kronicd/mvave_fm1_m_chip.git
cd mvave_fm1_m_chip
sh .toolchain/fetch.sh pcb      # Freerouting (with its Java) and easyeda2kicad, into .toolchain/
```

`--recursive` also fetches [`jlcpcb_tool`](https://github.com/kronicd/jlcpcb_tool), which the order scripts use. In a
clone made without it, run `git submodule update --init`.

You also need **KiCad 10**. The scripts look for it in `/Applications/KiCad/KiCad.app` (macOS); elsewhere, set
`KICAD` to its folder. Some scripts run in KiCad's own Python, written `$KIPY` below. On macOS that's:

```sh
KIPY=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
```

## What's in this folder

| File | What it is | Edit it? |
|---|---|---|
| `netlist.py` | Every part, its value and LCSC number, and which net each pin is on | Yes: the schematic's source |
| `layout.py` | Where each part goes on the schematic sheet | Yes |
| `sd-mic-board.kicad_sch` | The schematic, generated from the two files above | No: regenerate it |
| `nets.txt`, `bom.csv` | The net list and the bill of materials, generated with the schematic | No |
| `sd-mic-board.kicad_pcb` | The PCB: placed and routed, edited by hand in KiCad | Yes, in KiCad |
| `layout_pcb.py` | The script the PCB started from, and the routing steps (`dsn`, `finish`) | Rarely |
| `lib/` | Footprints and 3D models not in KiCad's library, and the copied regulator corner (`rpi_corner.json`). `fmx.pretty/` and `sdboard.pretty/` have a README with each footprint's source | When adding a part |
| `jlc_cpl.json`, `jlc_cpl_fix.json` | Part rotations for JLCPCB's assembly (worked out, and by hand) | Rarely |
| `sim/` | ngspice checks of the power paths: the FM-1 / USB hand-over, USB unplug, and booting with the tab and no host | When power changes |
| `DESIGN.md` | How it all works, and the open questions | Yes |

## Changing the schematic

Don't edit the schematic in KiCad: change `netlist.py` (and `layout.py` if a part is new), then regenerate it and run
the checks:

```sh
python3 hardware/tools/make_schematic.py hardware/sd-mic-board   # writes the .kicad_sch, nets.txt and bom.csv
hardware/tools/erc.sh hardware/sd-mic-board                      # KiCad's ERC, and a check against netlist.py
```

ERC should report one warning, `same_local_global_label` on 3V3_FM1, which is harmless. The net check should find no
differences.

Then bring the PCB up to date: open it in KiCad and use **Tools > Update PCB from Schematic** (F8). That keeps the
layout and adds or changes only what's new. New parts arrive unplaced and unrouted.

## Changing the PCB

The PCB is edited by hand in KiCad. Move parts, route, and save as usual. A few things to know:

- **Leave the locked copper alone.** The RP2354's corner (its regulator, copied from Raspberry Pi's design) and each
  decoupling capacitor's short tracks and vias are locked on purpose. Move them only together with their parts.
- **Close KiCad before running any script here.** The scripts edit the same files.
- **Check it with DRC** when you're done (below).

### Autorouting with Freerouting

To autoroute some or all of the board, Freerouting needs a `.dsn` file. **Don't use KiCad's File > Export >
Specctra DSN**: it leaves out things this board needs. Freerouting would then run tracks over the inner ground and
power layers, and through areas that must stay clear. Make the file with our script instead:

```sh
$KIPY hardware/sd-mic-board/layout_pcb.py dsn     # writes hardware/sd-mic-board/sd-mic-board.dsn
```

It adds what KiCad's export misses:
- the inner layers as power planes, so Freerouting only puts vias in them;
- keep-outs under the RP2354 and over Raspberry Pi's copied copper;
- a 0.3 mm margin along every board edge;
- a ring around the mic's sound hole.

Then route:

1. **Lock any tracks you want to keep** (select them in KiCad and press U), and save. Freerouting may rip up anything
   unlocked.
2. Open `sd-mic-board.dsn` in Freerouting, route, and save the result as `sd-mic-board.ses` in this folder.
3. Bring the routes back into the board, and clean up:

   ```sh
   $KIPY hardware/sd-mic-board/layout_pcb.py finish         # imports the routes, adds the copper pours
   $KIPY hardware/tools/prune_dangling.py hardware/sd-mic-board   # removes leftover track ends
   ```

Or do all of it in one go: `hardware/tools/pcb.sh hardware/sd-mic-board route` routes the board as saved. It keeps a
copy of the board first, as `sd-mic-board.kicad_pcb.before-route`.

**Freerouting will say about 3 connections are left.** That's expected. They're inside Raspberry Pi's regulator
corner, where copper pours (not tracks) make the connection, and the `.dsn` keeps Freerouting out of that area.
KiCad's DRC counts the pours and shows them connected. Don't try to route them.

`hardware/tools/pcb.sh hardware/sd-mic-board`, without `route`, rebuilds the whole board from scratch: outline,
placement, routing. **It throws away every hand edit**, so you'll rarely want it.

### Checking it (DRC)

```sh
/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli pcb drc --schematic-parity --severity-all \
    hardware/sd-mic-board/sd-mic-board.kicad_pcb
```

Check the board as saved, without `--refill-zones`: the Gerbers are made from the zone fills in the file (issue #5).
Refill the zones in KiCad (**B**) before you save.

Or in KiCad: **Inspect > Design Rules Checker**, with "Test for parity between PCB and schematic" ticked.

The board as it stands shows **no errors, nothing unconnected, and 13 warnings**. The warnings are expected:
- 3 for narrow copper between Raspberry Pi's paired vias, on the inner planes, as in their design;
- 6 for the card socket's and the line-in jack's outlines running past the board's edges, where those parts sit
  flush;
- 2 for outlines clipped by pads: J5's pin-1 circle by Q2's pad, and J1's outline by its own shield pad;
- 2 for J10's and C35's footprints differing from the library's: their paste is removed on the board (neither is fitted).

JLCPCB trims silkscreen at board edges and off pads, so none of these affect the board.

## Ordering from JLCPCB

```sh
hardware/tools/fab.sh hardware/sd-mic-board
```

This writes `hardware/sd-mic-board/fab/`: the Gerber zip for the board, and `bom.csv` and `cpl.csv` for assembly.
Before writing anything it checks, and stops on any failure (`FORCE=1` writes the files anyway, as a preview: not fit
to order):
- the schematic, `nets.txt` and `bom.csv` are what `make_schematic.py` makes from `netlist.py` and `layout.py` now;
- KiCad's ERC has no errors, and `netcheck.py` finds the drawing makes `netlist.py`'s connections;
- KiCad's DRC on the board as saved (no zone refill: the Gerbers are exported from the saved copper, issue #5) has no
  errors, nothing unrouted and no mismatch with the schematic;
- `board_checks.py`: no drill in a placed part's pad (issue #2), every BOM part on the board with an LCSC number; it
  warns of a via within 0.06 mm of a placed pad's mask opening (issue #4, J8.9) and of paste on an unplaced part (J10);
- after the export, `gerber_hole_check.py` reads the Gerbers themselves: each inner layer's copper pieces, and every
  plated hole 0.2 mm clear of copper of another net (it fails on the e21f752 files of issue #5).

`sh .toolchain/fetch.sh pcb` installs what the Gerber check needs (gerbonara, shapely).

**Stale fab files** are caught before a push: `.githooks/pre-push` runs `hardware/tools/fab_check.sh` on the newest commit
being pushed that touches `hardware/`. It checks that commit out in a scratch worktree, runs fab.sh there, and compares
the result with the committed `fab/` files (KiCad's dates aside). Enable it once per clone with
`git config core.hooksPath .githooks`. `hardware/tools/fab_check.sh [commit]` runs the same by hand.

It also fixes part rotations. JLCPCB places parts using its own footprints, whose orientations don't always match
KiCad's. `fab.sh` compares them pad by pad with `jlcpcb_tool`, saves the result in `jlc_cpl.json`, and applies the
fixes in `jlc_cpl_fix.json` for the few it can't work out.

Order settings: **4 layers, 1.6 mm, LeadFree HASL, Economic assembly, top side.** Not OSP: it forces Standard
assembly. Before you pay, check the assembly preview, especially L1's polarity dot, D1's cathode and U6's pin 1.
The full checklist is in [`human_todo.md`](../../human_todo.md), section 3.

To check part prices and stock for 5 boards:

```sh
python3 hardware/tools/jlcpcb_tool/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5
```

## What's on the panel

The order is one panel of three boards joined by mouse bites:

- **The main board** goes in the FM-1. It's based on Optimist's outline, so it fits where Optimist's SD board does,
  but 6 mm wider at the neck and head. It has four layers (signals on the outside, ground and 3.3 V planes inside),
  with every part on the top.
- **The USB tab** snaps off. It has a USB-A plug made from the board's own edge, the BOOT and RESET buttons, and
  the 5 V to 3.3 V supply for programming. A short flat cable joins it to J6 on the main board.
- **The expansion breakout** snaps off. A short flat cable from J7 on the main board brings seven spare RP2354
  pins out to labelled 2.54 mm holes. It also has the line-in's passives fitted and an empty footprint for the jack.

Both cables are straight 10-way 0.5 mm flat cables with same-side contacts (type A), lying flat. The USB-A plug
needs a 0.5 mm shim on its back to grip in a socket.
