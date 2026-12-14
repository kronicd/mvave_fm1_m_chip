# Addon firmware (RP2354), switching design

Firmware for the board's RP2354A (`hardware/sd-mic-board/`, [`DESIGN.md`](../../hardware/sd-mic-board/DESIGN.md)).

**By default the board is an m-card.** Two bus switches (U8: the LCD, U9: the card) start on the FM-1's side, so the
card and the panel are wired to the FM-1 as on m-card, and stock firmware never notices the addon. This firmware only
listens on the LCD's select until FM-1 firmware knocks (`../common/fmx_proto.h`). Then it answers: its ID, the mic,
the LED, and on request it takes the display (passing the FM-1's own LCD writes on, and drawing fills) or the card.

The SD-card emulator of the earlier design (the RP2354 *as* the card, CMD56, the 4-bit card driver, and their tests)
is on the `pre-switching` branch. It isn't needed here: the FM-1 reaches the card directly with LCD_CS high and the
RP2354 with LCD_CS low, so mic reads and card writes simply take turns on the bus.

**Status:** builds for the board and a Pico 2; the protocol passes its host tests, and `lcd_bus.pio` runs cycle by
cycle in epio against a model of the FM-1 (words, markers, the knock at the slow clock, a reply, the release at CS
rise). **Not run on hardware.**

## Layout

| Path | What |
|---|---|
| `src/lcdproto.c`, `lcdproto.h` | The protocol engine: the knock, the ops, the replies, display mode's pass-through. Plain C, hardware free, host tested |
| `src/lcd_bus.c`, `lcd_bus.h`, `lcd_bus.pio` | The FM-1's LCD bus: `lcd_rx` (PIO0) hears every byte with its D/C, and every CS rise, into a DMA ring; `lcd_tx` (PIO1) sends a reply in a read selection; `lcd_cs_watch` (PIO1) floats J12-2 at every CS rise; the switches' selects |
| `src/panel.c`, `panel.h` | The ST7789V on SPI0 (through U8), for display mode: bytes passed on, fills |
| `src/mic.c`, `i2s_rx.pio` | The ICS-43432: PIO2 is the I2S master at exactly the FM-1's 44117.647 Hz; DMA into a 32 KiB ring (~93 ms) |
| `src/main.c` | The main loop, the watchdog, the LED, the debug console (output through a ring: never blocks the loop) |
| `src/pins.h` | Pins, as `netlist.py` |
| `boards/fmx_addon.h` | The board for the SDK: RP2354A, 2 MB flash, LED on GPIO18 |
| `tests/` | `make -C firmware/addon/tests`: `test_lcdproto.c` (the FM-1's client and `mic_example.c` against the engine, through a bus model: the slow clock, the lease, the reply timeout, deferred switching), `pio/lcd_bus.c` (`lcd_bus.pio` run in epio: `lcd_rx`, `lcd_tx`, `lcd_cs_watch`), `mic/` (the I2S receiver) |
| `../common/` | The FM-1 side: `fmx_proto.h` (the protocol), `fmx_client.c` (on six hooks into the firmware's LCD driver), `examples/mic_example.c` |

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
counters, the mic), `t` trace protocol events as they happen, `m` mic on / off, `a` a few samples, `f` a test fill
(display mode), `r` back to m-card mode (the knock forgotten), `h` help. `d` / `c` flip the display / card switch by
hand with no knock; they exist only in a build with `-DFMX_CONSOLE_SWITCHES=ON` (`cmake ... -DFMX_CONSOLE_SWITCHES=ON`),
off by default, because a stray byte on the UART's open pin would otherwise move the panel.

The console's output goes into a 2 KiB ring that the main loop empties as fast as the UART takes it; USB drops what
its host doesn't read (`PICO_STDIO_USB_STDOUT_TIMEOUT_US=0`), and a message that doesn't fit is dropped whole. Nothing
the console does can hold up the bus poll. UART0 is the console's own (the SDK's stdio on it is off: it blocks).

With the cable plugged in while the FM-1 is on, the tab's regulator and the FM-1 both feed the 3.3 V rail. Q1 stops
the FM-1 feeding back into the regulator; the regulator may carry part of the FM-1's 3.3 V load meanwhile (up to its
200 mA). Fine for debugging; don't leave it that way.

## How it works

- **Pins.** GPIO19..22 are handed to PIO (`pio_gpio_init`, which also clears the RP2350's pad isolation: without it
  the pads read as frozen) and their internal pulls are off: the board has its own (R2 on J12-2), and the reset
  pull-down would fight it. GPIO22 is an input except while a reply is sent.
- **Listening.** `lcd_rx` polls (it doesn't `wait`, so CS is looked at all the time) and turns every byte the FM-1
  sends while LCD_CS is low into a 9-bit word (the byte and its D/C), and each CS rise, with or without a clock after
  the last byte, into a marker, all into a 16 KiB DMA ring. The main loop decodes them. It follows an SCK of up to
  10 MHz (15 cycles a bit at 150 MHz; 11 is where it breaks, `tests/pio/lcd_bus.c`). At the stock firmware's 60 MHz
  LCD clock it garbles what it hears, which doesn't matter: only an exact knock at the slow clock (an ST7789 NOP,
  then the data "FMX2") wakes it, so the FM-1 sends the knock and every op at <= 10 MHz (`fmx_io_t.slow`).
- **Ops** are commands F0h..F8h (no ST7789 command uses them) with fixed-size data, which may come in a separate
  selection (fm1-base's `lcd_cmd` / `lcd_data` raise CS in between).
- **Replies.** After an op that answers, `lcd_tx` is armed once the ring is drained, and only if the read hasn't
  begun (if it has, the reply is dropped and counted as late: the FM-1 reads 0xFF and asks again). In the next
  selection (CS high, then low) it lets the first byte go by (the FM-1 drives D/C for it: felucca-bsp's `fm1_sd_open`
  sends the panel's NOP there), skips the reply's first bit (the pull-up gives it), then drives J12-2. `lcd_cs_watch`
  floats the pin within 2 cycles of CS rising, in hardware, whatever `lcd_tx` is doing; the main loop then stops
  `lcd_tx` and its DMA. So the FM-1's D/C and the RP2354 never drive the line at once. The FM-1 sends 0xFF
  meanwhile, which a panel on the bus ignores. A reply not read within 3 ms (`FMX_REPLY_TIMEOUT_MS`) is dropped and
  `lcd_tx` stopped, and a new knock ends it too: the addon can't be left deaf by a missed read.
- **The lease.** A knock lasts `FMX_LEASE_MS` (1 s) after the last valid op (`FMX_OP_KEEPALIVE` is the op that does
  nothing else; clients send one at least every 250 ms). After that the RP2354 forgets the knock, stops the mic and
  gives the display and the card back, so an FM-1 that reset is an m-card again within a second. Panel traffic isn't
  a keepalive (a rebooting FM-1 would hold the lease for ever). A knock also starts from m-card.
- **Switches.** U8 and U9 change only between transfers: an op (or the lease) says which side each should be on, and
  the change happens at the next deselect marker, if LCD_CS is high then, else at the next time it is. An op that
  needs the display (`FMX_OP_FILL`) goes in a later selection than the `FMX_OP_DISPLAY` that turns it on.
- **The watchdog** (500 ms, fed from the main loop) resets the chip if the loop stops. A reset drops GPIO6 / 7 to the
  pull-downs: the board is an m-card again.
- **Display mode.** U8 gives the panel to SPI0. Commands other than the ops, and their data, are passed on as they
  come. SPI0 runs at 31.25 MHz, over the ST7789V's rated 15 MHz but well under the 60 MHz this panel runs at on
  fm1-base.

## Not done yet

- The card on the RP2354's side (SPI1): `FMX_OP_CARD` works the switch, but nothing uses the card there yet (a USB
  card reader is the obvious use).
- Display mode is a pass-through and fills. Anything more GPU-like (sprites, text, a frame buffer) is still to
  design.
- `lcd_bus.pio` runs in epio, against a model of the FM-1 and an ideal pad: not on silicon. Open questions for the first
  board: that PIO1's `set pindirs` from `lcd_cs_watch` overrides `lcd_tx`'s (the datasheet's per-pin merge: the higher
  SM wins a same-cycle write, a later write replaces an earlier one); that PIO0 reads GPIO22 while its function is PIO1;
  the margin of the polls against the real FM-1's 10 MHz clock and the 150R / 470R in the lines.
- A reply armed for a read that never comes (a client that breaks the "nothing between an op and its read" rule) is
  driven into the next selection of two bytes or more for up to 3 ms, until the timeout stops it.
