# FatFs R0.15 with patch1 (ChaN)

Unmodified copies of `ff.c`, `ff.h`, `ffunicode.c`, `diskio.h` and `00history.txt` from FatFs R0.15 w/patch1
(http://elm-chan.org/fsw/ff/), taken from `.toolchain/no-OS-FatFS/src/ff15/source/` (carlk3's library, which ships
ChaN's sources as they are). `LICENSE.txt` is ChaN's licence (a 1-clause BSD style: keep the notice in source
redistributions; no notice is needed for binaries).

Not copied: `ffsystem.c` (only for FF_USE_LFN 3 or FF_FS_REENTRANT, both off here) and ChaN's example `diskio.c`.
Ours are `../../src/ffconf.h` (the configuration) and `../../src/diskio.c` (the glue to `sd_spi.c`).

SHA-256 of the copies, to check them against the originals:

| File | SHA-256 |
|---|---|
| `ff.c` | `cd849b935e2c41f294e1f5420754a61df92a96044fd885d0346cf33c4a755ef8` |
| `ff.h` | `d8a6671be75cc8ce2e4ebf79edd3bcc37a28676060a90de5d43604208464e3f9` |
| `ffunicode.c` | `3f1632c1f1e64b0b683b0d7e51341b9870728f398604869dd8211f1819509a8e` |
| `diskio.h` | `c3fe4b9ff54b4d7c2292722e5d2bb6ad174e096c347fa34c7eafbfaa8bd5464f` |
