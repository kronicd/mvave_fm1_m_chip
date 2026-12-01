"""A small drawing kit for make_schematic.py: place parts so that a chosen pin lands on a chosen point, draw wires,
power symbols and net labels, and write KiCad schematic items. A board's layout.py uses it to draw the schematic the
way a person would: related parts wired together, power as symbols, labels only where a net leaves a block.

All coordinates are millimetres on the sheet, y down. Directions are 'up', 'down', 'left', 'right' (sheet axes).
A part is placed with put(ref, pin, point, out): `out` is the direction the wire leaves that pin, away from the part's
body. Pins are named by number ("U3.46") or, when the name is unique, by name ("U3.XIN").

Nothing here decides what is connected: the nets come from netlist.py, and hardware/tools/netcheck.py compares the
drawing's netlist (KiCad's own export) with it.
"""
import math
import re
import sys

DIRS = {"up": (0, -1), "down": (0, 1), "left": (-1, 0), "right": (1, 0)}
NAMES = {v: k for k, v in DIRS.items()}
OPP = {"up": "down", "down": "up", "left": "right", "right": "left"}
PIN_OUT = {0: (-1, 0), 180: (1, 0), 90: (0, -1), 270: (0, 1)}      # symbol axes (y up): from the pin end, away from the body
POWER_SYMBOL = {"GND": "power:GND", "VBUS": "power:+5V", "1V1": "power:+1V1"}      # anything else: power:+3V3


def snap(v):
    """onto the 1.27 mm grid, where KiCad wants every pin and wire end"""
    return r2(round(v / 1.27) * 1.27)


def r2(v):
    return round(v, 2) + 0.0


class Layout:
    def __init__(self, syms, resolved, uid, name, root):
        self.syms, self.uid, self.name, self.root = syms, uid, name, root
        self.parts = {r[0]: r for r in resolved}      # ref -> (ref, lib, value, fp, lcsc, group, {pin: net})
        self.at = {}                                  # ref -> (x, y, rotation, mirrored)
        self.segs, self.labels, self.psyms, self.shapes, self.notes = [], [], [], [], []
        self.paper = "A3"
        self.hide_ref = set()

    # --- geometry ----------------------------------------------------------------------------------------------
    def _pin(self, ref, key):
        pins = self.syms[self.parts[ref][1]][1]
        hits = [p for p in pins if p["number"] == key] or [p for p in pins if p["name"] == key]
        if not hits:
            sys.exit(f"layout: {ref} has no pin '{key}'")
        if len({(p["x"], p["y"]) for p in hits}) > 1:
            sys.exit(f"layout: {ref} pin '{key}' is ambiguous")
        return hits[0]

    @staticmethod
    def _xf(v, rot, mirror):
        x, y = v
        if mirror:
            x = -x
        c, s = round(math.cos(math.radians(rot))), round(math.sin(math.radians(rot)))
        return x * c - y * s, x * s + y * c

    def pinpos(self, ref, key):
        p = self._pin(ref, key)
        x, y, rot, mirror = self.at[ref]
        rx, ry = self._xf((p["x"], p["y"]), rot, mirror)
        return (r2(x + rx), r2(y - ry))

    def pinout(self, ref, key):
        p = self._pin(ref, key)
        x, y, rot, mirror = self.at[ref]
        rx, ry = self._xf(PIN_OUT[p["ang"]], rot, mirror)
        return NAMES[(round(rx), -round(ry))]

    def pt(self, spec):
        if isinstance(spec, str):
            ref, key = spec.split(".", 1)
            return self.pinpos(ref, key)
        return (snap(spec[0]), snap(spec[1]))

    def at_(self, spec, d, n=2.54):
        """the point n mm from `spec` in direction d"""
        x, y = self.pt(spec)
        dx, dy = DIRS[d]
        return (r2(x + dx * n), r2(y + dy * n))

    # --- placing -----------------------------------------------------------------------------------------------
    def put(self, ref, key, point, out, mirror=False):
        """Place `ref` so that its pin `key` is at `point` with the wire leaving towards `out`."""
        if ref in self.at:
            sys.exit(f"layout: {ref} placed twice")
        p = self._pin(ref, key)
        for rot in (0, 90, 180, 270):
            rx, ry = self._xf(PIN_OUT[p["ang"]], rot, mirror)
            if NAMES[(round(rx), -round(ry))] == out:
                px, py = self._xf((p["x"], p["y"]), rot, mirror)
                tx, ty = self.pt(point)
                self.at[ref] = (r2(tx - px), r2(ty + py), rot, mirror)
                return self.at[ref]
        sys.exit(f"layout: cannot turn {ref}.{key} to '{out}'")

    def at_xy(self, ref, x, y, rot=0, mirror=False):
        self.at[ref] = (snap(x), snap(y), rot, mirror)

    def pins_of(self, ref):
        """(number -> point) for every pin of a placed part"""
        return {p["number"]: self.pinpos(ref, p["number"]) for p in self.syms[self.parts[ref][1]][1]}

    # --- wires, labels, power -----------------------------------------------------------------------------------
    def wire(self, *specs):
        pts = [self.pt(s) for s in specs]
        for a, b in zip(pts, pts[1:]):
            if a == b:
                continue
            if a[0] != b[0] and a[1] != b[1]:
                sys.exit(f"layout: wire {a} -> {b} is not straight (from {specs})")
            self.segs.append((a, b))
        return pts[-1]

    def route(self, a, b, first="h"):
        """a wire from a to b with one bend: horizontal first ('h') or vertical first ('v')"""
        (ax, ay), (bx, by) = self.pt(a), self.pt(b)
        if ax == bx or ay == by:
            return self.wire(a, b)
        return self.wire((ax, ay), (bx, ay) if first == "h" else (ax, by), (bx, by))

    def stub(self, spec, d, n=2.54):
        """a wire n mm from `spec` in direction d; returns its far end"""
        end = self.at_(spec, d, n)
        self.wire(spec, end)
        return end

    def label(self, net, point, text_dir="right"):
        """a net label on `point`; its text runs towards text_dir"""
        x, y = self.pt(point)
        angle, just = {"right": (0, "left bottom"), "left": (180, "right bottom"), "up": (90, "left bottom"),
                       "down": (270, "right bottom")}[text_dir]
        self.labels.append((net, x, y, angle, just))

    def tag(self, spec, net, d, n=2.54):
        """a short stub from a pin and a label on its end, text running outwards"""
        end = self.stub(spec, d, n)
        self.label(net, end, d)
        return end

    def power(self, net, point, out=None):
        """a power symbol on `point`; `out` is where the wire arrives from (default: above a ground, below a supply)"""
        x, y = self.pt(point)
        out = out or ("up" if net == "GND" else "down")
        self.psyms.append((net, x, y, out))
        return (x, y)

    def rail(self, net, spec, d=None, n=2.54):
        """a wire from `spec` away in direction d, ending in a power symbol; returns the symbol's point"""
        d = d or ("down" if net == "GND" else "up")
        end = self.stub(spec, d, n)
        self.power(net, end, OPP[d])
        return end

    # --- notes ---------------------------------------------------------------------------------------------------
    def frame(self, x0, y0, x1, y1, title):
        self.shapes.append((x0, y0, x1, y1))
        self.notes.append((title, x0 + 2, y0 + 3, 2.54, True))

    def note(self, text, x, y, size=1.27):
        self.notes.append((text, x, y, size, False))

    # --- output ----------------------------------------------------------------------------------------------------
    def _prop_pos(self, ref):
        """where the reference and value text go: beside a two-pin part, around the body of a bigger one"""
        lib, out = self.parts[ref][1], self.parts[ref][6]
        pins = self.syms[lib][1]
        pts = {self.pinpos(ref, n) for n in dict.fromkeys(p["number"] for p in pins)}
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        cx, cy = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2
        if len(pts) == 2:
            if min(xs) == max(xs):          # vertical: text to the right
                return (cx + 2.2, cy - 1.3, "left"), (cx + 2.2, cy + 1.3, "left")
            return (cx, cy - 2.5, "center"), (cx, cy + 2.5, "center")
        if len(pts) == 1:
            ox, oy = DIRS[self.pinout(ref, pins[0]["number"])]
            return (cx - ox * 2 + 2.2, cy - oy * 2 - 1.3, "left"), (cx - ox * 2 + 2.2, cy - oy * 2 + 1.3, "left")
        return (min(xs), min(ys) - 3.5, "left"), (min(xs), max(ys) + 8, "left")

    def unplaced(self):
        return [r for r in self.parts if r not in self.at]

    def emit(self, in_bom, prop):
        out = []
        ref_of = self.parts
        for ref, (_, lib, value, fp, lcsc, group, pinmap) in ref_of.items():
            x, y, rot, mirror = self.at[ref]
            flag = ref.startswith("#")
            bom = "yes" if in_bom(ref) else "no"
            pins = self.syms[lib][1]
            pin_txt = " ".join(f'(pin "{n}" (uuid "{self.uid(ref, "pin", n)}"))' for n in dict.fromkeys(p["number"] for p in pins))
            (rx, ry, rj), (vx, vy, vj) = self._prop_pos(ref)
            hide_r = flag or ref in self.hide_ref
            out.append(
                f'(symbol (lib_id "{lib}") (at {x} {y} {rot}){" (mirror y)" if mirror else ""} (unit 1) (exclude_from_sim no)'
                f' (in_bom {bom}) (on_board {"no" if flag else "yes"}) (dnp no) (uuid "{self.uid(ref)}")'
                f' {prop("Reference", ref, rx, ry, hide_r, rj, (-rot) % 180)} {prop("Value", value, vx, vy, flag, vj, (-rot) % 180)}'
                f' {prop("Footprint", fp, x, y, True)} {prop("Datasheet", "", x, y, True)} {prop("LCSC", lcsc, x, y, True)}'
                f' {pin_txt} (instances (project "{self.name}" (path "/{self.root}" (reference "{ref}") (unit 1)))))')
        # power symbols
        for i, (net, x, y, d) in enumerate(self.psyms, 1):
            lib = POWER_SYMBOL.get(net, "power:+3V3")
            # the library symbol's wire arrives from above for a ground (pin angle 270), from below for a supply (90)
            base = "up" if lib == "power:GND" else "down"
            rot = {"up": 0, "left": 90, "down": 180, "right": 270}[d] if base == "up" else \
                  {"down": 0, "right": 90, "up": 180, "left": 270}[d]
            ref = f"#PWR{i:02d}"
            tx, ty = DIRS[OPP[d]]
            just = "left" if tx > 0 else "right" if tx < 0 else "center"
            out.append(
                f'(symbol (lib_id "{lib}") (at {x} {y} {rot}) (unit 1) (exclude_from_sim no) (in_bom no) (on_board no)'
                f' (dnp no) (uuid "{self.uid("pwr", i)}") {prop("Reference", ref, x, y, True)}'
                f' {prop("Value", net, r2(x + tx * 3.3), r2(y + ty * 3.3), False, just)}'
                f' {prop("Footprint", "", x, y, True)} {prop("Datasheet", "", x, y, True)}'
                f' (pin "1" (uuid "{self.uid("pwr", i, "pin")}"))'
                f' (instances (project "{self.name}" (path "/{self.root}" (reference "{ref}") (unit 1)))))')
        # wires (split where a pin sits on one, since a pin joins a wire only at the wire's end), and junctions
        pinpts = set()
        for ref in self.parts:
            pinpts |= set(self.pins_of(ref).values())
        for net, x, y, d in self.psyms:
            pinpts.add((x, y))
        segs = []
        for a, b in self.segs:
            cuts = sorted((p for p in pinpts if self._inside(p, a, b)), key=lambda p: abs(p[0] - a[0]) + abs(p[1] - a[1]))
            chain = [a] + cuts + [b]
            for s, e in zip(chain, chain[1:]):
                if (s, e) not in segs and (e, s) not in segs:
                    segs.append((s, e))
        for i, (a, b) in enumerate(segs):
            out.append(f'(wire (pts (xy {a[0]} {a[1]}) (xy {b[0]} {b[1]})) (stroke (width 0) (type default)) (uuid "{self.uid("wire", i)}"))')
        ends = {}
        for a, b in segs:
            for p in (a, b):
                ends[p] = ends.get(p, 0) + 1
        junctions = []
        for p in sorted(ends):
            through = sum(1 for a, b in segs if p not in (a, b) and self._inside(p, a, b))
            if ends[p] + 2 * through + (1 if p in pinpts else 0) >= 3:
                junctions.append(p)
        for i, (x, y) in enumerate(junctions):
            out.append(f'(junction (at {x} {y}) (diameter 0) (color 0 0 0 0) (uuid "{self.uid("jct", i)}"))')
        for i, (net, x, y, angle, just) in enumerate(self.labels):
            out.append(f'(label "{net}" (at {x} {y} {angle}) (effects (font (size 1.27 1.27)) (justify {just})) (uuid "{self.uid("lbl", i)}"))')
        for i, (x0, y0, x1, y1) in enumerate(self.shapes):
            out.append(f'(rectangle (start {x0} {y0}) (end {x1} {y1}) (stroke (width 0.15) (type dash)) (fill (type none)) (uuid "{self.uid("box", i)}"))')
        for i, (text, x, y, size, bold) in enumerate(self.notes):
            out.append(f'(text "{text}" (exclude_from_sim no) (at {x} {y} 0) (effects (font (size {size} {size}){" bold" if bold else ""}) (justify left top)) (uuid "{self.uid("txt", i)}"))')
        # a pin left open on purpose gets a no-connect flag
        for ref, (_, lib, value, fp, lcsc, group, pinmap) in ref_of.items():
            pos, done = self.pins_of(ref), set()
            for n, net in pinmap.items():
                if net is None and pos[n] not in done:
                    done.add(pos[n])
                    out.append(f'(no_connect (at {pos[n][0]} {pos[n][1]}) (uuid "{self.uid(ref, "nc", n)}"))')
        return out

    @staticmethod
    def _inside(p, a, b):
        if a[0] == b[0] == p[0]:
            return min(a[1], b[1]) < p[1] < max(a[1], b[1])
        if a[1] == b[1] == p[1]:
            return min(a[0], b[0]) < p[0] < max(a[0], b[0])
        return False
