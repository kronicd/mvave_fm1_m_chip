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
TP = "fmx:TestPoint_Pad_D0.8mm"          # (0.8 mm since 2026-12-14, lib/fmx.pretty: KiCad's smallest is 1.0. Was 1.5
                                         # until 2026-12-13: those crowded the bottom layer)
TP_BIG = "TestPoint:TestPoint_Pad_D1.0mm"  # (the tab's SWD pads: 1.5 mm until 2026-12-14)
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
# The switching design (DESIGN.md, 2026-12-13): the LCD's four SPI lines reach J3 through U8, the LCD switch, so
# J3 carries the panel side of them (LCD_*_P); J12 pins 1, 6-10 still pass straight through.
LCD_SIDE = {"FM_MISO_DC": "LCD_DC_P", "LCD_CS": "LCD_CS_P", "FM_CLK": "LCD_SCK_P", "FM_MOSI": "LCD_MOSI_P"}
J3_BY_PLACE = {k: LCD_SIDE.get(v, v) for k, v in J12_BY_PLACE.items()}
UQFN16 = "fmx:UQFN-16_1.8x2.6mm_P0.4mm"     # (KiCad's footprint, copied to lib/fmx.pretty to carry a 3D model: KiCad has none)
TMUX1574 = "C2673120"                     # (TI TMUX1574RSVR, UQFN-16 1.8 x 2.6 mm: 600 at JLCPCB, 2026-12-13. Was the
                                          # TSSOP-16 TMUX1574PWR, C2673443: 32 mm^2 with its leads, this 4.7. The
                                          # TECH PUBLIC TPTMUX1574RSVR, C56302543, has another pinout: DESIGN.md)


def R(ref, value, a, b, group, lcsc="", fp=None):
    return (ref, "Device:R", value, fp or R0402, lcsc, group, {"1": a, "2": b})


def C(ref, value, a, b, group, fp=C0402, lcsc=""):
    return (ref, "Device:C", value, fp, lcsc, group, {"1": a, "2": b})


def T(ref, net, label, group, fp=TP):
    return (ref, "Connector:TestPoint", label, fp, "", group, {"1": net})


def SW(ref, a, b, label, group):    # a 3.9 x 3.0 mm tactile switch to GND (XUNPU TS-1088-AR02016, Basic; 2026-12-12:
    # was the 5.1 x 5.1 mm TS-1187A, C318884. The smallest Basic or Preferred switch in JLCPCB's catalog)
    # (the value is the part, not the label, so the BOM groups the two buttons; their names are silkscreen text)
    return (ref, "Switch:SW_Push", "TS-1088 tactile switch", "Button_Switch_SMD:SW_SPST_TS-1088-xR020", "C720477", group,
            {"1": a, "2": b})


# Parts that are copper on the board, not parts: never in the BOM (the generator also leaves out TP, JP and #FLG).
BOARD_ONLY = {"J4", "J9", "J10", "C35"}   # (copper only, not assembled: J4's pads, J9's holes, the line-in's jack)


PARTS = [
    # --- FM-1 side: the J12 tap (as m-card / Optimist), the select, and a gated MISO -------------------------------
    # J2: the cable from J12; J3: the LCD's own flex. (One value per socket type, so the BOM groups the five
    # C2856816s on one line; the role is in each one's comment.)
    ("J2", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact", FPC10_BOT,
     "C2856816", "fm1", dict(J12_BY_PLACE)),
    ("J3", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm top contact", FPC10_TOP,
     "C3446068", "fm1", dict(J3_BY_PLACE)),
    T("TP1", "J12_6", "J12-6", "fm1"),
    T("TP2", "J12_8", "J12-8", "fm1"),
    T("TP3", "J12_9", "J12-9", "fm1"),
    # LCD_CS high = LCD not selected = the FM-1 is talking to the card. R1 pulls it low (LCD selected, card not)
    # while the FM-1 resets. The RP2354 watches it on GPIO19 in every mode (DESIGN.md).
    # 4.7k, not 47k (2026-12-13): RP2350 erratum E9 (A2 chips) holds a floating input at about 2.2 V against anything
    # weaker than 8.2k. 0.7 mA from the FM-1's pin while it drives LCD_CS high.
    R("R1", "4.7k", "LCD_CS", "GND", "fm1"),
    # R6 (2026-12-14): GPIO19 reaches LCD_CS (J12-3, the FM-1's PC7) through 470R, so the RP2354 can drive audio back
    # to the FM-1 on PC7 (S/PDIF, as m-accelerator does with 510R) without a fight if both ever drive it: 7 mA at most.
    R("R6", "470", "LCD_CS", "RP_FM_CS", "fm1"),
    # GPU mode (DESIGN.md): the RP2354 answers on J12-2 while LCD_CS is LOW, and floats GPIO22 otherwise (the card
    # answers then). R3 limits the current if it ever drives while the FM-1 or the card does. R2 holds the line high.
    R("R2", "47k", "MCU_MISO", "3V3", "fm1"),
    R("R3", "150", "MCU_MISO", "FM_MISO_DC", "fm1"),        # (m-card v1.1's R1: 12 MHz on an FM-1)
    R("R4", "330", "FM_CLK", "MCU_CLK", "fm1"),             # (Optimist v7's R5 / R6 values)
    R("R5", "330", "FM_MOSI", "MCU_MOSI", "fm1"),

    # --- The switches (DESIGN.md): two TMUX1574 (4-channel 2:1). Each joins its common side (D, the card or the
    # LCD) to the A side (the FM-1) with SEL low, or the B side (the RP2354) with SEL high. ~EN is tied low (its
    # turn-on is 12-35 us; SEL switches in 160-350 ns). SEL has a 4.7k pull-down: the chip's own is 6 MOhm, and RP2350
    # erratum E9 holds a floating pin at about 2.2 V against anything weaker than 8.2k. So a blank or crashed RP2354
    # leaves both on the FM-1: a plain SD board, as m-card.
    # U8, the LCD switch: D = the panel (J3), A = the FM-1 (J2), B = the RP2354's SPI0 (GPIO2-5)
    # (pins by name: the UQFN's numbers aren't the TSSOP's)
    ("U8", "Analog_Switch:TMUX1574RSV", "TMUX1574RSVR", UQFN16, TMUX1574, "switch", {
        "SEL": "SEL_LCD", "S1A": "LCD_CS", "S1B": "RP_LCD_CS", "D1": "LCD_CS_P",
        "S2A": "FM_MISO_DC", "S2B": "RP_LCD_DC", "D2": "LCD_DC_P", "GND": "GND",
        "D3": "LCD_SCK_P", "S3B": "RP_LCD_SCK", "S3A": "FM_CLK",
        "D4": "LCD_MOSI_P", "S4B": "RP_LCD_MOSI", "S4A": "FM_MOSI", "~{EN}": "GND", "VDD": "3V3"}),
    C("C34", "100nF", "3V3", "GND", "switch"),
    R("R35", "4.7k", "SEL_LCD", "GND", "switch"),
    R("R34", "100k", "LCD_CS_P", "3V3", "switch"),     # (keeps the panel deselected while U8 switches. 100k: in the
                                                       # default mode it meets R1's 4.7k pull-down through U8, and
                                                       # 10k left LCD_CS at 1.06 V with the FM-1's pin floating; 100k
                                                       # gives 0.15 V. Review, 2026-12-14)
    # U9, the card switch: D = the card in SPI mode (CLK, DI = CMD, DO = DAT0, CS = DAT3), A = the FM-1 as m-card
    # wires it, B = the RP2354's SPI1 (GPIO24-27). The card stays in SPI mode for both hosts (no power cycle).
    ("U9", "Analog_Switch:TMUX1574RSV", "TMUX1574RSVR", UQFN16, TMUX1574, "switch", {
        "SEL": "SEL_SD", "S1A": "FM_CLK", "S1B": "RP_SD_CLK", "D1": "SD_CLK",
        "S2A": "FM_MOSI", "S2B": "RP_SD_MOSI", "D2": "SD_CMD", "GND": "GND",
        "D3": "SD_DAT0", "S3B": "RP_SD_MISO", "S3A": "SD_DO_FM",
        "D4": "SD_DAT3", "S4B": "RP_SD_CS", "S4A": "SD_CS_FM", "~{EN}": "GND", "VDD": "3V3"}),
    C("C32", "100nF", "3V3", "GND", "switch"),
    R("R33", "4.7k", "SEL_SD", "GND", "switch"),
    R("R32", "150", "SD_DO_FM", "FM_MISO_DC", "switch"),   # (the card's DO onto J12-2, m-card v1.1's 150R)
    # U10: the card's CS is NOT LCD_CS (selected while the LCD isn't), m-card's inverter. A gate, not a 2N7002 and a
    # pull-up: the card must let go of the bus the moment the FM-1 selects the LCD, and a pull-up rises in hundreds of ns.
    # (UMW's SN74LVC1G04DBVR, C434067, since 2026-12-14: JSM's, C49365647, has no footprint at EasyEDA, so
    # jlcpcb_tool's jlc_cpl.py couldn't work out JLCPCB's rotation for it)
    ("U10", "74xGxx:74LVC1G04", "74LVC1G04", SOT235, "C434067", "switch",
     {"1": NC, "2": "LCD_CS", "3": "GND", "4": "SD_CS_FM", "5": "3V3"}),
    C("C33", "100nF", "3V3", "GND", "switch"),

    # --- Power: 3.3 V from J12-7, a cuttable jumper for an outside supply, a bead ----------------------------------
    ("JP1", "Jumper:SolderJumper_2_Bridged", "3V3 from J12 (cut for ext)",
     "Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm", "", "power", {"1": "3V3_FM1", "2": "3V3_IN"}),
    T("TP4", "3V3_IN", "3V3 ext in", "power"),
    ("FB1", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "power",
     {"1": "3V3_IN", "2": "3V3_FB"}),
    # An ideal diode from the FM-1's 3.3 V onto the board's (2026-12-15), as the USB tab's Q1 / Q2: so the tab's USB
    # supply can't reach J12-7 and try to power a switched-off FM-1 through it. Q3's body diode points FM-1 -> board;
    # with the FM-1's 3.3 V present Q4 pulls Q3's gate low and Q3 conducts fully (about 10 mV at 160 mA). With it
    # absent R70 holds Q3 off, and its body diode blocks the board's rail. All Basic parts. (No pull-down on Q4's
    # gate: 3V3_FB only floats with JP1 cut and nothing on TP4, and then Q3 can only join the rail to nothing.)
    ("Q3", "Transistor_FET:AO3401A", "AO3401A", "Package_TO_SOT_SMD:SOT-23", "C15127", "power",
     {"1": "Q3_G", "2": "3V3", "3": "3V3_FB"}),                       # (G, S on the board's rail, D on the FM-1's)
    R("R70", "100k", "Q3_G", "3V3", "power"),
    ("Q4", "Transistor_FET:2N7002", "2N7002", "Package_TO_SOT_SMD:SOT-23", "C8545", "power",
     {"1": "Q4_G", "2": "GND", "3": "Q3_G"}),                         # (G senses the FM-1's 3.3 V, S, D)
    # The latch (2026-12-15 review): Q4 sensing 3V3_FB alone, Q3 held itself on once the tab's USB 3.3 V was on the
    # rail (3V3_FB is Q3's own drain, and a MOSFET conducts both ways), so a switched-off FM-1 stayed fed through
    # J12-7. Now Q4's gate comes from 3V3_FB through R71, and the tab's Q5 pulls it down (through the cable's J6-10,
    # was a ground: the row's end, so the USB pair keeps its grounds on 1 and 5) whenever the tab's own 3.3 V (U7's output, which nothing on the board can drive) is up: with USB in,
    # Q3 is off and the board runs from USB; with it out, Q3 is as before. sim/fm1_diode.sh checks it.
    R("R71", "10k", "3V3_FB", "Q4_G", "power"),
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
        # The flash is inside (RP2354), on ~QSPI_SS (which keeps the BOOTSEL pad). The QSPI lines are shared with U11,
        # the PSRAM, selected by GPIO8 (QMI chip select 1: GPIO0, 8, 19 or 47 only, io_bank0.h XIP_SS_N_1).
        "QSPI_SD0": "QSPI_SD0", "QSPI_SD1": "QSPI_SD1", "QSPI_SD2": "QSPI_SD2", "QSPI_SD3": "QSPI_SD3",
        "QSPI_SCLK": "QSPI_SCLK", "~{QSPI_SS}": "QSPI_SS",
        "GPIO0": "UART_TX", "GPIO1": "UART_RX",
        # The switching design (DESIGN.md, 2026-12-13). The LCD on SPI0 (GPIO2 SCK, 3 TX; GPIO4, SPI0's RX pin,
        # as a plain output for D/C; GPIO5 CSn), through U8's B side.
        "GPIO2": "RP_LCD_SCK", "GPIO3": "RP_LCD_MOSI", "GPIO4": "RP_LCD_DC", "GPIO5": "RP_LCD_CS",
        # the switches' selects (4.7k pull-downs: the FM-1's side by default)
        "GPIO6": "SEL_SD", "GPIO7": "SEL_LCD",
        # The PSRAM's select (the QMI's chip select 1: GPIO0, 8 or 19 only)
        "GPIO8": "PSRAM_CS",
        # The mic, PDM on PIO: CLK on GPIO9 (side-set), data in on GPIO11 (in_pins is free-standing). GPIO10, between
        # them, is left free (it was the I2S WS: 2026-12-15). Both on U3's left side, its corner towards the mic
        "GPIO9": "MIC_CLK", "GPIO10": NC, "GPIO11": "MIC_DATA",
        # GPIO12-17 and GPIO28: the expansion socket J7, from U3's bottom-left corner (2026-12-14: the card's SPI1 was
        # on GPIO12-15, which faced away from U9, and J7 had GPIO24-28 from U3's right side, facing away from J7)
        "GPIO12": "EXP_GPIO12", "GPIO13": "EXP_GPIO13", "GPIO14": "EXP_GPIO14", "GPIO15": "EXP_GPIO15",
        "GPIO16": "EXP_GPIO16", "GPIO17": "EXP_GPIO17",
        "GPIO18": "LED",
        # The FM-1's bus, watched in every mode (and answered in GPU mode): GPIO19..22 consecutive for one PIO program
        "GPIO19": "RP_FM_CS", "GPIO20": "MCU_CLK", "GPIO21": "MCU_MOSI", "GPIO22": "MCU_MISO", "GPIO23": NC,
        # The card in SPI mode on SPI1 (GPIO24 RX, 25 CSn, 26 SCK, 27 TX), through U9's B side: U3's right side,
        # towards U9
        "GPIO24": "RP_SD_MISO", "GPIO25": "RP_SD_CS", "GPIO26/ADC0": "RP_SD_CLK", "GPIO27/ADC1": "RP_SD_MOSI",
        "GPIO28/ADC2": "EXP_ADC2", "GPIO29/ADC3": "CARD_DET",
    }),
    # U11, 8 MB of QSPI PSRAM (2026-12-14, for sampling), on U3's QSPI lines with the internal flash; as the Pico Plus
    # 2's. 3.3 V part (the -3 in its name), QSPI_IOVDD is 3.3 V. R60 keeps it deselected until firmware sets GPIO8 up.
    ("U11", "Memory_RAM:APS6404L-3SQRx-SN", "APS6404L-3SQR-SN", "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm", "C5333729",
     "mcu", {"1": "PSRAM_CS", "2": "QSPI_SD1", "3": "QSPI_SD2", "4": "GND", "5": "QSPI_SD0", "6": "QSPI_SCLK",
             "7": "QSPI_SD3", "8": "3V3"}),
    C("C60", "100nF", "3V3", "GND", "mcu"),
    R("R60", "2.2k", "PSRAM_CS", "3V3", "mcu"),       # (2.2k: GPIO8 comes out of reset with its pull-down on (36k
                                                       # minimum), and the APS6404L wants CE# within 200 mV of VDD
                                                       # from power-up until 150 us after: 3.11 V at worst, 10k gave
                                                       # 2.58 V. 1.8k is Extended only. m-accelerator review, 2026-12-14)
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
    # RUN has a pull-up and a cap, as on the Pico. The BOOTSEL and RESET buttons are on the snap-off USB tab (below).
    R("R16", "10k", "RUN", "3V3", "mcu"),
    C("C26", "100nF", "RUN", "GND", "mcu"),
    ("Y1", "local:Crystal_GND24", "12MHz ABM8-272-T3", "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm", "C20625731", "mcu",
     {"1": "XIN", "2": "GND", "3": "XTAL_OUT", "4": "GND"}),
    R("R11", "1k", "XOUT", "XTAL_OUT", "mcu"),
    C("C24", "15pF", "XIN", "GND", "mcu"), C("C25", "15pF", "XTAL_OUT", "GND", "mcu"),
    # USB series resistors: 22 ohm 0402 (Basic, C25092) since 2026-12-14, not Raspberry Pi's 27 ohm, which JLCPCB has
    # in 0402 only as an Extended part (the 0603 27 ohm, C25190, took the space). USB full speed needs 28-44 ohm in all
    # (the driver plus this); 22 is common on other MCUs (ATmega32U4); on the RP2350 it's outside the datasheet's
    # "27 ohm required", so check USB on the first board (and go back to 27 if it's unreliable).
    R("R12", "22", "USB_DP", "USB_DP_PAD", "mcu"), R("R13", "22", "USB_DM", "USB_DM_PAD", "mcu"),
    # (BOOTSEL, USB D+ / D-, SWCLK, SWDIO, RUN and ADC2 have no test pads of their own since 2026-12-13: J6, the USB
    # tab's cable, carries the first five, and J7 ADC2. The tab has SWD pads, TP20 / TP21)
    T("TP16", "UART_TX", "TX", "mcu"), T("TP17", "UART_RX", "RX", "mcu"),
    R("R14", "1k", "LED", "LED_A", "mcu"),
    ("D1", "Device:LED_Small", "LED", "LED_SMD:LED_0603_1608Metric", "", "mcu", {"1": "GND", "2": "LED_A"}),

    # --- The snap-off USB tab (2026-12-13): the USB-A edge plug, its ESD array and the BOOTSEL / RESET buttons, on a
    # tab joined to the board by mouse bites. Its socket J5 and the board's J6 take a 10-way 0.5 mm FFC, contact n to
    # contact n, so the snapped-off tab still programs the board. The tab's nets are its own (TAB_*): the cable
    # isn't on the board, so the same nets on both sides would leave DRC an unroutable connection across the break.
    # J6 pins: 1 GND, 2 3V3, 3 D-, 4 D+, 5 GND, 6 BOOTSEL, 7 RUN, 8 SWCLK, 9 SWDIO, 10 Q4_G (J5 is J6 reversed: 1 Q4_G, 6 and 10 GND). The USB power path (U7,
    # Q1, Q2) is on the tab too (2026-12-13): the cable carries the board's 3.3 V, and the board has no 5 V at all.
    # local:USB_A_PCB_Edge is KiCad's USB_A without its shield pin: bare pads have no shell.
    ("J4", "local:USB_A_PCB_Edge", "USB-A plug (PCB edge pads)", USB_PLUG, "", "tab",
     {"1": "TAB_VBUS", "2": "TAB_DM", "3": "TAB_DP", "4": "TAB_GND"}),
    # ESD at the pads (bare pads get touched): SRV05-4, Preferred Extended. IO1 = D+, IO2 = D-. VP (pin 5) is left open
    # (2026-12-16, issue #4, sim/usb_boot_nohost.sh): on VBUS, the RP2354's D+ pull-up fed the VBUS net through the steering
    # diode when booted with the tab on and no host (VBUS ~2.1 V, the rail stuck near 2.56 V). Open, the TVS still clamps.
    ("U6", "Power_Protection:SRV05-4", "SRV05-4", SOT236, "C7420376", "tab",
     {"1": "TAB_DP", "2": "TAB_GND", "3": "TAB_DM", "4": NC, "5": NC, "6": NC}),
    # hold BOOTSEL, tap RESET, and the bootrom shows up as a USB drive
    SW("SW1", "TAB_BOOTSEL", "TAB_GND", "BOOTSEL", "tab"),
    SW("SW2", "TAB_RUN", "TAB_GND", "RESET", "tab"),
    # J5 faces J6 across the slot (J6's opening to the right, J5's to the left) with a straight FFC, same-side contacts
    # (type A), lying flat: a flat cable keeps each lane's place, and the two sockets number their contacts from
    # opposite ends, so J6's contact n meets J5's contact 11 - n. J5 is wired by place for that (2026-12-14: it was
    # contact n to contact n, which would have put 3V3 on SWDIO).
    ("J5", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact", FPC10_BOT, "C2856816",
     "tab", {"1": "TAB_Q4_G", "2": "TAB_SWDIO", "3": "TAB_SWCLK", "4": "TAB_RUN", "5": "TAB_BOOTSEL", "6": "TAB_GND",
             "7": "TAB_DP", "8": "TAB_DM", "9": "TAB_3V3", "10": "TAB_GND", "MP": "TAB_GND"}),
    T("TP20", "TAB_SWCLK", "SWCLK", "tab", TP_BIG), T("TP21", "TAB_SWDIO", "SWDIO", "tab", TP_BIG),   # (a debugger on the tab)
    ("#FLG09", "power:PWR_FLAG", "PWR_FLAG", "", "", "tab", {"1": "TAB_VBUS"}),
    ("#FLG10", "power:PWR_FLAG", "PWR_FLAG", "", "", "tab", {"1": "TAB_GND"}),
    ("#FLG12", "power:PWR_FLAG", "PWR_FLAG", "", "", "tab", {"1": "TAB_VBUS_IN"}),
    # the board's end of the cable
    ("J6", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact", FPC10_BOT,
     "C2856816", "usb", {"1": "GND", "2": "3V3", "3": "USB_DM_PAD", "4": "USB_DP_PAD", "5": "GND", "6": "BOOTSEL",
                         "7": "RUN", "8": "SWCLK", "9": "SWDIO", "10": "Q4_G", "MP": "GND"}),
    # The expansion socket: spare RP2354 pins for add-ons. Pins: 1 GND, 2 3V3, 3 GPIO28 / ADC2, 4 GPIO17, 5 GPIO16,
    # 6 GPIO15, 7 GPIO14, 8 GPIO13, 9 GPIO12, 10 GND. GPIO12 / 13 and 16 / 17 are UART0 or I2C0, GPIO14 / 15 I2C1 or
    # UART0, GPIO12-15 also SPI1; GPIO28 is ADC2 or UART0's TX. (Since 2026-12-14, in the order the lines leave U3's
    # bottom-left corner for J7 on its left, so none crosses another.)
    ("J7", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact", FPC10_BOT, "C2856816",
     "mcu", {"1": "GND", "2": "3V3", "3": "EXP_ADC2", "4": "EXP_GPIO17", "5": "EXP_GPIO16", "6": "EXP_GPIO15",
             "7": "EXP_GPIO14", "8": "EXP_GPIO13", "9": "EXP_GPIO12", "10": "GND", "MP": "GND"}),
    # The expansion breakout (2026-12-14): a second snap-off board (layout_pcb.py, BK0..). J8 takes a 10-way 0.5 mm FFC
    # from J7: like J5 / J6, the two face each other (J7's opening to the right, J8's to the left) and number from
    # opposite ends, so with a straight type A cable lying flat J7's contact n meets J8's contact 11 - n, and J8 is
    # wired by place for that (a fold in the cable turns its contacts over: then it needs a type B cable). J9 is a
    # 1 x 10 2.54 mm header's holes (no part: solder a header or wires), labelled on the silkscreen in J7's order. Its
    # own nets, BRK_*, like the USB tab's: the cable isn't on the board.
    ("J8", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm bottom contact", FPC10_BOT,
     "C2856816", "brk", {"1": "BRK_GND", "2": "BRK_GPIO12", "3": "BRK_GPIO13", "4": "BRK_GPIO14", "5": "BRK_GPIO15",
                         "6": "BRK_GPIO16", "7": "BRK_GPIO17", "8": "BRK_ADC2", "9": "BRK_3V3", "10": "BRK_GND",
                         "MP": "BRK_GND"}),
    ("J9", "Connector_Generic:Conn_01x10", "Header 1x10 2.54mm (expansion breakout)",
     "Connector_PinHeader_2.54mm:PinHeader_1x10_P2.54mm_Vertical", "", "brk",
     {"1": "BRK_GND", "2": "BRK_3V3", "3": "BRK_ADC2", "4": "BRK_GPIO17", "5": "BRK_GPIO16", "6": "BRK_GPIO15",
      "7": "BRK_GPIO14", "8": "BRK_GPIO13", "9": "BRK_GPIO12", "10": "BRK_GND"}),
    # A line-in on the breakout (2026-12-15): the five passives assembled (Basic parts, under a cent each; easy to lift
    # off), the jack NOT fitted (BOARD_ONLY: out of the BOM and the placement): solder one on for a line-in. J10, a
    # 3.5 mm TRS jack, its tip and ring mixed to mono through
    # R80 / R81 (10k), AC-coupled by C80 (1 uF) onto GPIO28 / ADC2, biased at half of 3.3 V by R82 / R83 (100k each):
    # the RP2350's ADC (12 bits, about 9 effective; up to 500 ksps) hears line level (about 2 V p-p at most) round
    # 1.65 V. The high-pass corner is 1 / (2 pi x 1 uF x 50k) = 3.2 Hz. Fitting R82 / R83 puts the bias on J9's A2 too.
    ("J10", "local:AudioJack3_PJ313D", "HC-PJ-313D-B-SMT", "fmx:AUDIO-TH_HC-PJ-313D-B-SMT", "C7501802", "brk",
     {"1": "BRK_GND", "2": "LINE_R", "3": "LINE_T"}),
    R("R80", "10k", "LINE_T", "LINE_MIX", "brk"), R("R81", "10k", "LINE_R", "LINE_MIX", "brk"),
    C("C80", "1uF", "LINE_MIX", "BRK_ADC2", "brk"),
    R("R82", "100k", "BRK_ADC2", "BRK_3V3", "brk"), R("R83", "100k", "BRK_ADC2", "BRK_GND", "brk"),
    # C36 (2026-12-17): a spare, fitted and connected to nothing, on the breakout: the 100 nF 0603 for C35 (the unfitted
    # bypass at J1.4, on the bottom) if the bench says it's needed. Lift it off and solder it there
    C("C36", "100nF", NC, NC, "brk", C0603, "C14663"),
    # 5 V to 3.3 V: XC6206P332MR-G (C5446, Basic), 200 mA: enough for programming only (DESIGN.md)
    # (2026-12-16, issue #4, sim/usb_unplug.sh) D5, a Schottky, in series from J4's VBUS (TAB_VBUS: J4, U6, Q2's R18) to U7's
    # input (TAB_VBUS_IN, with C50): with USB unplugged and the FM-1 on, the board's rail could come back through Q1 and
    # U7's output-to-input body diode and hold VBUS, so Q2 and Q1 stayed on and Q5 held Q3 off (the rail sat near 2.56 V).
    # Behind D5 that can't reach Q2's gate. R73 gives U7's output (Q5's gate) a way to discharge: it has none otherwise.
    ("D5", "Device:D_Schottky", "B5819W", "Diode_SMD:D_SOD-123", "C8598", "tab",
     {"1": "TAB_VBUS_IN", "2": "TAB_VBUS"}),                          # (K to U7, A to the plug)
    C("C50", "1uF", "TAB_VBUS_IN", "TAB_GND", "tab"),
    ("U7", "Regulator_Linear:XC6206PxxxMR", "XC6206P332MR-G", SOT233, "C5446", "tab",
     {"1": "TAB_GND", "2": "TAB_3V3_USB", "3": "TAB_VBUS_IN"}),
    C("C51", "1uF", "TAB_3V3_USB", "TAB_GND", "tab"),
    # R73 2.2k (2026-12-17, was 100k): C51 through 100k held Q5 on for ~180 ms after USB was pulled with the FM-1 running
    # (the rail at 2.54 V meanwhile); 2.2k makes it ~5 ms (sim/power_events.sh) for 1.5 mA from USB. The same part as R60
    R("R73", "2.2k", "TAB_3V3_USB", "TAB_GND", "tab"),
    # U7's output onto the rail through Q1, a P-MOSFET switched by VBUS (an ideal diode, all Basic parts). With USB,
    # Q2 pulls Q1's gate low and Q1 is fully on: about 1 mV lost at 40 mA, where a Schottky lost 0.3-0.45 V and left
    # the USB PHY below its 3.135 V minimum (DESIGN.md). Without USB, R17 holds Q1's gate at the rail and Q1 is off;
    # its body diode (drain = anode, on the LDO side) then blocks the FM-1's 3.3 V from back-feeding the LDO.
    # Q2's gate is driven from VBUS directly (through R18): a divider let a 2.5 V-threshold 2N7002 drop out at 4.75 V
    # USB. R19 holds it low when VBUS floats. Simulated in ngspice over Vth 1.0-2.5 V and VBUS 4.75-5.25 V (DESIGN.md).
    # (on the tab, Q1's source is TAB_3V3: the cable's pin 2, the board's 3V3 rail on the far side of J6)
    ("Q1", "Transistor_FET:AO3401A", "AO3401A", "Package_TO_SOT_SMD:SOT-23", "C15127", "tab",
     {"1": "TAB_Q1_G", "2": "TAB_3V3", "3": "TAB_3V3_USB"}),         # (G, S on the rail, D on the LDO)
    R("R17", "100k", "TAB_Q1_G", "TAB_3V3", "tab"),
    ("Q2", "Transistor_FET:2N7002", "2N7002", "Package_TO_SOT_SMD:SOT-23", "C8545", "tab",
     {"1": "TAB_Q2_G", "2": "TAB_GND", "3": "TAB_Q1_G"}),            # (G, S, D)
    R("R18", "1k", "TAB_VBUS", "TAB_Q2_G", "tab"),
    R("R19", "10k", "TAB_Q2_G", "TAB_GND", "tab"),
    # Q5 (2026-12-15): holds the board's Q4 off (so Q3 off) while U7's 3.3 V is up, through the cable's J5-1 (the
    # board's J6-10, Q4_G): the board never runs from both, and Q3 can't latch on from the tab's supply (netlist Q4)
    ("Q5", "Transistor_FET:2N7002", "2N7002", "Package_TO_SOT_SMD:SOT-23", "C8545", "tab",
     {"1": "TAB_3V3_USB", "2": "TAB_GND", "3": "TAB_Q4_G"}),          # (G on U7's output, S, D to the cable)

    # --- The card, in SPI mode behind U9 (the FM-1's by default, the RP2354's on request) --------------------------
    ("J1", "Connector:Micro_SD_Card_Det1", "TF-01A push-push", "sdboard:TF-SMD_TF-01A", "C91145", "card",
     {"1": "SD_DAT2", "2": "SD_DAT3", "3": "SD_CMD", "4": "SD_VDD", "5": "SD_CLK", "6": "GND", "7": "SD_DAT0",
      "8": "SD_DAT1", "9": "CARD_DET", "SH": "GND"}),
    # pull-ups on the card's side of U9: CS (DAT3) high is "deselected" while U9 switches; DAT1 and DAT2 are unused in
    # SPI mode and must not float
    R("R21", "10k", "SD_CMD", "3V3", "card"), R("R22", "10k", "SD_DAT0", "3V3", "card"),
    R("R23", "10k", "SD_DAT1", "3V3", "card"), R("R24", "10k", "SD_DAT2", "3V3", "card"),
    R("R25", "10k", "SD_DAT3", "3V3", "card"), R("R26", "47k", "CARD_DET", "3V3", "card"),
    C("C31", "100nF", "3V3", "GND", "card"),
    # The card's own supply (issue #3, 2026-12-15): a card's input capacitance landing on the shared 3V3 dipped the
    # RP2354's rail by ~0.7-0.9 V (sim), where VREG_AVDD has ~65 mV of headroom on a 3.2 V J12. R72 in series and C30,
    # the card's reservoir, on SD_VDD: the dip ~0.2 V (a 4.7 uF card), the card at ~2.9 V writing (SD: 2.7-3.6 V).
    # A resistor, not a bead: a bead is an inductor at the card's microsecond step and rang with C30 (worse than
    # nothing). The pull-ups stay on 3V3 (R72 drops ~0.2 V at most: no back-powering to speak of).
    R("R72", "2.2", "3V3", "SD_VDD", "card", "C22939", R0603), C("C30", "10uF", "SD_VDD", "GND", "card"),
    # C35 (2026-12-17, issue #4): a spare place for a bypass right at J1.4, on the bottom (no room on the top: J1.4 is inside
    # the socket's courtyard). NOT fitted (BOARD_ONLY: out of the BOM and the placement): if scoping J1.4 during card writes
    # shows deep fast dips, solder a 100 nF 0603 there by hand
    C("C35", "100nF", "SD_VDD", "GND", "card", C0603),
    # (R72 in 0603: no low-ohm 0402 is a Basic part at JLCPCB; 22 mW writing, its insertion pulse brief)
    ("#FLG11", "power:PWR_FLAG", "PWR_FLAG", "", "", "card", {"1": "SD_VDD"}),

    # --- The mic: on this board, by the card socket; it hears through the case's bottom wall (DESIGN.md, "The mic")
    # MSM261DDB019 (C51928210, 2026-12-15; was the TDK ICS-43432, C574021, $8.48): MEMSensing's PDM mic, 66 dB(A) SNR,
    # Extended with Economic assembly. CLK 1.1-4.8 MHz (we run 2.82), L/R to GND: DATA changes on CLK's falling edge,
    # the RP2354 latches it on the rising edge. Its footprint is JLCPCB / EasyEDA's (lib/fmx.pretty), the port unplated.
    ("U5", "local:MSM261DDB019", "MSM261DDB019", "fmx:MIC-LGA-5_3.5x2.65mm_MSM261DDB019", "C51928210", "mic",
     {"1": "MIC_DATA", "2": "GND", "3": "GND", "4": "MIC_CLK", "5": "3V3_MIC"}),
    # (L/R, pin 2, low: the left channel; pin 3 is the ring round the sound port)
    ("FB2", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "mic",
     {"1": "3V3", "2": "3V3_MIC"}),
    C("C40", "1uF", "3V3_MIC", "GND", "mic"), C("C41", "100nF", "3V3_MIC", "GND", "mic"),
    R("R40", "100k", "MIC_DATA", "GND", "mic"),  # (DATA is tri-state while CLK is high, and when the mic sleeps or is off:
                                                 # the pull-down keeps the line at 0. The datasheet asks for none)
    ("#FLG05", "power:PWR_FLAG", "PWR_FLAG", "", "", "mic", {"1": "3V3_MIC"}),
]

# JLCPCB / LCSC numbers for the passives, by (value, footprint); Basic parts wherever there is one
# (hardware/tools/jlcpcb_tool/jlc_lookup.py, 2026-11-30). Applied to any part left without a number above.
JLC = {
    # 0402, every value JLCPCB has as Basic (150 ohm: Preferred Extended), 2026-12-12. 10 uF 6.3 V X5R in 0402 keeps
    # roughly a third of its capacitance at 3.3 V bias.
    ("100nF", C0402): "C1525", ("15pF", C0402): "C1548", ("1uF", C0402): "C52923", ("10uF", C0402): "C15525",
    ("47k", R0402): "C25792", ("1k", R0402): "C11702", ("10k", R0402): "C25744", ("100k", R0402): "C25741",
    ("22", R0402): "C25092", ("470", R0402): "C25117", ("150", R0402): "C25082", ("330", R0402): "C25104", ("4.7k", R0402): "C25900", ("2.2k", R0402): "C25879",
    ("100nF", C0603): "C14663", ("1uF", C0603): "C15849", ("15pF", C0603): "C1644", ("10uF", C0805): "C15850",
    ("4.7uF", C0402): "C23733", ("10k", R0603): "C25804", ("47k", R0603): "C25819", ("100k", R0603): "C25803",
    ("1k", R0603): "C21190", ("330", R0603): "C23138", ("150", R0603): "C22808", ("33", R0603): "C23140",
    ("33", R0402): "C25105", ("27", R0603): "C25190", ("22", R0603): "C23345",
    ("120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric"): "C14709", ("LED", "LED_SMD:LED_0603_1608Metric"): "C2286",
}
PARTS = [(r, l, v, fp, lcsc or JLC.get((v, fp), ""), g, p) for r, l, v, fp, lcsc, g, p in PARTS]

