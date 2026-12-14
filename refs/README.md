# Reference repositories

Shallow clones taken 2026-11-30, `.git` removed. Each keeps its own licence; nothing here is ours. Re-clone from
the URL to update.

| Folder | Source | Licence | Why it's here |
|---|---|---|---|
| `jvitkauskas_m-card` | https://github.com/jvitkauskas/m-card | CC0-1.0 | Original SD addon: KiCad board (generated from Python), BOM, J12 tap circuit |
| `w0ts_optimist` | https://github.com/w0ts/optimist | GPL-3.0 | Optimist firmware; `hardware/` has the larger SD board, tray, J12 measurements and bench notes |
| `w0ts_fm1-base` | https://github.com/w0ts/fm1-base | MPL-2.0 | Firmware base with SD support |
| `w0ts_felucca-bsp` | https://github.com/w0ts/felucca-bsp | MPL-2.0 | Bare-metal BSP: `boards/fm1/` drivers, `docs/BOARD_IO.md` |
| `jvitkauskas_m-bootloader` | https://github.com/jvitkauskas/m-bootloader | MIT | Bootloader with SD boot (was `w0ts/m-bootloader`, gone by 2026-12-15; not re-fetched under the old name) |
| `jvitkauskas_m-apps` | https://github.com/jvitkauskas/m-apps | see LICENSE | SD launcher and apps |
| `jvitkauskas_clean-flash` | https://github.com/jvitkauskas/clean-flash | none stated | Firmware image format draft |
| `isod89_sloop-fm1` | https://github.com/isod89/sloop-fm1 | GPL-3.0 | SLOOP groovebox firmware (likely target) |
| `isod89_clipper-fm1` | https://github.com/isod89/clipper-fm1 | see LICENSE | SLOOP-derived synth firmware |
| `aroum_fm1-custom-fw` | https://github.com/aroum/fm1-custom-fw | none stated | `REVERSE_ENGINEERING.md`: full QFN-48 pin allocation; `HARDWARE_MODS.md` |
| `AL-255_FM-1-RE` | https://github.com/AL-255/FM-1-RE | see LICENSE | Stock firmware RE; `docs/io/03-audio-dac.md` has codec/ADC registers |
| `ip2k_lunar-modulator` | https://github.com/ip2k/lunar-modulator | see LICENSE | `docs/01-hardware.md`: parts list from photos, I2S DAC notes |
| `joakimeriksson_fm1-emu` | https://github.com/joakimeriksson/fm1-emu | see LICENSE | Emulator, useful for firmware work without hardware |
| `kagaimiq_jielie` | https://github.com/kagaimiq/jielie | none stated | General JieLi chip notes |
| `cicloid_awesome-fm-1` | https://github.com/cicloid/awesome-fm-1 | see LICENSE | Index of FM-1 projects |
| `maxfridbe_mvave-fm1` | https://github.com/maxfridbe/mvave-fm1 | see LICENSE | Backup / flash / recovery workflow |
| `fm1-dev_wiki` | https://github.com/fm1-dev/wiki | CC BY-SA 4.0 (text, photos) | Community wiki (fetched 2026-12-15): `docs/img/teardown/` has photos of two units' boards, front and back, labelled and close up; `docs/Teardown.md` names the parts; `docs/Clocks-and-Power.md` the I/O voltage |

The JieLi docs in `../docs/soc-ac791n/` come from the AC79 SDK mirror at
https://github.com/amitv87/fw-AC79_AIoT_SDK (branch `release/AC79NN_SDK_V1.2.0`, Apache-2.0). JieLi's own SDK is on
Gitee: https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK
