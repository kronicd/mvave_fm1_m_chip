"""Write <board>/<board>.kicad_sch from <board>/netlist.py and the symbols in hardware/symbols/ (KiCad's own,
fetched from gitlab.com/kicad/libraries/kicad-symbols, plus our own in symbols/local/). Every pin gets a net label
at its end (no wires), so the drawing reads as the netlist; KiCad's ERC can check it. Also writes nets.txt and
bom.csv next to it.

    python3 hardware/tools/make_schematic.py hardware/sd-mic-board

Before writing, it checks: every symbol pin is in the part's map (a net or NC), every map key is a real pin, every
net has at least two pins, and no net is driven by two power outputs. Layout is automatic and plain: parts in
columns by group. Tidy it in KiCad if you like; the nets are what matter.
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


SYMS = {lib: load(lib) for lib in sorted({p[1] for p in PARTS})}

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

# --- layout: parts packed in columns, in netlist order; boxes include the labels ---------------------------------
def box(lib, out):
    """the part's extent around its origin (sheet axes, y down), pins and their labels included"""
    x0 = x1 = y0 = y1 = 0.0
    for p in SYMS[lib][1]:
        length = len(out[p["number"]] or "") * 1.1 + 2
        px, py = p["x"], -p["y"]
        end = {0: (px - length, py), 180: (px + length, py), 90: (px, py + length), 270: (px, py - length)}[p["ang"]]
        for qx, qy in ((px, py), end):
            x0, x1, y0, y1 = min(x0, qx), max(x1, qx), min(y0, qy), max(y1, qy)
    return x0, y0 - 3, x1, y1 + 3           # (room for the reference and value)


PAGE_W, PAGE_H, MARGIN, GAP = 594, 420, 20, 6
place = {}
col_x, col_w, y = MARGIN, 0.0, MARGIN
for ref, lib, value, fp, lcsc, group, out in resolved:
    x0, y0, x1, y1 = box(lib, out)
    if y + (y1 - y0) > PAGE_H - MARGIN:
        col_x, col_w, y = col_x + col_w + GAP, 0.0, MARGIN
    place[ref] = (snap(col_x - x0 + 1.27), snap(y - y0 + 1.27))
    col_w = max(col_w, x1 - x0 + 2.54)
    y += y1 - y0 + GAP
if col_x + col_w > PAGE_W - MARGIN:
    sys.exit("does not fit the page")
LABEL_ANGLE = {0: 180, 180: 0, 90: 270, 270: 90}


def prop(name, value, x, y, hide=False):
    h = " (hide yes)" if hide else ""
    return f'(property "{name}" "{value}" (at {x} {y} 0) (effects (font (size 1.27 1.27)){h}))'


lines = [f'(kicad_sch (version 20250114) (generator "make_schematic.py") (generator_version "1.0")',
         f'(uuid "{ROOT}") (paper "A2")',
         f'(title_block (title "{TITLE}") (comment 1 "hardware/{NAME}/DESIGN.md; draft, not reviewed"))',
         "(lib_symbols", *[SYMS[k][0] for k in SYMS], ")"]
for ref, lib, value, fp, lcsc, group, out in resolved:
    x, y = place[ref]
    pins = SYMS[lib][1]
    flag = ref.startswith("#")
    ys = [p["y"] for p in pins]
    bom_flag = "yes" if in_bom(ref) else "no"
    pin_txt = " ".join(f'(pin "{n}" (uuid "{uid(ref, "pin", n)}"))' for n in dict.fromkeys(p["number"] for p in pins))
    lines.append(f'(symbol (lib_id "{lib}") (at {x} {y} 0) (unit 1) (exclude_from_sim no) (in_bom {bom_flag})'
                 f' (on_board {"no" if flag else "yes"}) (dnp no) (uuid "{uid(ref)}")'
                 f' {prop("Reference", ref, x, round(y - max(ys) - 2.54, 2), flag)}'
                 f' {prop("Value", value, x, round(y - min(ys) + 2.54, 2), flag)}'
                 f' {prop("Footprint", fp, x, y, True)} {prop("Datasheet", "", x, y, True)} {prop("LCSC", lcsc, x, y, True)}'
                 f' {pin_txt} (instances (project "{NAME}" (path "/{ROOT}" (reference "{ref}") (unit 1)))))')
    done = set()
    for p in pins:
        net = out[p["number"]]
        lx, ly = round(x + p["x"], 2), round(y - p["y"], 2)
        if (lx, ly) in done:          # (stacked hidden pins share one end: one label or flag)
            continue
        done.add((lx, ly))
        if net is None:
            lines.append(f'(no_connect (at {lx} {ly}) (uuid "{uid(ref, "nc", p["number"])}"))')
        elif flag:
            lines.append(f'(label "{net}" (at {lx} {ly} 0) (effects (font (size 1.27 1.27)) (justify left bottom))'
                         f' (uuid "{uid(ref, "lbl", p["number"])}"))')
        else:
            a = LABEL_ANGLE[p["ang"]]
            just = "right" if a == 180 else "left"
            lines.append(f'(label "{net}" (at {lx} {ly} {a}) (effects (font (size 1.27 1.27)) (justify {just} bottom))'
                         f' (uuid "{uid(ref, "lbl", p["number"])}"))')
lines.append('(sheet_instances (path "/" (page "1")))')
lines.append(")")
open(os.path.join(HERE, f"{NAME}.kicad_sch"), "w").write("\n".join(lines) + "\n")

if not os.path.exists(os.path.join(HERE, f"{NAME}.kicad_pro")):
    open(os.path.join(HERE, f"{NAME}.kicad_pro"), "w").write('{"meta": {"filename": "%s.kicad_pro", "version": 1}}\n' % NAME)

with open(os.path.join(HERE, "nets.txt"), "w") as f:
    for net in sorted(nets):
        f.write(f"{net:14s} {' '.join(sorted(nets[net]))}\n")

bom = collections.defaultdict(list)
for ref, lib, value, fp, lcsc, group, out in resolved:
    if in_bom(ref):
        bom[(value, fp, lcsc)].append(ref)
with open(os.path.join(HERE, "bom.csv"), "w") as f:
    f.write("Comment,Designator,Footprint,LCSC,Qty\n")
    for (value, fp, lcsc), refs in sorted(bom.items(), key=lambda kv: kv[1][0]):
        f.write(f'"{value}","{",".join(refs)}","{fp}","{lcsc}",{len(refs)}\n')

print(f"ok: {len(resolved)} parts, {len(nets)} nets -> {NAME}.kicad_sch, nets.txt, bom.csv")
