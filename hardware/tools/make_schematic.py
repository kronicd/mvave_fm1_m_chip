"""Write <board>/<board>.kicad_sch from <board>/netlist.py (the parts and nets), <board>/layout.py (where they go) and
the symbols in hardware/symbols/ (KiCad's own, fetched from gitlab.com/kicad/libraries/kicad-symbols, plus our own in
symbols/local/). Also writes nets.txt and bom.csv next to it.

    python3 hardware/tools/make_schematic.py hardware/sd-mic-board

Before writing, it checks: every symbol pin is in the part's map (a net or NC), every map key is a real pin, every
net has at least two pins, no net is driven by two power outputs, and layout.py places every part. layout.py only
draws; the nets are the netlist's. hardware/tools/netcheck.py (run by erc.sh) checks that the drawing's connections
are the netlist's.
"""
import collections
import os
import re
import sys
import uuid

import importlib.util

if len(sys.argv) != 2:
    sys.exit(__doc__)
HERE = os.path.abspath(sys.argv[1])
NAME = os.path.basename(HERE)
SYMDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "symbols")
_spec = importlib.util.spec_from_file_location("netlist", os.path.join(HERE, "netlist.py"))
_mod = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_mod)
PARTS = _mod.PARTS
TITLE = getattr(_mod, "TITLE", NAME)
BOARD_ONLY = set(getattr(_mod, "BOARD_ONLY", ()))   # copper on the board (a PCB-edge plug), not parts: not in the BOM


def in_bom(ref):
    return not ref.startswith(("#", "TP", "JP")) and ref not in BOARD_ONLY
NS = uuid.uuid5(uuid.UUID("3b0f6a52-8c1e-4f7d-9a21-5e6d7c8b9a10"), NAME)
ROOT = str(uuid.uuid5(NS, "root"))
G = 2.54


def uid(*key):
    return str(uuid.uuid5(NS, "/".join(map(str, key))))


def snap(v):
    return round(round(v / G) * G, 2)


def block(text, name):
    i = text.index(f'(symbol "{name}"')
    depth = 0
    for j in range(i, len(text)):
        depth += text[j] == "("
        depth -= text[j] == ")"
        if depth == 0:
            return text[i:j + 1]
    raise ValueError(name)


PIN_RE = re.compile(r'\(pin (\w+) \w+\s*\(at ([-\d.]+) ([-\d.]+) (\d+)\)\s*\(length ([-\d.]+)\)\s*(\(hide yes\)\s*)?'
                    r'\(name "([^"]*)"[\s\S]*?\(number "([^"]*)"')


def load(lib_id):
    lib, name = lib_id.split(":")
    text = open(os.path.join(SYMDIR, lib, f"{name}.kicad_sym")).read()
    body = block(text, name)
    if "(extends" in body:
        sys.exit(f"{lib_id} extends another symbol: use the parent")
    pins = [dict(type=m[1], x=float(m[2]), y=float(m[3]), ang=int(m[4]), length=float(m[5]), hidden=bool(m[6]),
                 name=m[7], number=m[8]) for m in PIN_RE.finditer(body)]
    return body.replace(f'(symbol "{name}"', f'(symbol "{lib_id}"', 1), pins


SYMS = {lib: load(lib) for lib in sorted({p[1] for p in PARTS} | {"power:GND", "power:+3V3", "power:+5V", "power:+1V1"})}

# --- resolve and check ---------------------------------------------------------------------------------------------
errors = []
resolved = []          # (ref, lib, value, fp, lcsc, group, {pin_number: net or None})
for ref, lib, value, fp, lcsc, group, pinmap in PARTS:
    pins = SYMS[lib][1]
    numbers = {p["number"] for p in pins}
    out = {}
    for key, net in pinmap.items():
        hits = [p["number"] for p in pins if p["number"] == key] or [p["number"] for p in pins if p["name"] == key]
        if not hits:
            errors.append(f"{ref}: no pin '{key}' in {lib}")
        for n in hits:
            if n in out and out[n] != net:
                errors.append(f"{ref}: pin {n} given twice ({out[n]}, {net})")
            out[n] = net
    for n in sorted(numbers - set(out), key=lambda s: (len(s), s)):
        errors.append(f"{ref}: pin {n} ({[p['name'] for p in pins if p['number'] == n][0]}) not in the map")
    resolved.append((ref, lib, value, fp, lcsc, group, out))

nets = collections.defaultdict(list)
drivers = collections.defaultdict(list)
for ref, lib, *_, out in resolved:
    types = {p["number"]: p["type"] for p in SYMS[lib][1]}
    for n, net in out.items():
        if net is None:
            continue
        nets[net].append(f"{ref}.{n}")
        if types[n] == "power_out" or lib == "power:PWR_FLAG":
            drivers[net].append(ref)
for net, members in nets.items():
    real = [m for m in members if not m.startswith("#")]
    if len(real) < 2:
        errors.append(f"net {net}: only {members}")
for net, d in drivers.items():
    if len(d) > 1:
        errors.append(f"net {net}: driven by {d}")
if errors:
    print("\n".join(errors))
    sys.exit(1)

# --- layout: drawn by the board's layout.py, with the kit in sch_layout.py ---------------------------------------
def prop(name, value, x, y, hide=False, just="left", ang=0):
    j = "" if just == "center" else f" (justify {just})"
    return f'(property "{name}" "{value}" (at {x} {y} {ang}) (effects (font (size 1.27 1.27)){j}{" (hide yes)" if hide else ""}))'


sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sch_layout
L = sch_layout.Layout(SYMS, resolved, uid, NAME, ROOT)
_spec = importlib.util.spec_from_file_location("layout", os.path.join(HERE, "layout.py"))
_lay = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_lay)
_lay.build(L)
if L.unplaced():
    sys.exit(f"layout.py leaves parts unplaced: {', '.join(L.unplaced())}")

lines = [f'(kicad_sch (version 20250114) (generator "make_schematic.py") (generator_version "1.0")',
         f'(uuid "{ROOT}") (paper "{L.paper}")',
         f'(title_block (title "{TITLE}") (comment 1 "hardware/{NAME}/DESIGN.md; draft, not reviewed"))',
         "(lib_symbols", *[SYMS[k][0] for k in SYMS], ")"]
lines += L.emit(in_bom, prop)
lines.append('(sheet_instances (path "/" (page "1")))')
lines.append(")")
open(os.path.join(HERE, f"{NAME}.kicad_sch"), "w").write("\n".join(lines) + "\n")

if not os.path.exists(os.path.join(HERE, f"{NAME}.kicad_pro")):
    open(os.path.join(HERE, f"{NAME}.kicad_pro"), "w").write('{"meta": {"filename": "%s.kicad_pro", "version": 1}}\n' % NAME)

with open(os.path.join(HERE, "nets.txt"), "w") as f:
    for net in sorted(nets):
        f.write(f"{net:14s} {' '.join(sorted(nets[net]))}\n")

# one line per part: grouped by value and LCSC number (a part on two land patterns, such as Raspberry Pi's wide-pad
# 4.7 uF, is still one line: JLCPCB places from cpl.csv, and the BOM's footprint column is for reading), by value and
# footprint where there's no LCSC number
bom = collections.defaultdict(list)
fps = collections.defaultdict(list)
for ref, lib, value, fp, lcsc, group, out in resolved:
    if in_bom(ref):
        key = (value, lcsc, "" if lcsc else fp)
        bom[key].append(ref)
        if fp not in fps[key]:
            fps[key].append(fp)
with open(os.path.join(HERE, "bom.csv"), "w") as f:
    f.write("Comment,Designator,Footprint,LCSC,Qty\n")
    for key, refs in sorted(bom.items(), key=lambda kv: kv[1][0]):
        value, lcsc, _ = key
        f.write(f'"{value}","{",".join(refs)}","{" / ".join(fps[key])}","{lcsc}",{len(refs)}\n')

print(f"ok: {len(resolved)} parts, {len(nets)} nets -> {NAME}.kicad_sch, nets.txt, bom.csv")
