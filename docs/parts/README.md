# Part datasheets

Copies of the publishers' datasheets, kept here so the design notes can cite pages. Each one remains its publisher's
document, under its publisher's terms; they are here for reference only. Where the exact download URL wasn't
recorded when the file was fetched, the publisher's site is given instead.

| File | Part | Publisher | Source |
|---|---|---|---|
| `rp2350/rp2350-datasheet_official.pdf` | RP2350 / RP2354 | Raspberry Pi Ltd | https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf (fetched 2026-11-30) |
| `rp2350/rp2350-datasheet_LCSC-C41378174_2025-02.pdf` | RP2350 (older copy) | Raspberry Pi Ltd | LCSC's copy for part C41378174 (lcsc.com) |
| `rp2350/hardware-design-with-rp2350.pdf` | RP2350 minimum system | Raspberry Pi Ltd | https://datasheets.raspberrypi.com/rp2350/hardware-design-with-rp2350.pdf |
| `TMUX1574_TI_datasheet.pdf` | TMUX1574 bus switch (SCDS391C) | Texas Instruments | https://www.ti.com/lit/ds/symlink/tmux1574.pdf (fetched 2026-12-13) |
| `PCM182x_datasheet.pdf` | PCM1820 / PCM1821 audio ADC (SBASA61A) | Texas Instruments | https://www.ti.com/lit/ds/symlink/pcm1821.pdf |
| `ST7789V_Sitronix_datasheet.pdf` | ST7789V LCD controller | Sitronix | Newhaven Display's copy: https://www.newhavendisplay.com/appnotes/datasheets/LCDs/ST7789V.pdf (fetched 2026-12-13) |
| `APS6404L-3SQR_datasheet.pdf` | APS6404L-3SQR QSPI PSRAM (v2.3) | AP Memory | SparkFun's copy: https://cdn.sparkfun.com/assets/5/1/a/2/b/APS6404L_3SQR.pdf (fetched 2026-12-14) |
| `MSM261DDB019_datasheet.pdf` | MSM261DDB019 PDM MEMS mic (DS-042 v1.2), the board's mic since 2026-12-15 | MEMSensing Microsystems (Suzhou) | https://datasheet.lcsc.com/datasheet/pdf/00c1e78cae19c9f44682e898a84a6044.pdf?productCode=C51928210 (LCSC's copy, fetched 2026-12-15) |
| `ICS-43432_datasheet.pdf` | ICS-43432 I2S MEMS mic (the board's mic until 2026-12-15) | TDK InvenSense | https://invensense.tdk.com/download-pdf/ics-43432-data-sheet/ |
| `ICS-43434_datasheet_v1.2.pdf` | ICS-43434 I2S MEMS mic (DS-000069 v1.2) | TDK InvenSense | https://invensense.tdk.com/products/ics-43434/ |
| `SJ3-3506x_datasheet.pdf` | SJ3-3506x 3.5 mm jack | Same Sky (formerly CUI Devices) | https://www.sameskydevices.com/product/resource/sj3-3506x.pdf |
| `XC6206_Torex_datasheet.pdf` | XC6206 LDO | Torex Semiconductor | torexsemi.com (URL not recorded; LCSC part C5446) |
| `HC-PJ-313D-B-SMT_datasheet.pdf` | HC-PJ-313D-B-SMT 3.5 mm TRS jack (the breakout's line-in, not fitted) | Shenzhen Hong Cheng Electronics (hcdz2017.com) | JLCPCB / LCSC's file store for C7501802, via `jlc_lookup.py --fetch` |
| `AO3401A_AOS_datasheet.pdf` | AO3401A P-MOSFET | Alpha and Omega Semiconductor | aosmd.com (URL not recorded; LCSC part C15127) |
| `2N7002_JSCJ_datasheet.pdf` | 2N7002 N-MOSFET | Jiangsu Changjiang Electronics Technology (JSCJ) | cj-elec.com (URL not recorded; LCSC part C8545, the part on the board) |

The `.txt` files beside some of them are text extracted from the PDFs for searching; they lose tables and figures,
so check the PDF.

The JieLi AC791N / AC7911B documents in `../soc-ac791n/` are JieLi's, from its AC79 SDK: see `../../refs/README.md`.
