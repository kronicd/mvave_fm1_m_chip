#!/usr/bin/env python3
"""Core 1's cost per byte, measured: m33_harness.c (the engine built for the RP2354 with the firmware's compiler and
flags) runs on an emulated Cortex-M33 (unicorn); every sdemu_step() call's instructions are counted, by the kind of
byte it handled. Then the counts are checked against the time a byte takes on the wire.

    python3 firmware/addon/tests/timing/step_cost.py ELF [--sys-mhz 150] [--spi-mhz 20]

Cycles from instructions, by the Cortex-M33's timings (its Technical Reference Manual): every executed instruction
is decoded (capstone) and charged 1 cycle, +1 for a load (LDR/LDRB/...), 1 + n for LDM / POP / PUSH of n registers,
+2 for a branch actually taken (the pipeline refills), up to 12 for a divide. RAM is zero wait state (core 1 runs
from SRAM). The bus loop's own work around each step (BUS_OVERHEAD, bus.c: FSTAT checks, the RX pop, the TX push,
the loop branch) is added on top.

The budget, from bus.c's lockstep: a step's reply must be queued before the next byte has fully arrived, so every
step that produces a reply that matters must fit in one byte time. A step whose reply is 0xFF anyway (the command
bytes before the last) may run long: its slot goes out as the idle byte, which is the same.
"""
import struct
import sys

import capstone
from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP

KINDS = ["idle", "command byte", "command's last byte", "data in", "data out", "other", "crc1", "crc2", "block out",
         "deselect", "write token", "stop token"]
BUS_OVERHEAD = 10         # bus.c's loop beyond the harness's copy of it: 3 PIO register accesses (+2 wait states
                          # each, the bus fabric's), the FSTAT test's branch back to the loop's top (2)


def load_elf(path):
    d = open(path, "rb").read()
    e_phoff, = struct.unpack_from("<I", d, 0x1C)
    e_phentsize, e_phnum = struct.unpack_from("<HH", d, 0x2A)
    segs = []
    for i in range(e_phnum):
        p_type, p_off, p_vaddr, _, p_filesz, p_memsz, _, _ = struct.unpack_from("<8I", d, e_phoff + i * e_phentsize)
        if p_type == 1:
            segs.append((p_vaddr, d[p_off:p_off + p_filesz], p_memsz))
    e_entry, = struct.unpack_from("<I", d, 0x18)
    # symbols
    e_shoff, = struct.unpack_from("<I", d, 0x20)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", d, 0x2E)
    shdrs = [struct.unpack_from("<10I", d, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    syms = {}
    for sh in shdrs:
        if sh[1] == 2:  # SYMTAB
            strtab = shdrs[sh[6]]
            for j in range(sh[5] // 16):
                st_name, st_value, st_size, st_info, _, _ = struct.unpack_from("<IIIBBH", d, sh[4] + j * 16)
                n = d[strtab[4] + st_name:d.index(b"\0", strtab[4] + st_name)].decode()
                if n:
                    syms[n] = st_value & ~1
    return segs, e_entry, syms


def main():
    elf = sys.argv[1]
    sys_mhz = float(sys.argv[sys.argv.index("--sys-mhz") + 1]) if "--sys-mhz" in sys.argv else 150.0
    spi_mhz = float(sys.argv[sys.argv.index("--spi-mhz") + 1]) if "--spi-mhz" in sys.argv else 20.0
    segs, entry, syms = load_elf(elf)
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.mem_map(0x20000000, 0x00100000)
    for vaddr, data, memsz in segs:
        uc.mem_write(vaddr, data + b"\0" * (memsz - len(data)))
    kind_addr, done_addr, fail_addr = syms["g_kind"], syms["g_done"], syms["g_fail"]
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB | capstone.CS_MODE_MCLASS)
    decoded = {}

    def cost_of(uc_, addr, size):
        if addr not in decoded:
            ins = next(md.disasm(bytes(uc_.mem_read(addr, size)), addr), None)
            m = ins.mnemonic.split(".")[0] if ins else ""
            ops = ins.op_str if ins else ""
            base = 1
            if m in ("ldr", "ldrb", "ldrh", "ldrsb", "ldrsh", "ldrd", "ldrex", "ldrexb"):
                base = 2
            elif m in ("ldm", "ldmia", "ldmdb", "pop", "push", "stm", "stmia", "stmdb"):
                base = 1 + ops.count(",") + 1 - ops.count("-") * 0
            elif m in ("udiv", "sdiv"):
                base = 12
            branch = m in ("b", "bl", "blx", "bx", "cbz", "cbnz", "tbb", "tbh") or m.startswith("b") and len(m) <= 3 \
                or (m == "pop" and "pc" in ops) or (m.startswith("ldr") and ops.startswith("pc"))
            decoded[addr] = (base, branch)
        return decoded[addr]

    cycles = [0]
    prev = [None]
    start = [None]
    queued = [None]
    costs = {k: [] for k in range(len(KINDS))}
    to_queue = {}                     # kind -> cycles from the call's start to its first queued reply (g_mark = 3)
    mark = syms["g_mark"]

    def hook(uc_, addr, size, _):
        p = prev[0]
        if p and p[2] and addr != p[0] + p[1]:
            cycles[0] += 2                   # the branch before this one was taken
        base, br = cost_of(uc_, addr, size)
        cycles[0] += base
        prev[0] = (addr, size, br)

    def on_write(uc_, access, addr, size, value, _):
        if addr != mark:
            return
        if value == 1:
            start[0] = cycles[0]
            queued[0] = None
        elif value == 3 and start[0] is not None and queued[0] is None:
            queued[0] = cycles[0] - start[0]
        elif value == 2 and start[0] is not None:
            k = struct.unpack("<I", uc_.mem_read(kind_addr, 4))[0]   # (read at the end: the harness may retag a call)
            costs.setdefault(k, []).append(cycles[0] - start[0] - 2)    # (less the two marker stores)
            if queued[0] is not None:
                to_queue.setdefault(k, []).append(queued[0])
            start[0] = None

    uc.hook_add(UC_HOOK_MEM_WRITE, on_write, begin=mark, end=mark + 3)
    if "xreg" in syms:                    # the idle byte set straight in the PIO's SMx_INSTR: busy is queued then
        xr = syms["xreg"]

        def on_xreg(uc_, access, addr, size, value, _):
            if start[0] is not None and queued[0] is None and value:
                queued[0] = cycles[0] - start[0]
        uc.hook_add(UC_HOOK_MEM_WRITE, on_xreg, begin=xr, end=xr + 3)
    if "txf_reg" in syms:                 # the data response written straight to the FIFO register: queued too
        txf = syms["txf_reg"]

        cnt = syms["txf_writes"]

        def on_txf(uc_, access, addr, size, value, _):
            # every store is a FIFO entry, whatever its value: count it for the harness (take_txf)
            n = struct.unpack("<I", uc_.mem_read(cnt, 4))[0]
            uc_.mem_write(cnt, struct.pack("<I", n + 1))
            if start[0] is not None and queued[0] is None:
                queued[0] = cycles[0] - start[0]
        uc.hook_add(UC_HOOK_MEM_WRITE, on_txf, begin=txf, end=txf + 3)
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.reg_write(UC_ARM_REG_SP, 0x200FFF00)
    # run until g_done
    pc = entry | 1
    while True:
        uc.emu_start(pc, 0xFFFFFFFF, count=2_000_000)
        if struct.unpack("<I", uc.mem_read(done_addr, 4))[0]:
            break
        pc = uc.reg_read(UC_ARM_REG_PC) | 1
    fails = struct.unpack("<I", uc.mem_read(fail_addr, 4))[0]

    byte_cycles = sys_mhz / spi_mhz * 8
    print(f"core 1 at {sys_mhz:g} MHz, SPI at {spi_mhz:g} MHz: a byte is {byte_cycles:.0f} cycles")
    print(f"  {'step':22} {'calls':>7} {'mean':>6} {'p99':>5} {'max':>5}  cycles, with the bus loop's {BUS_OVERHEAD}")
    worst = {}
    for k, name in enumerate(KINDS):
        c = sorted(x + BUS_OVERHEAD for x in costs.get(k, []))
        if not c:
            continue
        worst[name] = c[-1]
        print(f"  {name:22} {len(c):7} {sum(c) / len(c):6.1f} {c[int(len(c) * 0.99)]:5} {c[-1]:5}")
    ok = fails == 0
    if fails:
        print(f"FAIL: the driver saw {fails} errors on the emulated M33")
    if "--dma" in sys.argv:
        # The DMA path (dmabus.c). What matters is the few calls with a deadline, in byte times from the byte landing
        # to the reply being queued (the lockstep of sdemu.h; epio: a reply queued within a byte of byte k goes out in
        # byte k + 2):
        #   crc1          a block's first CRC byte: the data response goes out in the byte after the next: 1 byte
        #   command's last byte   dispatch: the four drivers take R1 up to 8 bytes late and fail at 9 (measured:
        #                 tests/compat, EW_R1_DELAY). 7 bytes: a byte of margin
        #   stop token    CMD25's 0xFD: busy (the idle byte 0x00) by the byte after the stuff byte: m-apps polls from
        #                 there (measured: tests/compat, EW_STOP_DELAY, fails at 1 byte late): 1 byte, as a data response
        # No reply, so no byte-time deadline (the ring holds ~2000 bytes): the deselect marker (core 1 sets X before
        # the reselect's first bytes, a gap of several bytes), a write's start token, the idle scan; reported only.
        # The bulk calls (idle, data in, data out, crc2) are reported, and judged on throughput: the per-byte calls
        # must average no more than a byte, or core 1 falls behind the ring (it has 2000 bytes of slack).
        # Judged on the time to the reply being queued (the g_mark = 3 store in the harness's TX hooks), not the whole
        # call: what comes after (bookkeeping, the epilogue) delays nothing on the wire.
        limits = {"crc1": 1, "command's last byte": 7, "stop token": 1}
        # spi_target.pio takes byte k + 1's reply in byte k's last low phase, 5 PIO cycles before byte k reaches core
        # 1 (tests/pio: core 1 may react within a byte less 5 cycles). The data response is the one deadline that tight.
        PIO_EARLY = 5
        print(f"  {'to the reply queued':22} {'calls':>7} {'mean':>6} {'max':>5}  cycles, with the bus loop's {BUS_OVERHEAD}")
        for k, name in enumerate(KINDS):
            q = to_queue.get(k, [])
            if not q or name not in limits:
                continue
            m = max(q) + BUS_OVERHEAD
            print(f"  {name:22} {len(q):7} {sum(q) / len(q) + BUS_OVERHEAD:6.1f} {m:5}  ({m / byte_cycles:.1f} bytes, "
                  f"limit {limits[name]})")
            if m > limits[name] * byte_cycles - (PIO_EARLY if limits[name] == 1 else 0):
                print(f"FAIL: '{name}' queues its reply up to {m} cycles in ({m / byte_cycles:.1f} bytes), "
                      f"limit {limits[name]} byte(s)")
                ok = False
        burst = struct.unpack("<I", uc.mem_read(syms["g_burst"], 4))[0] if "g_burst" in syms else 1
        c = costs.get(3, [])                # data in: each call took `burst` bytes
        if c:
            per = (sum(c) / len(c) + BUS_OVERHEAD) / burst
            print(f"data in, {burst} byte(s) a call: {per:.0f} cycles a byte (a byte is {byte_cycles:.0f})")
            if per > byte_cycles:
                print(f"FAIL: a block's data costs {per:.0f} cycles a byte: core 1 falls behind the ring")
                ok = False
        blk = costs.get(8, [])
        if blk:
            print(f"note: a block out costs up to {max(blk)} cycles, {max(blk) / 515:.0f} a byte "
                  f"({'fits' if max(blk) / 515 < byte_cycles else 'over'} a byte time)")
    else:
        for name, est in worst.items():
            if name == "command byte":
                continue      # its reply is 0xFF either way: may be late
            if est > byte_cycles:
                print(f"FAIL: '{name}' steps take up to {est} cycles, more than a byte ({byte_cycles:.0f})")
                ok = False
        if "command byte" in worst and worst["command byte"] > 2 * byte_cycles:
            print(f"FAIL: 'command byte' steps take up to {worst['command byte']} cycles: more than two bytes")
            ok = False
    print("ok" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
