# firmware/common: the FM-1 side

Code for FM-1 firmware that wants the addon's extras. It's plain C99, with no dependencies beyond the firmware's own
SD driver, and it assumes a little-endian CPU (the FM-1's pi32v2 is).

| File | What |
|---|---|
| `fmx_proto.h` | The protocol: how to recognise the addon (CID OID "FX", PNM "FMX01"), CMD56's argument, the pages (info, audio) and commands (mic start / stop, LED), their 512-byte layouts. Shared with the addon's firmware |
| `fmx_client.h/.c` | `fmx_detect`, `fmx_get_info`, `fmx_command`, `fmx_read_audio`, on four hooks (`fmx_io_t`) into the firmware's SD driver: send a command, read a data block, write one, deselect |
| `examples/mic_example.c` | Sample code: `fmx_mic_open` / `fmx_mic_close`, a live feed (`fmx_mic_pump` into an `fmx_ring_t`, `fmx_mic_sample` for the audio code), `fmx_mic_record` to a WAV file via FatFs, and the hooks for fm1-base's `device/sd.c` |

## Using it

1. Write the four hooks for your SD driver (`mic_example.c` has fm1-base's; Optimist's equivalents are noted there).
2. After the card mounts, call `fmx_mic_open(&io, gain)`. 0 means an ordinary SD card: carry on without a mic.
3. Read the mic from the main loop: `fmx_mic_pump` about 3 times per 60 Hz pass (each read is up to 248 samples, about
   5.6 ms). The addon buffers ~186 ms, so a slow pass loses nothing.
4. Use the samples: `fmx_mic_sample` in the audio callback, or `fmx_mic_record` to put them in a WAV file.

Rules:
- Only call these from the main loop, never from an interrupt: the SD bus is shared with the LCD, and the driver's
  sessions sit between LCD transfers.
- The mic's rate is 44117.647 Hz (24 MHz / 544), the FM-1's own, so no resampling is needed. A WAV can only hold a
  whole rate, so files say 44118 Hz.
- `fmx_audio_t.seq` numbers every sample since the mic started. A gap means samples were lost (`fmx_mic_record`
  fills gaps with silence; the ring counts them in `lost`).

## Tested

`firmware/addon/tests/` runs `fmx_client.c` against the addon's emulator through a simulated driver, and through
fm1-base's real `device/sd.c` (`tests/compat/test_fm1base.c`, which also runs `mic_example.c`). The mic itself is
mocked there, so the tests check the data path, not real audio.
