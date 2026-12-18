# Developing for FMX

For FM-1 firmware that wants to use the board, and for the RP2354's own firmware. Back to the [README](../README.md).

## FM-1 firmware developers

Your firmware talks to FMX over the FM-1's existing screen bus, with the screen driver it already has. You don't
need any other wiring. The client library is plain C99 with no dependencies:

| File | What |
|---|---|
| [`firmware/common/fmx_proto.h`](../firmware/common/fmx_proto.h) | The protocol: the knock, the ops, the reply formats |
| [`firmware/common/fmx_client.h`](../firmware/common/fmx_client.h) / `.c` | The calls your firmware makes, over five small hooks into your screen driver |
| [`firmware/common/examples/`](../firmware/common/examples/) | Worked examples: the mic (`mic_example.c`), the card hand-over and files (`card_example.c`), and loading, trimming and playing audio from PSRAM (`edit_example.c`) |

[`firmware/common/README.md`](../firmware/common/README.md) explains the hooks and the rules. The ones that matter most:

- **Detect it first.** `fmx_open` knocks and checks the reply. If it returns 0, you have a plain m-card (or nothing):
  carry on as before.
- **Keep the lease.** The knock lasts 1 s from the last call. Send any call, or `fmx_keepalive`, at least every
  250 ms. If your firmware resets or goes quiet, the board quietly becomes an m-card again.
- **Talk slowly.** The knock and every call go at 10 MHz or less, not the screen's usual 60 MHz. The client does this
  through a `slow` hook you supply.
- **Hand the card over cleanly.** Unmount your own filesystem, call `fmx_card(1)`, use the RP2354's file calls, then
  `fmx_card(0)` and `fmx_card_wait()` before you mount again. The RP2354 never hands the card back mid-write.
- **Main loop only.** These are screen-bus transfers: never call them from an interrupt.
- **Wait for the display.** After `fmx_display(1)` or `(0)`, call `fmx_display_wait()` before your own drawing: the
  screen's switch only moves between transfers, and after the RP2354's fills are out.
- **Free PSRAM at start-up.** The RP2354 keeps PSRAM through your firmware's reset: call `fmx_psram_reset` after
  `fmx_open`. Your `data` hook must also take up to 136 bytes in one call (the largest op).

Any FM-1 firmware with a screen driver can use FMX. `mic_example.c` has the hooks for fm1-base (with felucca-bsp's
SPI helpers). No released FM-1 firmware uses FMX yet.

## RP2354 firmware developers

The board's own firmware is in [`firmware/addon/`](../firmware/addon/README.md): the bus listener and protocol, the
mic, the screen, our own SD card driver with FatFs, the PSRAM driver, and USB (console, drive and picotool's reset).

```sh
git clone --recursive https://github.com/kronicd/mvave_fm1_m_chip.git
cd mvave_fm1_m_chip
sh .toolchain/fetch.sh             # once: Arm GCC, the Pico SDK, picotool, ... into .toolchain/ (macOS or Linux, x86_64)
firmware/addon/build.sh            # -> firmware/addon/build/fmx_addon.uf2
firmware/addon/build.sh pico2      # the same for a Pico 2 wired up for bring-up (no PSRAM)
make -C firmware/addon/tests       # host tests: the protocol, PIO, mic, SD card, FatFs, PSRAM (not the firmware build)
make -C firmware/addon/tests 2>&1 | grep -i skipped    # should print nothing: a skipped suite still exits 0
```

The build and the tests are separate; run both. Details, expected check counts and troubleshooting are in
[Build and test](../firmware/addon/README.md#build-and-test).

The pins are in [`firmware/addon/src/pins.h`](../firmware/addon/src/pins.h). The expansion port's pins are free for
your own use.

## What's where in the repo

| Path | What |
|---|---|
| [`docs/FINDINGS.md`](FINDINGS.md) | What's known about the FM-1's hardware, from community reverse engineering. There's no public FM-1 schematic. |
| [`docs/fm1_to_rp2350_offload_considerations.md`](fm1_to_rp2350_offload_considerations.md) | A design note, not built: FM-1 firmware sending the RP2354 code to run, and keeping it contained |
| `docs/fm1-board/` | Photos of the FM-1's board, J12's pinout and the case measurements |
| `docs/soc-ac791n/` | Documents for the FM-1's SoC, the JieLi AC7911B |
| [`docs/parts/`](parts/README.md) | Datasheets for the board's parts, each with its source |
| `hardware/tray/` | The printed tray, with the mic's sound channel (OpenSCAD; not yet printed) |
| `refs/` | Copies of the community FM-1 projects this builds on ([`refs/README.md`](../refs/README.md); fetch them with `sh refs/fetch.sh`) |
| [`CREDITS.md`](../CREDITS.md) | Designs, footprints, 3D models and documents from others, and their licences |

