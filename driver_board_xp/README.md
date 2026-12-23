# 48XP driver board (USB2LT48_XP)

An experimental driver board for the LabTool-48XP, to go between the
USB2LPT 1.7 adapter and the programmer. The 48XP uses the parallel port
differently from the LabTool-48 (LT48), so the
[LT48's driver board](../driver_board/README.md) does not fit it.

**Status:** designed, not tested. **USB2LT48 does not support the 48XP**:
there is no firmware for this board yet, and nobody has tried it on a
48XP. Don't build it expecting a working programmer.

![The 48XP driver board, 3D picture](USB2LT48_XP.png)

## What it does

- Lets the adapter both write to and read from the data lines (EPP),
  through 74LVC06A open-drain drivers and a 74LVC541A read buffer.
- Makes the 48XP's address strobe, data strobe and nWrite from three
  lines of the adapter: strobe, output enable and direction.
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

## R8 or R9: never both

R8 and R9 choose when nWrite goes low. Fit **one** of them (100R). With
both, two outputs drive against each other.

| Fitted | nWrite is low |
|---|---|
| R8 (JW1, the default) | for the whole write phase |
| R9 (JWS) | only during a write strobe |

R9 is marked `D.N.P.` (do not populate), but is still listed in the BOM
and the placement file: tell an assembly house to leave it off.

## Files

| File | Contents |
|---|---|
| `USB2LT48_XP.kicad_*` | KiCad project |
| `USB2LT48_XP Schematic.pdf`, `USB2LT48_XP.png` | Schematic and 3D picture |
| `USB2LT48_XP-*.gbr`, `USB2LT48_XP-*.drl` | Gerbers and drill files |
| `USB2LT48_XP.csv` | BOM |
| `USB2LT48_XP-all.pos` | Placement file |
| `USB2LT48_XP 39x39mm 20261222.zip` | The files for the board maker |

The [emulator board](../emulator_board/README.md) is for testing this one.
