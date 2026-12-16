# TODO

The work list for the switching design on `main` ([`DESIGN.md`](hardware/sd-mic-board/DESIGN.md)). What needs a person before
ordering (hands, a real FM-1, the JLCPCB account) is the short list in [`human_todo.md`](human_todo.md). The earlier
design's list (the RP2354 as an SD card: core 1's timing, the DMA bus path, the SPI-target PIO) is on the
`pre-switching` branch.

## State (2026-12-17)

- **Board:** schematic ERC-clean; placed, hand-edited and routed, with the fixes from issues #1-#5 (DRC on the board as
  saved: no errors, nothing unconnected). `fab.sh`'s checks pass; placement corrections checked in JLCPCB's preview
  (L1 still to check: out of stock). Not ordered.
- **RP2354 firmware:** builds for the board and a Pico 2; host tests pass (the protocol engine against the FM-1's
  client and sample code, the PIO programs in epio, the mic, the SD driver, storage and FatFs, the PSRAM setup, the
  panel). Nothing has run on hardware.
- **FM-1 firmware:** none uses the addon yet. `firmware/common/` has the client and an example.

## The board

- [x] Route it, DRC clean, commit (2026-12-14).
- [ ] Review the routed board (`human_todo.md`, section 1).
- [ ] The checks against a real FM-1 and the order (`human_todo.md`, sections 2 and 3).
- [ ] Optional: probe pads on the four host lines (J12-2 to -5), as m-accelerator's D0.2 has, for bring-up with a
      logic analyser.

## RP2354 firmware (`firmware/addon/`)

- [x] **PSRAM:** QMI chip select 1 on GPIO8 at 75 MHz, and the self-test over the whole 8 MB (host tested).
- [ ] **Audio back to the FM-1:** S/PDIF out on GPIO19 (PC7, through R6), in PIO. The FM-1 side needs to receive it.
- [x] **The card on the RP2354's side** (SPI1): our SD driver, FatFs, the USB drive and the FM-1's storage jobs (host tested).
- [ ] **Display mode** beyond pass-through and fills (sprites, text, a frame buffer): to design.
- [x] Run `lcd_bus.pio` cycle by cycle on the host (epio, `tests/pio/lcd_bus.c`).

## Working with m-accelerator (jvitkauskas)

He's happy to use this board if it supports his capabilities; it does on paper (the comparison, 2026-12-14: the
host link on the same four lines, S/PDIF on PC7, PSRAM, the card on SPI1, the LCD on SPI0). To agree with him:

- [ ] One discovery and handoff protocol: ours is `firmware/common/fmx_proto.h` (the knock and ops F0h..F9h, FBh); his
      is his bench formats and a proposed ownership handoff.
- [ ] The supervisor / companion-program model (his `docs/apps.md`): a supervisor in the RP2354's flash, companions
      loaded into SRAM from SPI or the card.
- [ ] A pin map for his companion programs: our `firmware/addon/src/pins.h` against his D0.2 names.
- [ ] The power difference: his Pico runs from its own USB; ours runs from J12-7 (the measurement in
      `human_todo.md`).

## Bring-up (needs hardware)

Start on a Pico 2 wired to an FM-1 (`firmware/addon/build.sh pico2`, the pins in `firmware/addon/src/pins.h`), then the board:

- [ ] m-card mode with stock firmware and m-card firmware: the display and the card work with the RP2354 idle,
      blank, and held in reset.
- [ ] The knock and the ops from FM-1 firmware; the bus at the FM-1's clocks (12 MHz on the card path).
- [ ] The switches: SEL_LCD / SEL_SD handovers with the bus idle, and back.
- [ ] The mic: real samples; the PDM timing at 2.8 MHz; R40 on SD.
- [ ] Card-detect polarity: `CARD_DET_PRESENT_LEVEL` against the TF-01A socket.
- [ ] Power: the current on J12-7, idle and with the card writing (`human_todo.md`).
- [ ] The 2 ms crystal wait (`boards/fmx_addon.h`): clean starts at power-up, several units, cold and warm.
- [ ] J12 pins 6, 8 and 9: still unprobed (passed through to the LCD).

## Before each commit

- [ ] `make -B -s -C firmware/addon/tests`, `firmware/addon/build.sh` and `firmware/addon/build.sh pico2` if the
      firmware changed.
- [ ] `python3 hardware/tools/make_schematic.py hardware/sd-mic-board` and `hardware/tools/erc.sh
      hardware/sd-mic-board` if `netlist.py` or `layout.py` changed (one expected warning, on 3V3_FM1).
- [ ] `hardware/tools/fab.sh hardware/sd-mic-board` if the board or the schematic changed (its checks: ERC, DRC on the
      board as saved, `board_checks.py`, the Gerber check), and commit `fab/`: the pre-push hook checks it.
- [ ] `sh hardware/sd-mic-board/sim/run_all.sh` (ngspice, ~5 min) if anything on a power path changes.
- [ ] `git push` (`GIT_SSH_COMMAND='ssh -o BatchMode=yes' git push`).
