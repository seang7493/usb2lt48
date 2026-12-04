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
| `test/sim_hw.py` | Pin model: ports, Driver Board and an LT48, with checks for electrical hazards and timing at the LT48 |
| `test/test_extension.py` | Tests for the current version (reads variable addresses from the .lst) |
| `test/measure_delays.py` | The pin delays of a build in FX2 cycles at the FX2's pins (for the timing sweep and the CRO) |
| `lt48_test/lt48_timing.a51` | Not for the FX2: test handlers that run on the LT48's own MCU as soft opcodes 71h and 72h, for the timing sweep (`tools/timing_sweep.py`) |
| `test/test_lt48_timing.py` | Emulator tests of those handlers |
| `usb_speed/usb_speed.a51` | For tests: makes the FX2 connect again at USB full or high speed (`tools/usb2lt48_speed`); `test/test_usb_speed.py` tests it in the emulator |

The protocol is specified in `docs/specs/USB2LT48 Shim DLL to USB Protocol
Specification V1.0.md`; notes on writing this code are in
`docs/notes/extension-notes.md`.

## Current state: version 0.7

Version 0.7: on the pins, one tight loop per Receive Schedule "mid" action
from Busy low to the next strobe; about twice as fast per strobe
(`docs/notes/extension-notes.md`, "the critical path";
`test/measure_turnaround.py` measures it in the emulator).

Version 0.6: with StrobeCount 0, FinalTest and FinalRead wait for Busy and
then test or read the "over" byte (shim spec 4.5); before, they only waited.

Answers every opcode the stock firmware passes on. Enters and leaves
USB2LT48_MODE on the pins (taking them over from the stock firmware and
handing them back), detects and powers the Driver Board, monitors it from
the main-loop hook, and runs data transfers on the real pins; or in
LOOPBACK, where no pin is touched. Stores the configuration values, and
applies the a-bit rule including RECOVERY_RESYNC. Data transfer operations run end to end in loopback: all
Receive Schedules and Nibble options, assertion tests (ArrayTest periodic),
the BAD_PACKING checks, and the reply header backpatched at the end.
Busy waits are timed with Timer 0 and end in BUSY_TIMEOUT when
BusyDurationTimeout runs out; in loopback Busy is simulated
(LoopbackBusyDuration). See the header of
`usb2lt48.a51` for the exact behaviour.

## Building, testing and loading

From the repository root:

```
tools\build_firmware.cmd                      (assemble, add the CRC: build\usb2lt48.hex, .lst)
python firmware\test\test_extension.py        (optional: run the tests on the PC)
python firmware\test\test_lt48_timing.py      (optional: the LT48 test handlers)
build\usb2lt48_load.exe                       (load into the adapter and self-test)
```

The loader is in `tools/usb2lt48_load/`. It writes the code first, then the
version block, patches the hook last, reads everything back, and sends a few
test packets, including a code check (CHECK_EXTENSION) with one bit of the
stored CRC flipped and put back. `--unload` puts the stock hook back; unplugging the adapter
does the same.
