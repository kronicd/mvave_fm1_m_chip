# firmware/common: the FM-1 side

FMX (FM-1 eXpansion) is the protocol between the FM-1 and the addon. Code for FM-1 firmware that wants the addon's extras ([`DESIGN.md`](../../hardware/sd-mic-board/DESIGN.md)).
Plain C99, no dependencies beyond the firmware's own LCD driver; assumes a little-endian CPU (the FM-1's pi32v2 is).

The board is an m-card until the firmware knocks: the card is the FM-1's own at all times, through its normal SD
driver and FatFs. These calls reach the RP2354 on the LCD's select instead, so mic reads and card writes take turns
on SPI1 the same way the screen and the card already do.

| File | What |
|---|---|
| `fmx_proto.h` | The protocol: the knock, the ops (F0h..F8h: ID, mic start / stop / read, LED, display, fill, card, keepalive; F9h `FMX_OP_FS` and FBh `FMX_OP_MEM_WRITE`: the card's files and the PSRAM), the lease, the read selection, the reply layouts, the error codes. Shared with the addon's firmware |
| `fmx_client.h/.c` | `fmx_open` (knock and ask), `fmx_id`, `fmx_mic_start` / `stop`, `fmx_read_audio`, `fmx_led`, `fmx_display`, `fmx_display_wait`, `fmx_fill`, `fmx_card`, `fmx_card_wait`, `fmx_keepalive`, the storage and PSRAM calls (`fmx_fs_*`, `fmx_mem_*`, `fmx_psram_*`, `fmx_rec_*`, `fmx_wav_*`, below), on five hooks (`fmx_io_t`) into the firmware's LCD driver: a command byte, data bytes, a read selection, a delay, and the slow clock |
| `examples/card_example.c` | Sample code: `fmx_card_example`, the card hand-over done right (unmount, `fmx_card(1)`, wait for FatFs, list the root, load a file into PSRAM and read some, record the mic to a WAV, `fmx_card(0)`, `fmx_card_wait`, remount, read the PSRAM again), each step with its why |
| `examples/edit_example.c` | Sample code: `fmx_play_open` (LOAD a WAV into PSRAM, then EDIT: trim ms off the ends, on the RP2354), `fmx_play_pump` (stream the result with MEM_READ into a ring), `fmx_play_frame` (the DAC side, resampling by nearest sample), and `fmx_play_audio`, the small part the FM-1 firmware replaces with its own mixer |
| `examples/mic_example.c` | Sample code: `fmx_mic_open` / `fmx_mic_close`, a live feed (`fmx_mic_pump` into an `fmx_ring_t`, `fmx_mic_sample` for the audio code), `fmx_mic_record` to a WAV file on the card, the display calls, and the hooks for fm1-base (device/lcd.c plus felucca-bsp's SPI1 helpers) |

## Using it

1. Write the five hooks for your LCD driver (`mic_example.c` has fm1-base's). The read hook is the unusual one:
   LCD_CS low, one byte with D/C driven (fm1_sd_open's NOP), then PC8 as SPI1's input and the bytes clocked in while
   sending 0xFF, then CS high and PC8 back to D/C (fm1_sd_close). The `slow` hook sets the LCD's SPI clock to
   `FMX_WRITE_HZ_MAX` (10 MHz) or less for the knock and every op, and back to the panel's own afterwards (the stock
   60 MHz is too fast for the RP2354 to follow: it hears garbage, which is harmless but useless).
2. After `lcd_init`, call `fmx_mic_open(&io, gain)`. 0 means a plain m-card (or no addon): carry on without a mic.
3. Read the mic from the main loop: `fmx_mic_pump` about 3 times per 60 Hz pass. The addon buffers ~93 ms.
4. Use the samples: `fmx_mic_sample` in the audio callback, or `fmx_mic_record` to a WAV file.
5. Optionally, `fmx_display(&io, true)` and then `fmx_display_wait(&io, true, 50)`: the panel is the RP2354's, the
   firmware's LCD writes still work (passed on), and `fmx_fill` draws on the RP2354's side. `fmx_display(&io, false)`
   and `fmx_display_wait(&io, false, 100)` give it back (it waits for queued fills to finish first). Call
   `fmx_display_wait(&io, true, 50)` after each `fmx_fill` too, before your own LCD writes (`fmx_display_example` in
   `mic_example.c`). While the RP2354 has the panel the LCD's clock stays at 10 MHz or less, for your own writes too: the
   client holds it slow from `fmx_display(true)` until a status confirms the panel is back, and your read hook must
   leave the clock as it found it.

Rules:
- Main loop only, never from an interrupt: these are LCD transfers.
- The knock and every op at 10 MHz or less (the `slow` hook, which `fmx_client.c` calls around each op), and every LCD
  write while the RP2354 has the panel (the client holds the clock slow then); the read at
  10 MHz or less, each clock phase at least 40 ns.
- The knock is a lease of `FMX_LEASE_MS` (1 s) from the last op. A mic feed renews it with every read; anything else
  (a display that is only passed through, an idle FM-1) calls `fmx_keepalive` at least every `FMX_KEEPALIVE_MS`
  (250 ms). When the lease lapses (the FM-1 reset, or went quiet) the RP2354 gives the panel and the card back and
  stops the mic: `fmx_id` then says no, and `fmx_open` knocks again.
- Read within 3 ms of an op that answers (`fmx_client.c` does it in 50 us); otherwise the reply is dropped.
- Switches change only between transfers, so `FMX_ST_DISPLAY` follows `fmx_display` a little later. `fmx_fill` may
  come straight after `fmx_display(true)`: fills are queued (4 deep; more are dropped and counted) and drawn once the
  switch has moved. Your own LCD writes may not: call `fmx_display_wait` first. `FMX_ST_BUSY` is set while a fill is
  queued or drawing; LCD bytes you send meanwhile are held and drawn after it.
- Nothing else on the LCD between an op that answers (`fmx_id`, `fmx_read_audio`) and its read: `fmx_client.c` does
  them back to back.
- The card belongs to the FM-1 unless it calls `fmx_card(&io, true)`, which it may only do with the card unmounted.
  To take it back: `fmx_card(&io, false)`, then `fmx_card_wait(&io, 1000)` before remounting. The RP2354 finishes a
  write in hand, unmounts its FatFs or drops its USB drive, and leaves the card idle with CRC checking off; only then
  does the switch go back (`FMX_ST_CARD` clears). If `fmx_card_wait` returns false, don't touch the card.
- The mic's rate is 44117.647 Hz (24 MHz / 544), the FM-1's own. A WAV holds a whole rate, so files say 44118 Hz.
- `fmx_audio_t.h.seq` numbers every sample since the mic started; a gap means samples were lost.

## The card's files and the PSRAM

With the card on the RP2354's side, the RP2354 does the filesystem work on its own core and the FM-1 only asks and polls
(`fmx_proto.h` has the whole story; the functions return 0 or an `FMX_E_*`):

```c
fm1_unmount();                      /* the FM-1's FatFs lets go first */
fmx_card(&io, true);
fmx_fs_card_wait(&io, 3000);        /* until the RP2354's FatFs has mounted it (not at once: a card is looked for) */
fmx_fs_list(&io, "/", &n, 1000);    fmx_fs_list_read(&io, 0, entries, 20, &got);     /* names, sizes, dir flag; 6 a read */
fmx_fs_load(&io, "SONG.WAV", 0, &h, &size, 10000);                                  /* a file into PSRAM */
fmx_mem_read(&io, h + 44, buf, 512);   fmx_mem_write(&io, h, data, len);            /* 256 / 128 bytes an op, chunked for you */
fmx_wav_trim(&io, h, size, 100, 50, true, &res, 1000);                              /* EDIT: res.handle / frames / rate / channels */
fmx_fs_save(&io, "OUT.PCM", res.handle, res.size, 10000);
fmx_rec_start(&io, "TAKE1.WAV", 2, 0);  /* ... fmx_keepalive while it runs ... */  fmx_rec_stop(&io, &samples, &lost, 3000);
fmx_psram_reset(&io);               /* or fmx_psram_free(&io, h): the PSRAM is a bump arena, a handle an offset in it */
fmx_card(&io, false);  fmx_card_wait(&io, 1000);  fm1_mount();
```

- **One op, a sub-command.** Op numbers are nearly used up (FAh, FCh and FEh are the ST7789's), so `FMX_OP_FS` (F9h) takes a
  fixed 52-byte block (`fmx_fs_cmd_t`: sub-command, flags, a count, four numbers, a 32-byte NUL padded path); `FMX_OP_MEM_WRITE`
  (FBh) takes 136 (an address, a length, 128 data bytes). **Your `data` hook must take up to `FMX_MEM_WR_ARGS` (136)
  bytes in one call** (`mic_example.c`'s fm1-base hook did 16: it now has a buffer of `FMX_ARGS_MAX`).
- **Jobs.** LIST, LOAD, SAVE, REC_START and EDIT start a job and return; the RP2354 runs it a chunk at a time on core 1;
  the `fmx_fs_*` calls poll `FMX_FS_STATUS` every 2 ms (each poll is an op, so it renews the lease) until it is done or
  `timeout_ms` has passed (`FMX_E_TIMEOUT`: it carries on, poll again with `fmx_fs_wait`). A command the RP2354 can't take
  (a job is busy, the card isn't its side yet, no PSRAM) says so at once (`FMX_E_BUSY`, `FMX_E_NOT_OURS`, `FMX_E_USB`,
  `FMX_E_NO_CARD`, `FMX_E_NO_FS`, `FMX_E_NO_PSRAM`, ...) and changes nothing. Only one job at a time.
- **PSRAM.** Handles are offsets in the 8 MB window; MEM_READ / MEM_WRITE work only inside what is allocated, and only when
  no job runs. What LOAD put there stays through a hand-back and a re-knock; a fresh start should `fmx_psram_reset`.
- **Recording.** `fmx_rec_start` takes the mic for a WAV (16-bit mono, 44118 Hz, as `mic_example.c`'s): the RP2354 moves the
  mic's samples through a ring in PSRAM (SRAM if there is none: 3 s or 0.74 s of slack for the card's latency) to the
  file, and `fmx_rec_stop` finishes it (the header's sizes). While it records, `fmx_mic_start` / `stop` are ignored and
  `fmx_read_audio` answers no samples (`FMX_AUDIO_RECORDING`). The FM-1 only has to keep the lease (`fmx_keepalive`).
- **EDIT** (`fmx_wav_info`, `fmx_wav_trim`) reads the RIFF header of a WAV that is in PSRAM (16-bit PCM, mono or stereo, any
  rate, other chunks skipped) and answers a handle on the PCM, and its format. A trim moves no audio: the handle is a window
  inside the file's own place. Trims that leave nothing (start + end >= the length) are `FMX_E_RANGE`; zeros change nothing.
  It needs no card. More edits (gain, fade, reverse) have numbers reserved (`FMX_E_UNSUPPORTED`).
- **The hand-back finishes things.** `fmx_card(false)`, a new knock or the lease running out ends a recording (its WAV is
  finished: err `FMX_E_ABORTED`), stops a LOAD or SAVE at its next chunk, closes the files and unmounts, then U9 goes back
  (`fmx_card_wait`). Don't remount before it says so.

## Extending the protocol

How to add something new for the FM-1 to ask of the RP2354 (`fmx_proto.h` has the details).

- **Ops are LCD command bytes.** Each request is a command byte (D/C low), then its data bytes (D/C high), as the panel
  takes its own commands. FMX uses bytes the ST7789V doesn't define. Taken: F0h–F8h (ID, mic start / stop / read, LED,
  display, fill, card, keepalive), F9h (`FMX_OP_FS`) and FBh (`FMX_OP_MEM_WRITE`). FAh, FCh and FEh are the panel's own
  and are passed on to it. **FDh is the one clean spare**; FFh is free too, but it is what the FM-1 clocks out during a
  read selection, so leave it.
- **Each op byte has one fixed data length** (`FMX_OP_ARGS`): the RP2354 counts bytes to know where an op ends.
- **New things go in as sub-commands of `FMX_OP_FS`.** F9h always carries the 52-byte `fmx_fs_cmd_t`: `cmd` (which
  sub-command: a `uint8_t`, 0–11 taken), `flags`, a 16-bit `n`, four 32-bit numbers `a`–`d` and a 32-byte `path`. A new
  sub-command is a new `cmd` value whose arguments fit those fields; the ones it doesn't use are 0. This costs no op
  byte and gets the job machinery below for free.
- **Bulk data goes through the PSRAM.** Anything bigger than the block, the FM-1 writes into PSRAM first
  (`FMX_OP_MEM_WRITE`, 128 bytes an op, into a handle from `FMX_FS_LOAD` or the allocator) and the sub-command names it
  by handle and length. Results come back the same way: the sub-command writes into a handle, the FM-1 reads it with
  `FMX_FS_MEM_READ` (256 bytes a read).
- **Two ways to answer.** A quick sub-command answers in the next read selection (as `FMX_FS_STATUS`, `FMX_FS_LIST_READ`
  and `FMX_FS_MEM_READ` do), into the RP2354's reply buffer (about 500 bytes, the size of a mic read). Anything that takes
  longer starts a **job** on core 1 (as LIST, LOAD, SAVE, REC and EDIT do): one at a time, a command refused at once with
  its reason in `FMX_FS_STATUS`'s `rej`, the job's own result in its `state` and `err`, polled by the FM-1 (`fmx_fs_wait`),
  stopped by `FMX_FS_ABORT` or the hand-back. Core 0's bus loop never waits for it.
- **Something that doesn't fit the 52-byte shape** (a different length, a stream) needs its own op byte: FDh, with its
  own fixed block, or made length-prefixed (a length byte, then that many) as the one variable-length op.
- **No compatibility to keep.** There is no released hardware and no other firmware yet, so the protocol can change
  as needed: `fmx_proto.h` is shared by both sides, so change it, the client and the RP2354's firmware together.
  (A sub-command the RP2354 doesn't know is refused, `rej` `FMX_E_ARG`; `FMX_E_UNSUPPORTED` marks one that is reserved
  but not done.)
- **Where it goes.** The protocol in `fmx_proto.h`; the FM-1 call in `fmx_client.c`; the RP2354's side in `lcdproto.c`
  (decoding, quick answers) and `storage.c` (jobs); tests in `firmware/addon/tests/` (`test_lcdproto.c` for the framing,
  `test_fmx.c` end to end).

## Tested

`firmware/addon/tests/test_lcdproto.c` runs `fmx_client.c` and `mic_example.c` against the addon's protocol engine
(`lcdproto.c`) through a model of the LCD bus: stock panel traffic changes nothing, the knock, the ID, mic reads with
a gap, a WAV recording, display mode's pass-through and fills (queued before the switch moves, back to back, the hand-back
waiting for them, `fmx_display_wait`), the card and LED ops, an op cut short, every op at the
slow clock, the lease (renewed, lapsed, lapsing mid-transfer), a reply that times out, a knock through a waiting reply,
switches that wait for CS, and each storage op's framing, replies, paging and errors (against a model of storage). `test_fmx.c`
runs `fmx_client.c`, `card_example.c` and `edit_example.c` against the engine, the real `storage.c` and FatFs over a model of
an SD card, with a mic and a PSRAM model: the hand-over, LIST / LOAD / MEM / SAVE / EDIT, recordings (through the PSRAM and
the SRAM ring), the hand-back and the lease ending a recording, the USB drive, no PSRAM. `test_storage.c` and `test_wav.c` cover the
jobs and the WAV parser on their own. `firmware/addon/tests/pio/lcd_bus.c` runs the receiver's and the sender's PIO programs in
epio and feeds the knock through the engine. The mic, the panel and FatFs are models, so the tests check the protocol,
not real audio or real hardware. The `slow` hook in `mic_example.c` (`fm1_sd_baud` as the divider setter) has
not been run on an FM-1.
