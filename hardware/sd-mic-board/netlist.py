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
SOT235 = "Package_TO_SOT_SMD:SOT-23-5"
TP = "TestPoint:TestPoint_Pad_D1.5mm"
FPC10 = "sdboard:FPC-SMD_10P-P0.50_XUNPU_FPC-0.5AS-10PWBH20"   # (Optimist's footprint for C3446068)

# J12 as probed (refs/w0ts_optimist/hardware/research/archive-v6-tested/DESIGN.md): pins 6, 8, 9 unknown, passed through
J12 = {"1": "GND", "2": "FM_MISO_DC", "3": "LCD_CS", "4": "FM_CLK", "5": "FM_MOSI", "6": "J12_6", "7": "3V3_FM1",
       "8": "J12_8", "9": "J12_9", "10": "GND", "MP": "GND"}


def R(ref, value, a, b, group, lcsc="", fp=None):
    return (ref, "Device:R", value, fp or R0603, lcsc, group, {"1": a, "2": b})


def C(ref, value, a, b, group, fp=C0603, lcsc=""):
    return (ref, "Device:C", value, fp, lcsc, group, {"1": a, "2": b})


def T(ref, net, label, group):
    return (ref, "Connector:TestPoint", label, TP, "", group, {"1": net})


PARTS = [
    # --- FM-1 side: the J12 tap (as m-card / Optimist), the select, and a gated MISO -------------------------------
    ("J2", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm (from FM-1 J12)", FPC10, "C3446068",
     "fm1", dict(J12)),
    ("J3", "Connector_Generic_MountingPin:Conn_01x10_MountingPin", "FPC 10P 0.5mm (LCD cable)", FPC10, "C3446068",
     "fm1", dict(J12)),
    T("TP1", "J12_6", "J12-6", "fm1"),
    T("TP2", "J12_8", "J12-8", "fm1"),
    T("TP3", "J12_9", "J12-9", "fm1"),
    # No gates (2026-11-30, to save two Extended part types): the RP2354 reads LCD_CS itself. LCD_CS high = LCD not
    # selected = the FM-1 is talking to "the card". R1 pulls it low (LCD selected, MCU idle) while the FM-1 resets.
    R("R1", "47k", "LCD_CS", "GND", "fm1", "C25819"),
    # The MCU drives MCU_MISO only while LCD_CS is high (firmware: PIO pindirs). R3 limits the current if it ever
    # drives while the FM-1 drives D/C. R2 holds the reply high (0xFF, an absent card) while the MCU boots.
    R("R2", "47k", "MCU_MISO", "3V3", "fm1", "C25819"),
    R("R3", "150", "MCU_MISO", "FM_MISO_DC", "fm1"),        # (m-card v1.1's R1: 12 MHz on an FM-1)
    R("R4", "330", "FM_CLK", "MCU_CLK", "fm1"),             # (Optimist v7's R5 / R6 values)
    R("R5", "330", "FM_MOSI", "MCU_MOSI", "fm1"),

    # --- Power: 3.3 V from J12-7, a cuttable jumper for an outside supply, a bead ----------------------------------
    ("JP1", "Jumper:SolderJumper_2_Bridged", "3V3 from J12 (cut for ext)",
     "Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm", "", "power", {"1": "3V3_FM1", "2": "3V3_IN"}),
    T("TP4", "3V3_IN", "3V3 ext in", "power"),
    ("FB1", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "power",
     {"1": "3V3_IN", "2": "3V3"}),
    C("C3", "10uF", "3V3", "GND", "power", C0805),
    T("TP5", "GND", "GND", "power"),
    ("#FLG01", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "GND"}),
    ("#FLG02", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3_FM1"}),
    ("#FLG03", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3"}),
    ("#FLG04", "power:PWR_FLAG", "PWR_FLAG", "", "", "power", {"1": "3V3_IN"}),

    # --- The MCU: RP2354A (RP2350A + 2 MB flash in the package), after Raspberry Pi's "Hardware design with RP2350"
    # (docs/parts/rp2350/). KiCad's RP2354A symbol only extends RP2350A, so the RP2350A symbol is used, valued RP2354A.
    ("U3", "MCU_RaspberryPi:RP2350A", "RP2354A", "Package_DFN_QFN:QFN-60-1EP_7x7mm_P0.4mm_EP3.4x3.4mm", "C41378174", "mcu", {
        "IOVDD": "3V3", "ADC_AVDD": "3V3", "USB_OTP_VDD": "3V3", "QSPI_IOVDD": "3V3",
        "VREG_VIN": "3V3", "VREG_AVDD": "VREG_AVDD", "VREG_LX": "VREG_LX", "VREG_FB": "1V1", "VREG_PGND": "GND",
        "DVDD": "1V1", "GND": "GND",
        "XIN": "XIN", "XOUT": "XOUT", "RUN": "RUN", "SWCLK": "SWCLK", "SWDIO": "SWDIO",
        "USB_DM": "USB_DM", "USB_DP": "USB_DP",
        # The flash is inside (RP2354): its QSPI lines stay open. QSPI_SS keeps the BOOTSEL pad.
        "QSPI_SD0": NC, "QSPI_SD1": NC, "QSPI_SD2": NC, "QSPI_SD3": NC, "QSPI_SCLK": NC, "~{QSPI_SS}": "QSPI_SS",
        "GPIO0": "UART_TX", "GPIO1": "UART_RX",
        # FM-1 side, all on PIO: SPI target (SD card emulation). GPIO2..5 consecutive for one PIO program.
        # GPIO2 is LCD_CS straight from J12: the card is selected while it is HIGH.
        "GPIO2": "LCD_CS", "GPIO3": "MCU_CLK", "GPIO4": "MCU_MOSI", "GPIO5": "MCU_MISO",
        "GPIO6": "EXT_SEL", "GPIO7": NC,
        # The mic, I2S on PIO: data in, then BCLK and WS consecutive (side-set)
        "GPIO8": "MIC_SD", "GPIO9": "MIC_SCK", "GPIO10": "MIC_WS",
        "GPIO11": "CARD_DET",
        # The card, 4-bit SD on PIO (carlk3's no-OS-FatFS layout: CLK = D0 - 2, D0..D3 consecutive)
        "GPIO12": "SDIO_CLK_MCU", "GPIO13": "SDIO_CMD",
        "GPIO14": "SDIO_D0", "GPIO15": "SDIO_D1", "GPIO16": "SDIO_D2", "GPIO17": "SDIO_D3",
        "GPIO18": "LED", "GPIO19": NC, "GPIO20": NC, "GPIO21": NC, "GPIO22": NC, "GPIO23": NC, "GPIO24": NC,
        "GPIO25": NC, "GPIO26/ADC0": "SPARE_ADC0", "GPIO27/ADC1": NC, "GPIO28/ADC2": NC, "GPIO29/ADC3": NC,
    }),
    # Core regulator, as the guide's figure 3 / 4 (layout and inductor orientation matter: see DESIGN.md)
    C("C10", "4.7uF", "3V3", "GND", "mcu", C0402),                     # (C6: VREG_VIN, against VREG_PGND)
    ("L1", "Device:L", "3.3uH AOTA-B201610S3R3-101-T", "", "C42411119", "mcu", {"1": "VREG_LX", "2": "1V1"}),
    C("C11", "4.7uF", "1V1", "GND", "mcu", C0402),                     # (C7: the output; VREG_FB senses here)
    R("R15", "33", "3V3", "VREG_AVDD", "mcu", fp=R0402),                  # (R3 + C9: VREG_AVDD's RC filter)
    C("C12", "4.7uF", "VREG_AVDD", "GND", "mcu", C0402),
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
    ("Y1", "Device:Crystal_GND24", "12MHz ABM8-272-T3", "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm", "C20625731", "mcu",
     {"1": "XIN", "2": "GND", "3": "XTAL_OUT", "4": "GND"}),
    R("R11", "1k", "XOUT", "XTAL_OUT", "mcu"),
    C("C24", "15pF", "XIN", "GND", "mcu"), C("C25", "15pF", "XTAL_OUT", "GND", "mcu"),
    R("R12", "27", "USB_DP", "USB_DP_PAD", "mcu"), R("R13", "27", "USB_DM", "USB_DM_PAD", "mcu"),
    T("TP11", "USB_DP_PAD", "USB D+", "mcu"), T("TP12", "USB_DM_PAD", "USB D-", "mcu"),
    T("TP13", "SWCLK", "SWCLK", "mcu"), T("TP14", "SWDIO", "SWDIO", "mcu"), T("TP15", "RUN", "RUN", "mcu"),
    T("TP16", "UART_TX", "TX", "mcu"), T("TP17", "UART_RX", "RX", "mcu"),
    T("TP18", "EXT_SEL", "EXT SEL (595 Q)", "mcu"), T("TP19", "SPARE_ADC0", "ADC0", "mcu"),
    R("R14", "1k", "LED", "LED_A", "mcu"),
    ("D1", "Device:LED_Small", "LED", "LED_SMD:LED_0603_1608Metric", "", "mcu", {"1": "GND", "2": "LED_A"}),

    # --- The card, owned by the MCU (4-bit SD) --------------------------------------------------------------------
    ("J1", "Connector:Micro_SD_Card_Det1", "TF-01A push-push", "sdboard:TF-SMD_TF-01A", "C91145", "card",
     {"1": "SDIO_D2", "2": "SDIO_D3", "3": "SDIO_CMD", "4": "3V3", "5": "SDIO_CLK", "6": "GND", "7": "SDIO_D0",
      "8": "SDIO_D1", "9": "CARD_DET", "SH": "GND"}),
    R("R20", "22", "SDIO_CLK_MCU", "SDIO_CLK", "card"),
    R("R21", "10k", "SDIO_CMD", "3V3", "card"), R("R22", "10k", "SDIO_D0", "3V3", "card"),
    R("R23", "10k", "SDIO_D1", "3V3", "card"), R("R24", "10k", "SDIO_D2", "3V3", "card"),
    R("R25", "10k", "SDIO_D3", "3V3", "card"), R("R26", "47k", "CARD_DET", "3V3", "card", "C25819"),
    C("C30", "10uF", "3V3", "GND", "card", C0805), C("C31", "100nF", "3V3", "GND", "card"),

    # --- The mic: on this board, by the card socket; it hears through the case's bottom wall (DESIGN.md, "The mic")
    ("U5", "Sensor_Audio:ICS-43434", "ICS-43434", "Sensor_Audio:InvenSense_ICS-43434-6_3.5x2.65mm", "C5656610", "mic",
     {"1": "MIC_WS", "2": "GND", "3": "GND", "4": "MIC_SCK", "5": "3V3_MIC", "6": "MIC_SD"}),   # (LR low: left slot)
    ("FB2", "Device:FerriteBead_Small", "120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric", "", "mic",
     {"1": "3V3", "2": "3V3_MIC"}),
    C("C40", "1uF", "3V3_MIC", "GND", "mic"), C("C41", "100nF", "3V3_MIC", "GND", "mic"),
    R("R40", "100k", "MIC_SD", "GND", "mic"),    # (the SD line's pull-down, as the ICS-43434 datasheet shows)
    ("#FLG05", "power:PWR_FLAG", "PWR_FLAG", "", "", "mic", {"1": "3V3_MIC"}),
]

# JLCPCB / LCSC numbers for the passives, by (value, footprint); Basic parts wherever there is one
# (hardware/tools/jlc_lookup.py, 2026-11-30). Applied to any part left without a number above.
JLC = {
    ("100nF", C0603): "C14663", ("1uF", C0603): "C15849", ("15pF", C0603): "C1644", ("10uF", C0805): "C15850",
    ("4.7uF", C0402): "C23733", ("10k", R0603): "C25804", ("47k", R0603): "C25819", ("100k", R0603): "C25803",
    ("1k", R0603): "C21190", ("330", R0603): "C23138", ("150", R0603): "C22808", ("33", R0603): "C23140",
    ("33", R0402): "C25105", ("27", R0603): "C25190", ("22", R0603): "C23345",
    ("120R@100MHz 2A", "Inductor_SMD:L_0603_1608Metric"): "C14709", ("LED", "LED_SMD:LED_0603_1608Metric"): "C2286",
}
PARTS = [(r, l, v, fp, lcsc or JLC.get((v, fp), ""), g, p) for r, l, v, fp, lcsc, g, p in PARTS]

