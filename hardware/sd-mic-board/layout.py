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
    L.put("TP15", "1", (left - 21, ry), "down")
    L.put("C26", "1", (left - 30, ry), "up")
    L.label("RUN", (left - 40, ry), "left")      # (to J6, the USB tab's cable: the RESET button is on the tab)
    L.rail("3V3", "R16.2", "up")
    gnd("C26.2")

    # --- USB: D+ and D- cross once, then series resistors, test points, on to the plug -------------------------------
    y_dp, y_dm = 129.0, 141.0
    L.wire("U3.52", (left - 3, P("52")[1]), (left - 3, y_dp))
    L.put("R12", "1", (left - 8.5, y_dp), "right")
    L.wire((left - 3, y_dp), "R12.1")
    L.wire("U3.51", (left - 6.5, P("51")[1]), (left - 6.5, y_dm))
    L.put("R13", "1", (left - 8.5, y_dm), "right")
    L.wire((left - 6.5, y_dm), "R13.1")
    tx = left - 8.5 - 7.62 - 6
    L.put("TP11", "1", (tx, y_dp), "down")
    L.put("TP12", "1", (tx, y_dm), "down")
    x_plug = 116.0
    L.label("USB_DP_PAD", (tx - 40, y_dp), "right")
    L.label("USB_DM_PAD", (tx - 40, y_dm), "right")

    # --- BOOTSEL: R10 to the flash select, a test point and a button to ground ---------------------------------------
    by = 147.32
    L.wire("U3.60", (left - 3, P("60")[1]), (left - 3, by))
    L.put("R10", "1", (left - 8.5, by), "right")
    L.wire((left - 3, by), "R10.1")
    nb = (left - 8.5 - 7.62 - 6, by)
    L.wire("R10.2", nb, (nb[0] - 12, by))
    L.label("BOOTSEL", nb, "right")              # (to J6: the BOOTSEL button is on the USB tab)
    L.put("TP10", "1", (nb[0] - 12, by), "right")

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
    L.put("TP13", "1", (left - 6, P("24")[1]), "right")
    L.wire("U3.24", "TP13.1")
    L.put("TP14", "1", (left - 12, P("25")[1]), "right")
    L.wire("U3.25", "TP14.1")
    L.label("SWCLK", L.pt("TP13.1"), "left")     # (also on J6, to the USB tab's test pads)
    L.label("SWDIO", L.pt("TP14.1"), "left")

    # --- GPIO side: test points and the LED wired, everything else out on a label -------------------------------------
    def out(pin, net, n=5.08):
        L.tag(f"U3.{pin}", net, "right", n)

    L.put("TP16", "1", (right + 5, P("2")[1]), "left")
    L.wire("U3.2", "TP16.1")
    L.put("TP17", "1", (right + 16, P("3")[1]), "left")
    L.wire("U3.3", "TP17.1")
    out("31", "LCD_CS")                          # (GPIO19..22: the FM-1's SPI, watched, netlist.py)
    out("32", "MCU_CLK")
    out("33", "MCU_MOSI")
    out("34", "MCU_MISO")
    out("4", "RP_LCD_SCK")                       # (GPIO2..5: SPI0 to the LCD, through U8)
    out("5", "RP_LCD_MOSI")
    out("7", "RP_LCD_DC")
    out("8", "RP_LCD_CS")
    out("9", "SEL_SD")                           # (GPIO6, 7: the switches' selects)
    out("10", "SEL_LCD")
    out("12", "MIC_SD")
    out("13", "MIC_SCK")
    out("14", "MIC_WS")
    out("15", "CARD_DET")
    out("16", "RP_SD_MISO")                      # (GPIO12..15: SPI1 to the card, through U9)
    out("17", "RP_SD_CS")
    out("18", "RP_SD_CLK")
    out("19", "RP_SD_MOSI")
    # LED: GPIO18 -> R14 -> LED -> ground
    ly2 = P("29")[1]
    out("40", "SPARE_ADC0")                      # (GPIO26..28, 16, 17, 24, 25: the expansion socket J7)
    out("41", "EXP_ADC1")
    out("42", "EXP_ADC2")
    out("27", "EXP_GPIO16")
    out("28", "EXP_GPIO17")
    out("36", "EXP_GPIO24")
    out("37", "EXP_GPIO25")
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
    x2, x3, y1 = 322.0, 382.0, 28.0
    L.put("J2", "1", (x2, y1), "right", mirror=True)
    L.put("J3", "1", (x3, y1), "left")
    # (the sockets' pin k is J12's pin 11 - k: they sit turned on the board, wired by place, netlist.py)
    # The LCD's four SPI lines (pins 6-9) go through U8, the LCD switch: J2 has the FM-1's side, J3 the panel's
    switched = {9: ("FM_MISO_DC", "LCD_DC_P"), 8: ("LCD_CS", "LCD_CS_P"), 7: ("FM_CLK", "LCD_SCK_P"),
                6: ("FM_MOSI", "LCD_MOSI_P")}
    for k in range(1, 11):
        if k in switched:
            L.tag(f"J2.{k}", switched[k][0], "right", 7.62)
            L.tag(f"J3.{k}", switched[k][1], "left", 7.62)
        else:
            L.wire(f"J2.{k}", f"J3.{k}")
    mid = (x2 + x3) / 2
    for k, net in ((5, "J12_6"), (4, "3V3_FM1"), (3, "J12_8"), (2, "J12_9")):
        L.label(net, (mid - 6, y1 + 2.54 * (k - 1)), "right")
    L.rail("GND", (mid, y1), "up")
    L.rail("GND", (mid, y1 + 22.86), "down")
    gnd("J2.MP")
    gnd("J3.MP")
    for i, (tp, net) in enumerate((("TP1", "J12_6"), ("TP2", "J12_8"), ("TP3", "J12_9"))):
        x = x2 + 6 + 20 * i
        L.put(tp, "1", (x, 76), "down")
        L.tag(f"{tp}.1", net, "down", 2.54)

    def pin_on(ref, net):
        return next(n for n, v in L.parts[ref][6].items() if v == net)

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

    series("R4", x2 + 4, 88, "FM_CLK", "MCU_CLK")
    series("R5", x2 + 4, 98, "FM_MOSI", "MCU_MOSI")
    # MISO: R3 to the reply line, R2 holds it high; R1 holds LCD_CS low
    series("R3", x2 + 4, 132, "FM_MISO_DC", "MCU_MISO")
    n = (round(L.pt("R3.1")[0] + 3, 2), 132)
    L.put("R2", "1", n, "down")
    L.rail("3V3", "R2.2", "up")
    L.put("R1", "1", (x2 + 4, 108), "left")
    L.wire((x2 + 1, 108), "R1.1")
    L.label("LCD_CS", (x2 + 1, 108), "left")
    gnd("R1.2")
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
    L.rail("3V3", "J1.4", "left", 2.54)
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
    L.put("C30", "1", (352, by0), "up")
    L.rail("3V3", "C30.1", "up")
    gnd("C30.2")
    L.put("C31", "1", (366, by0), "up")
    L.rail("3V3", "C31.1", "up")
    gnd("C31.2")
    L.frame(296, 146, 405, 252, "SD card")

    # =================================================================================================================
    # The switches (switch_plan.md): U8 the LCD's, U9 the card's; A side = the FM-1, B side = the RP2354
    # =================================================================================================================
    def switch(ref, x, y, cap, sel_r):
        """a TMUX1574, by pin name (its package decides the numbers)"""
        L.at_xy(ref, x, y)
        num = {p["name"]: p["number"] for p in L.syms[L.parts[ref][1]][1]}
        for name in ("D1", "D2", "D3", "D4", "SEL", "S1A", "S1B", "S2A", "S2B", "S3A", "S3B", "S4A", "S4B"):
            L.tag(f"{ref}.{num[name]}", L.parts[ref][6][num[name]], L.pinout(ref, num[name]), 7.62)
        L.rail("GND", f"{ref}.{num['~{EN}']}", L.pinout(ref, num["~{EN}"]), 2.54)   # (~EN low: always on)
        L.rail("3V3", f"{ref}.{num['VDD']}", "up")
        gnd(f"{ref}.{num['GND']}")
        L.put(cap, "1", (x + 30, y - 18), "up")
        L.rail("3V3", f"{cap}.1", "up")
        gnd(f"{cap}.2")
        sel = L.parts[ref][6][num["SEL"]]
        L.put(sel_r, pin_on(sel_r, sel), (x - 30, y + 24), "up")
        L.tag(f"{sel_r}.{pin_on(sel_r, sel)}", sel, "up", 2.54)
        gnd(f"{sel_r}.{'2' if pin_on(sel_r, sel) == '1' else '1'}")

    sx, sy = 460.0, 60.0
    switch("U8", sx, sy, "C34", "R35")
    # the panel's CS held high (deselected) while U8 switches
    L.put("R34", pin_on("R34", "LCD_CS_P"), (sx - 42, sy + 24), "down")
    L.tag(f"R34.{pin_on('R34', 'LCD_CS_P')}", "LCD_CS_P", "down", 2.54)
    L.rail("3V3", f"R34.{'2' if pin_on('R34', 'LCD_CS_P') == '1' else '1'}", "up")
    L.frame(412, 20, 560, 110, "LCD switch (U8)")
    sy2 = 160.0
    switch("U9", sx, sy2, "C32", "R33")
    series("R32", sx + 4, sy2 + 40, "SD_DO_FM", "FM_MISO_DC")     # (the card's DO onto J12-2, as m-card)
    # U10: the card's CS = NOT LCD_CS
    L.at_xy("U10", sx + 70, sy2 + 30)
    L.tag("U10.2", "LCD_CS", "left", 5.08)
    L.tag("U10.4", "SD_CS_FM", "right", 5.08)
    L.rail("3V3", "U10.5", "up")
    gnd("U10.3")
    L.put("C33", "1", (sx + 85, sy2 + 15), "up")
    L.rail("3V3", "C33.1", "up")
    gnd("C33.2")
    L.frame(412, 118, 560, 215, "Card switch (U9) and the card's CS (U10)")

    # =================================================================================================================
    # The mic
    # =================================================================================================================
    mx, my = 258.0, 258.0
    L.at_xy("U5", mx, my)
    L.tag("U5.5", "MIC_WS", "right", 5.08)
    L.tag("U5.6", "MIC_SCK", "right", 5.08)
    sd = L.stub("U5.7", "right", 5.08)
    L.put("R40", "1", sd, "up")
    gnd("R40.2")
    L.wire(sd, (sd[0] + 2.54, sd[1]))
    L.label("MIC_SD", (sd[0] + 2.54, sd[1]), "right")
    p3 = L.pt("U5.4")
    eg = (p3[0], round(p3[1] + 5.08, 2))
    L.wire("U5.4", eg)
    lr = L.pt("U5.1")
    L.wire("U5.1", (lr[0] - 5.08, lr[1]), (lr[0] - 5.08, eg[1]), eg)
    gnd(eg)
    gnd(L.stub("U5.2", "left", 2.54))               # (CONFIG to ground)
    p5 = L.pt("U5.3")
    L.put("FB2", "2", (p5[0], round(p5[1] - 7.62, 2)), "down")
    L.wire("U5.3", "FB2.2")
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
    n2 = (94.0, 40.0)
    L.wire("FB1.2", n2)
    L.put("C3", "1", n2, "up")
    gnd("C3.2")
    L.rail("3V3", n2, "up")
    flag("#FLG03", n2, "right")
    L.put("TP5", "1", (116.0, 40.0), "down")
    gnd("TP5.1")
    flag("#FLG01", (116.0, 41.27), "right")
    L.frame(18, 20, 132, 62, "Power in")

    # =================================================================================================================
    # USB for programming: the board's edge is the plug; ESD diode at the pads
    # =================================================================================================================
    L.wire("R12.2", (tx - 40, y_dp))
    L.wire("R13.2", (tx - 40, y_dm))

    def socket(ref, x, y, nets):
        """a 10-way FPC socket, pin 1 at (x, y), its pins out to the left: labels, or rails for the power nets"""
        L.put(ref, "1", (x, y), "left")
        for k in range(1, 11):
            net = L.parts[ref][6][str(k)]
            if net in ("GND", "3V3", "VBUS"):
                L.rail(net, f"{ref}.{k}", "left", 5.08)
            else:
                L.tag(f"{ref}.{k}", net, "left", 7.62)
        mp = L.parts[ref][6]["MP"]
        if mp == "GND":
            gnd(f"{ref}.MP")
        else:
            L.tag(f"{ref}.MP", mp, "down", 2.54)

    socket("J6", 100.0, 140.0, None)
    L.frame(18, 104, 128, 200, "Cable to the USB tab (J6)")

    # =================================================================================================================
    # USB power: 5 V to 3.3 V, onto the rail through an ideal diode (Q1, switched by VBUS through Q2)
    # =================================================================================================================
    vb = (30.0, 240.0)
    L.rail("VBUS", vb, "up")
    flag("#FLG08", vb, "left")
    L.put("C50", "1", vb, "up")
    gnd("C50.2")
    L.put("U7", "3", (48.0, 240.0), "left")
    L.wire(vb, "U7.3")
    gnd("U7.1")
    n3 = (72.0, 240.0)
    L.wire("U7.2", n3)
    L.put("C51", "1", n3, "up")
    gnd("C51.2")
    L.put("Q1", "3", (82.0, 240.0), "left")
    L.wire(n3, "Q1.3")
    s = L.pt("Q1.2")
    n4 = (round(s[0] + 4, 2), 240.0)
    L.wire("Q1.2", n4)
    L.rail("3V3", n4, "up")
    x17 = round(n4[0] + 8, 2)
    L.put("R17", "2", (x17, 240.0), "up")
    L.wire(n4, "R17.2")
    g = L.pt("Q1.1")
    L.put("Q2", "3", (g[0], round(g[1] + 16, 2)), "up")
    L.wire("Q1.1", "Q2.3")
    L.wire("R17.1", (x17, round(g[1] + 4, 2)), (g[0], round(g[1] + 4, 2)))
    gnd("Q2.2")
    q2g = L.pt("Q2.1")
    n5 = (round(q2g[0] - 8, 2), q2g[1])
    L.wire(n5, "Q2.1")
    L.put("R18", "2", n5, "down")
    L.put("R19", "1", n5, "up")
    L.rail("VBUS", "R18.1", "up")
    gnd("R19.2")
    L.frame(18, 214, 128, 285, "USB power")

    # =================================================================================================================
    # The snap-off USB tab: the plug, ESD, the buttons, and J5 (its end of the cable to J6)
    # =================================================================================================================
    L.at_xy("J4", 40.0, 320.0)
    for k in ("1", "2", "3"):
        L.tag(f"J4.{k}", L.parts["J4"][6][k], "right", 7.62)
    L.tag("J4.4", "TAB_GND", "down", 2.54)
    L.at_xy("U6", 100.0, 325.0)
    L.tag("U6.1", "TAB_DP", "left", 5.08)
    L.tag("U6.3", "TAB_DM", "left", 5.08)
    L.tag("U6.5", "TAB_VBUS", "up", 2.54)
    L.tag("U6.2", "TAB_GND", "down", 2.54)
    for i, (sw, net) in enumerate((("SW1", "TAB_BOOTSEL"), ("SW2", "TAB_RUN"))):
        y = 355.0 + 12.0 * i
        L.put(sw, "1", (40.0, y), "left")
        L.tag(f"{sw}.1", net, "left", 5.08)
        L.tag(f"{sw}.2", "TAB_GND", "right", 5.08)
    for i, (tp, net) in enumerate((("TP20", "TAB_SWCLK"), ("TP21", "TAB_SWDIO"))):
        x = 90.0 + 16 * i
        L.put(tp, "1", (x, 362.0), "down")
        L.tag(f"{tp}.1", net, "down", 2.54)
    for i, (fl, net) in enumerate((("#FLG09", "TAB_VBUS"), ("#FLG10", "TAB_GND"))):
        p = (60.0 + 24 * i, 392.0)
        L.wire(p, (p[0] + 5.08, p[1]))
        L.label(net, p, "left")
        flag(fl, (p[0] + 5.08, p[1]), "right")
    socket("J5", 180.0, 310.0, None)
    L.frame(18, 292, 200, 405, "Snap-off USB tab: plug, ESD, buttons, J5 (cable to J6)")

    # =================================================================================================================
    # The expansion socket J7: spare RP2354 pins for add-ons
    # =================================================================================================================
    socket("J7", 290.0, 310.0, None)
    L.put("TP19", "1", (240.0, 380.0), "down")
    L.tag("TP19.1", "SPARE_ADC0", "down", 2.54)
    L.frame(210, 292, 320, 405, "Expansion (J7)")
