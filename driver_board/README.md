# Driver board (USB2LT48)

The board between the USB2LPT 1.7 adapter and a LabTool-48 (LT48), or a
48LV. This is the board to build if you want to run your programmer
through USB2LT48.

**Status:** built, tested and in use.

![The driver board, 3D picture](Render3D.png)

## What it does

- Drives the LT48's lines through 74LVC07A open-collector drivers. They
  keep the LT48's 1K pull-ups from feeding the adapter's 3.3 V supply,
  and never drive an LT48 that is switched off.
- Holds nCommand in a latch (74LVC02A).
- Lets the firmware detect the board and a powered LT48 before it
  switches the board on. The adapter powers the board.

How it works is in the
[hardware description](../docs/specs/USB2LPT%20Release%201.7%20Hardware%20Description.md),
section 5.

## Connectors

| Connector | Goes to |
|---|---|
| J1, DB25 plug | the USB2LPT adapter |
| J2, DB25 socket | the LT48, through a parallel cable of at most 2 m |

## Files

| File | Contents |
|---|---|
| `USB2LT48.kicad_*` | KiCad project |
| `Schematic.pdf`, `Render3D.png` | Schematic and 3D picture |
| `USB2LT48-1V0-250411.zip` | Gerbers, drill files and BOM for ordering |
| `USB2LT48-*.gbr`, `USB2LT48-*.drl` | The Gerbers and drill files on their own |
| `USB2LT48 BOM.csv` | BOM with manufacturers and part numbers, for ordering (not in the zip) |
| `USB2LT48.csv` | The original BOM, as in the zip |
| `USB2LT48-top.pos`, `USB2LT48-bottom.pos` | Placement files |

The board can also be ordered from a PCBWay shared project: see
"Driver Board" in the [main README](../README.md#driver-board).

Not for the LabTool-48XP: that needs [another board](../driver_board_xp/README.md).
