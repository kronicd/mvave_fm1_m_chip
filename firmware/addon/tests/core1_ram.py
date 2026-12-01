#!/usr/bin/env python3
"""Everything core 1 can reach from bus_core1_main must be in RAM: a flash (XIP) cache miss would stall it past the
bus's deadlines. Follows every direct branch and call in the firmware's disassembly (b, b.n, b.w, bl, the conditional
branches, cbz / cbnz); calls through registers are reported (they go through dmabus's RAM copy of its HAL, whose
targets are bus_dma.c's functions, checked here too).

    python3 firmware/addon/tests/core1_ram.py firmware/addon/build/fmx_addon.elf
"""
import collections
import re
import subprocess
import sys

elf = sys.argv[1]
objdump = sys.argv[2] if len(sys.argv) > 2 else "arm-none-eabi-objdump"
dis = subprocess.run([objdump, "-d", "--no-show-raw-insn", elf], capture_output=True, text=True, check=True).stdout
calls = collections.defaultdict(set)
addr = {}
indirect = set()
cur = None
BR = re.compile(r"\t(b|bl|blx|b\.n|b\.w|b[a-z]{2}(?:\.n|\.w)?|cbz|cbnz)\s+(?:r\d+,\s*)?[0-9a-f]+ <([^+>]+)")
veneer_target = {}      # a linker veneer (a long branch: RAM to flash, say) -> the address it jumps to
for line in dis.splitlines():
    m = re.match(r"^([0-9a-f]{8}) <(.+)>:$", line)
    if m:
        cur = m.group(2)
        addr[cur] = int(m.group(1), 16)
        continue
    if not cur:
        continue
    m = BR.search(line)
    if m and m.group(2) != cur:
        calls[cur].add(m.group(2))
    if re.search(r"\tblx\s+r\d+", line):
        indirect.add(cur)
    if cur.endswith("_veneer"):  # its literal: ldr pc, [pc] then .word <target>
        w = re.search(r"\t\.word\s+0x([0-9a-f]+)", line)
        if w:
            veneer_target[cur] = int(w.group(1), 16) & ~1
by_addr = {a: n for n, a in addr.items()}
for v, a in veneer_target.items():                 # follow a veneer to the function it reaches
    if a in by_addr:
        calls[v].add(by_addr[a])

roots = ["bus_core1_main"]
hal = ["rx_head", "tx_push", "tx_stream", "tx_busy", "tx_cut", "set_idle"]   # (bus_dma.c's, through the HAL copy)
if any(indirect & set(calls)) or indirect:
    roots += [h for h in hal if h in addr]
seen = set()
todo = list(roots)
while todo:
    f = todo.pop()
    if f in seen:
        continue
    seen.add(f)
    todo += list(calls.get(f, ()))
flash = sorted(f for f in seen if addr.get(f, 0) >> 28 == 1)
veneers = sorted(f for f in seen if f.endswith("_veneer"))   # a long branch out of core 1's code: never wanted
print(f"core 1: {len(seen)} functions reachable from bus_core1_main (and the HAL's targets); in flash: "
      f"{', '.join(flash) if flash else 'none'}; veneers: {', '.join(veneers) if veneers else 'none'}")
sys.exit(1 if flash or veneers else 0)
