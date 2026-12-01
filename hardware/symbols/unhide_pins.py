"""Local copies of two KiCad symbols with no hidden pins, so every pin of the part is on the drawing.

    python3 hardware/symbols/unhide_pins.py

RP2350A: KiCad stacks its six IOVDD pins and three DVDD pins on one point each, hidden. Here every pin has its own
place on the top edge, in one row, and the body is 3.81 mm taller to make room for the pin names. Crystal_GND24: the second ground pin (4) goes to the top.
"""
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
PIN = re.compile(r'\t\t\t\(pin \w+ \w+\n(?:\t\t\t\t.*\n|\t\t\t\t\t.*\n|\t\t\t\t\t\t.*\n|\t\t\t\t\t\t\t.*\n|\t\t\t\t\t\t\t\t.*\n)*?\t\t\t\)\n')


def rewrite(src, dst, edit):
    t = open(os.path.join(HERE, src)).read()
    t = PIN.sub(lambda m: edit(m.group(0)), t)
    if "RP2350A" in src:      # a taller body, so the top pins' names clear GPIO0's
        t = t.replace("(start -21.59 41.91)", "(start -21.59 45.72)")
    os.makedirs(os.path.dirname(os.path.join(HERE, dst)), exist_ok=True)
    open(os.path.join(HERE, dst), "w").write(t)


def number(block):
    return re.search(r'\(number "([^"]*)"', block).group(1)


TOP = ["46", "53", "44", "54", "1", "11", "20", "30", "38", "45", "49", "48", "50", "6", "23", "39"]


def rp(block):
    n = number(block)
    block = block.replace("\t\t\t\t(hide yes)\n", "")
    if n in TOP:
        x = round(-19.05 + 2.54 * TOP.index(n), 2)
        block = re.sub(r'\(at [-\d.]+ 45.72 270\)', f'(at {x} 49.53 270)', block)
    return block


def xtal(block):
    if number(block) == "4":
        block = block.replace("\t\t\t\t(hide yes)\n", "")
        block = re.sub(r'\(at 0 -5.08 90\)', '(at 0 5.08 270)', block)
    return block


rewrite("MCU_RaspberryPi/RP2350A.kicad_sym", "local/RP2350A.kicad_sym", rp)
rewrite("Device/Crystal_GND24.kicad_sym", "local/Crystal_GND24.kicad_sym", xtal)
