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
| `test/test_v01.py` | Tests for the current version |

The protocol is specified in `docs/specs/USB2LT48 Shim DLL to USB Protocol
Specification V0.1.md`; notes on writing this code are in
`docs/notes/extension-notes.md`.

## Current state: version 0.1

Answers every opcode the stock firmware passes on, but does not yet enter
USB2LT48_MODE. See the header of `usb2lt48.a51` for the exact behaviour.

## Building, testing and loading

From the repository root:

```
tools\build_firmware.cmd                      (assemble: build\usb2lt48.hex, .lst)
python firmware\test\test_v01.py              (optional: run the tests on the PC)
build\usb2lt48_load.exe                       (load into the adapter and self-test)
```

The loader is in `tools/usb2lt48_load/`. It writes the code first, then the
version block, patches the hook last, reads everything back, and sends a few
test packets. `--unload` puts the stock hook back; unplugging the adapter
does the same.
