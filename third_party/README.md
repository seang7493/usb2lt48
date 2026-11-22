# third_party (local only)

Put local copies of third-party sources here. Everything in this folder
except this file is ignored by git.

Expected for development:

| Folder | Contents | Author |
|---|---|---|
| `usb2lpt/firmware/` | `USB2LPT2.A51` (2011-09-22), `EZUSBFX2.MCU`, `MAKROS.I51` | haftmann#software (`EZUSBFX2.MCU`: R. Fourre / W.W. Heinz) |
| `usb2lpt/driver/` | `Usb2lpt.c`, `Usb2lpt.h` | haftmann#software |

The firmware extension in `firmware/` assembles against the stock firmware's
symbol layout, so the exact version matters. Record any other version you
test with in `docs/notes/`.
