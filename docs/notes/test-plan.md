# USB2LT48 test plan

Status: written 2026-11-24, before anything was built. Layers 1 to 4 and the
tests of sections 7.1 to 7.4 have since been built and run; the results are in
`usb2lpt-findings.md`. Not run: USB hubs, CPU load, Windows XP and 11. Programming: one flash chip so far (findings, 2026-12-08).

## 1. The problem

LT48WDR.exe can't be used to test the shim and the FX2 extension
completely:

- It only issues the transfer types (TTs) that the device libraries for
  the chips being programmed happen to use. We don't know how to make it
  produce all of them.
- It can't produce the error paths on demand: Busy timeouts, failed
  assertions, resume after a timeout, aborts with operations in flight.
- There is no reference system to compare against: no PC with a
  suitable parallel port and a Windows version on which the original
  driver runs is available.

So the shim and the extension are tested in layers, most of them without
the LT48 or the FX2. The real application is the last step, a smoke test
rather than the coverage test.

## 2. Overview

| Layer | What runs | Hardware | Tests |
|---|---|---|---|
| 1 | Shim core, linked into a test program | none | TT → packet encoding, reply → result decoding, error and resume handling |
| 2 | Reference model of the original kernel plugin + simulated LT48 | none | The shim's results against what the original driver would have returned |
| 3 | FX2 extension in an 8051 simulator + simulated LT48 | none | Byte loop, Receive Schedules, assertions, aborts, timeouts |
| 4 | Shim + real FX2 + real LT48 running a test program | all | Everything end to end, with known answers |
| 5 | LT48WDR.exe with the shim | all | Smoke test, and recordings for layers 1 and 2 |
| S | Stress tests (section 7) | FX2, then all | Pseudo-random data at full speed for hours: bit faults, lost or repeated packets, hangs |

Layers 1–3 run on any PC (layer 3 also in the Linux workspace) and
belong in an automated test run.

## 3. Layer 1: shim core tests

**Structure this requires.** The shim is split into:

- a thin **hooking layer**: CreateFileA / DeviceIoControl / CloseHandle,
  patched in LT48WDR.exe's import table only, plus the WinDriver IOCTL
  dispatch. The device-library DLLs are not hooked: the application gives
  them wrapper functions for the driver, and it is very unlikely that they
  call the driver directly. (Process-wide inline hooks, suggested in the
  round-1 review, are deferred unless that turns out to be wrong.);
- a **core** with no Windows dependencies beyond plain C, that turns
  `(TransferType, LtTransfer_t)` into USB2LT48 packets and turns reply
  packets back into the `LtTransfer_t` results (BufferPtr, RequestSize,
  ResumeData, return code);
- a **transport** below the core (the real one calls IOCTL_VLPT_OutIn;
  test ones are scripted or simulated).

The test program links the core with a scripted transport.

**Normal-DLL mode.** The shim DLL is also usable as an ordinary DLL,
without the shim loader: a program (the test harness, or any other tool)
loads it with LoadLibrary and calls exported functions directly. Loading
the DLL must therefore not install any hooks by itself. Hooks are only
installed when the shim loader asks for it, through an exported function
called after injection (which also keeps hook installation out of
DllMain).

The exported API copies the **signatures of the Windows calls** the
application uses on the old driver: `CreateFileA`, `DeviceIoControl` and
`CloseHandle`, under the DLL's own names (prefix T.B.D., e.g.
`U48_DeviceIoControl`), same parameters, same `WINAPI` calling convention,
same return values and `SetLastError` codes. Code written for the old
WinDriver kernel driver then works with the DLL after renaming the three
calls. The hooks installed by the loader are thin wrappers that pass calls
on `\\.\WINDRVR` handles to these same functions, so the hooked and the
direct paths run the same code, and recorded application traffic can be
replayed through the plain DLL unchanged.

**Handles.** The DLL's CreateFileA returns a real handle to the NUL
device (`\\.\NUL`, opened non-inheritable), so the application can pass
it to any Windows function without harm. The DLL keeps a table of these
handles; its DeviceIoControl and CloseHandle (and the hooks) route a call
to the USB2LT48 session only if the handle is in the table, and pass
anything else on unchanged. Points to watch:

- The entry is removed from the table *before* the NUL handle is really
  closed, because Windows may reuse the handle value straight away.
- If the handle is closed some other way (plain CloseHandle in normal-DLL
  mode, or NtClose), the table entry goes stale and the value may later
  belong to an unrelated object. The DLL can check that a handle still
  refers to `\Device\Null` (NtQueryObject, available on XP) before using
  it. In normal-DLL mode the caller must use the DLL's CloseHandle.
- A duplicated handle (DuplicateHandle) is not in the table, so calls on it
  reach the real NUL device and fail harmlessly.

**OVERLAPPED is not supported.** The DLL's DeviceIoControl fails with
ERROR_NOT_SUPPORTED if lpOverlapped is not NULL; every call completes
synchronously. (The application never passes one.) FILE_FLAG_OVERLAPPED
in CreateFileA is accepted and ignored, because the application opens
`\\.\WINDRVR` with that flag but still passes NULL to DeviceIoControl.

**CreateFileW too.** The DLL exports both `CreateFileA` and
`CreateFileW`, so code written for the old driver can use either form. Only
the forms LT48WDR.exe actually imports are patched in its import table
(CreateFileA, according to the driver spec). Each hooked call is handled by
the DLL only if it opens `\\.\WINDRVR`; everything else goes to the
original function.

**Tests:**

- Every TT, gen 1 and gen 2, with typical parameters: check the packets
  produced byte for byte against expected values.
- Boundary sizes: RequestSize 0, 1, 254, 255, 256, 7FFFh; vectors that
  must be split across operations and USB packets; packets filled exactly
  to the reply-size limit.
- Assertion counter carried across operations and packets.
- Replies fed back from a script: SUCCESS, ASSERT_FAILED at the first,
  a middle and the last byte, BUSY_TIMEOUT at StrobeCount 0, k and n,
  BAD_* codes, short replies, missing sequence numbers, replies out of
  order.
- Resume: a TT that timed out is restarted with the returned BufferPtr,
  RequestSize and ResumeData, and the combined result equals an
  uninterrupted run.
- Abort handling: the opcode "a" bit toggles, operations already in flight are
  accounted for, and the next transfer starts clean.

## 4. Layer 2: reference model

A small C model of the original kernel plugin, written from the Device
Driver Interface Specification. For each TT it does what the old driver
did: port reads and writes on a **simulated parallel port**, with the
polling loop and the timeout counted the way the old driver counted it.

The simulated parallel port is connected to a **simulated LT48**:

- Busy goes high after each strobe and drops after a configurable time
  (per byte, or from a script);
- Busy can be made to stay high forever (hung LT48);
- the returned byte for each strobe comes from a script, or by default
  echoes the byte sent;
- in Command Mode it can apply a pass/fail rule (bit 0) to test assertions;
- it records every byte it received, with nCommand, in order.

The same simulated LT48 is also attached behind the shim, through a
transport that runs the USB2LT48 protocol in C (a software FX2). Each
test runs a TT through both paths and compares:

- the `LtTransfer_t` results returned to the application;
- the byte stream the LT48 received (bytes and nCommand);
- for errors: which byte failed, and where a timeout left the transfer.

Writing the model is also a review of the driver spec: anything the model
can't decide from the spec is a gap in the spec.

The software FX2 is a test fixture, not product code. Layer 3 replaces it
with the real extension.

## 5. Layer 3: FX2 extension in an 8051 simulator

Run the assembled extension (together with the stock firmware image) in
an 8051 simulator, for example ucsim (s51) from SDCC. The simulated LT48
from layer 2 is connected to the simulated port pins: port B (data), PA0
nStrobe, PA1 nReset, PA2 nCommand, PA3 BackMux, PD7 Busy, PD3–PD6
BackData, PD0–PD2 for the driver board detect.

Packets go in through a simulated EP2 buffer and replies come out of EP6.
Exactly how depends on what the simulator can model for the FX2's USB
registers. If it can't, a small test entry point in the extension can call
the hook directly with a packet in XRAM.

Tests: the same scripts as layer 2, plus:

- ChangeOperatingMode entry and exit, including NO_DRIVER_BOARD and
  LT48_UNPOWERED;
- pin sequencing: CTL0–2 and PA0/1/3 never both driving; nStrobe pulse
  width; the delay before the first Busy sample after releasing nStrobe;
- BAD_MODE, BAD_OPCODE, BAD_PARAMETER, BAD_PACKING;
- the reply-size limit per operation and per USB packet;
- timeouts, with the timeout count multiplied by BUSY_TIMEOUT_SCALE.

Timing in the simulator is only approximate. Real timing is measured in
layer 4.

Done differently from the plan above: `firmware/test/sim8051.py` is our
own small emulator, and `firmware/test/sim_hw.py` models the pins, the
Driver Board and an LT48 (a byte per strobe, Busy for a set time, a reply
on the nibbles), with the delays of the open-collector edges. It records
electrical hazards (PA and CTL driving one pin, PD1 powering no board) and
timing violations at the LT48 (strobe width, data setup and hold, Busy
sampled too early, a strobe while Busy is high). The tests in
`test_extension.py` check that both stay empty.

## 6. Layer 4: hardware in the loop

Shim core + real transport + FX2 with the extension + driver board + LT48.

**LT48 test program.** The LT48 runs code uploaded by the PC (soft opcodes
LABTOOL_OP_70..77, code at XMem/CMem 4000h–47FFh). A small LT48-side test
program would make every TT testable with known answers:

- echo the byte received (or a function of it, e.g. its complement, so
  stuck bits show);
- hold Busy for a time given in the data;
- never release Busy (timeout test);
- return a chosen pass/fail pattern (assertion tests);
- count bytes received, to check nothing was lost or repeated.

**Clean-room note.** Writing this program needs the calling interface of
the soft opcodes: entry point, how the program receives bytes, returns
data and releases Busy. To keep with the project's working principle,
this interface is written up as behaviour in the Parallel Interface
Specification (by the author, who holds the firmware analysis). The
program is then written from that specification. Alternatively the author
writes this one small program himself.

**Also measured here:** the timings marked T.B.C. in the parallel spec,
the Busy-sampling delay, driver board power-up and settling (scope), the
real value for BUSY_TIMEOUT_SCALE, and throughput with 2–4 packets in
flight.

## 7. Stress tests

Pseudo-random data flows in each direction at the highest possible speed
for a long time (hours, overnight), and every byte is checked. The aim is
to find faults that functional tests with known small data sets won't
show: single bit errors, lost, repeated or reordered packets, hangs, and
timing margins that only fail now and then.

Two stages, each a separate tool mode:

### 7.1 USB transport only (FX2, no driver board or LT48)

Tests the USB link, usb2lpt.sys, the shim's posted-read machinery and
the extension's packet handling.

**Main mode: the FX2 simulates an LT48 that returns what it was sent.**
Transfer types 1C, 38 and 45 already exchange data in place: each byte
from the buffer is sent with a strobe, and what comes back replaces it in
the same buffer. With a **loopback setting** in the extension (proposed:
a diagnostic flag in ChangeOperatingMode, T.B.D.), every read opportunity
returns the byte the FX2 last put on the data lines, instead of reading
the pins, and Busy is always ready. The driver board and LT48 are not
touched and need not be connected.

The test then runs through the real path end to end: the shim core
encodes ordinary data-transfer operations, the FX2 executes them, and the
shim decodes the replies. Using the full-byte form (Receive Byte,
ArrayRead) gives 8 bits in each direction for every byte. Every other
Receive Schedule and nibble option can be run the same way, and the
result is always predictable from the data sent.

Later extensions of the same setting: a simulated Busy time, and a Busy
that never clears, to test timeouts and resume on real USB without an
LT48. Done in extension v0.4 as LoopbackBusyDuration (shim spec 4.4.1),
with the stress tool's `--busy` and `--inject-timeouts` options.

**Additional modes**, if a fault needs to be located (numbers T.B.D.):

- **Generate (IN only):** the FX2 produces pseudo-random data from a seed
  in the request; the PC checks it.
- **Check (OUT only):** the PC sends pseudo-random data; the FX2 checks
  it, or returns a CRC-16 of each block, and reports the result.

Loopback can't say which direction a fault happened in; these two can.

Rules for the data and the bookkeeping:

- The generator is a simple LFSR or xorshift that the 8051 can run
  cheaply. Each packet is **seeded from its sequence number**, so a lost
  or repeated packet is reported as exactly that and does not throw every
  later comparison out of step.
- Packet sizes include the edge cases (1, 63, 64, 65, 511, 512 bytes)
  mixed with random sizes, and runs at fixed full size for maximum
  throughput.
- Requests are kept in flight at the depth the shim will use (2–4) and
  also deeper, using the decoupled OUT-only / IN-only model.
- Counted and reported: packets and bytes each way, bit errors (with
  position and pattern of the first few), lost, repeated and out-of-order
  sequence numbers, timeouts, failed calls, throughput, and a histogram of
  reply latency. Progress is printed regularly so a run can be stopped at
  any time with a result.

### 7.2 Through the driver board and LT48

Tests the parallel link: data lines, the nibble return path (BackMux,
BackData), the Busy handshake and the driver board's open-collector
edges. Needs the LT48 test program of layer 4 with an echo function
(preferably returning a function of the byte, such as its complement, so
a stuck or shorted line shows up), and the shim core with the real
transport.

- Data: pseudo-random, plus patterns aimed at the hardware: walking ones
  and zeros, 00h/FFh alternating (all lines switching together, ground
  bounce), 55h/AAh (adjacent lines switching opposite ways, crosstalk).
- Both nCommand levels, Receive Schedules with and without returned
  data, and long runs of 255-strobe operations.
- **Margin test:** shorten the delays (strobe width, Busy-sampling delay,
  BackMux settling) step by step, to find where errors start. The nominal
  delays should have a clear margin; how much is the useful result of this
  test. Done as `tools/timing_sweep.py`: each step is a firmware variant
  built with one delay changed (exact FX2 cycles, `/DEFINE:SET_...`), so
  the code measured is the code that ships, with no diagnostic setting in
  the extension. The LT48 checks every strobe itself, with our own soft
  opcodes (`firmware/lt48_test/`): a count and a pattern compare on the
  LT48 side for strobes, a pattern of replies for the nibble reads.
  `test_timing controls` proves the check catches a damaged byte and
  missing strobes. Only the test burst runs on the variant; everything in
  command mode runs on the default firmware, since a lost strobe inside an
  ordinary command would turn the bytes after it into opcodes.
- Conditions worth varying: a USB hub in between, other USB traffic on
  the same controller (for example copying to a USB disk), and CPU load on
  the PC. Decided (2026-11-28, owner): not run. A failure there would be
  in the USB stack or the host, outside this project's control, and the
  shim already recovers from USB faults (shim README).

**Cable lengths.** Run the margin test and a long stress run with each
parallel cable between the driver board and the LT48: none (driver board
plugged straight in), 0.3 m, 1.2 m, 1.8 m and 10 m. Optionally also with
a cable between the FX2 and the driver board instead. What to expect and
look for:

- Propagation delay is small (about 5 ns/m, so ~50 ns each way on 10 m).
- Cable capacitance matters more: roughly 50–100 pF/m, so a 10 m cable can
  add the order of 1 nF to each line. The rising edges come from pull-up
  resistors (driver board open collectors into the LT48's 1 kΩ inputs), so
  they slow down in proportion: from under 1 µs at 0 m to several µs at
  10 m. That eats directly into the strobe width, the Busy-sampling delay
  and the BackMux settling time.
- In the LT48, nStrobe goes through a 74HC14 Schmitt-trigger inverter
  into a CPLD, which produces nBusy (to the MCU's P3.2) and, through a
  second 74HC14 gate, Busy. Busy drives the DB25 pin and clocks a 74HC374
  octal register that latches the data. So the data is latched a few gate
  delays after nStrobe's *slow* rising edge crosses the Schmitt threshold.
- The Schmitt input (about 1 V of hysteresis at 5 V) protects nStrobe from
  double triggering on a slow, noisy rising edge, and from small ringing
  after the fast falling edge. Only a ring large enough to go back above
  the upper threshold (around 3 V) while nStrobe should be low would make
  a false latch: a doubled byte rather than a bit error.
- The data inputs of the 74HC374 have no hysteresis and need the CMOS
  input-high level (3.5 V at 5 V supply) at the latch moment, more than
  nStrobe needs to trigger. A data line going from 0 to 1 is released
  before nStrobe goes low, so it has the strobe width plus nStrobe's own
  rise time to get there. On a long cable both edges slow down together,
  so the strobe width must grow with the cable's rise time to keep this
  setup margin. Watch for this with patterns where many lines go 0 → 1
  at once.
- Busy comes back from a push-pull 74HC14 output: sharp edges, but on a
  long cable they can ring at the driver board end. The FX2 samples
  levels, not edges, so this only matters close to a sample.
- If the FX2 samples Busy before the real rising edge has reached the
  LT48, it still sees the previous "not busy" and moves on to the next
  byte, changing the data before it was latched. The Busy-sampling delay
  (T_rise + T_send, measured from releasing nStrobe) prevents this, and
  must grow with the cable's rise time.
- Look at nStrobe and Busy at the LT48 end on the scope, and count bytes
  in the echo test.
- Crosstalk between neighbouring wires grows with length (flat cables
  without a ground between signals are worst); the 55h/AAh pattern is
  aimed at this.
- Busy and BackData come back from the LT48 through the same cable, so
  the PC side sees them late and slow as well.

**Slow mode.** If long cables need longer delays, they should not slow
down the normal case (driver board plugged straight into the LT48).
Rather than a fixed second mode, the delays could be **configuration
options** (strobe width, Busy-sampling delay, BackMux settling; a spare
configuration opcode in 0x36..0x3F, T.B.D.), set by the shim from a user
setting such as "cable length" or "long cable". The margin test for each
cable gives the values. A later refinement: the shim measures the margin
at start-up with the LT48 echo function and picks the delays itself.
For reference, the original setup used a PC parallel port and a cable,
so the original LT48 timings already allowed for some cable.

The diagnostic opcodes are a test feature. Whether they stay in release
firmware, or only in a test build, is T.B.D.

### 7.3 Pin timing on the scope

The margin test (7.2) finds where errors start, but not how close the
pins come to the LT48's timings, or why. This section measures the edges
themselves at the LT48 connector, the only fixed point of reference
(hardware description, section 5.2). It settles the FIXMEs in the
hardware description (5.1, 5.2) and the FX2 delay defaults
(`firmware/usb2lt48.a51`, "Delays on the pins"), and it gives evidence for
the T.B.C. timings of the parallel spec (section 5.1).

What a scope can and cannot show:

- **Measured directly:** what the FX2 and the Driver Board deliver
  (strobe width, setup and hold of data and nCommand, rise and fall
  times), and the LT48's own reactions (nStrobe to Busy, Busy pulse
  width, Busy to BackData, BackMux to BackData).
- **Not measured:** the LT48's input minima (T_strobe, T_setup, T_hold).
  They are only compared with what we deliver: the margin is the result.
- **The FX2's sample moments** (Busy, BackData) are not visible on any
  pin. They are a known number of FX2 cycles from visible edges
  (`firmware/test/measure_delays.py`, 83.3 ns per cycle, +/- 1 cycle).

**Equipment.** OWON VDS6104A (4 channels, USB, controlled with SCPI
through VISA; commands in `docs/notes/usb2lpt-findings.md`). 10x probes,
DC coupling. The edges towards the LT48 fall fast (LVC07A), so use short
ground connections (spring tips) where the falling edge or its ringing
matters; the rising edges are slow (around 1 µs) and are not affected.
The LT48 is powered, ZIF socket empty.

**Probe points.** No test points could be soldered on yet, so the probes
are held on the Driver Board's connector pins: two at a time, both on the
same side of the board. Pins 1..13 of both DB25 connectors are on the
component side (with the driver chips and the large parts), pins 14..25
on the solder side. "FX2 connector" is the one to the USB2LPT adapter,
"LT48 connector" the one the LT48 plugs into. DB25 pin numbers:

| Side | LT48 connector | FX2 connector |
|---|---|---|
| Component side (1..13) | 1 nStrobe, 2 Data 1 (D0), 10 BackData 4, 11 Busy, 12 BackData 3, 13 BackData 2 | 1 nStrobe (FX2 output), 11 Busy (as the FX2 sees it) |
| Solder side (14..25) | 15 BackData 1, 16 nCommand (after the board's latch), 17 BackMux, 18..25 ground | 21 PD0, 22 GluePwr (PD1, the board's supply), 23 PD2 |

Ground: a short ground at the same side as the probe tips.

With the board plugged straight into the LT48, the LT48 side of the board
is the LT48 connector. With a cable in between, the reference stays the
Driver Board's LT48 connector, what the FX2 software deals with (owner,
2026-12-01; 7.4).

**Thresholds.** Edges are timed where the receiving input switches, not
at 50 %:

- nStrobe at the LT48: 74HC14 Schmitt input; rising edge at its upper
  threshold (about 3 V), falling edge at its lower one (about 2 V).
- Data and nCommand at the LT48: CMOS levels without hysteresis; high
  counts from 3.5 V, low from 1.0 V.
- Busy and BackData at the FX2: its input thresholds (TTL-like, about
  0.8 V / 2.0 V).

The exact values are T.B.C. (parts' data sheets at 5 V); the script keeps
them as parameters, and also reports 10-90 % rise and fall times.

**Traffic.** Each capture needs strobes repeating while the scope waits
for a trigger. `test_timing burst` (the LT48's own soft opcodes 71/72,
7.2) gives long bursts in data mode with a chosen pattern; `test_timing
prepare` loads the handlers first. Echo Many and the fixed TTs (opcode
with nCommand low, parameters high) give nCommand edges.

Each capture uses two channels on one side of the board. Captures that
share a reference edge are combined statistically (minimum, mean and
maximum of each interval), not sample by sample.

| Capture | Side | Ch 1 | Ch 2 | Trigger | Traffic |
|---|---|---|---|---|---|
| A1 strobe | component | nStrobe | Busy | nStrobe falling | receive check (data mode), Echo Many |
| A2 data | component | nStrobe | D0 | nStrobe falling | receive check 55h/AAh (D0 changes every strobe) |
| A3 nCommand | both sides | nStrobe | nCommand | nStrobe falling | Echo Many and Set LEDs repeated (opcode with nCommand low, parameters high) |
| B1 T_back | component | Busy | BackData 2 | Busy falling | send check 5Ah/A5h and 0Fh/F0h (both nibbles change every byte) |
| B2 T_mux | solder | BackMux | BackData 1 | BackMux falling | as B1 |
| C power | solder, FX2 connector | GluePwr | PD0 | GluePwr rising, then falling | entering and leaving the mode (`usb2lt48_send "31 01 03 00"` with DRIVER_POWER, `"31 02 00 00"` to leave; after an error the abort bit flips: 39h) |
| D cable | component | nStrobe at one end | nStrobe at the other end (then Busy at both ends) | nStrobe falling | as A1 |

A3 needs nStrobe (component side) and nCommand (solder side) together: done with a
clip from the solder side to pin 16 (`usb2lpt-findings.md`, 2026-11-28).

**Measurements** (each over many strobes in one capture: minimum, mean,
maximum):

- **A, send side:**
  - nStrobe low width at the LT48 thresholds (against T_strobe 500 ns).
  - D0 and nCommand: last change to valid level -> nStrobe rising
    (against T_setup 100 ns); nStrobe rising -> next change of D0 (against
    T_hold 300 ns); nCommand hold after nStrobe rising (with the board's
    latch, T_hold applies to nCommand, parallel spec 5.2).
  - Rise and fall times of nStrobe, D0, nCommand (against T_rise
    830 ns, T_fall 400 ns).
  - nStrobe rising -> Busy rising (the LT48's reaction; T_send, T_persist).
  - Busy pulse width (the LT48's service time per byte; T_fpga in data
    mode).
  - Busy falling -> next nStrobe falling: the FX2's turnaround as the LT48
    sees it, compared with the emulator (`measure_turnaround.py`).
  - nStrobe rising -> the FX2's first Busy sample (from the cycle count)
    compared with nStrobe rising -> Busy rising: the send window's margin,
    the one that failed on 10 m (7.2).
- **B, read side:**
  - Busy falling -> BackData 2 settled (T_back 500 ns, B1), and BackMux
    falling -> BackData 1 settled (T_mux 100 ns, B2), at the LT48
    connector.
  - Each compared with the FX2's sample moments (cycle counts from the
    BackMux and nStrobe edges): the margin of the nibble reads.
- **C, Driver Board power** (hardware description 5.1):
  - GluePwr from PD1 switched on to 3.0 V and to its final level, and the
    settled level under load (FIXME there: 2 ms assumed).
  - The same for switching off (the 2 ms before detection runs again).
  - Monitoring: PD0 pulled low and released, time back to a high level
    with the board present (FIXME there: the delay of the check).
  - No glitch on the LT48 inputs while the supply ramps (idle levels set
    first): GluePwr with nCommand or BackMux, all on the solder side.
    nStrobe is on the component side, so checking it waits for a clip or breakout.
- **D, the cable:** delay and rise time added by each cable, both
  directions, and ringing on Busy at the FX2 end.

**Cables.** A1, A2, B1 and D with each cable of 7.2 (none, 0.3 m, 1.2 m,
1.8 m, 10 m), with the shipped firmware and with the sweep's lowest
passing variant, so each margin of 7.2 can be seen on the pins.

**Script.** `tools/scope_timing.py` (T.B.D.): sets up the channels,
timebase and trigger, starts the traffic, takes single captures, reads the
samples, finds the edges and prints each measurement with its LT48 limit
and the margin; optionally saves the raw samples (CSV) for a second look.
Before it measures, it checks the sample scaling with a known signal
(still unconfirmed, see the findings).

**Results** go to `docs/notes/usb2lpt-findings.md`. Then, with the owner:
the delay defaults with a safety margin (how much is T.B.D.), the
hardware description FIXMEs, and whether the measured LT48 reactions
confirm the T.B.C. values of the parallel spec.

### 7.4 Physical timing characterisation at 0 m and 1.8 m

The timings of the parallel spec (section 5.1) are guesses, and the
shipped delays follow them. Before the byte loops are optimised, what the
LT48 and the cable physically do is measured as accurately as the
equipment allows, with no cable and with the 1.8 m cable, so the spec
gets measured values and the firmware's delays can be set from them
(owner, 2026-12-01). Two cable lengths give a straight-line estimate for
others. Only what does not depend on the firmware belongs here; how fast
the firmware is goes to 7.5 (owner, 2026-12-01).

**Reference point: the Driver Board's LT48 connector**, at both lengths
(owner). With no cable it is the LT48's own connector, the spec's
reference; with a cable it is what the FX2 software deals with. No
breakout at the LT48 end is needed (this replaces the T.B.D. in 7.3).
Probe points, sides and thresholds as in 7.3.

**Setup and hold relative to nStrobe rising** (owner): the LT48 latches
the data at Busy rising (its 74HC374, parallel spec 5.1), which the PC
cannot control. So both are measured from the edge the FX2 drives: setup
is the latest time before nStrobe rises that a data bit or nCommand may
still change, hold how long after nStrobe rises it must stay. A data
change while nStrobe is low is allowed: a Centronics printer may need the
data stable for the whole pulse, but only the LT48 is driven here. Both
separately for a bit going high (pull-up only, slow) and going low
(driven).

**Accuracy.** Measured (findings, "The scope's sample interval"): CH1
alone 1 ns per sample from 500 ns/div, CH1 + CH2 2 ns from 1 us/div, one
channel from each pair or all four 4 ns; the record is tb/500 per sample
down to that limit. So captures use CH1 alone or CH1 + CH2, the others
off. Several shots per point (minimum, mean, maximum). Sweeps resolve one
FX2 cycle (83 ns).

| What | How | Parallel spec | 1.8 m | 0 m |
|---|---|---|---|---|
| Rise and fall of nStrobe, Data, nCommand, BackMux (FX2 driven), Busy, BackData (LT48 driven) | Scope: 10-90 % and the threshold crossings | T_rise, T_fall | done | done |
| nStrobe rising to Busy rising | Scope | T_send, T_persist | done | done |
| Busy falling and BackData | Scope: BackData change to Busy falling | T_back | done | done |
| BackMux to BackData | Scope, both directions (rising: pull-up only) | T_mux | done | done |
| When the LT48 takes the byte (setup, hold) | Wait-loop variants `setup`, `late`, `hold` (`tools/timing_sweep.py`): the data changes N + 2 cycles before or after the release; the LT48's own receive check tells which byte it took | T_setup, T_hold | done | done |
| Narrowest strobe the LT48 takes | A variant as short as the FX2 can make it (`narrow`: 2 cycles, 167 ns, the byte out before the strobe); pass or fail, and the pulse on the scope. Only a bound if it passes | T_strobe | done: taken | done: taken (no scope shot) |

The FX2's own sample moments are not visible; they are cycle counts from
visible edges (7.3). The LT48's own turnaround limit (T_turn, T_fpga)
cannot be found from the FX2 side beyond what Busy shows: Busy high per
FPGA byte is the LT48's figure (findings: 4.67..5.08 us).

**Results** go to `docs/notes/usb2lpt-findings.md`, one table per cable
length (1.8 m: "Timing characterisation at 1.8 m", "Shortest strobe,
setup and hold at 1.8 m"; 0 m and per metre: "Timing characterisation at
0 m, and per metre of cable"). Then, with the owner: a margin rule (T.B.D.),
the parallel spec's table rewritten with measured values (marked as
measured on one LT48, firmware 2.20), and the firmware delays set from
it.

### 7.5 Performance: before and after the byte-loop optimisation

How fast the firmware moves bytes, measured on the same set-up before and
after the byte-loop work (specialised loops per mid action, the delays
from 7.4, the BackMux order: `docs/notes/extension-notes.md`, "For the
byte-loop optimisation"), so the improvement is quantified (owner,
2026-12-01). 1.8 m cable, shipped build of each version.

| What | How |
|---|---|
| Turnaround (Busy falling to the next release) and period per strobe, for each mid action (wait, read, test every byte, test every 8th byte) | Emulator: `firmware/test/measure_turnaround.py` at Busy 2.0 us (command bytes) and 4.8 us (FPGA bytes) |
| The same on the pins | Scope, nStrobe and Busy (CH1 + CH2): Echo Many (command bytes) and FPGA bytes D0h with TT 2C, 2D (vectors of 1), 2E |
| Per strobe through the DLL, USB included | `fpga_pump` modes 2c, 2d, 2e (5 s each), Echo Many; `test_shim_stress` rates per round type |
| The firmware's shortest delays | `tools/timing_sweep.py --set` with every delay at its shortest: passes or not |

Baseline, extension v0.21 (findings, "FPGA bytes with a read on every
byte", "Echo Many on the scope"): emulator at Busy 4.8 us wait 7.25,
read 8.58, test every byte 9.67, every 8th 7.25 us per strobe; at Busy
2.0 us wait 4.75, read 8.56, test every byte 9.00, every 8th 5.78 us.
Through the DLL: TT 2C 8.52, 2E 11.23, 2D 11.30 us per strobe. Every
delay at its shortest passes at 1.8 m (300,000 strobes).

After, extension v0.23 (the byte loops per kind of read; findings,
"Extension v0.23"): emulator at Busy 4.8 us wait 6.50, read bits 3..0
6.59, both 7.34, test every byte 8.17, every 8th 6.68 us; at Busy 2.0 us
3.67, 4.09, 4.34, 6.43, 3.95 us. Through the DLL: TT 2C 8.54, 2E 9.81, 2D
10.43 us per strobe; `test_shim_stress` echo38 6.05 (v0.21: 10.99),
vectors 7.57 (9.92) us. On the pins (scope, FPGA bytes with TT 2C):
7.25 -> 6.50 us strobe to strobe, the same as the emulator; through the
DLL in that session 9.69 -> 8.65 us (findings, "Extension v0.23").
v0.24 (ArrayTest): test every byte 5.44 us at Busy 2.0 us, 7.92 at 4.8 us
(emulator); FPGA bytes, test every byte, through the DLL 10.20 us.

## 8. Layer 5: LT48WDR.exe

- Program, read and verify real chips from several device families.
- The shim has a **logging mode** that records every TT with its
  parameters and results (and optionally the USB packets) to a file.
- Recorded sessions are converted into layer-1 and layer-2 test cases,
  and replayed against every new build.
- The logs show which TTs the application actually uses, per device
  family. That decides priorities for anything not yet covered.

## 9. Windows versions

Windows XP (32-bit) is the minimum target (see the shim spec §2). Layers
1–3 don't depend on the Windows version. What does:

- the hooking layer and the build toolchain (XP needs an XP-capable
  toolset: MSVC v141_xp, or MinGW with msvcrt);
- the probe's `--overlapped` tests, which so far have only been run on the
  development PC's Windows. XP's USB stack is older, so they must be
  repeated there.

No XP machine is available now. These checks are left for a volunteer or
an XP virtual machine with USB passthrough.

## 10. Order of work

1. Minimal firmware extension and loader (in progress: version bytes,
   hook answering one test opcode). A good first real slice after that:
   ChangeOperatingMode with the loopback setting and one data-transfer
   opcode (the TT 1C/38/45 shape), which makes the USB stress test of
   section 7.1 available early.
2. Shim core / transport split, and layer 1.
3. Simulated LT48 and the reference model (layer 2).
4. Layer 3, as the extension grows.
5. LT48 test program interface in the parallel spec, then layer 4.
6. Layer 5 and the logging mode.
