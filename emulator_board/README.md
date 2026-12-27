# Emulator board

Test equipment for developers: it stands in for a LabTool-48XP, so the
[48XP driver board](../driver_board_xp/README.md) and its firmware can be
tested before anyone connects a real 48XP. You don't need it to use a
programmer.

It imitates only the 48XP's parallel port. It cannot program chips.

**Status:** being split into two separate PCBs. The two KiCad projects
here still hold both boards, so **don't order from them yet**. Version
20261227, both boards on one PCB joined by breakaway tabs, is complete and
has its manufacturing files: see the tag
[`emulator-board-20261227`](https://github.com/seang7493/usb2lt48/tree/emulator-board-20261227/emulator_board).
Nothing has been built, and the firmware is not written.

## The two boards

| Board | What it is |
|---|---|
| **RP2350** (`rp2350/`) | Carries a Waveshare RP2350-Plus module (Raspberry Pi Pico 2 pinout), which plays the 48XP: it answers the strobes and records what it sees. Probe points for GP28 and ground. |
| **XP_AFE** (`xp_afe/`) | The 48XP's analogue front end: series resistors, capacitors and 1K pull-ups to 5 V on the parallel port lines, with a test point on each side of every series resistor. |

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

| File | Contents |
|---|---|
| `rp2350/rp2350.kicad_*` | KiCad project of the RP2350 board |
| `xp_afe/xp_afe.kicad_*` | KiCad project of the XP_AFE board |

## Change log

- **20261227:** J1 pin 16 (nInitSel) is driven by GP27. The current 48XP
  driver board needs it held high, or it pulls both strobes low. Ground
  pads for the connector shells. The GP27 probe point is gone.
  The last version with both boards on one PCB.
- **20261222:** first version. Don't order it: J1 pin 16 is not connected.
