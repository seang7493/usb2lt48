# third_party (local only)

Put local copies of third-party sources here. Everything in this folder
except this file is ignored by git.

Expected for development:

| Folder | Contents | Author |
|---|---|---|
| `usb2lpt/src/firmware/` | `USB2LPT2.A51` (2011-09-22), `EZUSBFX2.MCU`, `MAKROS.I51` | haftmann#software (`EZUSBFX2.MCU`: R. Fourre / W.W. Heinz) |
| `usb2lpt/src/sys/` | `Usb2lpt.c`, `Usb2lpt.h` | haftmann#software |
| `asem51/` | ASEM-51 v1.3 for Windows (`ASEMW.EXE`), needed to assemble the firmware | W.W. Heinz |

The USB2LPT sources are only for reading; no build needs them. The firmware
extension relies on fixed addresses in the stock firmware
(`firmware/usb2lpt_stock.inc`), so the exact version matters. Record any other version you
test with in `docs/notes/`.
