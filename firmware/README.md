# FX2 firmware extension

8051 assembly for **ASEM-51**, loaded at run time into the free RAM of a
USB2LPT 1.7 adapter (stock firmware USB2LPT2 of 2011-09-22) and hooked into
the stock opcode handler (002Fh) and main loop (0036h). Nothing is flashed.

| File | Contents |
|---|---|
| `usb2lt48.a51` | The extension |
| `fx2.inc` | FX2 registers used, with the names from the Cypress manual |
| `usb2lpt_stock.inc` | What the extension relies on in the stock firmware: hooks, free areas, variables, the hook calling convention |
| `test/sim8051.py` | Small 8051 emulator plus a model of the stock opcode loop, for testing on a PC |
| `test/sim_hw.py` | Pin model: ports, Driver Board and an LT48, with checks for electrical hazards and timing at the LT48 |
| `test/test_extension.py` | Tests for the current version (reads variable addresses from the .lst) |
| `test/measure_delays.py` | The pin delays of a build in FX2 cycles at the FX2's pins (for the timing sweep and the CRO) |
| `test/measure_turnaround.py` | Time from Busy low to the next strobe, per Receive Schedule, in the emulator |
| `lt48_test/lt48_timing.a51` | Not for the FX2: test handlers that run on the LT48's own MCU as soft opcodes 71h and 72h, for the timing sweep (`tools/timing_sweep.py`) |
| `test/test_lt48_timing.py` | Emulator tests of those handlers |
| `usb_speed/usb_speed.a51` | For tests: makes the FX2 connect again at USB full or high speed (`tools/usb2lt48_speed`); `test/test_usb_speed.py` tests it in the emulator |

The protocol is specified in `docs/specs/USB2LT48 Shim DLL to USB Protocol
Specification V1.0.md`; notes on writing this code are in
`docs/notes/extension-notes.md`.

## What it does

The current version is 0.27 (`EXT_VERSION`). The extension:

- answers every opcode the stock firmware passes on;
- enters and leaves USB2LT48_MODE: takes the pins over from the stock
  firmware and hands them back, and keeps the adapter's LEDs working
  meanwhile; or LOOPBACK, where no pin is touched and Busy is simulated;
- detects and powers the Driver Board, and monitors it and the LT48's power
  from the main-loop hook;
- runs data transfers: all Receive Schedules and Nibble options, assertion
  tests, Busy timeouts (timed with Timer 0);
- resets the LT48 through nReset and confirms it (LT48_RESET);
- checks its own code (CHECK_EXTENSION), the opcode "a" bit, the SequenceNumbers and
  the packing of every packet.

The header of `usb2lt48.a51` gives the details and what each version changed.

## Building, testing and loading

From the repository root:

```
tools\build_firmware.cmd                      (assemble, add the CRC: build\usb2lt48.hex, .lst)
python firmware\test\test_extension.py        (optional: run the tests on the PC)
python firmware\test\test_lt48_timing.py      (optional: the LT48 test handlers)
build\usb2lt48_load.exe                       (load into the adapter and self-test)
```

The loader is in `tools/usb2lt48_load/`. It writes the code first, then the
version block, patches the hooks last, reads everything back, and sends a few
test packets, including a code check (CHECK_EXTENSION) with one bit of the
stored CRC flipped and put back. `--unload` puts the stock hooks back;
unplugging the adapter does the same. The loader is only needed for firmware
work: the shim DLL carries the extension and loads it itself.
