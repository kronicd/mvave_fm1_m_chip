# Findings: SD + mic addon for the FM-1

Status labels: **[datasheet]** from JieLi's AC7911B datasheet; **[probed]** measured on an FM-1 by someone in the
community; **[reported]** stated in a community doc, not checked here; **[guess]** our inference.

## 1. The SoC

- JieLi **AC7911B**, QFN-48, marking `C156211-11..` [reported: aroum, AL-255, ip2k]. Datasheet:
  `soc-ac791n/datasheet/AC7911B_Datasheet_V1.3_20230303.pdf`.
- It has 4 audio ADC channels (16-bit) with 4 mic preamps, plus a 10-bit SAR ADC [datasheet, p.3].
- The mic inputs share pins with GPIOs [datasheet, table 1-1]:

| Mic input | Pin | GPIO | What the FM-1 uses it for |
|---|---|---|---|
| MIC0P | 10 | PA2 | LCD backlight enable [reported: felucca, aroum] |
| MIC0N | 11 | PA1 | 74HC595 latch (key matrix) [reported: aroum] |
| MIC2P | 9 | PA3 | 74HC595 shift clock [reported] |
| MIC2N | 8 | PA4 | 74HC595 data [reported] |
| MIC1P | 18 | PH9 | LED row driver [reported] |
| MIC1N | 19 | PH8 (bonded with PH7) | MIDI IN UART RX [reported] |
| MIC3P | 20 | PH6 (bonded with PH4) | LED row driver [reported] |

So every mic-capable pin is already in use. aroum's pin table says all 48 pins are connected and none is free.

- Audio out goes over I2S (ALNK0) on PC0 MCLK, PC1 BCLK, PC2 LRCK, PC6 data to an external DAC, probably U9
  [reported: felucca `fm1_audio.h`, ip2k `docs/01-hardware.md`]. The DAC looks output-only, so there is no codec
  ADC to borrow. The other ALNK data pins (PC3–PC5, PA7–PA10) are taken or not bonded out (PC5 shares pin 34 with
  PC2, the LRCK).

## 2. J12, the LCD connector the SD boards tap

10-pin 0.5 mm FFC, bottom contact. Pin 1 is at the dot. Source: `refs/w0ts_optimist/hardware/research/archive-v6-tested/DESIGN.md`,
photos in `fm1-board/j12/`.

| J12 pin | Signal | Status |
|---|---|---|
| 1, 10 | GND | [probed] |
| 2 | PC8, LCD D/C, reused as SD MISO | [probed] |
| 3 | PC7, LCD CS | [probed] |
| 4 | PC9, SPI1 CLK | [probed] |
| 5 | PC10, SPI1 MOSI | [probed] |
| 6 | ? | not probed |
| 7 | 3.3 V | [probed] |
| 8, 9 | ? Probably LCD reset and backlight | not probed |

How the SD trick works: the card's CS is the inverse of the LCD's CS, so the card is selected whenever the LCD
isn't. The card's DO drives the LCD's D/C line through 150 Ω. SPI runs at 10–12 MHz for the card. With the board
fitted, the LCD may need dropping from 60 to 30 MHz [probed: Optimist bench notes].

There is no spare chip select on J12. A third SPI device needs a select from somewhere else.

## 3. Options for the mic

### A. Analog mic into MIC0P (PA2) via J12

The best result for the least hardware, if it's possible. The SoC's own preamp and 16-bit ADC do the work. The
addon needs only an electret or analog MEMS mic, a bias resistor and a coupling cap.

- It only works without soldering if PA2 itself appears on J12 pin 6, 8 or 9. If a transistor on the main board
  drives the backlight (Q2, the SOT-23 next to U2 in `fm1-board/j12/j12-wiring-points.png`, is a candidate
  [guess]), J12 carries the LED's cathode, not PA2, and this option needs a trace cut and a wire.
- The addon then has to keep the backlight on by itself, for example tied on from 3.3 V or switched by a spare
  line. Firmware can no longer dim or blank the backlight through PA2.
- Firmware has to drive the audio ADC. The AC79 SDK has the driver (closed `.a` libs plus headers), and
  `refs/AL-255_FM-1-RE/docs/io/03-audio-dac.md` maps the ADC/codec registers. felucca-bsp has no ADC-in driver yet.

**First job: probe J12 pins 6, 8 and 9.** Toggle PA2 from firmware and watch each pin with a meter or scope.

### B. Small MCU with a digital mic, on the shared SPI bus

This always works, whatever J12 turns out to be. An MCU on the addon (RP2040 / RP2350, CH32V203 or STM32G0 class; the design uses an RP2354A) reads an
I2S or PDM MEMS mic and buffers the audio. The FM-1 pulls blocks of samples over SPI1 between LCD and SD transfers.
Mono 16-bit audio at 44.1 kHz is 88 KB/s, a small slice of a 10 MHz bus.

- It needs a chip select. The options are:
  1. One soldered wire from a spare 74HC595 output. aroum says U3 has outputs Q4–Q7 unused [reported, check].
     The firmware already shifts the 595s for the key scan, so the select comes free in software.
  2. J12 pin 6, if it turns out to be spare.
  3. A select protocol on the existing lines (e.g. the MCU watches MOSI while the SD card is deselected). This is
     hacky and fragile. Avoid it.
- The SD card's CS logic then becomes "not LCD and not mic" (one more gate).
- It costs more parts, a second firmware (on the MCU), and an SPI protocol both sides agree on.
- Option: the MCU could also sample a line-in jack, since the 3.5 mm audio-in path costs little extra here.

### C. SAR ADC on PC9 / PC10 (ADC8 / ADC9)

This is technically possible and practically bad. Those pins are the SPI clock and data, the SAR ADC is 10-bit,
and sampling would fight the LCD and SD traffic. Rejected.

### D. The MCU pretends to be the SD card (chosen 2026-11-30; replaced 2026-12-13)

> Replaced by the switching design on `main` ([`DESIGN.md`](../hardware/sd-mic-board/DESIGN.md)): bus switches leave the card on
> the FM-1, and the RP2354 is reached on the LCD's select. This option is the `pre-switching` branch's.

A variant of B. The MCU sits where m-card puts its
card and answers as an SD card in SPI mode. Behind it, it owns the real card (4-bit SD) and the mic.

- Old firmware sees a plain SD card, because the MCU passes block reads and writes through.
- New firmware detects the addon by its CID and reads mic audio with `CMD56` (GEN_CMD), interleaved with card
  I/O. So there's no select line, no swap and no soldering.
- It works because the FM-1's SD drivers allow 100 ms for a read's data token, 600 ms of write busy and 1 s for
  card start-up (`refs/w0ts_optimist/firmware/src/storage/sd/sd_mmc.c`, `refs/w0ts_fm1-base/device/sd.c`). The
  tight limit is the command reply. Measured since against the four drivers (`firmware/addon/tests/compat`): they
  take R1 up to 8 bytes late and fail at 9. The firmware meets it (the `pre-switching` branch's `todo.md`, section 1); a board still has to
  confirm it.
- The risk: a bug in the MCU firmware takes the card away from every FM-1 firmware. Test it against m-bootloader,
  m-apps, Optimist and SLOOP.

Option A is still worth the J12 probe, since it would allow a cheaper analog-only board, but the design no longer
waits on it.

## 4. Mechanical

All in `refs/w0ts_optimist/hardware/research/fm1/MEASUREMENTS.md` and the tray in `refs/w0ts_optimist/hardware/tray/`.
The Optimist board (78.2 × 25.4 mm) sits right of the battery with the card slot cut in the bottom wall. A mic
needs a hole in the case, ideally far from the speaker (white plug at 85.6–90 mm across, 44–51 mm up on the main
board) to limit feedback.

## 5. Open questions

1. What are J12 pins 6, 8, 9? Is PA2 one of them?
2. What part is U9 (the DAC), and does it have an ADC? It's 10 leads, marking unread [reported: ip2k].
3. Are U3's Q4–Q7 really unconnected?
4. Where in the case can a mic hole go without picking up the speaker or key noise?
5. What can J12 pin 7 (3.3 V) supply? The addon may draw up to about 150 mA. Most likely the SoC's internal I/O
   regulator, which JieLi rates for about 100 mA of outside load (`hardware/sd-mic-board/DESIGN.md`, "Power"). The
   whole FM-1 draws up to about 200 mA from its battery while playing (measured, 2026-12-15).
6. Firmware owner: extend SLOOP, Optimist or fm1-base? Optimist already streams samples from SD, so
   record-to-SD fits there with the least new work. (SLOOP has no SD driver: `firmware/addon/tests/compat/README.md`.)
7. How long does the FM-1 take from power-on to its firmware's first SD access? Only Optimist's SD build probes the
   card at boot, once (the `pre-switching` branch's `todo.md`, section 5); the RP2354 needs about 2–8 ms to answer.
