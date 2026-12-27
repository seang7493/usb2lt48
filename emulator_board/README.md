# Emulator board

Test equipment for developers: it stands in for a LabTool-48XP, so the
[48XP driver board](../driver_board_xp/README.md) and its firmware can be
tested before anyone connects a real 48XP. You don't need it to use a
programmer.

It imitates only the 48XP's parallel port. It cannot program chips.

It is two separate PCBs, joined by a cable.

**Current version: 20261227**, both boards. The design is complete, but
nothing has been built, and the firmware is not written.

## The two boards

| Board | What it is |
|---|---|
| **RP2350** (`rp2350/`) | Carries a Waveshare RP2350-Plus module (Raspberry Pi Pico 2 pinout), which plays the 48XP: it answers the strobes and records what it sees. Probe points for GP28 and ground. |
| **XP_AFE** (`xp_afe/`) | The 48XP's analogue front end: series resistors, capacitors and 1K pull-ups to 5 V on the parallel port lines, with a test point on each side of every series resistor. |

The RP2350 board:

![The RP2350 board, 3D picture](rp2350/rp2350%20Render3D.png)

The XP_AFE board:

![The XP_AFE board, 3D picture](xp_afe/xp_afe%20Render3D.png)

## How it is connected

It needs **two** 48XP driver boards: the one under test, and a second one
turned round, which buffers the data lines for the RP2350.

```
USB2LPT adapter
      |
48XP driver board (under test)
      |  DB25 cable, plug to plug
      J5
   XP_AFE  J4 ------ DE9 cable, 1 to 1 ------ J2  RP2350 --- USB to the PC
      J3                                      J1
      |                                       |
      J2 --- second 48XP driver board ------ J1
```

| Connector | Board | Goes to |
|---|---|---|
| J5, DB25 socket | XP_AFE | J2 of the driver board under test |
| J3, DB25 plug | XP_AFE | J2 of the second driver board |
| J1, DB25 socket | RP2350 | J1 of the second driver board |
| J2, DE9 socket | RP2350 | J4 on the XP_AFE |
| J4, DE9 plug | XP_AFE | J2 on the RP2350 board |

The DE9 cable carries the strobes, nInit, nPresent, 5 V for the pull-ups
and ground.

Beside each connector is a plated hole for grounding its metal shell with
a short hand-soldered wire: TP26 (J5), TP27 (J3), TP30 (J4), TP31 (J1)
and TP32 (J2). They are optional, and not in the BOM.

## Before you switch it on

- **The second driver board needs R9 fitted and R8 left off.** Otherwise
  it drives nWrite against the board under test.
- **Don't leave a 5 V source on J5 while the RP2350's USB is unplugged.**
  Its pins are 5 V tolerant only while it is powered. Wired as designed,
  this takes care of itself: the XP_AFE's pull-ups get their 5 V from the
  RP2350's USB, over the DE9 cable, so both lose power together. It
  matters if you power the XP_AFE from another supply, or connect
  something to J5 that puts out 5 V itself.
- **GP26, GP27 and GP28 are never 5 V tolerant.** Connect at most 3.3 V to the
  GP28 probe point.

The GPIO assignment, and what the firmware must do, are in the
[scoping note](../docs/notes/lt48xp-scoping.md), "The emulator board".

## Files

`rp2350/` and `xp_afe/` hold the same set of files, named after the
folder:

| File | Contents |
|---|---|
| `*.kicad_*` | KiCad project |
| `* Schematic.pdf`, `* Render3D.png` | Schematic and 3D picture |
| `*.gbr`, `*.drl`, `*-job.gbrjob` | Gerbers, drill files and Gerber job file |
| `* BOM.csv` | BOM with manufacturers and part numbers, for ordering |
| `rp2350.csv`, `xp_afe.csv` | BOM as KiCad exports it |
| `*-all.pos` | Placement file (without the test points and shell pads) |
| `emulator_rp2350_62x51mm_20261227.zip`, `emulator_xp_afe_56x51mm_20261227.zip` | The files for the board maker |

The PCB must be 1.6 mm thick, as the connectors straddle its edge. The
files don't say so: give it with the order.

## Two ways to order it

Version 20261227 exists in two forms. They are **electrically the same**:
the same parts, reference designators, connections and tracks. Order
whichever your board maker charges less for.

| | Two separate PCBs | One PCB with breakaway tabs |
|---|---|---|
| Git tag | [`emulator-board-20261227-split`](https://github.com/seang7493/usb2lt48/tree/emulator-board-20261227-split/emulator_board) | [`emulator-board-20261227`](https://github.com/seang7493/usb2lt48/tree/emulator-board-20261227/emulator_board) |
| Zips for the board maker | `emulator_rp2350_62x51mm_20261227.zip` and `emulator_xp_afe_56x51mm_20261227.zip` | `emulator_board_120x51mm_20261227.zip` |
| Size | 61.8 x 51 mm and 56 x 51 mm | 119.8 x 51 mm; snap it apart along the tabs |

They differ only in the board outline: the breakaway form has a slot and
two perforated tabs between the boards. The files in this folder are the
two separate PCBs. Later changes are made only to those, so the breakaway
form stays at version 20261227.

## Change log

- **20261227, two PCBs:** the same circuit and layout, cut into two boards,
  because board makers may charge much more for breakaway tabs.
- **20261227, one PCB:** both boards joined by breakaway tabs. J1 pin 16
  (nInitSel) is driven by GP27: the current 48XP driver board needs it
  held high, or it pulls both strobes low. Ground pads for the connector
  shells. The GP27 probe point is gone.
- **20261222:** first version. Don't order it: J1 pin 16 is not connected.
