# TODO

> **2026-12-13: `main` is the switching redesign** ([`switch_plan.md`](switch_plan.md)). The firmware sections below
> (the SD emulator, CMD56, core 1's bus paths and their tests) describe the `pre-switching` branch's design; on `main`
> the firmware is `firmware/addon/README.md`'s.


Work list for getting the addon working on real hardware. The approach for each risk is to write a host test that exposes it, watch it fail, fix it, and keep all existing tests passing (`make -B -s -C firmware/addon/tests`).

## State (2026-12-12)

The firmware: everything that can be checked without hardware has been. Host tests, the four drivers through both bus paths, the mic test, the PIO tests (583 checks, and a whole card session through the PIO, an epio DMA ring and the real `dmabus.c`: 84) and the DMA path's M33 timing all pass. `make timing` exits non-zero only because the byte path (`bus.c`) is over budget, which is expected.

The board: schematic ERC clean; a 4-layer layout, generated and autorouted (`hardware/tools/pcb.sh`), with a short list of DRC errors to fix by hand (section 6a). L1 is out of stock at JLCPCB, pre-orderable (section 6a). Not ordered; nothing has run on hardware.

## Up next (2026-12-12)

The short list of what needs a person before ordering the boards is [`human_todo.md`](human_todo.md).

In order:

1. **Finish the board by hand in KiCad:** one short gap (RUN), two thin segments and three small clearances (section 6a).
2. **Before ordering** (section 6a): check J4's pads against a real USB-A socket (a 1:1 print) and the tongue's fit in the case and tray; the mic's sound channel.
3. **Order from JLCPCB:** 4 layers, 1.6 mm, LeadFree HASL, Economic assembly (`hardware/tools/fab.sh`).
4. **Bring-up on a Pico 2 wired to an FM-1** (`firmware/addon/build.sh pico2`; wiring in `firmware/addon/README.md`) can run in parallel: the DMA path on real silicon, the boot race, the SPI clock each driver settles on, the console's bus counters. Section 6.

## 1. Core 1 timing

At 150 MHz and 20 MHz SPI, core 1 has 60 cycles per byte (100 at 12 MHz). `make timing` measures both bus paths on an emulated Cortex-M33 (`tests/timing/`, the firmware's `-O3`, cycles per the M33 TRM).

- [x] Harness check: only bus-loop and engine work fall between the `g_mark` stores.
- [x] Decided: per-byte stepping (`bus.c`) can't fit. Its steps run 2–4 times a byte (max ~290 cycles). That is the reason for the DMA path; `make timing` reports it failing, as expected.
- [x] The DMA path (`dmabus.c`) fits at 20 MHz. Judged on the time from a byte landing to its reply being queued, against limits the drivers and the PIO set:
  - a block's first CRC byte: 50 cycles (0.8 byte; limit a byte less 5 PIO cycles, 55). Answered inline in `dmabus_poll()` from values worked out as the block arrived.
  - command dispatch to R1: 398 cycles (6.6 bytes; limit 7: about 22 cycles of margin, now the tightest). The four drivers take R1 up to 8 bytes late and fail at 9 (measured with `EW_R1_DELAY`, in `make`). R1 is written to the TX FIFO directly; any R2/R3/R7 bytes follow by DMA.
  - CMD25's stop token to busy: 45 cycles (0.8 byte; limit a byte less 5, 55). Answered inline in `dmabus_poll()`, which sets X through the state machine's SMx_INSTR. The limit was first guessed at 2 bytes; measured (`EW_STOP_DELAY`, in `make`), m-apps fails if busy is even one byte late: it sends 0xFD, one stuff byte, and polls from the next. At the old 115 cycles the DMA path would have failed m-apps' CMD25.
  - a block's data: 54 cycles a byte with core 1 taking 8 bytes a pass (it spins and re-reads the DMA write address while a block arrives). A block out costs 9 cycles a byte to prepare.
- [x] Everything core 1 runs in the DMA build is in RAM (32 functions from `bus_core1_main` and the HAL's targets, the HAL table copy, the CRC tables): `tests/core1_ram.py`, `make core1`, on the built firmware. It follows every branch form and resolves linker veneers (a RAM-to-flash call goes through one); it fails on a `printf` put on core 1's path. (An earlier version followed only `bl` / `b` / `b.w` and saw 19 functions; it happened to be right.) `sdemu.c` no longer calls the C library's `memcpy`, which is in flash.
- [ ] The cycle model is the TRM's per-instruction timings with zero-wait-state SRAM, no bus contention. DMA traffic on the same SRAM bank can add wait states: a margin check on a board (section 6).
- [ ] Add a step_cost check that late-byte recovery works (byte path). Low value now that the DMA path is the plan.

## 2. The DMA bus path

Core 1 works per command and per block instead of per byte. As built (`dmabus.c`, `bus_dma.c`): **the default build** since 2026-12-02 (`firmware/addon/build.sh`; `build.sh <board> bytes` for `bus.c`, to compare against). Bring-up counters (`dmabus_stats_t`, the console's `s`): ring overruns (core 1 fell most of a ring behind: it resyncs, and nothing stale is dispatched), the worst lag, data responses sent late, R1 or a response written into a full TX FIFO. Tested by `tests/test_dmabus_stats.c`.

- **RX:** one DMA channel copies the PIO RX FIFO into a 2048-word ring (ring wrap on the write address, endless transfer count). Core 1 reads the channel's write address directly (`head_reg`) to see how far the host has got.
- **Idle:** no TX channel: the PIO sends its X register when the TX FIFO is empty. Core 1 sets X to 0xFF, or 0x00 while a write is busy.
- **Responses:** when a command's 6 bytes are in, core 1 dispatches it and writes R1 straight into the TX FIFO; any R2/R3/R7 bytes follow by DMA.
- **Data out (CMD17/18, CID/CSD/SCR, CMD6, CMD56 read):** core 1 converts the block (token, 512 bytes, CRC16) into TX words, frees the engine's buffer, and starts one DMA transfer. A command's first byte cuts a running stream (CMD12 during CMD18).
- **Data in (CMD24/25, CMD56 write):** core 1 copies the block from the ring as it arrives, working out the CRC16. When the 512th byte is in, it prepares both possible data responses; the first CRC byte is answered by one compare and a FIFO store in `dmabus_poll()`. Busy is X = 0x00.
- **Deselect:** the PIO realigns itself (section 3) and pushes a marker word; core 1 cuts the stream, calls `sdemu_deselect` and sets X.
- **Resources:** two channels from `dma_claim_unused_channel()`, no IRQs. carlk3's driver (PIO1, DMA_IRQ_1, its own two channels) checked against its source: see `card.c`'s comment. PIO1 is carlk3's alone, as it clears PIO1's instruction memory at every card start-up.

Tested:

- [x] `sdemu`'s buffer API (`sdemu_command(_crc)/reply/data_out/data_block(_done)/write_token/write_dest/write_end/busy_now`), by `tests/test_sdemu_buf.c`.
- [x] The four drivers through the real `dmabus.c` behind a host model (`tests/compat`, `EW_DMA=1`): core 1 looking every 1–8 bytes, dispatch taking 8 byte times (in `make`); they fail at 10 bytes away and at 9 for dispatch.
- [x] A whole card session (init, CMD17 × 3, CMD24 with its data response and busy, CMD13) through the real `spi_target.pio` in epio, its RX FIFO drained into an SRAM ring by epio's DMA, and the real `dmabus.c` reading that ring through `head_reg` (`tests/pio/pio_dma.c`): 18.75, 20 and 12.5 MHz, core 1 looking every 8 to 90 PIO cycles. It catches a core 1 that's too slow, the PIO's old pull order, and a missing data response.
- [ ] Not run anywhere: the endless RX transfer on the real DMA (TRANS_COUNT mode 0xF), and the TX stream as a DREQ-paced channel (epio has no memory-to-FIFO DMA, so `pio_dma.c` copies the stream into the TX FIFO itself). Section 6.

## 3. The PIO

- [x] `spi_target.pio` realigns itself on CS: a CS check (`jmp pin`) at the start of every bit, in SCK's low phase; on CS low a marker word (above 0xFF) into the RX FIFO, then wait for CS high, drop stale TX bytes and the partial byte, restart at `entry`. Core 1 only reacts to the marker. It failed with the old `rx_restart` design (a restart of 100+ cycles landed after the reselect).
- [x] It holds 20 MHz: the byte boundary comes from the shift counters (`PULL IFEMPTY` / `PUSH IFFULL` at 8 bits), so every bit runs 3 instructions per SCK phase. (The first self-aligning version only held 18.75 MHz; m-apps starts at 20.) Byte k+1's reply is pulled in byte k's last low phase, before byte k is pushed, so the lockstep holds however fast core 1 is. Core 1 may react within a byte less 5 PIO cycles.
- [x] epio checks (`tests/pio/pio_spi.c`): framing at 9.4–20 MHz (20 MHz as 4+3 and 3+4 cycle phases), core 1's reaction budget at each, deselect / 1–2 LCD bytes / reselect with gaps of 0–40 cycles. 25 MHz fails, as it should.
- [x] The MISO guard floats MISO (GPIO22; GPIO5 before 2026-12-12) 2 PIO cycles (13 ns) after CS falls, and drives it 2 cycles after CS rises (epio). The pad's own output-disable time isn't modelled: section 6.
- [ ] Not covered: a CS change while SCK is high (the FM-1 shouldn't do that).

## 4. The mic

- [x] `tests/mic/mic_i2s.c` runs `i2s_rx.pio` as assembled (its own small interpreter: epio doesn't emulate side-set, which makes the clocks) against an ICS-43432 model from its datasheet, then `mic.c`'s conversion: BCLK = clk / 2, 64 BCLK a frame, WS changing on falling BCLK, the I2S one-BCLK delay, the 24-bit sample in bits 30..7, the right slot empty, gain 0–8. It catches a missing I2S delay, a wrong shift and swapped clocks. It checks that `mic.c`'s conversion line is the one it tests.
- [ ] On the real mic: the data's setup and hold against BCLK at 2.8 MHz, and the board's pull-down on SD (R40). Section 6.

## 5. The FM-1 side: boot and clock

Found by reading the drivers in `refs/` (2026-12-02):

- **When each first sends CMD0.** m-bootloader only from its menu (PLAY held 1 s at power-up, or a boot fault), so at least ~1 s in, then 20 CMD0s. fm1-base only when the app calls `plat_sd_start()`, at least ~0.8 s in, then 20 CMD0s. m-apps always after m-bootloader used the card. **Optimist's SD build (`FELUCCA_SDCARD=1`) probes once at every boot, before the LCD starts, an estimated few ms to tens of ms after its entry: one CMD0, one attempt.** If that's missed, the card reads as missing until the user enters PROJECT or picks SD CARD.
- **The RP2354's start-up:** about 2–8 ms from power-good to core 1 answering, mostly the crystal wait. That is 2 ms on the board (`PICO_XOSC_STARTUP_DELAY_MULTIPLIER` 2 in `boards/fmx_addon.h`, down from the SDK's 6; the datasheet's 1 ms is for this very crystal and load). The Pico 2 build keeps the SDK's 6. The FM-1 and the addon power up together (J12 pin 7). Nobody has timed the FM-1's own ROM-to-firmware start; its ROM runs on a very slow clock before the loader switches it, which may well take longer than the RP2354.
- `main.c` starts core 1 first and answers as "still starting" (CARD_INIT) from boot, not as an empty slot. `EW_BOOT_MS` (tests/compat) models a late addon: every driver gives up if it misses their CMD0s.
- **The real SPI clock.** The card's DO reaches the FM-1 through 150 Ω (R3) into the LCD's D/C line, which has a capacitor (C82) on the FM-1. m-card's and m-apps' notes: the FM-1 reads up to 8–12 MHz that way, the SMK-37 up to 16. So 20 MHz is a worst case; at 12 MHz core 1 has 100 cycles a byte. m-apps tries 20 MHz first (its "24" from a 60 MHz LSB; a true 24 MHz from `run-ram`'s 48 MHz LSB, which the PIO doesn't hold) and steps down on CRC errors, checked on data sectors.
- [x] The crystal wait is 2 ms on the board, not the SDK's 6 (2026-12-02). 2 rather than 1 for some margin: the SDK's other boards only ever raise it (16, 64), and a crystal that isn't stable when the PLL starts is worse than a missed CMD0.
- [ ] On the board: check it starts cleanly at power-up across a few units and cold and warm (section 6); if not, raise it first.
- [ ] Optimist could retry its boot CMD0 a few times, or wait a few ms first: a small change in someone else's firmware, worth suggesting upstream.

## 6. Bring-up (needs hardware)

On a Pico 2 wired as `firmware/addon/README.md`'s bring-up section, then the board:

- [ ] Power-on to the first SCK edge on J12, with Optimist's SD build: settles section 5's boot race.
- [ ] The 2 ms crystal wait: clean starts at power-up, several units, cold and warm.
- [ ] The DMA path's hardware: the endless RX transfer, ring wrap and `head_reg`; the TX stream's byte offset against the PIO (the reply must land in byte k+2: watch R1's slot with a logic analyser).
- [ ] The cycle margins with real SRAM contention: the console's counters (`s`: overruns, lag max, late responses, TX full), and the tightest margins (dispatch 398 of 420, first CRC byte 50 of 55, stop token 45 of 55 at 20 MHz).
- [ ] What clock each driver settles on (m-apps logs it; fm1-base's `plat_sd_info`).
- [ ] The MISO guard's real switching time (the pad's output disable).
- [ ] The mic: real samples, the I2S setup and hold at 2.8 MHz.
- [ ] **Card-detect polarity:** `CARD_DET_PRESENT_LEVEL` against the TF-01A socket and the pull-up on GPIO11.
- [ ] **3.3 V budget:** about 150 mA from J12 pin 7, not measured.
- [ ] **J12 pins 6, 8 and 9:** still unprobed.

## 6a. Board changes (planned)

The board is generated: `netlist.py` makes the schematic (`hardware/tools/make_schematic.py`), and `layout_pcb.py` the
layout (`hardware/tools/pcb.sh`). `fab.sh` writes the JLCPCB files.

- [x] **USB for programming** in the schematic (2026-12-02): the board's edge as a USB-A plug (J4, copper pads, not a
  part), BOOTSEL and RESET buttons, RUN's pull-up and cap, an XC6206P332MR-G LDO (C5446, Basic) from VBUS, an
  ideal diode onto 3V3 (AO3401A + 2N7002, Basic), and SRV05-4 ESD on the pads. All Basic or Preferred Extended. ERC clean but for J4's
  footprint library. Details in `hardware/sd-mic-board/DESIGN.md`, "USB for programming".
- [x] **Lay out the board, first pass** (2026-12-11, `hardware/tools/pcb.sh`; DESIGN.md, "Board layout"): Optimist v7's outline plus the USB-A tongue; the RP2354 corner copied from Raspberry Pi's RPI-RP2350A-MINIMAL_R4-S1 (CREDITS.md); J2 and J3 aligned under each other; autorouted.
- [x] **Four layers** (2026-12-11): signals outside, GND on In1, 3V3 on In2, JLCPCB's standard stackup (Economic assembly takes 4). Freerouting: 5 unconnected, where 2 layers gave 7 to 17.
- [ ] **Finish the board by hand in KiCad** (`hardware/sd-mic-board/sd-mic-board.kicad_pcb`; DRC in `drc.rpt`, 2026-12-12, the FM-1's SPI on GPIO19–22). Do these last: rerunning `pcb.sh` rebuilds the board and loses hand edits (and Freerouting's result moves from run to run).
  - [ ] RUN: the track stops 0.6 mm short of U3 pin 26. Join it
  - [ ] SDIO_D3: two segments necked to 0.075 mm at U3 (rule 0.1, JLCPCB's limit 0.09). Widen them
  - [ ] The mic's VDD track: 0.10 mm from U5's GND ring, rule 0.127. Nudge it away
  - [ ] MIC_SCK: 0.119 mm from U5's GND ring. Nudge it away
  - [ ] J12_6: 0.124 mm from JP1's pad 2, on the bottom. Nudge it away
  - [ ] Optional, warnings only: 16 silk overlaps, silk by the edge and over copper, 5 thin copper connections, 2 dangling stubs and a dangling via. J4's unused SH pin (schematic parity) is expected
  - [ ] Then: KiCad's DRC clean, and `hardware/tools/fab.sh hardware/sd-mic-board` for the JLCPCB files
- [x] **The FM-1's SPI moved to GPIO19–22** (2026-12-12): the RP2354's right side, facing the column up to J2 / J3. On GPIO2–5 (the left side) Freerouting left MCU_CLK and LCD_CS unrouted. Firmware (`pins.h`, `spi_target.pio`), the PIO tests, the netlist, the schematic and the docs all changed; every build and host test passes.
- [x] **Router guidance** (2026-12-12, all in the `.dsn` only): a 0.3 mm keep-out band along every edge; keep-outs over Raspberry Pi's copied zones and under the RP2354 on the top; a fixed 1V1 ring on the bottom through Raspberry Pi's four 1V1 vias under the chip; a keep-out round the mic's GND ring. Solid pours on C10–C12, U6 and U5's GND pads. Rules: 0.1 mm minimum track (JLCPCB multilayer: 0.09), one thermal spoke enough.
- [x] **Copied corner fixed** (2026-12-12): its nets now come from U3's pads (the regulator's VREG_LX copper had no net on every board before, because the schematic calls it `Net-(U3-VREG_LX)`); placement keeps parts off the copied copper (a part on a 1V1 via had shorted it to GND) and stops if any of it changes net; tracks are kept out from under the RP2354 on the top; a 1V1 pour under it on the bottom joins its DVDD vias.
- [ ] Review the layout: placement is automatic, not tidy. Check the tongue against the case and tray, the mic's sound channel (DESIGN.md, "The mic"), and the tray's keep-outs.
- [x] **Licence:** GPL-3.0 for the hardware is fine (2026-12-11), so Optimist's footprints are copied in (`lib/sdboard.pretty`).
- [x] L1's footprint: Raspberry Pi's, from the minimal board (`lib/rpi.pretty`).
- [x] Draw J4's footprint (`lib/usbplug.pretty`), from SparkFun's USB-A pad positions.
- [x] **The mic and Economic assembly** (2026-12-11): JLCPCB places the ICS-43434 with Standard assembly only, so U5 is now the ICS-43432 (C574021, Economic too; $8.50 against $4.25, but Economic saves about $100 on 5 boards). The same I2S format; CONFIG tied to GND; JLCPCB / EasyEDA's footprint (`lib/fmx.pretty`).
- [ ] Check J4 against a real USB-A socket (print the copper layer 1:1) before ordering.
- [x] **J2's socket** (2026-12-12): the XUNPU FPC-05F-10PH20 (C2856798) was down to 2 at JLCPCB, so J2 is now the same series' FPC-05F-10PH15 (C2856816, 14,600 in stock, 1.5 mm tall rather than 2), EasyEDA's footprint (`lib/fmx.pretty`). Its contacts are where the PH20's were, so J2 still sits under J3 contact for contact.
- [ ] **L1 was short for 5 boards (back in stock, 1,362 on 2026-12-14: recheck at order time):** the core regulator's inductor, Abracon AOTA-B201610S3R3-101-T (C42411119), Raspberry Pi's choice, had 4 at JLCPCB on 2026-12-12 (9 that morning), 0 on 2026-12-13; 5 boards need 5, plus JLCPCB's extras. It can be pre-ordered (minimum 31, $0.2849 each) into My Parts Lib: see human_todo.md, section 3. Decided (2026-12-12): keep this part. At order time, if JLCPCB still has too few, pick Global Sourcing for L1 in the BOM step, or consign a strip from Digi-Key; or order 4 boards. Not another 3.3 uH 0806 inductor: Raspberry Pi's design guide warns against it (its layout is tuned for this part and its polarity mark), and none of JLCPCB's in-stock ones lists a polarity mark (closest, as a fallback only: COILANK APS201610M3R3F, C48783272). J3's top-contact socket (C3446068) had 45. Recheck with `python3 hardware/tools/jlcpcb_tool/jlc_lookup.py --cost hardware/sd-mic-board/bom.csv 5` before ordering.
- [ ] Order the board at 1.6 mm (2026-12-11: JLCPCB's Economic assembly only takes 0.8–1.6 mm, so not 2.0), LeadFree HASL (cheaper than ENIG and allowed with Economic assembly; OSP isn't), ENIG if the USB contacts wear; a 0.5 mm shim on the tongue's back for the USB-A socket; room for the tongue in the tray.
- [x] Check U7's pinout (1 GND, 2 VOUT, 3 VIN) and capacitors against Torex's XC6206 datasheet (2026-12-11: C5446 is Torex's own part; SOT-23 pin 1 VSS, 2 VOUT, 3 VIN; 1 uF ceramic in and out; VIN 1.8-6.0 V, so USB's 5.25 V is inside it). Copy in `docs/parts/`. Note that other makers' XC6206 clones (e.g. TWGMC's) print a different SOT-23 pin order: don't swap in an alternative without checking.
- [x] USB power onto 3V3 through an ideal diode of two Basic parts (Q1 AO3401A, Q2 2N7002), not a Schottky, whose
  0.3–0.45 V drop left the USB PHY below the RP2350's 3.135 V minimum. `hardware/sd-mic-board/sim/usb_power.sh`
  checks it in ngspice (rail on USB, back-feed with the FM-1 on).
- [x] Check Q1 and Q2 against their datasheets (2026-12-11, `docs/parts/`): Q1 AO3401A (AOS) Vgs(th) -0.5 to -1.3 V, Rds(on) < 85 mohm at Vgs -2.5 V; Q2 2N7002 (JSCJ) Vth 1.0-1.6 V, Rds(on) <= 7 ohm at 5 V. Both fit the design and the ngspice range. On a board, still measure the drop across Q1 at load.

## 7. Before each commit

Tools: `sh .toolchain/fetch.sh` sets up everything below, per host (macOS x86_64 in `.toolchain/`, Linux x86_64 in `.toolchain/linux-x86_64/`): the Arm GCC, picotool, the SDK's `pioasm` (built with `-include cstdint`: the SDK's 2.1.1 doesn't build with newer host compilers otherwise), epio and a Python venv with unicorn + capstone. `build.sh` and the tests' Makefile find them through the `env.sh` / `env.mk` it writes.

- [ ] `make -B -s -C firmware/addon/tests` after the builds (`core1` checks the built firmware; `make` stops at `timing`, which fails on the byte path: run `make pio` too)
- [ ] `firmware/addon/build.sh` and `firmware/addon/build.sh pico2` (the DMA bus path; `bytes` after either for `bus.c`), then `make -C firmware/addon/tests core1`
- [ ] `hardware/tools/erc.sh hardware/sd-mic-board` (Linux: KiCad from apt; one expected warning, a local and a global label with the same name)
- [ ] `sh hardware/sd-mic-board/sim/usb_power.sh` (ngspice) if the USB power path changes
- [ ] Update the README "Known gaps" section.
- [ ] `git push` (`GIT_SSH_COMMAND='ssh -o BatchMode=yes' git push`)
