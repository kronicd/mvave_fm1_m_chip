"""The SD + mic board's parts and nets: the one source for hardware/tools/make_schematic.py.

Each part: (ref, lib_id, value, footprint, lcsc, group, pins). `pins` maps a pin number, or a pin name (which then
matches every pin with that name, e.g. the MCU's stacked IOVDD), to a net. NC marks a pin left open on purpose.
Every pin of every symbol must appear (make_schematic.py checks), so a forgotten pin is an error, not an open.

Footprints and LCSC numbers: a value here is either from m-card / Optimist (known to have been ordered) or a
KiCad standard footprint name that still has to be checked when the board is laid out. "" means not chosen yet.
See DESIGN.md.
"""

NC = None

R0603 = "Resistor_SMD:R_0603_1608Metric"
C0603 = "Capacitor_SMD:C_0603_1608Metric"
C0805 = "Capacitor_SMD:C_0805_2012Metric"
C0402 = "Capacitor_SMD:C_0402_1005Metric"
R0402 = "Resistor_SMD:R_0402_1005Metric"
# The RP2354 and its core regulator's corner are copied from Raspberry Pi's RP2350A minimal board (MIT; layout_pcb.py,
# DESIGN.md), with its footprints (lib/rpi.pretty): the QFN with its thermal vias, the inductor, the 0402 parts.
RPI_QFN = "rpi:rpi_rp2350a_vias"
RPI_L = "rpi:abracon_aota-b201610s3r3-101-t"
RPI_C = "rpi:generic_capc1005x50"
RPI_CW = "rpi:generic_capc1005x50_wide"
RPI_R = "rpi:generic_resc1005x35"
SOT235 = "Package_TO_SOT_SMD:SOT-23-5"
TP = "TestPoint:TestPoint_Pad_D1.5mm"
SOT233 = "Package_TO_SOT_SMD:SOT-23-3"
SOT236 = "Package_TO_SOT_SMD:SOT-23-6"
# The USB-A plug is the board itself: four contact pads on a tongue at its edge, no part (DESIGN.md, "USB for
# programming"). A footprint of our own (lib/usbplug.pretty), from SparkFun's USB-A pad positions.
USB_PLUG = "usbplug:USB_A_Plug_PCB_Edge"   # (lib/usbplug.pretty, drawn for this board: unverified)
# The two sockets as Optimist's v6 (tested): J2, the cable from J12, bottom contact (an 80 mm type A cable arrives gold
# down); J3, the LCD's own cable, top contact. Single-sided contacts on purpose: a cable turned over doesn't connect,
# where a double-sided socket would take it mirrored (J12 pin 7, 3.3 V, onto pin 4, CLK). Optimist's footprints
# (GPL-3.0), in lib/sdboard.pretty.
FPC10_BOT = "fmx:FPC-SMD_10P-P0.50_XUNPU_FPC-05F-10PH15"         # (C2856816: the same XUNPU series as Optimist's
                                                                 # FPC-05F-10PH20, 1.5 mm tall rather than 2, its
                                                                 # contacts in the same places; the PH20, C2856798,
                                                                 # was down to 2 at JLCPCB, 2026-12-12)
FPC10_TOP = "sdboard:FPC-SMD_10P-P0.50_XUNPU_FPC-0.5AS-10PWBH20"  # (C3446068)

# J12 as probed (refs/w0ts_optimist/hardware/research/archive-v6-tested/DESIGN.md): pins 6, 8, 9 unknown, passed through
J12 = {"1": "GND", "2": "FM_MISO_DC", "3": "LCD_CS", "4": "FM_CLK", "5": "FM_MOSI", "6": "J12_6", "7": "3V3_FM1",
       "8": "J12_8", "9": "J12_9", "10": "GND", "MP": "GND"}
# Both sockets sit turned (180 degrees) with their openings to the head's top edge, so the part's own pin n is J12's
# pin 11 - n: wired by place, as Optimist's J2_AT / J3_AT. J12 pin n lands on the socket's n-th contact from the left.
J12_BY_PLACE = {**{str(11 - int(k)): v for k, v in J12.items() if k != "MP"}, "MP": "GND"}


def R(ref, value, a, b, group, lcsc="", fp=None):
    return (ref, "Device:R", value, fp or R0402, lcsc, group, {"1": a, "2": b})


def C(ref, value, a, b, group, fp=C0402, lcsc=""):
    return (ref, "Device:C", value, fp, lcsc, group, {"1": a, "2": b})


def T(ref, net, label, group):
    return (ref, "Connector:TestPoint", label, TP, "", group, {"1": net})


def SW(ref, a, b, label, group):    # a 3.9 x 3.0 mm tactile switch to GND (XUNPU TS-1088-AR02016, Basic; 2026-12-12:
    # was the 5.1 x 5.1 mm TS-1187A, C318884. The smallest Basic or Preferred switch in JLCPCB's catalog)
    return (ref, "Switch:SW_Push", label, "Button_Switch_SMD:SW_SPST_TS-1088-xR020", "C720477", group,
            {"1": a, "2": b})


# Parts that are copper on the board, not parts: never in the BOM (the generator also leaves out TP, JP and #FLG).
BOARD_ONLY = {"J4"}


PARTS = [
    # --- FM-1 side: the J12 tap (as m-card / Optimist), the select, and a gated MISO -------------------------------
    ("J2", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact (from FM-1 J12)", FPC10_BOT,
     "C2856816", "fm1", dict(J12_BY_PLACE)),
    ("J3", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm top contact (LCD cable)", FPC10_TOP,
     "C3446068", "fm1", dict(J12_BY_PLACE)),
    T("TP1", "J12_6", "J12-6", "fm1"),
    T("TP2", "J12_8", "J12-8", "fm1"),
    T("TP3", "J12_9", "J12-9", "fm1"),
    # No gates (2026-11-30, to save two Extended part types): the RP2354 reads LCD_CS itself. LCD_CS high = LCD not
    # selected = the FM-1 is talking to "the card". R1 pulls it low (LCD selected, MCU idle) while the FM-1 resets.
    # 4.7k, not 47k (2026-12-13): RP2350 erratum E9 (A2 chips) holds a floating input at about 2.2 V against anything
    # weaker than 8.2k. 0.7 mA from the FM-1's pin while it drives LCD_CS high.
    R("R1", "4.7k", "LCD_CS", "GND", "fm1"),
    # The MCU drives MCU_MISO only while LCD_CS is high (firmware: PIO pindirs). R3 limits the current if it ever
    # drives while the FM-1 drives D/C. R2 holds the reply high (0xFF, an absent card) while the MCU boots.
    R("R2", "47k", "MCU_MISO", "3V3", "fm1"),
    R("R3", "150", "MCU_MISO", "FM_MISO_DC", "fm1"),        # (m-card v1.1's R1: 12 MHz on an FM-1)
    R("R4", "330", "FM_CLK", "MCU_CLK", "fm1"),             # (Optimist v7's R5 / R6 values)
    R("R5", "330", "FM_MOSI", "MCU_MOSI", "fm1"),

    # --- Power: 3.3 V from J12-7, a cuttable jumper for an outside supply, a bead ----------------------------------
    ("JP1", "Jumper:SolderJumper_2_Bridged", "3V3 from J12 (cut for ext)",
     "Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm", "", "power", {"1": "3V3_FM1", "2": "3V3_IN"}),
    T("TP4", "3V3_IN", "3V3 ext in", "power"),
    ("FB1", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "power",
     {"1": "3V3_IN", "2": "3V3"}),
    C("C3", "10uF", "3V3", "GND", "power"),
    T("TP5", "GND", "GND", "power"),
    ("#FLG01", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "GND"}),
    ("#FLG02", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3_FM1"}),
    ("#FLG03", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3"}),
    ("#FLG04", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3_IN"}),

    # --- The MCU: RP2354A (RP2350A + 2 MB flash in the package), after Raspberry Pi's "Hardware design with RP2350"
    # (docs/parts/rp2350/). KiCad's RP2354A symbol only extends RP2350A, so the RP2350A symbol is used, valued RP2354A. local:RP2350A is KiCad's with the stacked hidden power pins spread out (symbols/unhide_pins.py): every pin is on the drawing.
    ("U3", "local:RP2350A", "RP2354A", RPI_QFN, "C41378174", "mcu", {
        "IOVDD": "3V3", "ADC_AVDD": "3V3", "USB_OTP_VDD": "3V3", "QSPI_IOVDD": "3V3",
        "VREG_VIN": "3V3", "VREG_AVDD": "VREG_AVDD", "VREG_LX": "VREG_LX", "VREG_FB": "1V1", "VREG_PGND": "GND",
        "DVDD": "1V1", "GND": "GND",
        "XIN": "XIN", "XOUT": "XOUT", "RUN": "RUN", "SWCLK": "SWCLK", "SWDIO": "SWDIO",
        "USB_DM": "USB_DM", "USB_DP": "USB_DP",
        # The flash is inside (RP2354): its QSPI lines stay open. QSPI_SS keeps the BOOTSEL pad.
        "QSPI_SD0": NC, "QSPI_SD1": NC, "QSPI_SD2": NC, "QSPI_SD3": NC, "QSPI_SCLK": NC, "~{QSPI_SS}": "QSPI_SS",
        "GPIO0": "UART_TX", "GPIO1": "UART_RX",
        # FM-1 side, all on PIO: SPI target (SD card emulation), GPIO19..22 consecutive for one PIO program: the
        # QFN's right side (pins 31-34), the side facing the column up to J2 / J3. (Was GPIO2..5, on the left: the
        # tracks had to cross the whole chip, and Freerouting left MCU_CLK and LCD_CS unrouted. 2026-12-12)
        # LCD_CS comes straight from J12: the card is selected while it is HIGH.
        "GPIO2": NC, "GPIO3": NC, "GPIO4": NC, "GPIO5": NC,
        "GPIO6": "EXT_SEL", "GPIO7": NC,
        # The mic, I2S on PIO: data in, then BCLK and WS consecutive (side-set)
        "GPIO8": "MIC_SD", "GPIO9": "MIC_SCK", "GPIO10": "MIC_WS",
        "GPIO11": "CARD_DET",
        # The card, 4-bit SD on PIO (carlk3's no-OS-FatFS layout: CLK = D0 - 2, D0..D3 consecutive)
        "GPIO12": "SDIO_CLK_MCU", "GPIO13": "SDIO_CMD",
        "GPIO14": "SDIO_D0", "GPIO15": "SDIO_D1", "GPIO16": "SDIO_D2", "GPIO17": "SDIO_D3",
        "GPIO18": "LED",
        "GPIO19": "LCD_CS", "GPIO20": "MCU_CLK", "GPIO21": "MCU_MOSI", "GPIO22": "MCU_MISO", "GPIO23": NC, "GPIO24": NC,
        "GPIO25": NC, "GPIO26/ADC0": "SPARE_ADC0", "GPIO27/ADC1": NC, "GPIO28/ADC2": NC, "GPIO29/ADC3": NC,
    }),
    # Core regulator, as the guide's figure 3 / 4 (layout and inductor orientation matter: see DESIGN.md)
    C("C10", "4.7uF", "3V3", "GND", "mcu", RPI_CW, "C23733"),                    # (C6: VREG_VIN, against VREG_PGND)
    ("L1", "Device:L", "3.3uH AOTA-B201610S3R3-101-T", RPI_L, "C42411119", "mcu", {"1": "1V1", "2": "VREG_LX"}),
    # (L1's pin 1 on 1V1, as Raspberry Pi's minimal board: the part's polarity dot, the same way round on the reel)
    C("C11", "4.7uF", "1V1", "GND", "mcu", RPI_CW, "C23733"),                    # (C7: the output; VREG_FB senses here)
    R("R15", "33", "3V3", "VREG_AVDD", "mcu", "C25105", RPI_R),               # (R3 + C9: VREG_AVDD's RC filter)
    C("C12", "4.7uF", "VREG_AVDD", "GND", "mcu", RPI_C, "C23733"),
    ("#FLG06", "power:PWR_FLAG", "PWR_FLAG", "", "", "mcu", {"1": "1V1"}),
    ("#FLG07", "power:PWR_FLAG", "PWR_FLAG", "", "", "mcu", {"1": "VREG_AVDD"}),
    # Decoupling: 100 nF per power pin (USB_OTP_VDD and QSPI_IOVDD share one, as the guide does)
    C("C13", "100nF", "3V3", "GND", "mcu"), C("C14", "100nF", "3V3", "GND", "mcu"),
    C("C15", "100nF", "3V3", "GND", "mcu"), C("C16", "100nF", "3V3", "GND", "mcu"),
    C("C17", "100nF", "3V3", "GND", "mcu"), C("C18", "100nF", "3V3", "GND", "mcu"),   # (IOVDD x6)
    C("C19", "100nF", "3V3", "GND", "mcu"),                     # (ADC_AVDD)
    C("C20", "100nF", "3V3", "GND", "mcu"),                     # (USB_OTP_VDD + QSPI_IOVDD)
    C("C21", "100nF", "1V1", "GND", "mcu"), C("C22", "100nF", "1V1", "GND", "mcu"),
    C("C23", "100nF", "1V1", "GND", "mcu"),                     # (DVDD x3)
    R("R10", "1k", "QSPI_SS", "BOOTSEL", "mcu"),
    T("TP10", "BOOTSEL", "BOOT (to GND)", "mcu"),
    # BOOTSEL and RESET buttons (DESIGN.md, "USB for programming"): hold BOOTSEL, tap RESET, and the bootrom shows
    # up as a USB drive. RUN has a pull-up and a cap, as on the Pico; RESET pulls it low.
    SW("SW1", "BOOTSEL", "GND", "BOOTSEL", "mcu"),
    SW("SW2", "RUN", "GND", "RESET", "mcu"),
    R("R16", "10k", "RUN", "3V3", "mcu"),
    C("C26", "100nF", "RUN", "GND", "mcu"),
    ("Y1", "local:Crystal_GND24", "12MHz ABM8-272-T3", "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm", "C20625731", "mcu",
     {"1": "XIN", "2": "GND", "3": "XTAL_OUT", "4": "GND"}),
    R("R11", "1k", "XOUT", "XTAL_OUT", "mcu"),
    C("C24", "15pF", "XIN", "GND", "mcu"), C("C25", "15pF", "XTAL_OUT", "GND", "mcu"),
    # (0603: JLCPCB has no Basic or Preferred 27 ohm 0402, 2026-12-12)
    R("R12", "27", "USB_DP", "USB_DP_PAD", "mcu", fp=R0603), R("R13", "27", "USB_DM", "USB_DM_PAD", "mcu", fp=R0603),
    T("TP11", "USB_DP_PAD", "USB D+", "mcu"), T("TP12", "USB_DM_PAD", "USB D-", "mcu"),
    T("TP13", "SWCLK", "SWCLK", "mcu"), T("TP14", "SWDIO", "SWDIO", "mcu"), T("TP15", "RUN", "RUN", "mcu"),
    T("TP16", "UART_TX", "TX", "mcu"), T("TP17", "UART_RX", "RX", "mcu"),
    T("TP18", "EXT_SEL", "EXT SEL (595 Q)", "mcu"), T("TP19", "SPARE_ADC0", "ADC0", "mcu"),
    R("R14", "1k", "LED", "LED_A", "mcu"),
    ("D1", "Device:LED_Small", "LED", "LED_SMD:LED_0603_1608Metric", "", "mcu", {"1": "GND", "2": "LED_A"}),

    # --- USB for programming (DESIGN.md): the board's edge is a USB-A plug, used with the board out of the FM-1 ----
    # local:USB_A_PCB_Edge is KiCad's USB_A without its shield pin: bare pads have no shell (DRC's parity check flagged
    # USB_A's SH as a pin with no pad, 2026-12-13).
    ("J4", "local:USB_A_PCB_Edge", "USB-A plug (PCB edge pads)", USB_PLUG, "", "usb",
     {"1": "VBUS", "2": "USB_DM_PAD", "3": "USB_DP_PAD", "4": "GND"}),
    # ESD at the pads (bare pads get touched): SRV05-4, Preferred Extended. IO1 = D+, IO2 = D-, VP = VBUS.
    ("U6", "Power_Protection:SRV05-4", "SRV05-4", SOT236, "C7420376", "usb",
     {"1": "USB_DP_PAD", "2": "GND", "3": "USB_DM_PAD", "4": NC, "5": "VBUS", "6": NC}),
    # 5 V to 3.3 V: XC6206P332MR-G (C5446, Basic), 200 mA: enough for programming only (DESIGN.md)
    C("C50", "1uF", "VBUS", "GND", "usb"),
    ("U7", "Regulator_Linear:XC6206PxxxMR", "XC6206P332MR-G", SOT233, "C5446", "usb",
     {"1": "GND", "2": "3V3_USB", "3": "VBUS"}),
    C("C51", "1uF", "3V3_USB", "GND", "usb"),
    # U7's output onto the rail through Q1, a P-MOSFET switched by VBUS (an ideal diode, all Basic parts). With USB,
    # Q2 pulls Q1's gate low and Q1 is fully on: about 1 mV lost at 40 mA, where a Schottky lost 0.3-0.45 V and left
    # the USB PHY below its 3.135 V minimum (DESIGN.md). Without USB, R17 holds Q1's gate at the rail and Q1 is off;
    # its body diode (drain = anode, on the LDO side) then blocks the FM-1's 3.3 V from back-feeding the LDO.
    # Q2's gate is driven from VBUS directly (through R18): a divider let a 2.5 V-threshold 2N7002 drop out at 4.75 V
    # USB. R19 holds it low when VBUS floats. Simulated in ngspice over Vth 1.0-2.5 V and VBUS 4.75-5.25 V (DESIGN.md).
    ("Q1", "Transistor_FET:AO3401A", "AO3401A", "Package_TO_SOT_SMD:SOT-23", "C15127", "usb",
     {"1": "Q1_G", "2": "3V3", "3": "3V3_USB"}),                     # (G, S on the rail, D on the LDO)
    R("R17", "100k", "Q1_G", "3V3", "usb"),
    ("Q2", "Transistor_FET:2N7002", "2N7002", "Package_TO_SOT_SMD:SOT-23", "C8545", "usb",
     {"1": "Q2_G", "2": "GND", "3": "Q1_G"}),                        # (G, S, D)
    R("R18", "10k", "VBUS", "Q2_G", "usb"),
    R("R19", "100k", "Q2_G", "GND", "usb"),
    ("#FLG08", "power:PWR_FLAG", "PWR_FLAG", "", "", "usb", {"1": "VBUS"}),   # (VBUS comes from the computer)

    # --- The card, owned by the MCU (4-bit SD) --------------------------------------------------------------------
    ("J1", "Connector:Micro_SD_Card_Det1", "TF-01A push-push", "sdboard:TF-SMD_TF-01A", "C91145", "card",
     {"1": "SDIO_D2", "2": "SDIO_D3", "3": "SDIO_CMD", "4": "3V3", "5": "SDIO_CLK", "6": "GND", "7": "SDIO_D0",
      "8": "SDIO_D1", "9": "CARD_DET", "SH": "GND"}),
    R("R20", "22", "SDIO_CLK_MCU", "SDIO_CLK", "card"),
    R("R21", "10k", "SDIO_CMD", "3V3", "card"), R("R22", "10k", "SDIO_D0", "3V3", "card"),
    R("R23", "10k", "SDIO_D1", "3V3", "card"), R("R24", "10k", "SDIO_D2", "3V3", "card"),
    R("R25", "10k", "SDIO_D3", "3V3", "card"), R("R26", "47k", "CARD_DET", "3V3", "card"),
    C("C30", "10uF", "3V3", "GND", "card"), C("C31", "100nF", "3V3", "GND", "card"),

    # --- The mic: on this board, by the card socket; it hears through the case's bottom wall (DESIGN.md, "The mic")
    # ICS-43432 (C574021), not the ICS-43434: JLCPCB places the ICS-43434 with Standard assembly only (LGA, X-ray), the
    # ICS-43432 with Economic too (2026-12-11). The same 24-bit I2S, 64 SCK a frame, SCK 0.46-3.379 MHz (we run 2.8).
    # Its footprint is JLCPCB / EasyEDA's (lib/fmx.pretty), the sound hole made unplated.
    ("U5", "local:ICS-43432", "ICS-43432", "fmx:SENSOR-SMD_ICS-43432", "C574021", "mic",
     {"1": "GND", "2": "GND", "3": "3V3_MIC", "4": "GND", "5": "MIC_WS", "6": "MIC_SCK", "7": "MIC_SD"}),
    # (LR low: left slot; CONFIG to GND, as the datasheet asks)
    ("FB2", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "mic",
     {"1": "3V3", "2": "3V3_MIC"}),
    C("C40", "1uF", "3V3_MIC", "GND", "mic"), C("C41", "100nF", "3V3_MIC", "GND", "mic"),
    R("R40", "100k", "MIC_SD", "GND", "mic"),    # (the SD line's pull-down, as the datasheet asks)
    ("#FLG05", "power:PWR_FLAG", "PWR_FLAG", "", "", "mic", {"1": "3V3_MIC"}),
]

# JLCPCB / LCSC numbers for the passives, by (value, footprint); Basic parts wherever there is one
# (hardware/tools/jlc_lookup.py, 2026-11-30). Applied to any part left without a number above.
JLC = {
    # 0402, every value JLCPCB has as Basic (150 ohm: Preferred Extended), 2026-12-12. 10 uF 6.3 V X5R in 0402 keeps
    # roughly a third of its capacitance at 3.3 V bias.
    ("100nF", C0402): "C1525", ("15pF", C0402): "C1548", ("1uF", C0402): "C52923", ("10uF", C0402): "C15525",
    ("47k", R0402): "C25792", ("1k", R0402): "C11702", ("10k", R0402): "C25744", ("100k", R0402): "C25741",
    ("22", R0402): "C25092", ("150", R0402): "C25082", ("330", R0402): "C25104", ("4.7k", R0402): "C25900",
    ("100nF", C0603): "C14663", ("1uF", C0603): "C15849", ("15pF", C0603): "C1644", ("10uF", C0805): "C15850",
    ("4.7uF", C0402): "C23733", ("10k", R0603): "C25804", ("47k", R0603): "C25819", ("100k", R0603): "C25803",
    ("1k", R0603): "C21190", ("330", R0603): "C23138", ("150", R0603): "C22808", ("33", R0603): "C23140",
    ("33", R0402): "C25105", ("27", R0603): "C25190", ("22", R0603): "C23345",
    ("120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric"): "C14709", ("LED", "LED_SMD:LED_0603_1608Metric"): "C2286",
}
PARTS = [(r, l, v, fp, lcsc or JLC.get((v, fp), ""), g, p) for r, l, v, fp, lcsc, g, p in PARTS]

