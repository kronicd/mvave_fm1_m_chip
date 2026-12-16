"""Where the parts of the SD + mic board go on the sheet, and how they are wired. Drawing only: the nets are
netlist.py's, and hardware/tools/netcheck.py checks that this drawing makes the same connections.

Read it as a page: the RP2354 in the middle, its own parts around it (power, crystal, reset, USB), the FM-1 side
top right, the card and the mic below that, USB and power input on the left. Related parts are wired together; a net
label appears only where a net leaves its block.
"""


def build(L):
    L.paper = "A2"                               # (A3 until 2026-12-13: the switches needed room)
    OPP = {"up": "down", "down": "up", "left": "right", "right": "left"}

    def flag(ref, node, d):
        """a PWR_FLAG hung off `node`, towards d"""
        end = L.stub(node, d, 2.54)
        L.put(ref, "1", end, OPP[d])

    def gnd(spec, d="down", n=2.54):
        return L.rail("GND", spec, d, n)

    def pin_on(ref, net):
        return next(n for n, v in L.parts[ref][6].items() if v == net)

    def bank(refs, x_right, y_top, pitch, feed_x, net):
        """capacitors in a row hung from a rail at y_top, fed at feed_x (right of the row), grounded together"""
        xs = [round(x_right - pitch * i, 2) for i in range(len(refs))]
        for ref, x in zip(refs, xs):
            L.put(ref, "1", (x, y_top), "up")
        L.wire((feed_x, y_top), (max(xs, key=lambda x: abs(x - feed_x)), y_top))
        yb = L.pt(f"{refs[0]}.2")[1]
        L.wire((xs[0], yb), (xs[-1], yb))
        gnd((xs[-1], yb))

    # =================================================================================================================
    # The MCU, RP2354A
    # =================================================================================================================
    UX, UY = 230.0, 150.0
    L.at_xy("U3", UX, UY)
    P = lambda k: L.pinpos("U3", k)
    top, bot = P("46")[1], P("61")[1]
    left, right = P("21")[0], P("2")[0]

    # --- 3.3 V pins (the three before the six IOVDD, the six, and VREG_VIN): one rail above the chip, fed up to a bank
    rail_y = round(top - 7.62, 2)
    pins3 = ["53", "44", "54", "1", "11", "20", "30", "38", "45", "49"]
    for k in pins3:
        L.wire(f"U3.{k}", (P(k)[0], rail_y))
    L.wire((P(pins3[0])[0], rail_y), (P(pins3[-1])[0], rail_y))
    feed3 = P("1")[0]
    bank_y = 62.0
    L.wire((feed3, rail_y), (feed3, bank_y))
    L.rail("3V3", (feed3, bank_y), "up")
    bank(["C10", "C13", "C14", "C15", "C16", "C17", "C18", "C19", "C20"], feed3 - 6, bank_y, 8.89, feed3, "3V3")

    # --- core regulator: LX -> L1 -> 1V1 (the three DVDD pins), FB senses 1V1 ----------------------------------------
    ly = round(top - 12.0, 2)
    L.put("L1", "2", (P("48")[0], ly), "left")      # (pin 1 on 1V1, as Raspberry Pi's board: netlist.py)
    L.wire("U3.48", "L1.2")
    fb_y = round(top - 4.5, 2)
    for k in ("50", "6", "23", "39"):
        L.wire(f"U3.{k}", (P(k)[0], fb_y))
    L.wire((P("50")[0], fb_y), (P("39")[0], fb_y))
    feed1 = P("23")[0]
    L.wire("U3.23", "L1.1")
    L.wire("L1.1", (feed1, bank_y))
    L.rail("1V1", (feed1, bank_y), "up")
    bank(["C11", "C21", "C22", "C23"], feed1 + 8.89 * 4, bank_y, 8.89, feed1, "1V1")
    flag("#FLG06", (feed1, round(ly - 6, 2)), "right")

    # --- VREG_AVDD: 3.3 V through R15, C12 to ground ------------------------------------------------------------------
    ax = P("46")[0]
    L.put("R15", "2", (ax, round(top - 5.5, 2)), "down")
    L.wire("U3.46", "R15.2")
    L.rail("3V3", "R15.1", "up")
    node = (ax, round(top - 2.54, 2))
    L.put("C12", "1", (ax - 9.0, round(top - 1.5, 2)), "up")
    L.route(node, "C12.1", "h")
    gnd("C12.2")
    flag("#FLG07", (ax - 4.5, node[1]), "up")

    # --- ground pins -----------------------------------------------------------------------------------------------
    gy = round(bot + 5.08, 2)
    L.wire("U3.47", (P("47")[0], gy), (P("61")[0], gy))
    L.wire("U3.61", (P("61")[0], gy))
    gnd((P("61")[0], gy))

    # --- RUN: pull-up, reset button, cap, test point ----------------------------------------------------------------
    ry = 114.0
    L.wire("U3.26", (left - 8, P("26")[1]), (left - 8, ry), (left - 40, ry))
    L.put("R16", "1", (left - 12, ry), "down")
    L.put("C26", "1", (left - 30, ry), "up")
    L.label("RUN", (left - 40, ry), "left")      # (to J6, the USB tab's cable: the RESET button is on the tab)
    L.rail("3V3", "R16.2", "up")
    gnd("C26.2")

    # --- USB: D+ and D- cross once, then series resistors, test points, on to the plug -------------------------------
    y_dp, y_dm = 129.0, 139.7
    L.wire("U3.52", (left - 3, P("52")[1]), (left - 3, y_dp))
    L.put("R12", "1", (left - 8.5, y_dp), "right")
    L.wire((left - 3, y_dp), "R12.1")
    L.wire("U3.51", (left - 6.5, P("51")[1]), (left - 6.5, y_dm))
    L.put("R13", "1", (left - 8.5, y_dm), "right")
    L.wire((left - 6.5, y_dm), "R13.1")
    tx = left - 8.5 - 7.62 - 6
    x_plug = 116.0
    L.label("USB_DP_PAD", (tx - 40, y_dp), "right")
    L.label("USB_DM_PAD", (tx - 40, y_dm), "right")

    # --- BOOTSEL: R10 to the flash select, a test point and a button to ground ---------------------------------------
    # (out past the QSPI labels, then down: the QSPI pins below pin 60 carry the PSRAM's lines since 2026-12-14)
    by = P("60")[1]
    xb = left - 40
    L.wire("U3.60", (xb, by))
    L.put("R10", "1", (xb, round(by + 2.54, 2)), "up")
    L.wire((xb, by), "R10.1")
    nb = L.stub("R10.2", "down", 2.54)
    L.label("BOOTSEL", nb, "left")               # (to J6: the BOOTSEL button is on the USB tab)
    # --- QSPI: shared by the internal flash and U11, the PSRAM (labels out past R10) ----------------------------------
    for k in ("56", "57", "59", "58", "55"):
        L.tag(f"U3.{k}", L.parts["U3"][6][k], "left", 19.05)

    # --- crystal: XIN and XOUT (through R11) either side of Y1, 15 pF to ground -----------------------------------------
    xin_y, xout_y = P("21")[1], P("22")[1]
    cx = left - 34
    L.put("Y1", "1", (cx, xin_y + 1.27), "up")
    L.wire("U3.21", (cx, xin_y))
    L.wire((cx, xin_y), "Y1.1")
    L.put("R11", "1", (left - 8.5, xout_y), "right")
    L.wire("U3.22", "R11.1")
    L.wire("R11.2", (cx, xout_y))
    L.put("C25", "1", (cx + 14, xout_y), "up")
    L.wire((cx, xout_y), "Y1.3")
    gnd("C25.2")
    L.rail("GND", "Y1.2", "left")
    L.rail("GND", "Y1.4", "right")
    L.put("C24", "1", (cx - 28, xin_y), "up")
    L.wire((cx, xin_y), "C24.1")
    gnd("C24.2")

    # --- SWD test points -------------------------------------------------------------------------------------------
    L.tag("U3.24", "SWCLK", "left", 6.0)         # (to J6, and the USB tab's SWD pads)
    L.tag("U3.25", "SWDIO", "left", 12.0)

    # --- GPIO side: test points and the LED wired, everything else out on a label -------------------------------------
    def out(pin, net, n=5.08):
        L.tag(f"U3.{pin}", net, "right", n)

    L.put("TP16", "1", (right + 5, P("2")[1]), "left")
    L.wire("U3.2", "TP16.1")
    L.put("TP17", "1", (right + 16, P("3")[1]), "left")
    L.wire("U3.3", "TP17.1")
    out("31", "RP_FM_CS")                        # (GPIO19..22: the FM-1's SPI, watched; GPIO19 through R6)
    out("32", "MCU_CLK")
    out("33", "MCU_MOSI")
    out("34", "MCU_MISO")
    out("4", "RP_LCD_SCK")                       # (GPIO2..5: SPI0 to the LCD, through U8)
    out("5", "RP_LCD_MOSI")
    out("7", "RP_LCD_DC")
    out("8", "RP_LCD_CS")
    out("9", "SEL_SD")                           # (GPIO6, 7: the switches' selects)
    out("10", "SEL_LCD")
    out("12", "PSRAM_CS")                        # (GPIO8: the QMI's second chip select, to U11)
    out("43", "CARD_DET")                        # (GPIO29)
    out("13", "MIC_CLK")                         # (GPIO9; GPIO10 is free)
    out("15", "MIC_DATA")                        # (GPIO11)
    out("16", "EXP_GPIO12")                      # (GPIO12..17 and 28: the expansion socket J7)
    out("17", "EXP_GPIO13")
    out("18", "EXP_GPIO14")
    out("19", "EXP_GPIO15")
    # LED: GPIO18 -> R14 -> LED -> ground
    ly2 = P("29")[1]
    out("36", "RP_SD_MISO")                      # (GPIO24..27: SPI1 to the card, through U9)
    out("37", "RP_SD_CS")
    out("40", "RP_SD_CLK")
    out("41", "RP_SD_MOSI")
    out("42", "EXP_ADC2")
    out("27", "EXP_GPIO16")
    out("28", "EXP_GPIO17")
    lx = right + 30                              # (right of the GPIO19..22 labels below pin 29, so the LED's wire
    L.wire("U3.29", (lx, ly2), (lx, ly2 + 9))     # can't touch their ends)
    L.put("R14", "1", (lx, ly2 + 9), "left")
    L.put("D1", "2", (lx + 7.62 + 3, ly2 + 9), "left")
    L.wire("R14.2", "D1.2")
    e = L.at_("D1.1", "right", 2.54)
    L.wire("D1.1", e)
    gnd(e)

    L.frame(140, 20, 294, 212, "MCU: RP2354A")

    # =================================================================================================================
    # FM-1 side: J12 tapped by J2, passed on to the LCD cable J3
    # =================================================================================================================
    x2, y1 = 332.0, 28.0
    L.put("J2", "1", (x2, y1), "right", mirror=True)
    # (the sockets' pin k is J12's pin 11 - k: they sit turned on the board, wired by place, netlist.py)

    def series(ref, x, y, a, b, na=9.0, nb=9.0):
        """a -- ref -- b along y, centred near x; net a labelled at the left end, b at the right"""
        pa, pb = pin_on(ref, a), pin_on(ref, b)
        L.put(ref, pa, (x, y), "left")
        L.wire((x - 3, y), f"{ref}.{pa}")
        L.label(a, (x - 3, y), "left")
        end = (round(L.pt(f"{ref}.{pb}")[0] + 3, 2), y)
        L.wire(f"{ref}.{pb}", end)
        L.label(b, end, "right")
        return end

    def fan(ref, rows, side, gap=5.08, first=7.62, step=2.54):
        """a staircase out of a connector: row k goes `side` to its turn, then down to its own line, `gap` below the
        last; lower rows turn first, so nothing crosses. Returns {row: (x, y) where its own line starts}"""
        sgn = 1 if side == "right" else -1
        out = {}
        n = len(rows)
        for i, k in enumerate(rows):
            px, py = L.pt(f"{ref}.{k}")
            xt = round(px + sgn * (first + (n - 1 - i) * step), 2)
            yt = round(py + i * gap, 2)
            L.wire(f"{ref}.{k}", (xt, py), (xt, yt))
            out[k] = (xt, yt)
        return out

    def chain(at, y, x0, net, parts):
        """from point `at` along y: `net`'s label, then each (ref, label after it) in line; returns the end"""
        L.label(net, (round(at[0] + 1.27, 2), y), "right")
        x = x0
        for ref, after in parts:
            pa = pin_on(ref, net)
            pb = "2" if pa == "1" else "1"
            L.put(ref, pa, (x, y), "left")
            L.wire(at, f"{ref}.{pa}")
            at, net = f"{ref}.{pb}", L.parts[ref][6][pb]
            if after:
                L.label(after, (round(L.pt(at)[0] + 1.27, 2), y), "right")
            x = round(L.pt(at)[0] + 13.97, 2)
        return at

    def ends(ref, net_top, net_bot, side):
        """the connector's first and last rows (power): out a little, then up / down to the symbol, off the rows"""
        sgn = 1 if side == "right" else -1
        a = L.stub(f"{ref}.1", side, 2.54)
        L.power(net_top, L.wire(a, (a[0], round(a[1] - 5.08, 2))), "down")
        b = L.stub(f"{ref}.10", side, 2.54)
        L.power(net_bot, L.wire(b, (b[0], round(b[1] + 5.08, 2))), "up")

    rows = fan("J2", [2, 3, 4, 5, 6, 7, 8, 9], "right")
    xp = x2 + 38.1
    for k, tp in ((2, "TP3"), (3, "TP2"), (5, "TP1")):
        at = rows[k]
        L.label(L.parts["J2"][6][str(k)], (round(at[0] + 1.27, 2), at[1]), "right")
        L.put(tp, "1", (xp, at[1]), "left")
        L.wire(at, f"{tp}.1")
    L.label("3V3_FM1", L.wire(rows[4], (round(rows[4][0] + 2.54, 2), rows[4][1])), "right")
    L.tag(chain(rows[6], rows[6][1], xp, "FM_MOSI", [("R5", None)]), "MCU_MOSI", "right", 2.54)
    L.tag(chain(rows[7], rows[7][1], xp, "FM_CLK", [("R4", None)]), "MCU_CLK", "right", 2.54)
    # LCD_CS to GPIO19 through R6 (470R: the RP2354 may drive PC7 back, netlist.py); R1 hangs off U10's input
    L.tag(chain(rows[8], rows[8][1], xp, "LCD_CS", [("R6", None)]), "RP_FM_CS", "right", 2.54)
    e = chain(rows[9], rows[9][1], xp, "FM_MISO_DC", [("R3", "MCU_MISO"), ("R2", None)])
    L.power("3V3", L.stub(e, "right", 2.54), "left")
    ends("J2", "GND", "GND", "right")
    gnd("J2.MP")
    # J3: J12's lines on to the LCD's cable (rows 6-9 from U8's panel side)
    y3 = y1 + 74.0
    L.put("J3", "1", (x2, y3), "right", mirror=True)
    for k in range(2, 10):
        L.tag(f"J3.{k}", L.parts["J3"][6][str(k)], "right", 7.62)
    ends("J3", "GND", "GND", "right")
    gnd("J3.MP")
    L.note("J3 passes J12 on to the LCD's cable: rows 6-9 come from U8, the LCD switch", x2 - 26, y3 - 14)
    L.frame(296, 20, 405, 142, "FM-1 side")

    # =================================================================================================================
    # The card, in SPI mode behind U9
    # =================================================================================================================
    jx, jy = 388.0, 170.0
    L.put("J1", "5", (jx - 22.86, jy), "left")
    px = jx - 22.86
    for key, net in (("1", "SD_DAT2"), ("2", "SD_DAT3"), ("3", "SD_CMD"), ("5", "SD_CLK"), ("7", "SD_DAT0"),
                     ("8", "SD_DAT1"), ("9", "CARD_DET")):
        L.tag(f"J1.{key}", net, "left", 5.08)
    L.tag("J1.4", "SD_VDD", "left", 5.08)          # (the card's own supply, through R72: issue #3)
    L.rail("GND", "J1.6", "left", 2.54)
    e = L.stub("J1.SH", "right", 2.54)
    gnd(e)
    # pull-ups on a common 3.3 V line
    bx, by0 = 306.0, 196.0
    rows = (("R21", "SD_CMD"), ("R22", "SD_DAT0"), ("R23", "SD_DAT1"), ("R24", "SD_DAT2"), ("R25", "SD_DAT3"),
            ("R26", "CARD_DET"))
    for i, (ref, net) in enumerate(rows):
        y = by0 + 7.0 * i
        pin = pin_on(ref, net)
        other = "2" if pin == "1" else "1"
        L.put(ref, other, (bx + 4, y), "left")
        L.wire((bx, y), f"{ref}.{other}")
        L.tag(f"{ref}.{pin}", net, "right", 3)
    L.wire((bx, by0), (bx, by0 + 7.0 * (len(rows) - 1)))
    L.rail("3V3", (bx, by0), "up")
    # the card's supply: 3V3 -> R72 (2.2 ohm) -> SD_VDD, C30 its reservoir (issue #3)
    L.put("R72", "1", (330, by0 - 10), "left")
    L.rail("3V3", "R72.1", "up")
    L.tag("R72.2", "SD_VDD", "right", 5.08)
    flag("#FLG11", L.pt("R72.2"), "down")
    L.put("C30", "1", (352, by0), "up")
    L.tag("C30.1", "SD_VDD", "up", 5.08)
    gnd("C30.2")
    L.put("C31", "1", (366, by0), "up")
    L.rail("3V3", "C31.1", "up")
    gnd("C31.2")
    L.put("C35", "1", (380, by0), "up")            # (not fitted: a spare bypass at J1.4, on the bottom)
    L.tag("C35.1", "SD_VDD", "up", 5.08)
    gnd("C35.2")
    L.frame(296, 146, 405, 252, "SD card")

    # =================================================================================================================
    # The switches (DESIGN.md): U8 the LCD's, U9 the card's; A side = the FM-1, B side = the RP2354
    # =================================================================================================================
    def supply(ref, vdd, cap, n=15.24):
        """VDD up to 3.3 V, the decoupling cap hanging off that wire beside it, clear above the part"""
        top = L.rail("3V3", f"{ref}.{vdd}", "up", n)
        c = L.wire(top, L.at_(top, "right", 7.62))
        L.put(cap, "1", c, "up")
        gnd(f"{cap}.2")

    def switch(ref, x, y, cap, sel_r, wired=()):
        """a TMUX1574, by pin name (its package decides the numbers). `wired`: pins drawn by the caller"""
        L.at_xy(ref, x, y)
        num = {p["name"]: p["number"] for p in L.syms[L.parts[ref][1]][1]}
        for name in ("D1", "D2", "D3", "D4", "S1A", "S1B", "S2A", "S2B", "S3A", "S3B", "S4A", "S4B"):
            if name not in wired:
                L.tag(f"{ref}.{num[name]}", L.parts[ref][6][num[name]], L.pinout(ref, num[name]), 7.62)
        # SEL out to its label, the pull-down hanging off the line well clear of ~EN
        sel = L.parts[ref][6][num["SEL"]]
        sp = L.pt(f"{ref}.{num['SEL']}")
        e = L.wire(f"{ref}.{num['SEL']}", (round(sp[0] - 15.24, 2), sp[1]))
        L.label(sel, e, "left")
        L.put(sel_r, pin_on(sel_r, sel), (round(sp[0] - 10.16, 2), sp[1]), "up")
        gnd(f"{sel_r}.{'2' if pin_on(sel_r, sel) == '1' else '1'}")
        # ~EN tied low: out a little, then down to ground
        en = L.stub(f"{ref}.{num['~{EN}']}", "left", 2.54)
        gnd(L.wire(en, (en[0], round(en[1] + 2.54, 2))), "down", 2.54)
        supply(ref, num["VDD"], cap)
        gnd(f"{ref}.{num['GND']}")
        return num

    sx, sy = 474.0, 64.0
    num = switch("U8", sx, sy, "C34", "R35", wired=("D1",))
    # the panel's CS, held high (deselected) while U8 switches: R34 up from its line, clear of the label
    dp = L.pt(f"U8.{num['D1']}")
    e = L.wire(f"U8.{num['D1']}", (round(dp[0] - 15.24, 2), dp[1]))
    L.label("LCD_CS_P", e, "left")
    L.put("R34", pin_on("R34", "LCD_CS_P"), (round(dp[0] - 10.16, 2), dp[1]), "down")
    L.rail("3V3", f"R34.{'2' if pin_on('R34', 'LCD_CS_P') == '1' else '1'}", "up")
    L.frame(412, 20, 560, 110, "LCD switch (U8)")
    sy2 = 172.0
    num = switch("U9", sx, sy2, "C32", "R33", wired=("S3A", "S4A"))
    # the card's DO through R32 onto J12-2, out past the B side's labels
    s3a = L.pt(f"U9.{num['S3A']}")
    L.put("R32", pin_on("R32", "SD_DO_FM"), (round(s3a[0] + 30.48, 2), s3a[1]), "left")
    L.wire(f"U9.{num['S3A']}", f"R32.{pin_on('R32', 'SD_DO_FM')}")
    L.label("SD_DO_FM", (round(s3a[0] + 1.27, 2), s3a[1]), "right")
    L.tag(f"R32.{pin_on('R32', 'FM_MISO_DC')}", "FM_MISO_DC", "right", 5.08)
    # the card's CS from U10 (NOT LCD_CS): out right past the B side's labels, down, into U10's output
    s4a = L.pt(f"U9.{num['S4A']}")
    xt, yu = round(s4a[0] + 30.48, 2), round(s4a[1] + 30.48, 2)
    L.put("U10", "4", (xt, yu), "right")         # (the right way round: input left, output right, up to S4A)
    L.wire(f"U9.{num['S4A']}", (xt, s4a[1]), (xt, yu))
    L.label("SD_CS_FM", (round(s4a[0] + 1.27, 2), s4a[1]), "right")
    # U10's input: LCD_CS, with R1 (its pull-down, netlist.py) hanging off the line
    a = L.stub("U10.2", "left", 5.08)
    L.wire(a, L.at_(a, "left", 5.08))
    L.label("LCD_CS", L.at_(a, "left", 5.08), "left")
    L.put("R1", pin_on("R1", "LCD_CS"), a, "up")
    gnd(f"R1.{'2' if pin_on('R1', 'LCD_CS') == '1' else '1'}")
    supply("U10", "5", "C33", 7.62)
    gnd("U10.3")
    L.frame(412, 118, 560, 234, "Card switch (U9) and the card's CS (U10)")

    # =================================================================================================================
    # The mic
    # =================================================================================================================
    mx, my = 258.0, 258.0
    L.at_xy("U5", mx, my)
    L.tag("U5.4", "MIC_CLK", "right", 5.08)
    sd = L.stub("U5.1", "right", 5.08)
    L.put("R40", "1", sd, "up")
    gnd("R40.2")
    L.wire(sd, (sd[0] + 2.54, sd[1]))
    L.label("MIC_DATA", (sd[0] + 2.54, sd[1]), "right")
    p3 = L.pt("U5.3")
    eg = (p3[0], round(p3[1] + 5.08, 2))
    L.wire("U5.3", eg)                              # (the ring round the port)
    gnd(eg)
    gnd(L.stub("U5.2", "left", 2.54))               # (L/R to ground: the left channel)
    p5 = L.pt("U5.5")
    L.put("FB2", "2", (p5[0], round(p5[1] - 7.62, 2)), "down")
    L.wire("U5.5", "FB2.2")
    L.rail("3V3", "FB2.1", "up")
    ny = round(p5[1] - 3.81, 2)
    L.put("C40", "1", (mx - 22, ny), "up")
    L.put("C41", "1", (mx - 32, ny), "up")
    L.wire((mx, ny), "C41.1")
    gnd("C40.2")
    gnd("C41.2")
    flag("#FLG05", (mx, ny), "right")
    L.frame(214, 218, 294, 285, "Mic")

    # =================================================================================================================
    # Power in: 3.3 V from J12-7, or from outside with the jumper cut, through a bead
    # =================================================================================================================
    n0 = (30.0, 40.0)
    L.rail("3V3_FM1", n0, "up")
    flag("#FLG02", n0, "down")
    L.put("JP1", "1", (38.0, 40.0), "left")
    L.wire(n0, "JP1.1")
    n1 = (64.0, 40.0)
    L.wire("JP1.2", n1)
    L.put("TP4", "1", n1, "up")
    flag("#FLG04", n1, "up")
    L.put("FB1", "1", (80.0, 40.0), "left")
    L.wire(n1, "FB1.1")
    n2 = (90.0, 40.0)
    L.wire("FB1.2", n2)
    L.label("3V3_FB", n2, "right")
    # the ideal diode onto the board's 3.3 V (Q3, switched by Q4 from the FM-1's 3.3 V), as the USB tab's Q1 / Q2
    L.at_xy("Q3", 100.0, 48.0)
    L.tag("Q3.3", "3V3_FB", "up", 2.54)
    L.tag("Q3.1", "Q3_G", "left", 5.08)
    L.rail("3V3", "Q3.2", "down")
    L.at_xy("Q4", 78.0, 54.0)
    L.tag("Q4.1", "Q4_G", "left", 5.08)        # (3V3_FB through R71; the USB tab's Q5 holds it low, J6-5)
    L.tag("Q4.3", "Q3_G", "up", 2.54)
    gnd("Q4.2")
    L.put("R71", "1", (40.0, 48.0), "up")
    L.tag("R71.1", "3V3_FB", "up", 2.54)
    L.tag("R71.2", "Q4_G", "right", 5.08)
    L.put("R70", "1", (60.0, 52.0), "up")
    L.tag("R70.1", "Q3_G", "up", 2.54)
    L.rail("3V3", "R70.2", "down")
    L.put("C3", "1", (110.0, 40.0), "up")
    gnd("C3.2")
    L.rail("3V3", "C3.1", "up")
    flag("#FLG03", (110.0, 40.0), "right")
    L.put("TP5", "1", (116.0, 40.0), "down")
    gnd("TP5.1")
    flag("#FLG01", (116.0, 41.27), "right")
    L.frame(18, 20, 132, 62, "Power in")

    # =================================================================================================================
    # USB for programming: the board's edge is the plug; ESD diode at the pads
    # =================================================================================================================
    L.wire("R12.2", (tx - 40, y_dp))
    L.wire("R13.2", (tx - 40, y_dm))

    def socket(ref, x, y, nets, skip=()):
        """a 10-way FPC socket, pin 1 at (x, y), its pins out to the left: labels, or power symbols on short stubs
        (clear of the labels' text); `skip`: rows the caller wires"""
        L.put(ref, "1", (x, y), "left")
        for k in range(1, 11):
            if k in skip:
                continue
            net = L.parts[ref][6][str(k)]
            p = L.pt(f"{ref}.{k}")
            power = net in ("GND", "3V3", "VBUS")
            if power and k == 1:                     # up, off the top
                a = L.stub(f"{ref}.1", "left", 2.54)
                L.power(net, L.wire(a, (a[0], round(a[1] - 5.08, 2))), "down")
            elif power and k == 10:                  # down, off the bottom
                a = L.stub(f"{ref}.10", "left", 2.54)
                L.power(net, L.wire(a, (a[0], round(a[1] + 5.08, 2))), "up")
            elif power and k == 2:                   # out past row 1's stub, then up over it
                a = L.stub(f"{ref}.2", "left", 7.62)
                L.power(net, L.wire(a, (a[0], round(a[1] - 10.16, 2))), "down")
            elif power:                              # a middle row: the symbol on a short stub
                L.power(net, L.stub(f"{ref}.{k}", "left", 2.54), "right")
            elif net.startswith("TAB_GND") and k == 10:
                a = L.stub(f"{ref}.10", "left", 2.54)
                L.tag(a, net, "down", 5.08)
            else:
                L.tag(f"{ref}.{k}", net, "left", 7.62)
        mp = L.parts[ref][6]["MP"]
        if mp == "GND":
            gnd(f"{ref}.MP")
        else:
            L.tag(L.stub(f"{ref}.MP", "down", 2.54), mp, "right", 5.08)

    socket("J6", 100.0, 140.0, None)
    L.frame(18, 104, 128, 200, "Cable to the USB tab (J6)")

    # =================================================================================================================
    # USB power: 5 V to 3.3 V, onto the rail through an ideal diode (Q1, switched by VBUS through Q2)
    # =================================================================================================================
    def tgnd(spec):
        """the tab's ground: a short drop to a TAB_GND label (the tab's nets have no power symbols)"""
        L.tag(spec, "TAB_GND", "down", 5.08)

    X = 14.0                                       # (D5 and R73 took room: everything from C50 right moved over)
    vb = (30.0 + X, 240.0)
    L.tag(vb, "TAB_VBUS_IN", "up", 5.08)
    L.put("C50", "1", vb, "up")
    tgnd("C50.2")
    L.put("D5", "1", vb, "right")                 # (K on U7's side; A on J4's VBUS, to the left)
    L.tag("D5.2", "TAB_VBUS", "left", 2.54)
    flag("#FLG12", (round(vb[0] + 5.08, 2), vb[1]), "down")
    L.put("U7", "3", (48.0 + X, 240.0), "left")
    L.wire(vb, "U7.3")
    tgnd("U7.1")
    n3 = (72.0 + X, 240.0)
    L.wire("U7.2", n3)
    L.label("TAB_3V3_USB", (66.0 + X, 240.0), "up")   # (U7's output: Q5's gate too)
    L.put("C51", "1", n3, "up")
    tgnd("C51.2")
    L.put("Q1", "3", (82.0 + X, 240.0), "left")
    L.wire(n3, "Q1.3")
    r73 = (round(n3[0] + 5.08, 2), 240.0)          # (U7's output to ground: Q5's gate's way to discharge)
    L.put("R73", "1", r73, "up")
    tgnd("R73.2")
    s_ = L.pt("Q1.2")
    n4 = (round(s_[0] + 4, 2), 240.0)
    L.wire("Q1.2", n4)
    x17 = round(n4[0] + 8, 2)
    L.put("R17", "2", (x17, 240.0), "up")
    L.wire(n4, "R17.2")
    L.tag("R17.2", "TAB_3V3", "right", 7.62)      # (to J5 pin 9: the board's 3.3 V through the cable)
    g = L.pt("Q1.1")
    L.put("Q2", "3", (g[0], round(g[1] + 16, 2)), "up")
    L.wire("Q1.1", "Q2.3")
    L.wire("R17.1", (x17, round(g[1] + 4, 2)), (g[0], round(g[1] + 4, 2)))
    tgnd("Q2.2")
    q2g = L.pt("Q2.1")
    n5 = (round(q2g[0] - 8, 2), q2g[1])
    L.wire(n5, "Q2.1")
    L.put("R18", "2", n5, "down")
    L.put("R19", "1", n5, "up")
    L.tag("R18.1", "TAB_VBUS", "up", 2.54)
    tgnd("R19.2")
    # Q5: the board's Q4 (so Q3) held off while U7's 3.3 V is up, through the cable (J5-6 to J6-5)
    L.at_xy("Q5", 112.0 + X, 266.0)
    L.tag("Q5.1", "TAB_3V3_USB", "left", 5.08)
    L.tag("Q5.3", "TAB_Q4_G", "up", 5.08)
    tgnd("Q5.2")
    L.frame(18, 214, 128 + X, 285, "USB power (on the tab): 5 V to 3.3 V, an ideal diode (Q1) onto the cable's 3V3")

    # =================================================================================================================
    # The snap-off USB tab: the plug, ESD, the buttons, and J5 (its end of the cable to J6)
    # =================================================================================================================
    L.at_xy("J4", 36.0, 330.0)
    dp = L.pt("J4.3")
    L.put("U6", "1", (dp[0] + 30.48, dp[1]), "left")       # (IO1, D+, level with the plug's D+)
    L.wire("J4.3", "U6.1")
    L.label("TAB_DP", (round(dp[0] + 2.54, 2), dp[1]), "right")
    dm, io2 = L.pt("J4.2"), L.pt("U6.3")
    xm = round(dm[0] + 15.24, 2)
    L.wire("J4.2", (xm, dm[1]), (xm, io2[1]), "U6.3")
    L.label("TAB_DM", (round(dm[0] + 2.54, 2), dm[1]), "right")
    vb, vp = L.pt("J4.1"), L.pt("U6.5")
    yv = round(min(vb[1], vp[1]) - 12.7, 2)
    L.wire("J4.1", (round(vb[0] + 5.08, 2), vb[1]), (round(vb[0] + 5.08, 2), yv), (round(vp[0] - 10.16, 2), yv))   # (U6.5 is open)
    L.label("TAB_VBUS", (round(vb[0] + 7.62, 2), yv), "right")
    flag("#FLG09", (round(vp[0] - 10.16, 2), yv), "up")
    g4, vn = L.pt("J4.4"), L.pt("U6.2")
    yg = round(max(g4[1], vn[1]) + 12.7, 2)
    L.wire("J4.4", (g4[0], yg), (vn[0], yg), "U6.2")
    L.label("TAB_GND", (round(g4[0] + 2.54, 2), yg), "right")
    flag("#FLG10", (round(vn[0] - 10.16, 2), yg), "down")
    # J5, the tab's end of the cable: the buttons and the SWD pads straight off its lines, staggered so nothing
    # crosses (BOOTSEL and RUN to the tab's ground through the buttons)
    # (J5 is wired by place for the cable from J6, netlist.py: SWDIO on 2, SWCLK 3, RUN 4, BOOTSEL 5)
    socket("J5", 186.0, 306.0, None, skip=(2, 3, 4, 5))
    rows = fan("J5", [2, 3, 4, 5], "left", gap=10.16, first=10.16)
    xr = round(min(r[0] for r in rows.values()) - 12.7, 2)
    for k, ref in ((2, "TP21"), (3, "TP20"), (4, "SW2"), (5, "SW1")):
        at = rows[k]
        L.label(L.parts["J5"][6][str(k)], (round(at[0] - 1.27, 2), at[1]), "left")
        L.put(ref, "1", (xr, at[1]), "right")
        L.wire(at, f"{ref}.1")
        if ref.startswith("SW"):
            L.tag(f"{ref}.2", "TAB_GND", "left", 5.08)
    L.frame(18, 292, 200, 405, "Snap-off USB tab: plug, ESD, buttons, J5 (cable to J6)")

    # =================================================================================================================
    # The expansion socket J7: spare RP2354 pins for add-ons
    # =================================================================================================================
    socket("J7", 290.0, 310.0, None)
    L.frame(210, 292, 320, 405, "Expansion (J7)")

    # =================================================================================================================
    # The PSRAM: 8 MB on U3's QSPI lines, beside the internal flash; its own select on GPIO8, held high by R60
    # =================================================================================================================
    L.at_xy("U11", 384.0, 340.0)
    for k in ("6", "5", "2", "3", "7"):
        L.tag(f"U11.{k}", L.parts["U11"][6][k], "left", 10.16)
    ce = L.pt("U11.1")
    node = (round(ce[0] - 5.08, 2), ce[1])
    L.wire("U11.1", node, (round(node[0] - 5.08, 2), ce[1]))
    L.label("PSRAM_CS", (round(node[0] - 5.08, 2), ce[1]), "left")
    L.put("R60", pin_on("R60", "PSRAM_CS"), node, "down")
    L.rail("3V3", f"R60.{'2' if pin_on('R60', 'PSRAM_CS') == '1' else '1'}", "up")
    supply("U11", "8", "C60", 7.62)
    gnd("U11.4")
    L.frame(330, 292, 420, 370, "PSRAM (U11): 8 MB on the QSPI bus, CS on GPIO8")

    # =================================================================================================================
    # The expansion breakout (a snap-off board): J8, the cable from J7, to J9's header holes. J8 is wired by place for
    # the cable (netlist.py: its contact m is J7's 11 - m), so each pin has its own label rather than a crossing wire
    # =================================================================================================================
    L.put("J8", "1", (520.0, 262.0), "left")
    L.put("J9", "1", (470.0, 262.0), "right", mirror=True)
    for k in range(1, 11):
        L.tag(f"J9.{k}", L.parts["J9"][6][str(k)], "right", 7.62)
        L.tag(f"J8.{k}", L.parts["J8"][6][str(k)], "left", 7.62)
    L.tag(L.stub("J8.MP", "down", 2.54), "BRK_GND", "right", 5.08)
    # the breakout's line-in, not fitted (netlist.py): J10's tip and ring mixed to mono (R80, R81), AC-coupled (C80)
    # onto ADC2, biased at 1.65 V (R82, R83)
    L.at_xy("J10", 446.0, 322.0)
    L.tag("J10.3", "LINE_T", "right", 5.08)
    L.tag("J10.2", "LINE_R", "right", 5.08)
    L.tag("J10.1", "BRK_GND", "right", 5.08)
    for ref, x, top, bot in (("R80", 474.0, "LINE_T", "LINE_MIX"), ("R81", 484.0, "LINE_R", "LINE_MIX"),
                             ("C80", 498.0, "LINE_MIX", "BRK_ADC2"), ("R82", 512.0, "BRK_ADC2", "BRK_3V3"),
                             ("R83", 522.0, "BRK_ADC2", "BRK_GND")):
        L.put(ref, "1", (x, 318.0), "up")
        L.tag(f"{ref}.1", top, "up", 2.54)
        L.tag(f"{ref}.2", bot, "down", 2.54)
    L.put("C36", "1", (540.0, 318.0), "up")       # (a spare for C35, connected to nothing: both pins no-connect)
    L.frame(430, 244, 560, 340, "Expansion breakout (snap-off): J8 from J7's cable, J9 header holes; a line-in, not fitted (J10, R80-R83, C80)")
