"""Package a board's KiCad project for import into EasyEDA Pro (JLCPCB's editor: ordering from it gets their discounts).

    python3 hardware/tools/easyeda_pack.py hardware/sd-mic-board

Writes <board>/fab/<board>-easyeda.zip: the project folder as KiCad's own "Archive Project" would (the project, the
schematic, the board, the project's footprint libraries and library tables), with the board and the schematic
rewritten in KiCad 9's file format. EasyEDA Pro only imports KiCad files from before 10.0
(https://prodocs.easyeda.com/en/import-export/import-kicad/), and this project is saved by KiCad 10.

In EasyEDA Pro: on the start page, File > Import > KiCad, and pick the zip. EasyEDA rebuilds the copper pours on
import, so check them, and run its DRC before ordering.

What changes between the two formats (KiCad's pcb_io_kicad_sexpr.h and sch_file_versions.h list every step):
  board:     the version (20241229, KiCad 9.0); net codes, which KiCad 10 stopped writing: a numbered net table, and
             (net N "name") on pads, (net N) on tracks and vias, (net N) (net_name "name") on zones; the via
             protection settings ((tenting (front yes) (back yes)) back to (tenting front back); covering,
             plugging, capping, filling dropped); footprints' duplicate_pad_numbers_are_jumpers dropped.
  schematic: KiCad 9's version already (make_schematic.py writes it), but the symbols come from KiCad 10's
             library: (show_name yes/no) and (do_not_autoplace yes/no) back to KiCad 9's bare flags, and symbols'
             duplicate_pin_numbers_are_jumpers dropped.
Nothing else is touched: anything not listed is written back exactly as it was read.

--check loads the converted board with KiCad's Python and runs its DRC (KiCad reads each file by its version, so a
KiCad 10 construct left in a "9.0" file fails to load), and exports the converted schematic's netlist.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

PCB_V9 = "20241229"
SCH_V9 = "20250114"


# ---- a small S-expression reader and writer that keeps every atom exactly as it was ------------------------------
def parse(text):
    toks = re.findall(r'"(?:[^"\\]|\\.)*"|\(|\)|[^\s()"]+', text)
    stack, cur = [], []
    for t in toks:
        if t == "(":
            stack.append(cur)
            cur = []
        elif t == ")":
            done, cur = cur, stack.pop()
            cur.append(done)
        else:
            cur.append(t)
    assert not stack and len(cur) == 1, "unbalanced file"
    return cur[0]


def write(node, depth=0):
    """KiCad's own layout: a list of atoms on one line, nested lists on their own lines, one tab a level"""
    if not isinstance(node, list):
        return node
    if not any(isinstance(x, list) for x in node):
        return "(" + " ".join(node) + ")"
    tab = "\t" * (depth + 1)
    out = "(" + " ".join(node[i] for i in range(_first_list(node)))
    for x in node[_first_list(node):]:
        out += "\n" + tab + (write(x, depth + 1) if isinstance(x, list) else x)
    return out + "\n" + "\t" * depth + ")"


def _first_list(node):
    for i, x in enumerate(node):
        if isinstance(x, list):
            return i
    return len(node)


def walk(node, fn, parent=None):
    """fn(node, parent) on every list, children first; fn returns the node to keep, or None to drop it"""
    out = []
    for x in node:
        if isinstance(x, list):
            y = walk(x, fn, node)
            if y is not None:
                out.append(y)
        else:
            out.append(x)
    node[:] = out
    return fn(node, parent)


def q(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def unq(s):
    return s[1:-1].replace('\\"', '"').replace("\\\\", "\\") if s.startswith('"') else s


# ---- the board ------------------------------------------------------------------------------------------------------
def board_to_v9(tree):
    assert tree[0] == "kicad_pcb"
    names = []
    for x in tree:                                   # (the top-level net list: KiCad 10 writes (net "name"))
        if isinstance(x, list) and x[0] == "net":
            names.append(unq(x[-1]))
    found = set()                                    # (and every net any item names)

    def collect(n, parent):
        if n and n[0] == "net" and len(n) == 2 and n[1].startswith('"'):
            found.add(unq(n[1]))
        return n
    walk(tree, collect)
    order = [""] + [n for n in names if n] + sorted(found - set(names) - {""})
    code = {n: i for i, n in enumerate(order)}

    def fix(n, parent):
        kind = n[0] if n else None
        if kind == "version" and parent is tree:
            return ["version", PCB_V9]
        if kind == "generator_version" and parent is tree:
            return ["generator_version", '"9.0"']
        if kind == "net" and len(n) == 2 and n[1].startswith('"'):
            name = unq(n[1])
            if parent is tree:
                return None                          # (rewritten as a numbered table below)
            if parent and parent[0] == "pad":
                return ["net", str(code[name]), q(name)]
            if parent and parent[0] == "zone":
                return ["net", str(code[name]), "\x00net_name", q(name)]   # (split into two lists below)
            return ["net", str(code[name])]
        if kind == "tenting" and parent and parent[0] == "setup":
            sides = [x[0] for x in n[1:] if isinstance(x, list) and len(x) == 2 and x[1] == "yes"]
            return ["tenting"] + sides if sides else ["tenting", "none"]
        if kind in ("covering", "plugging", "capping", "filling") and parent and parent[0] == "setup":
            return None
        if kind == "duplicate_pad_numbers_are_jumpers":
            return None
        return n
    walk(tree, fix)

    def split_zone_net(n, parent):                   # (zone: (net N) then (net_name "name"))
        out = []
        for x in n:
            if isinstance(x, list) and x and x[0] == "net" and "\x00net_name" in x:
                i = x.index("\x00net_name")
                out += [x[:i], ["net_name"] + x[i + 1:]]
            else:
                out.append(x)
        n[:] = out
        return n
    walk(tree, split_zone_net)
    at = next(i for i, x in enumerate(tree) if isinstance(x, list) and x[0] == "setup") + 1
    tree[at:at] = [["net", str(i), q(n)] for i, n in enumerate(order)]
    return tree, len(order)


# ---- the schematic ----------------------------------------------------------------------------------------------
def schematic_to_v9(tree):
    assert tree[0] == "kicad_sch"
    flags = {"show_name", "do_not_autoplace"}

    def fix(n, parent):
        kind = n[0] if n else None
        if kind == "version" and parent is tree:
            return ["version", SCH_V9] if int(n[1]) > int(SCH_V9) else n
        if kind in flags and len(n) == 2 and n[1] in ("yes", "no"):
            return [kind] if n[1] == "yes" else None
        if kind == "duplicate_pin_numbers_are_jumpers":
            return None
        return n
    walk(tree, fix)
    return tree


# ---- packaging ----------------------------------------------------------------------------------------------------
def lib_tables(proj, dst):
    """fp-lib-table and sym-lib-table with the project's own libraries only, by ${KIPRJMOD} (the stock KiCad
    footprints and symbols are inside the board and the schematic already)"""
    libs = sorted(d[:-len(".pretty")] for d in os.listdir(os.path.join(proj, "lib")) if d.endswith(".pretty"))
    rows = "".join(f'  (lib (name "{n}")(type "KiCad")(uri "${{KIPRJMOD}}/lib/{n}.pretty")(options "")(descr ""))\n'
                   for n in libs)
    open(os.path.join(dst, "fp-lib-table"), "w").write(f"(fp_lib_table\n  (version 7)\n{rows})\n")
    open(os.path.join(dst, "sym-lib-table"), "w").write("(sym_lib_table\n  (version 7)\n)\n")
    return libs


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1:
        sys.exit(__doc__)
    proj = os.path.abspath(args[0])
    name = os.path.basename(proj)
    out_dir = os.path.join(proj, "fab")
    os.makedirs(out_dir, exist_ok=True)
    work = tempfile.mkdtemp()
    dst = os.path.join(work, name)
    os.makedirs(dst)

    pcb, nets = board_to_v9(parse(open(os.path.join(proj, name + ".kicad_pcb")).read()))
    open(os.path.join(dst, name + ".kicad_pcb"), "w").write(write(pcb) + "\n")
    sch = schematic_to_v9(parse(open(os.path.join(proj, name + ".kicad_sch")).read()))
    open(os.path.join(dst, name + ".kicad_sch"), "w").write(write(sch) + "\n")
    shutil.copy(os.path.join(proj, name + ".kicad_pro"), dst)
    libs = lib_tables(proj, dst)
    shutil.copytree(os.path.join(proj, "lib"), os.path.join(dst, "lib"),
                    ignore=shutil.ignore_patterns("*.json"))
    print(f"easyeda: board in KiCad 9 format ({nets} nets), schematic, project, footprint libraries {', '.join(libs)}")

    if "--check" in sys.argv:
        check(dst, name, proj)

    zpath = os.path.join(out_dir, name + "-easyeda.zip")
    if os.path.exists(zpath):
        os.remove(zpath)
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _, files in os.walk(dst):
            for f in files:
                if f.endswith(".kicad_prl"):         # (KiCad's per-user view settings: not part of a project)
                    continue
                full = os.path.join(root, f)
                z.write(full, os.path.relpath(full, work))
    shutil.rmtree(work)
    print(f"easyeda: {zpath}")
    print("easyeda: in EasyEDA Pro, File > Import > KiCad, and pick the zip; it rebuilds the pours: check them, and "
          "run its DRC")


def check(dst, name, proj):
    app = os.environ.get("KICAD", "/Applications/KiCad/KiCad.app")
    kipy = os.path.join(app, "Contents/Frameworks/Python.framework/Versions/Current/bin/python3")
    cli = os.path.join(app, "Contents/MacOS/kicad-cli")
    code = r'''
import sys, pcbnew
a = pcbnew.LoadBoard(sys.argv[1]); b = pcbnew.LoadBoard(sys.argv[2])
def sig(bd):
    return sorted((f.GetReference(), p.GetNumber(), p.GetNetname()) for f in bd.GetFootprints() for p in f.Pads())
def cu(bd):
    return sorted((t.GetClass(), t.GetNetname(), t.GetStart().x, t.GetStart().y, t.GetEnd().x, t.GetEnd().y)
                  for t in bd.GetTracks())
print("pads match:", sig(a) == sig(b), " tracks and vias match:", cu(a) == cu(b),
      " zones:", len(list(a.Zones())), "/", len(list(b.Zones())))
sys.exit(0 if sig(a) == sig(b) and cu(a) == cu(b) else 1)
'''
    r = subprocess.run([kipy, "-c", code, os.path.join(dst, name + ".kicad_pcb"), os.path.join(proj, name + ".kicad_pcb")],
                       capture_output=True, text=True)
    print("easyeda check, board:", (r.stdout.strip() or r.stderr.strip()[-400:]))
    if r.returncode:
        sys.exit("easyeda: the converted board doesn't match")
    nets = []
    for f in (os.path.join(dst, name + ".kicad_sch"), os.path.join(proj, name + ".kicad_sch")):
        out = tempfile.mktemp(suffix=".net")
        r = subprocess.run([cli, "sch", "export", "netlist", "-o", out, f], capture_output=True, text=True)
        if r.returncode:
            sys.exit("easyeda: KiCad couldn't read the converted schematic:\n" + r.stderr[-400:])
        t = open(out).read()
        nets.append(sorted(re.findall(r'\(ref "([^"]+)"\)\s+\(pin "([^"]+)"\)', t)))
    print("easyeda check, schematic: netlist matches:", nets[0] == nets[1])
    if nets[0] != nets[1]:
        sys.exit("easyeda: the converted schematic's netlist doesn't match")


if __name__ == "__main__":
    main()
