# FX2 firmware extension

8051 assembly for **ASEM-51**, loaded at run time into the free RAM of a
USB2LPT 1.7 adapter (stock firmware USB2LPT2 of 2011-09-22) and hooked into
the stock opcode handler at 002Fh. Nothing is flashed.

| File | Contents |
|---|---|
| `usb2lt48.a51` | The extension |
| `fx2.inc` | FX2 registers used, with the names from the Cypress manual |
| `usb2lpt_stock.inc` | What the extension relies on in the stock firmware: hooks, free areas, variables, the hook calling convention |
| `test/sim8051.py` | Small 8051 emulator plus a model of the stock opcode loop, for testing on a PC |
| `test/test_extension.py` | Tests for the current version (reads variable addresses from the .lst) |

The protocol is specified in `docs/specs/USB2LT48 Shim DLL to USB Protocol
Specification V0.1.md`; notes on writing this code are in
`docs/notes/extension-notes.md`.

## Current state: version 0.4

Answers every opcode the stock firmware passes on. Enters and leaves
USB2LT48_MODE with LOOPBACK only (no pin is touched), stores the
configuration values, and applies the a-bit rule including
RECOVERY_RESYNC. Data transfer operations run end to end in loopback: all
Receive Schedules and Nibble options, assertion tests (ArrayTest periodic),
the BAD_PACKING checks, and the reply header backpatched at the end.
A simulated Busy (LoopbackBusyDuration) is timed with Timer 0 and ends in
BUSY_TIMEOUT when BusyDurationTimeout runs out. See the header of
`usb2lt48.a51` for the exact behaviour.

## Building, testing and loading

From the repository root:

```
tools\build_firmware.cmd                      (assemble: build\usb2lt48.hex, .lst)
python firmware\test\test_extension.py        (optional: run the tests on the PC)
build\usb2lt48_load.exe                       (load into the adapter and self-test)
```

The loader is in `tools/usb2lt48_load/`. It writes the code first, then the
version block, patches the hook last, reads everything back, and sends a few
test packets. `--unload` puts the stock hook back; unplugging the adapter
does the same.
