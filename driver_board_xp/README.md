# 48XP driver board (USB2LT48_XP)

An experimental driver board for the LabTool-48XP, to go between the
USB2LPT 1.7 adapter and the programmer. The current version is
**20261226**; the date is printed on the board.

The 48XP uses the parallel port differently from the LabTool-48 (LT48), so
the [LT48's driver board](../driver_board/README.md) does not fit it.

**Status:** designed, not built or tested. **USB2LT48 does not support the
48XP**: there is no firmware for this board yet, and nobody has tried it on
a 48XP. Don't build it expecting a working programmer.

![The 48XP driver board, 3D picture](USB2LT48_XP%20Render3D.png)

## What it does

- Lets the adapter both write to and read from the data lines (EPP),
  through 74LVC06A open-drain drivers and a 74LVC541A read buffer.
- Makes the 48XP's address strobe, data strobe and nWrite from three
  lines of the adapter: strobe, output enable and direction.
- Resets the 48XP, by pulling both strobes and nInit low together.
- Holds the strobes off while the board's power is switched.
- Lets the firmware detect the board and a powered 48XP before it
  switches the board on, as on the LT48's board. The adapter powers it.

The logic and the reasons for it are in the
[scoping note](../docs/notes/lt48xp-scoping.md).

## Connectors

| Connector | Goes to |
|---|---|
| J1, DB25 plug | the USB2LPT adapter |
| J2, DB25 socket | the 48XP |

The round pads TP1 (next to J2) and TP2 (next to J1) are for grounding the
connectors' metal shells: solder a short wire from the pad to the shell.
TP3 is a second one for J2. No part is fitted there. The holes are 0.7 mm.

## R8 or R9: never both

R8 and R9 choose when nWrite goes low. Fit **one** of them (100R). With
both, two outputs drive against each other.

| Fitted | nWrite is low |
|---|---|
| R8 (JW1, the default) | for the whole write phase |
| R9 (JWS) | only during a write strobe |

R9 is marked `D.N.P.` (do not populate): tell an assembly house to leave
it off.

## Files

| File | Contents |
|---|---|
| `USB2LT48_XP.kicad_*` | KiCad project |
| `USB2LT48_XP Schematic.pdf`, `USB2LT48_XP Render3D.png` | Schematic and 3D picture |
| `USB2LT48_XP-*.gbr`, `USB2LT48_XP-*.drl`, `USB2LT48_XP-job.gbrjob` | Gerbers, drill files and Gerber job file |
| `USB2LT48_XP BOM.csv` | BOM with manufacturers and part numbers, for ordering |
| `USB2LT48_XP.csv` | BOM as KiCad exports it |
| `USB2LT48_XP-all.pos` | Placement file (without R9 and the shell pads) |
| `USB2LT48_XP 39x39mm 20261226.zip` | The files for the board maker |

Order the board 1.6 mm thick: the connectors straddle its edge. The zip does
not say so.

The [emulator board](../emulator_board/README.md) is for testing this one.

## Change log

**20261226** (current)

- Added the 48XP's reset. A test on a real 48XP showed that it needs
  both strobes and nInit (pins 14, 17 and 16) low together.
- The FX2's pin 16 is now nInitSel, active low: low pulls both strobes
  low, and with RnW_DnA high also nInit.
- New parts: U7 (74LVC32A), U9 (74LVC1G02), Q6, R17 and R18.
- Added pads for grounding the connector shells (TP1 to TP3).

**20261222**

- First design, never built. Replaced by 20261226 because it could not
  pull both strobes low at once. Its files are in git under the tag
  `xp-board-20261222`.
