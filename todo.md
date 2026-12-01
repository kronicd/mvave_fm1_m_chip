# TODO

Work list for getting the addon working on real hardware. The approach for each risk is to write a host test that exposes it, watch it fail, fix it, and keep all existing tests passing (`make -B -s -C firmware/addon/tests`).

## Uncommitted work in progress

- `sdemu.c/h`: inline `sdemu_step()` fast paths, running CRC7, `sdemu_unsend()`.
- `sd_crc.c/h`: table-driven CRC7.
- `bus.c`: a late byte calls `sdemu_unsend()` instead of dropping the reply.
- `tests/timing/`: the M33 cycle-cost test (`m33_harness.c`, `m33.ld`, `step_cost.py`). It currently FAILS.

All functional tests pass with these changes. Commit them once the timing harness measures correctly, even if the budget still fails.

## 1. Core 1 timing (current blocker)

At 150 MHz and 20 MHz SPI, core 1 has 60 cycles per byte (100 at 12 MHz). The measured means are 55–231 cycles and the maxes reach 256.

- [ ] Fix the harness so only bus-loop and engine work falls between the `g_mark` stores. Compute `g_kind` and call `backend_service` outside the window, then re-measure.
- [ ] Decide whether per-byte stepping on core 1 can ever fit. If the fixed numbers are still well over budget, skip further micro-optimisation and go to DMA (section 2).
- [ ] If staying per-byte: put hot `sdemu_t` fields first, use a global engine, use 32-bit counters, and let command dispatch run over budget (relying on `sdemu_unsend` and the driver's 8–16 byte R1 polling).
- [ ] Add a step_cost check that late-byte recovery works.
- [ ] Wire the timing test into `firmware/addon/tests/Makefile` (skip it with a message when unicorn or capstone is missing).

## 2. Migrate the SPI data path to DMA

Goal: core 1 works per command and per block instead of per byte, so the per-byte budget stops mattering for data transfers.

Design sketch:

- **RX:** one DMA channel copies the PIO RX FIFO into a power-of-two ring buffer (ring wrap on the write address), chained to itself so it never stops. Core 1 reads the DMA write pointer to see how far the host has got.
- **TX idle:** a second DMA channel feeds the PIO TX FIFO from a constant 0xFF word (no read increment), so the card always answers 0xFF when it has nothing to say.
- **Responses (R1/R3/R7):** after the 6 command bytes arrive in the RX ring, core 1 parses them, builds the reply, and switches the TX channel to the reply buffer. The SD spec allows NCR = 1–8 bytes before R1, which gives core 1 several byte times. Check the margin against each compat driver's R1 poll count.
- **Data out (CMD17/18, CID/CSD, CMD56 read):** core 1 prepares token + 512 bytes + CRC16 in a buffer, then TX DMA sends it in one transfer, chained back to the 0xFF channel. CMD18 needs double buffering and a CMD12 check in the RX ring while sending.
- **Data in (CMD24/25, CMD56 write):** core 1 watches the ring for the 0xFE/0xFC start token, then DMA or a ring copy takes 512 + 2 bytes. The data response (0x05/0x0B) has to go out in the byte right after the CRC, so it needs to be queued in TX ahead of time, or keep the current decision at the first CRC byte. Busy (0x00) bytes come from a constant-0x00 TX transfer until the backend write finishes.
- **TX/RX alignment:** a TX byte loaded into the FIFO comes out a fixed number of bytes after the RX byte core 1 is reacting to. Measure that offset and keep the reply-landing logic (today 2 bytes later) consistent.
- **CS deselect:** on CS high, abort both channels, clear the FIFOs, reset the ring pointers and the engine framing state. This ties in with the PIO self-realign work in section 3.
- **Resources:** pick DMA channels and IRQs that don't clash with carlk3's SDIO driver (PIO1, DMA_IRQ_1). Claim them with `dma_claim_unused_channel()`.

Tasks:

- [ ] Split `sdemu` into a parser/state machine that works on buffers (command in, reply/data buffer out) as well as the current byte-step API, so both bus backends share one engine.
- [ ] Host model of the DMA path in `tests/compat/emu_wire.c`: the RX ring, the TX queue with a fixed latency, and core 1 servicing at a configurable rate. Run all four compat drivers (fm1-base, Optimist, m-bootloader, m-apps) against it.
- [ ] Test the worst case: core 1 stalls for N bytes (backend busy, flash/XIP miss) and the drivers still recover.
- [ ] Implement `bus_dma.c` alongside `bus.c` and select one at build time. Keep `bus.c` until the DMA path passes on hardware.
- [ ] Measure core 1 cost per command and per block with the M33 harness.
- [ ] Update the firmware README and the timing notes.

## 3. PIO deselect/restart window

fm1-base deselects, sends 1 LCD byte, and reselects. `rx_restart` takes about 0.5–1 µs, so a byte can be lost or misframed.

- [ ] Wire-model test for deselect, one LCD byte, reselect. It should fail first.
- [ ] PIO interpreter test that runs the assembled `spi_target.pio` words (from `build/spi_target.pio.h`).
- [ ] Fix: make the PIO realign itself. Check CS at each SCK edge or wait, drop a partial byte, and wait for CS. Core 1 (or the DMA abort path) then only clears the FIFOs.
- [ ] Check the MISO guard state machine floats GPIO5 fast enough when CS goes low.

## 4. Other risks

- [ ] **Mic I2S alignment:** simulate `i2s_rx.pio` with an ICS-43434 model (24-bit data, one BCLK delay after WS). Check `(int32_t)(w<<1)>>8` in `mic.c`.
- [ ] **Card-detect polarity:** confirm `CARD_DET_PRESENT_LEVEL` against the socket's datasheet and the pull-up on GPIO11.
- [ ] **Start-up time:** the real card must be initialised and the emulator ready within about 1 s of power-up, before the FM-1 sends CMD0. Test with a slow-card model; answer "idle" until the backend is ready.
- [ ] **carlk3 resource sharing:** check PIO1 and DMA_IRQ_1 usage against our PIO0 programs and the new DMA channels.
- [ ] **3.3 V budget:** about 150 mA from J12 pin 7, not measured. Measure on the FM-1, or add a note and a test point.
- [ ] **J12 pins 6, 8 and 9:** still unprobed.

## 5. Before each commit

- [ ] `make -B -s -C firmware/addon/tests`
- [ ] `firmware/addon/build.sh` and `firmware/addon/build.sh pico2`
- [ ] `hardware/tools/erc.sh hardware/sd-mic-board`
- [ ] Update the README "Known gaps" section.
- [ ] `git push` (`GIT_SSH_COMMAND='ssh -o BatchMode=yes' git push`)
