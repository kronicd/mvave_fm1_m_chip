"""Check that the drawn schematic makes the connections the netlist says: export the netlist with KiCad's own
kicad-cli and compare it with <board>/nets.txt (which make_schematic.py writes from netlist.py).

    python3 hardware/tools/netcheck.py hardware/sd-mic-board

Every net must contain the same pins, and a net the drawing names (a label or power symbol) must carry the name
netlist.py gives it. Exit status 1 on any difference. KICAD as in erc.sh.
"""
import os
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

if len(sys.argv) != 2:
    sys.exit(__doc__)
DIR = os.path.abspath(sys.argv[1])
NAME = os.path.basename(DIR)
if sys.platform == "linux" and not os.environ.get("KICAD"):
    CLI = "kicad-cli"
else:
    CLI = os.path.join(os.environ.get("KICAD", "/Applications/KiCad/KiCad.app"), "Contents/MacOS/kicad-cli")

with tempfile.TemporaryDirectory() as tmp:
    xml = os.path.join(tmp, "net.xml")
    r = subprocess.run([CLI, "sch", "export", "netlist", "--format", "kicadxml", "-o", xml,
                        os.path.join(DIR, f"{NAME}.kicad_sch")], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"netcheck: kicad-cli failed:\n{r.stdout}{r.stderr}")
    root = ET.parse(xml).getroot()

# what the drawing makes: pins (without power symbols and flags) grouped by net
drawn = {}
for net in root.iter("net"):
    pins = frozenset(f'{n.get("ref")}.{n.get("pin")}' for n in net.iter("node") if not n.get("ref").startswith("#"))
    if pins:
        drawn[pins] = net.get("name").lstrip("/")

# what netlist.py says
want = {}
for line in open(os.path.join(DIR, "nets.txt")):
    name, *pins = line.split()
    pins = frozenset(p for p in pins if not p.startswith("#"))
    if pins:
        want[pins] = name

bad = 0
for pins, name in sorted(want.items(), key=lambda kv: kv[1]):
    if pins in drawn:
        got = drawn[pins]
        if not got.startswith(("Net-", "unconnected-")) and got != name:
            print(f"net {name}: drawn as '{got}'")
            bad += 1
        continue
    bad += 1
    parts = [(set(d), d_name) for d, d_name in drawn.items() if d & pins]
    print(f"net {name}: not drawn as one net. wanted {sorted(pins)}")
    for d, d_name in parts:
        print(f"    drawn '{d_name}': has {sorted(d & pins)}" + (f"  and extra {sorted(d - pins)}" if d - pins else ""))
for pins, name in drawn.items():
    if pins not in want and not any(pins & w for w in want) and not name.startswith("unconnected-"):
        bad += 1
        print(f"drawn net '{name}' {sorted(pins)} is not in the netlist")
print(f"netcheck: {len(want)} nets, {bad} differences")
sys.exit(1 if bad else 0)
