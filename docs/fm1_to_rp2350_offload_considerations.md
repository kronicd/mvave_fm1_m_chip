# Offloading code from the FM-1 to the RP2354

A design note, not built. It is about FM-1 firmware sending the RP2354 a piece of position-independent code to run,
and reading the result back. Nothing in the board's hardware stands in the way: what follows is what the firmware would
need, what the hardware gives it, and how to keep a loaded blob from owning the board.

The RP2354 is an RP2350 with 2 MB of flash in the package. "RP2350" below means its datasheet.

## What the hardware already gives you

- **A way in.** The FM-1's LCD bus. Its SPI clock goes up to `FMX_WRITE_HZ_MAX` (10 MHz). The RP2354 hears every byte
  through PIO0 and a DMA ring. `FMX_OP_MEM_WRITE` already writes 128 bytes an op into the 8 MB PSRAM, and each op renews
  the knock's lease. Throughput is very roughly a few hundred KB/s, set mostly by how fast the FM-1's firmware issues ops.
- **A way back.** `FMX_FS_MEM_READ` answers 256 bytes a read selection, so the FM-1 can read a result, or check what it
  sent.
- **Somewhere to run it.**
  - SRAM: the firmware uses about 176 KB of the 520 KB (`.data` 5 KB, `.bss` 164 KB, heap and two 2 KB stacks), so
    roughly 340 KB is free for an exec arena and its buffers.
  - The PSRAM's XIP window at `0x11000000` (cached) and `0x15000000` (uncached), already mapped writable
    (`XIP_CTRL.WRITABLE_M1`). Code can run from there in place. That is slower than SRAM, and it needs the cache
    invalidated after the writes.
- **Nothing locked.** Secure boot and the OTP's boot locks aren't enabled on this board. Even if they were, signature
  checks apply at boot, not to code loaded while running.
- **Spare PIO.** PIO0 (the bus receiver) uses 25 of its 32 instruction slots, and PIO1 (the reply sender and the CS
  watcher) also 25. PIO2 holds only the mic's 2-instruction program, so it has 30 slots free if the API lets a blob
  load a small program.
- **Spare pins.** The expansion breakout's seven: GPIO12–17 and GPIO28 / ADC2. GPIO19–22 are the bus and must stay as
  they are.

## The flow

1. **Build.** The FM-1 side builds a blob for the RP2354's Arm cores: Cortex-M33, ARMv8-M Mainline, Thumb only.
2. **Reserve, then upload.** `FMX_FS_RESET` or `FMX_FS_FREE` only release memory, and `FMX_OP_MEM_WRITE` only writes
   inside what is allocated (`storage.c`'s range check; after a RESET a write at 0 is `FMX_E_RANGE`, checked in
   `tests/test_fmx.c`). So a direct upload, with no file loaded first, needs a reservation: a new sub-command, say
   `FMX_FS_ALLOC` (or `UPLOAD_BEGIN`), that takes the code's, the input's and the output's sizes, allocates all three
   from the PSRAM arena and returns their handles in the status. Then the blob (and any input data) goes in 128-byte
   `FMX_OP_MEM_WRITE` ops into those handles, with the existing bounds check unchanged. (Issue #6.)
3. **Exec.** A new sub-command of `FMX_OP_FS`, say `FMX_FS_EXEC`, takes the blob's handle and length, the input's handle
   and length, an output handle and its size, and a time budget. Use a sub-command rather than a new op: the op bytes
   are nearly used up, and `FMX_OP_FS` already carries jobs (how the protocol extends:
   [`firmware/common/README.md`](../firmware/common/README.md), "Extending the protocol").
4. **Run.** It is a core 1 job like LOAD or EDIT, so the bus loop, the replies and the lease on core 0 never wait for it.
   The RP2354:
   - checks a header (magic, version, length, entry offset, CRC32);
   - copies the code into an SRAM exec arena;
   - issues `DSB` and `ISB`;
   - calls the entry with the Thumb bit set (`entry | 1`).
5. **Poll.** The FM-1 polls `FMX_FS_STATUS` until the job isn't busy: DONE with the blob's return code and the output's
   length, or ERROR with a reason (bad header, out of time, a fault).
6. **Read back.** `FMX_FS_MEM_READ` on the output handle.

### The blob's ABI

```c
typedef struct {
    uint32_t version;
    void (*log)(const char *msg);                 /* the debug console */
    uint32_t (*time_us)(void);
    /* ... only what the blob is meant to have: no raw peripheral access */
} fmx_api_t;

/* returns a status code; the RP2354 reports it, and how much of out was written */
int32_t entry(const fmx_api_t *api, const void *in, uint32_t in_len, void *out, uint32_t out_max, uint32_t *out_len);
```

### Position independence

- **The easy way:** no globals and no libc. All state lives on the stack or in the buffers passed in. Every call into
  the firmware goes through the API table it is handed. Code built like that is PC-relative by construction, and the
  loader has nothing to fix up.
- **If you want globals:** build with `-fPIE` and have the loader apply the `R_ARM_RELATIVE` relocations (a small table
  after the code, named in the header). Or use GCC's `-msingle-pic-base -mpic-register=r9` and have the loader point r9
  at the blob's data. The relocations are simpler to load and debug.
- **Floating point:** the M33 has a single-precision FPU (`-mfpu=fpv5-sp-d16 -mfloat-abi=hard`). The firmware would
  have to save and restore the FPU context around the call, or the blob would have to be built without it.
- **The RISC-V cores:** the RP2350's Hazard3 cores are there, but this firmware runs on the Arm side. Blobs are Arm
  Thumb.

## Containing it

As things stand, loaded code would run on core 1 privileged and Secure, so it would own the chip. Things it could reach:

- **The card and the PSRAM:** everything on them.
- **The flash.** It could rewrite the firmware. This is recoverable: BOOTSEL on the USB tab always works, because the
  bootrom is in ROM.
- **The OTP.** It could burn secure-boot keys, boot flags and lock bits. That is permanent, and a bad write can brick
  the chip in a way BOOTSEL can't undo.
- **The USB controller**, when the tab is plugged in. It could re-enumerate as a HID keyboard on the PC you're
  programming from. This is the nastiest case.
- **The switches and the bus.** It could hold U8 or U9 on the RP2354's side, or drive J12-2 (the FM-1's D/C) while the
  FM-1 drives it too.

The RP2350 has the means to contain it (datasheet sections 10.6 ACCESSCTRL, 10.2 Arm security, the Cortex-M33 MPU).

### Option A: unprivileged thread mode, MPU and ACCESSCTRL (simpler)

- **Unprivileged:** run the blob in thread mode, unprivileged, on its own stack (PSP).
- **MPU:**
  - the code region read-and-execute;
  - the input, output and stack regions read-write and never executable;
  - nothing else (`PRIVDEFENA` off), so the rest of SRAM, the PSRAM window, flash and every peripheral fault.
- **ACCESSCTRL:** it gates each peripheral by security and by privilege. Deny unprivileged access to all of them:
  USB, QMI and XIP, OTP, DMA, the PIOs, the watchdog, clocks, resets, GPIO and pads, SPI, UART, the bus's PIO0 and PIO1.
- **The API through `SVC`.** The handler checks every argument and every buffer range against the blob's regions
  before it acts.
- **A time budget** enforced by SysTick, in privileged mode. A blob that overruns is stopped and the job ends with an
  error.
- **Faults:** MemManage, BusFault and UsageFault from the blob end the job with an error, not the firmware.

### Option B: TrustZone

Mark the exec arena and its buffers Non-secure in the SAU, run the blob Non-secure, and expose the API through
non-secure-callable secure-gateway veneers (`SG`). ACCESSCTRL then denies Non-secure access to everything the blob
mustn't touch. The isolation is stronger, and it doesn't rely on getting every privilege check right. It needs more
build plumbing on both sides: the SDK's secure and non-secure split, and veneers.

### Either way

- **OTP soft locks:** set them before the first exec (`OTP.SW_LOCK*`: they hold until reset). Even a bug in the
  containment then can't write OTP.
- **W^X:** a blob arrives as data in PSRAM and is copied into a region that becomes executable but not writable. The
  input, output and stack regions are never executable. Don't run in place from PSRAM if the FM-1 can keep writing
  there with `MEM_WRITE` meanwhile.
- **One blob at a time,** as one job at a time already is. Exec refused while another job runs (`FMX_E_BUSY`).
- **Fail safe:** a wedged blob is caught either way. Core 1 silent for `STO_STALL_MS` (5 s) stops core 0 feeding the
  500 ms watchdog, and the reset puts the board back on the FM-1's side, an m-card again.
- **Leave the bus alone:** keep core 0's bus loop out of the blob's reach entirely. It is what keeps the FM-1's view of
  the board sane.

## Trust

No code signing: this is a DIY expansion, and anyone should be able to write and run their own blobs. Anything that can
drive the LCD bus with the knock can upload and run code, and in practice that is whatever firmware is running on the
FM-1, which already has the card, the screen and the speaker. So the trust boundary isn't who wrote the blob but what it
can reach once it runs: **the containment above is the boundary**. The hardware enforces it (the MPU, ACCESSCTRL,
privilege, optionally TrustZone), whatever the blob's code does.

### Inspecting a blob before it runs

These aren't a replacement for the containment, but they make it visible what runs, and they catch mistakes early:

- **A manifest in the header**, which the RP2354 holds the blob to: the API calls it may make, its time budget, its
  input, output and stack sizes. The `SVC` handler refuses calls the manifest doesn't list, so a blob can't do more than
  it says, and what it says can be shown before it runs.
- **A log of what ran:** the RP2354 prints each blob's SHA-256, length and manifest on the debug console (USB or
  UART) before it runs it, and its result after. Cheap, with the RP2350's SHA-256 block, and you see every exec.
- **A consent step, if you want one.** The FM-1 firmware can show the manifest and the hash and wait for a key before it
  sends the exec. Or a build of the RP2354 firmware can hold each exec until the console confirms it (`y` / `n`), for
  bring-up.
- **A static check before exec, as defense in depth.** The loader walks the code and refuses instructions an
  unprivileged blob never needs: `CPS`, `MSR` / `MRS` to special registers, `SG`, `BXNS` / `BLXNS`, `BKPT`, `SVC`
  numbers outside the API, coprocessor instructions other than the FPU's. Thumb-2 mixes 16- and 32-bit instructions with
  literal pools in the code, so a linear walk can misread data as code. The blob's build should keep literal pools out
  of the code region (a separate read-only section, which the header names), or the check can only warn. Unprivileged
  mode already makes these instructions fault or do nothing, so this catches bugs and makes intent visible; it doesn't
  carry the security.

### If you want the code itself checked: interpret it

If the point is to check what a blob does, not just to fence it in, run a bytecode instead of native code:

- **An eBPF-style VM:** bounded loops, a verifier that proves every memory access is inside the buffers it was given
  and every call is in the API, before it runs. Small enough to port, and the verifier is the trust boundary.
- **WebAssembly with an interpreter such as wasm3:** memory-safe by construction (every access bounds-checked, no raw
  pointers, imports only from what the host provides). A well-known toolchain on the FM-1 side (C to `.wasm` with clang).
  It takes a few tens of KB of flash and some SRAM.

Either costs speed, very roughly 10–50 times slower than native code, but on a 150 MHz M33 that still leaves useful
offload (audio effects, parsing, compression) for what the bus can feed it at a few hundred KB/s. Native blobs in the
contained sandbox are the fast path; a VM is the inspectable one. Both can sit behind the same `FMX_FS_EXEC`, with the
header saying which.

## What it would take

- **Protocol:** `FMX_FS_EXEC` in `fmx_proto.h`, its result in `fmx_fs_status_t`, and a blob header struct.
- **RP2354 firmware:**
  - the loader and the job, in `storage.c`'s job machinery on core 1;
  - the containment from option A (MPU regions, ACCESSCTRL, `SVC` API, SysTick budget, fault handlers);
  - OTP soft locks at start-up.
- **Inspection:** the manifest and its enforcement in the `SVC` handler, the hash log on the console, and optionally the
  static check (and later, if wanted, a VM).
- **FM-1 client:** `fmx_exec()` in `fmx_client.c`: upload, exec, wait, read back. Also a build recipe for blobs (a
  linker script with the entry at offset 0 and no absolute addresses, and a script that wraps the binary in the header).
- **Tests:** on the host, the loader and the job, with a blob as a plain function. On hardware: a blob that faults, one
  that overruns its budget, and one that tries USB, flash and OTP, and has each one stopped.
