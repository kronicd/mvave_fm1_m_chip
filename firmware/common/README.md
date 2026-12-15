# firmware/common: the FM-1 side

Code for FM-1 firmware that wants the addon's extras ([`DESIGN.md`](../../hardware/sd-mic-board/DESIGN.md)).
Plain C99, no dependencies beyond the firmware's own LCD driver; assumes a little-endian CPU (the FM-1's pi32v2 is).

The board is an m-card until the firmware knocks: the card is the FM-1's own at all times, through its normal SD
driver and FatFs. These calls reach the RP2354 on the LCD's select instead, so mic reads and card writes take turns
on SPI1 the same way the screen and the card already do.

| File | What |
|---|---|
| `fmx_proto.h` | The protocol: the knock, the ops (F0h..F8h: ID, mic start / stop / read, LED, display, fill, card, keepalive), the lease, the read selection, the reply layouts. Shared with the addon's firmware |
| `fmx_client.h/.c` | `fmx_open` (knock and ask), `fmx_id`, `fmx_mic_start` / `stop`, `fmx_read_audio`, `fmx_led`, `fmx_display`, `fmx_fill`, `fmx_card`, `fmx_card_wait`, `fmx_keepalive`, on six hooks (`fmx_io_t`) into the firmware's LCD driver: a command byte, data bytes, a read selection, a delay, and the slow clock |
| `examples/mic_example.c` | Sample code: `fmx_mic_open` / `fmx_mic_close`, a live feed (`fmx_mic_pump` into an `fmx_ring_t`, `fmx_mic_sample` for the audio code), `fmx_mic_record` to a WAV file on the card, the display calls, and the hooks for fm1-base (device/lcd.c plus felucca-bsp's SPI1 helpers) |

## Using it

1. Write the six hooks for your LCD driver (`mic_example.c` has fm1-base's). The read hook is the unusual one:
   LCD_CS low, one byte with D/C driven (fm1_sd_open's NOP), then PC8 as SPI1's input and the bytes clocked in while
   sending 0xFF, then CS high and PC8 back to D/C (fm1_sd_close). The `slow` hook sets the LCD's SPI clock to
   `FMX_WRITE_HZ_MAX` (10 MHz) or less for the knock and every op, and back to the panel's own afterwards (the stock
   60 MHz is too fast for the RP2354 to follow: it hears garbage, which is harmless but useless).
2. After `lcd_init`, call `fmx_mic_open(&io, gain)`. 0 means a plain m-card (or no addon): carry on without a mic.
3. Read the mic from the main loop: `fmx_mic_pump` about 3 times per 60 Hz pass. The addon buffers ~93 ms.
4. Use the samples: `fmx_mic_sample` in the audio callback, or `fmx_mic_record` to a WAV file.
5. Optionally, `fmx_display(&io, true)`: the panel is the RP2354's, the firmware's LCD writes still work (passed on),
   and `fmx_fill` draws on the RP2354's side. `fmx_display(&io, false)` gives it back.

Rules:
- Main loop only, never from an interrupt: these are LCD transfers.
- The knock and every op at 10 MHz or less (the `slow` hook, which `fmx_client.c` calls around each op); the read at
  10 MHz or less, each clock phase at least 40 ns.
- The knock is a lease of `FMX_LEASE_MS` (1 s) from the last op. A mic feed renews it with every read; anything else
  (a display that is only passed through, an idle FM-1) calls `fmx_keepalive` at least every `FMX_KEEPALIVE_MS`
  (250 ms). When the lease lapses (the FM-1 reset, or went quiet) the RP2354 gives the panel and the card back and
  stops the mic: `fmx_id` then says no, and `fmx_open` knocks again.
- Read within 3 ms of an op that answers (`fmx_client.c` does it in 50 us); otherwise the reply is dropped.
- Switches change at the end of the op's selection: send `fmx_fill` in a later selection than `fmx_display(true)` (the
  client's own calls do).
- Nothing else on the LCD between an op that answers (`fmx_id`, `fmx_read_audio`) and its read: `fmx_client.c` does
  them back to back.
- The card belongs to the FM-1 unless it calls `fmx_card(&io, true)`, which it may only do with the card unmounted.
  To take it back: `fmx_card(&io, false)`, then `fmx_card_wait(&io, 1000)` before remounting. The RP2354 finishes a
  write in hand, unmounts its FatFs or drops its USB drive, and leaves the card idle with CRC checking off; only then
  does the switch go back (`FMX_ST_CARD` clears). If `fmx_card_wait` returns false, don't touch the card.
- The mic's rate is 44117.647 Hz (24 MHz / 544), the FM-1's own. A WAV holds a whole rate, so files say 44118 Hz.
- `fmx_audio_t.h.seq` numbers every sample since the mic started; a gap means samples were lost.

## Tested

`firmware/addon/tests/test_lcdproto.c` runs `fmx_client.c` and `mic_example.c` against the addon's protocol engine
(`lcdproto.c`) through a model of the LCD bus: stock panel traffic changes nothing, the knock, the ID, mic reads with
a gap, a WAV recording, display mode's pass-through and fills, the card and LED ops, an op cut short, every op at the
slow clock, the lease (renewed, lapsed, lapsing mid-transfer), a reply that times out, a knock through a waiting reply,
switches that wait for CS. `firmware/addon/tests/pio/lcd_bus.c` runs the receiver's and the sender's PIO programs in
epio and feeds the knock through the engine. The mic, the panel and FatFs are models, so the tests check the protocol,
not real audio or real hardware. The `slow` hook in `mic_example.c` (`fm1_sd_close(baud)` as the divider setter) has
not been run on an FM-1.
