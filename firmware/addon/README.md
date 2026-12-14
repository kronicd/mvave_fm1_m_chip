# Addon firmware (RP2354), switching design

Firmware for the board's RP2354A (`hardware/sd-mic-board/`, [`DESIGN.md`](../../hardware/sd-mic-board/DESIGN.md)).

**By default the board is an m-card.** Two bus switches (U8: the LCD, U9: the card) start on the FM-1's side, so the
card and the panel are wired to the FM-1 as on m-card, and stock firmware never notices the addon. This firmware only
listens on the LCD's select until FM-1 firmware knocks (`../common/fmx_proto.h`). Then it answers: its ID, the mic,
the LED, and on request it takes the display (passing the FM-1's own LCD writes on, and drawing fills) or the card.

The SD-card emulator of the earlier design (the RP2354 *as* the card, CMD56, the 4-bit card driver, and their tests)
is on the `pre-switching` branch. It isn't needed here: the FM-1 reaches the card directly with LCD_CS high and the
RP2354 with LCD_CS low, so mic reads and card writes simply take turns on the bus.

**Status:** builds for the board and a Pico 2; the protocol passes its host tests. **Not run on hardware.**

## Layout

| Path | What |
|---|---|
| `src/lcdproto.c`, `lcdproto.h` | The protocol engine: the knock, the ops, the replies, display mode's pass-through. Plain C, hardware free, host tested |
| `src/lcd_bus.c`, `lcd_bus.h`, `lcd_bus.pio` | The FM-1's LCD bus: `lcd_rx` (PIO0) hears every byte with its D/C into a DMA ring; `lcd_tx` sends a reply in a read selection, then floats J12-2; the switches' selects |
| `src/panel.c`, `panel.h` | The ST7789V on SPI0 (through U8), for display mode: bytes passed on, fills |
| `src/mic.c`, `i2s_rx.pio` | The ICS-43432: PIO2 is the I2S master at exactly the FM-1's 44117.647 Hz; DMA into a 64 KiB ring |
| `src/main.c` | The main loop, the LED, the debug console |
| `src/pins.h` | Pins, as `netlist.py` |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | `make -C firmware/addon/tests`: `test_lcdproto.c` (the FM-1's client and `mic_example.c` against the engine, through a bus model), `lcd_bus.pio` assembled, `mic/` (the I2S receiver) |
| `../common/` | The FM-1 side: `fmx_proto.h` (the protocol), `fmx_client.c` (on five hooks into the firmware's LCD driver), `examples/mic_example.c` |

## Build

```sh
sh .toolchain/fetch.sh              # once: Arm GCC, Pico SDK, picotool, pioasm, ... in .toolchain/
firmware/addon/build.sh             # -> firmware/addon/build/fmx_addon.uf2 (the board)
firmware/addon/build.sh pico2       # -> firmware/addon/build-pico2/fmx_addon.uf2 (a Pico 2 wired the same way)
make -C firmware/addon/tests        # host tests
```

Flash: on the snap-off tab, hold BOOTSEL, tap RESET, and copy the `.uf2` to the drive that appears. With the tab
snapped off, the same through the 10-way cable from J5 to J6. SWD: the tab's TP20 / TP21.

## Debug console (USB and UART)

The console runs on **USB** (CDC serial: the board shows up as a serial port) and on **UART0** (GPIO0 / GPIO1, TP16 /
TP17, 115200) at once. USB comes through the tab's cable, so it works **while the board is in the FM-1 and running**:
lead the cable out of the case. Commands: `s` status (mode, who has the display and the card, bus and protocol
counters, the mic), `t` trace protocol events as they happen, `m` mic on / off, `a` a few samples, `d` / `c` flip the
display / card switch by hand, `f` a test fill (display mode), `r` back to m-card mode, `h` help.

With the cable plugged in while the FM-1 is on, the tab's regulator and the FM-1 both feed the 3.3 V rail. Q1 stops
the FM-1 feeding back into the regulator; the regulator may carry part of the FM-1's 3.3 V load meanwhile (up to its
200 mA). Fine for debugging; don't leave it that way.

## How it works

- **Listening.** `lcd_rx` turns every byte the FM-1 sends while LCD_CS is low into a 9-bit word (the byte and its
  D/C), and each CS rise into a marker, all into a 16 KiB DMA ring. The main loop decodes them. At the stock
  firmware's 60 MHz LCD clock it may garble what it hears, which doesn't matter: only an exact knock (an ST7789 NOP,
  then the data "FMX2") wakes it.
- **Ops** are commands F0h..F7h (no ST7789 command uses them) with fixed-size data, which may come in a separate
  selection (fm1-base's `lcd_cmd` / `lcd_data` raise CS in between).
- **Replies.** After an op that answers, `lcd_tx` is armed. In the next selection it lets the first byte go by (the
  FM-1 drives D/C for it: felucca-bsp's `fm1_sd_open` sends the panel's NOP there), skips the reply's first bit (the
  pull-up gives it), then drives J12-2 until CS rises. So the FM-1's D/C and the RP2354 never drive the line at
  once. The FM-1 sends 0xFF meanwhile, which a panel on the bus ignores.
- **Display mode.** U8 gives the panel to SPI0. Commands other than the ops, and their data, are passed on as they
  come. SPI0 runs at 31.25 MHz, over the ST7789V's rated 15 MHz but well under the 60 MHz this panel runs at on
  fm1-base.

## Not done yet

- The card on the RP2354's side (SPI1): `FMX_OP_CARD` works the switch, but nothing uses the card there yet (a USB
  card reader is the obvious use).
- Display mode is a pass-through and fills. Anything more GPU-like (sprites, text, a frame buffer) is still to
  design.
- `lcd_bus.pio` isn't run cycle by cycle on the host (the old design's `spi_target.pio` was, in epio); only assembled.
