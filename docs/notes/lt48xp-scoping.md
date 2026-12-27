# LabTool-48XP: scoping note

Status: scoping only (owner, 2026-12-11). The 48XP is outside the
project for the moment; this note collects what supporting it would take.
Nothing written or tried. **Nothing will be built until there is
evidence that the 48XP really works as described here** (owner,
2026-12-11).

**The interface itself has a draft specification** (2026-12-24):
`docs/specs/LabTool-48XP to PC Parallel Interface Specification
(draft).md`. New facts about the 48XP's pins, transfers, reset or timing
go there; this note keeps the history, the software's side and the
hardware design.

Naming: write "48XP" or "LabTool-48XP" for the programmer, never a bare
"XP", which in this project means Windows XP.

## Why the 48XP and not the 48UXP

The 48XP is in the same situation as the LabTool-48 and 48LV: its
software uses a WinDriver driver that is no longer supported. The 48UXP
is still sold and supported, and stays out of scope (README, "Not
supported").

## Sources: clean room

- The device's behaviour comes from the owner's behaviour-level
  description, from captures (below) and from measurements on our own
  hardware. Each fact below names its source.
- Nothing from disassembly or analysis of the vendor's software or
  firmware, and nothing from other projects about these models (Free48 /
  lt48uxp included).
- Unknowns stay T.B.D. here; guesses are marked as such or left out.
- No 48XP hardware is available (owner, 2026-12-11). Whatever is not
  described by the owner rests on the working assumption below, and
  stays TENTATIVE until checked on a 48XP.

**Working assumption (owner, 2026-12-11; TENTATIVE):** the 48XP's
interface is a minimal rearrangement of the LabTool-48 / 48LV interface.
Busy behaves exactly as the LT48's Busy, and each strobe as the LT48's
nStrobe (parallel spec, section 5.1: Busy-after-strobe, data
taken as Busy rises, T_strobe, T_setup, T_hold, T_send and the other
limits there).

## What carries over from the LT48 work

| Part | Carries over | Notes |
|---|---|---|
| USB2LPT adapter, `USB2LPT.SYS`, stock firmware checks | yes | same adapter |
| USB transport, posted reads, reconnects, dropouts, one program per adapter | yes | `shim/u48_usb.c`, `tools/common/` |
| Extension loader, CRC check, EEPROM comparison | yes | `tools/common/u48_ext.c` |
| Extension framework: packets, SequenceNumber, the opcode "a" bit, configuration, monitoring | largely | the byte loops and pin mode are new |
| Driver interface emulation (`\\.\WINDRVR`, IOCTLs), import hooks, launcher, setup | yes, as far as start-up shows | the same calls and codes (first run, below); two plug-ins open at once; setup not tried |
| Core (transfers to operations) | no | new parallel protocol |
| lt48d and the LT48 Server RPC Protocol | largely | transfer fields T.B.D. |
| Capture, pass-through and compare tools | yes | the first tool for characterising the 48XP |
| Emulator (`firmware/test/sim_hw.py`) | framework | new device model and board model |
| Driver Board | no | a new board is needed (owner) |

## The device: behavioural description

Source: the owner (2026-12-11), unless marked otherwise. "PC" below
means the host side, which here would be the FX2.

### Overview

The 48XP interface is based on the Enhanced Parallel Port (EPP)
definition of IEEE 1284, but is not a full or compliant implementation:

- The 48XP software does not use the operating system's own EPP drivers.
- There is no IEEE 1284 mode negotiation (IEEE 1284 section 7.4).
- COMMAND_MODE bytes are sent as EPP "address" bytes, DEFAULT_MODE bytes
  as EPP "data" bytes.
- Every byte is read back as a "data" byte; there are no address reads.
- Busy is on the PError pin, which EPP leaves user-defined.

### Parallel port use

EPP signal names and their pins are IEEE 1284's (source: the standard).
The FX2 pins are the USB2LPT adapter's (hardware description, pin
table). Only the rows the owner has described are filled in.

| DB25 pin | SPP name | EPP name | FX2 pin | Direction (from PC) | Use on the 48XP |
|---|---|---|---|---|---|
| 1 | nStrobe | nWrite | PA0 | out | low for both kinds of write |
| 14 | nAutoFd | nDStrb | PA1 | out | data strobe: DEFAULT_MODE writes, all reads |
| 17 | nSelectIn | nAStrb | PA3 | out | address strobe: COMMAND_MODE writes |
| 2..9 | Data 1..8 | AD0..AD7 | PB0..PB7 | both | bytes both ways |
| 12 | PError | (user defined) | PD5 | in | Busy, inverted: high = ready |
| 16 | nInit | nInit | PA2 | out | unknown; possibly the reset (below) |
| 11 | Busy | nWait | PD7 | in | must be low to end the wait loop; the EPP handshake (working assumption, below) |
| 10 | nAck | Intr | PD6 | in | T.B.D. |
| 13 | Select | (user defined) | PD4 | in | T.B.D. |
| 15 | nError | (user defined) | PD3 | in | T.B.D. |
| 18 | Ground | Ground | (ground) | ground | cable-inserted detect in the 48XP (47K to 5 V): must be grounded |

### Protocol

Read a byte:

1. Set the data lines to inputs.
2. Set nDStrb low.
3. Read the data lines.
4. Set nDStrb high.

Write a DEFAULT_MODE byte:

1. Set the data lines to outputs.
2. Put the byte on the data lines.
3. Set nWrite and nDStrb low together.
4. Set nWrite and nDStrb high together.

Write a COMMAND_MODE byte:

1. Set the data lines to outputs.
2. Put the byte on the data lines.
3. Set nWrite and nAStrb low together.
4. Set nWrite and nAStrb high together.

So nWrite is low only during writes, and nAStrb is never low with nWrite
high.

The modes (owner, 2026-12-11): COMMAND_MODE and DEFAULT_MODE are the
LT48's Command Mode and Default Mode (driver interface spec, phases
CM/DM and CS/DS; on the LT48 selected by nCommand, pin 16). In EPP terms
a Command Mode byte is an address byte and a Default Mode byte a data
byte: the strobe used selects the mode.

From our side (a deduction under the working assumption): if every
strobe carries its own mode, the 48XP needs no nCommand line and no
nCommand latch, and the LT48's T_chold rule (parallel spec 5.1, 5.2) has
nothing to apply to.

### Compared with the LT48

The LT48's pins are from the parallel spec (section 2); the 48XP's from
the owner's description above.

| DB25 pin | LT48 | 48XP |
|---|---|---|
| 1 | nStrobe | nWrite (low with either strobe for a write) |
| 2..9 | Data 1..8, PC to LT48 | AD0..AD7, both ways |
| 10 | BackData 4 | Intr: unknown |
| 11 | Busy (high = busy) | nWait: must be low to end the wait |
| 12 | BackData 3 | Busy inverted (high = ready) |
| 13 | BackData 2 | unknown |
| 14 | nReset | nDStrb: Default Mode writes, reads |
| 15 | BackData 1 | unknown |
| 16 | nCommand | nInit: unknown |
| 17 | BackMux | nAStrb: Command Mode writes |
| 18 | Ground | Ground, also the 48XP's cable-inserted detect |

Reading a whole byte on the data lines makes BackData and BackMux
unnecessary, and the strobes take over nCommand's job, which leaves
nInit free. Of the LT48's lines only nReset has no known place on the
48XP.

From our side (not the owner's description): nWrite, nDStrb and nAStrb
are all on port A of the FX2 (PA0, PA1, PA3), so "together" is one write
to IOA. These three pins share their nets with the GPIF's CTL0..2, as on
the LT48 (hardware description, footnote 3).

Who drives the data lines on a read (owner's guess, 2026-12-11;
TENTATIVE): nDStrb and nAStrb are combined in the 48XP into an
nOutputEnable that turns its data bus drivers on.

From our side (deductions, TENTATIVE):

- A write also takes a strobe low, so the enable must also need nWrite
  high, or nWrite must set the drivers' direction; otherwise the 48XP
  would drive against the PC on every write. In effect the 48XP would
  drive while (nDStrb low or nAStrb low) and nWrite high.
- That would include an address read (nAStrb low, nWrite high), which
  the PC never makes.
- The lines are released one driver disable time after the strobe rises
  (tens of nanoseconds for common bus drivers, not known for the 48XP).
  The PC must not drive the data lines before then.

Busy and waiting (owner, 2026-12-11):

- "Busy" here is the Busy signal of the LT48's parallel spec, on PError
  (pin 12). Its dynamics (Busy-after-strobe, parallel spec 5.1) do not
  fit EPP's nWait handshake, which is most likely why it was moved to a
  user-defined pin.
- In the software's byte mode the PC does not wait for nWait before
  ending a strobe: no EPP handshake there.
- **Working assumption (owner, 2026-12-19): the 48XP drives nWait.**
  The instrument works in real EPP mode, where the port's own hardware
  makes each cycle and ends it on nWait; the byte mode without
  feedback is a shortcut to save time. The levels are confirmed on a
  48XP (2026-12-24: nWait high while a strobe is low); the timing is
  not measured. The board, firmware and GPIF work are designed on it.
- The PC's wait polling loop ends when status register bits 7 and 5
  are both 1.

At the pins (from the standard PC status register, parallel spec
section 4: bit 7 is pin 11 inverted, bit 5 is pin 12 as it is): the
loop ends when **pin 11 (nWait) is low and pin 12 (PError) is high**.
So PError is high when the 48XP is ready: it carries the LT48's Busy
inverted (an nBusy), with the LT48's timing. Pin 11 low is EPP's
"ready" level for nWait. That the 48XP drives it is the working
assumption (above).

Reset (owner, 2026-12-11): one of the pins probably connects to the
48XP's reset circuit, as nReset does on the LT48. Which one is not
known. nInit is used by EPP itself, which would argue against it, but
the 48XP does not keep strictly to EPP, so it cannot be ruled out.

From our side (a deduction, not the owner's): nInit is the only PC
control output the description leaves unassigned (pins 1, 14 and 17 are
the strobes). If the reset is a plain PC output, it is nInit; otherwise
it would be a combination of the strobes that a normal transfer never
makes (nAStrb and nDStrb low together, say) or something on the data
lines. (Answered on 2026-12-24: both strobes and nInit low together, "The
reset sequence and the XP board", below.)

Also T.B.D.: how the PC knows the 48XP is there.

### Timing

T.B.D.: minimum and maximum times the device needs or guarantees.

### Electrical

Almost certainly 5 V logic (owner, 2026-12-11). Whether its data
outputs are push-pull or open collector is not known (driver board
section). Pull-ups on its inputs: assumed as on the LT48 (TENTATIVE;
the board design depends on them, driver board section), and now
supported by a partial schematic (below). T.B.D.: input thresholds,
behaviour while unpowered.

**A partial hand-drawn schematic** (someone else's, found and read by
the owner, 2026-12-11; not complete, not verified; nothing from it is
copied here beyond these observations):

- **1K pull-ups to 5 V, RF bypass capacitors and protection diode
  arrays on most (perhaps all) of the parallel port signals.** The
  arrays are marked SP720 (16-pin package; owner, 2026-12-11). That suggests the PC
  side is expected to drive open collector, as on the LT48. The 48XP's
  own drivers are not on the schematic.
- **A series resistor on every DB25 line** (current limiting), marked
  "220". The owner reads that as the EIA three-digit code, 22 x 10^0 =
  **22 ohm**, not 220 ohm (TENTATIVE): 220 ohm against 1K pull-ups would
  not work even with a real PC port (below).
- **Order from the connector inwards:** RF bypass capacitor and series
  resistor first, then the 1K pull-up on the 48XP's logic side.
- **The other interface connects to all four control lines and all five
  status lines**; what it does with them cannot be seen. There is at
  least one 74HCT07 (open-drain buffer, TTL input levels) with most
  gates undocumented.
- **Pin 18, normally a ground, is a cable-inserted detect:** pulled up
  to 5 V through 47K inside the 48XP, going to logic that is not traced.
  A PC cable grounds it. The owner's reading: plugging in the parallel
  cable disables another interface of the hardware that would otherwise
  drive the data bus with a strong transceiver. Very promising, not
  guaranteed.

What it means for the driver board (ours):

- The pull-up premise now has evidence: 1K to 5 V is what the LT48 has
  on its inputs (parallel spec section 3), so the open-drain design and
  the 100K/200K divider to PD2 work as drawn for the LT48.
- **Pin 18 must be grounded on the 48XP side of the board**, as it is
  (J2 pins 18..25 to GND). Without it the 48XP may keep the other
  interface on and fight the data bus.
- **Pin 18 switched by the board (owner's idea, 2026-12-13):** the 48UXP
  also uses pin 18 of its connector as an insertion detect, presumably to
  tell when it is safe for its USB side to drive the DB25 signals (owner;
  a peripheral normally grounds the pin). Instead of tying pin 18 to
  ground, a MOSFET could pull it low only while the Driver Board is
  powered: with the board off the programmer's own USB interface works,
  with it on ours does, and the user can switch without unplugging
  anything. Worked out (ours, untried):
  - **The hold is "not present"** (owner's design, 2026-12-13): Q5, an
    N-MOSFET with its source on ground and its drain on J2 pin 18 (no
    longer tied to GND); its gate on node P. R3 (100K) from P to the
    PD1 rail (the schematic's +3V3 net must be that rail), and Q4, an
    N-MOSFET with its gate on the hold node G (with the strobe clamps,
    below), source on ground, drain on P.
    Optional: 1M from P to ground, so Q5 stays off if the unpowered rail
    ever floats.
  - PD1 off: P is at the rail's 0 V, Q5 off, pin 18 at the 48XP's 5 V:
    not present. In the hold (G high, from the FX2's pins, so also while
    PD1 ramps): Q4 holds P low, Q5 off: not present. Powered and not in
    the hold: P at the rail, Q5 grounds pin 18: present.
  - So the firmware, not the rail's ramp, decides when the 48XP gives up
    its lines, and in the hold the board is fully off them (strobes
    clamped; nOE high, so data drivers, nWrite and the 74LVC541A off; Init
    low). Sequences: with the hold, below. (Until 2026-12-13 the MOSFET's
    gate came from the rail, with a pull-down: "present" followed the
    ramp, while the logic was undefined.)
  - Q5 sinks only the 47K pull-up's 0.1 mA and stands off 5 V; R3 draws
    33 uA, only in the hold, and Q5's gate charges in a few us.
  - Open: detection runs before PD1, with pin 18 still released, so the
    programmer's other interface may be driving lines then (a control
    line held low by its 74HCT07 would upset the PD0/PD2 checks). To be
    checked. Detection must stay before PD1 (the board is powered only
    after it), so if this happens, pin 18 needs pulling low before PD1,
    by something other than the PD1 rail.
  - The 48UXP itself stays out of scope; this only lets the board share a
    programmer that has another interface.
- **Sink current:** 5 V / 1K = 5 mA per line held low, at most 12 lines
  (8 data, 4 control) = 60 mA, all through the board's ground to the
  48XP's: well within a 74LVC06A output (24 mA rated), and none of it
  from PD1.
- **The SP720** (Littelfuse, now SP720ABG; public datasheet): 14
  inputs, each clamped to the array's V+ or V- pin when driven about one
  diode drop beyond it; about 3 pF per input. It adds little to the
  edges. Its V+ is on the 48XP's 5 V rail (owner, 2026-12-11).
- **Edges:** each line rises through 1K into the bypass capacitor, the
  SP720 (about 3 pF) and the cable. **The capacitor values, as on the
  emulator board's front end** (owner, 2026-12-24): from someone on a forum,
  so indicative only. 220 pF at the connector on every line (the LT48 has
  180 pF), and 390 pF more after the series resistor on pins 1, 14 and 17.
  The 390 pF is a through-hole part marked "390", which would be 39 pF as
  a three-digit code; 390 pF is assumed, as too much is safer than too
  little (owner). Calculated rise (2.2 x 1K x C, 10..90 %, no cable):
  about 0.5 us, and on those three about 1.3 us, or 0.6 us with 39 pF (the
  LT48's: about 0.45 us at 0 m, measured). One exception (ours): slow
  strobes give the data extra setup time, so test the setup on the
  emulator without C101, C114 and C117 too. The pin timing (strobe width, data setup, the time
  after a strobe before the next read) has to allow for it. Without
  removing a capacitor (ours): on a 48XP, the 10..90 % rise time of a
  released line divided by 2.2 x 1K gives the line's total capacitance,
  bypass capacitor included; the timing needs only that.
- **Unpowered 48XP** (corrected by the owner, 2026-12-11): the other
  interface's drivers have body diodes to the 48XP's real rail, which may
  be 0 V. The SP720's V+ is on that 5 V rail too (owner), so with the
  48XP off it clamps every protected line at about one diode drop above
  0 V: another path into the dead rail. Anything that pulls a line high then feeds that rail. The
  board never drives a 48XP line high (open drain, 74LVC541A inputs
  only), so the board itself is safe. The status lines are the
  exception: they go straight to the FX2 (as on the LT48 board), so
  whatever pulls the adapter's side high reaches the 48XP through the
  series resistor. In the pin mode the adapter's pull-up transistor is
  off and the FX2 pins are inputs; with it on (stock firmware, outside
  the pin mode) each status line could feed up to about
  (5 V - 0.6 V) / 4.7K = 0.9 mA into the dead rail (the series resistor
  hardly matters), 4.5 mA for all five. The LT48 is exposed in the same
  way (parallel spec section 3 asks to limit current into an unpowered
  LT48).
- **The series resistor and the low level:** the pull-ups are on the
  48XP's logic side of the series resistor (owner), so holding a line
  low leaves a divider at the 48XP's logic: 1K from 5 V against the
  series resistor plus the open-drain output (about 15 ohm).
  - With 22 ohm: 5 V x 37 / 1037 = about 0.18 V. Fine for any input,
    TTL levels (VIL 0.8 V) included.
  - With 220 ohm it would be about 0.95 V, above a TTL-level VIL, and a
    real PC port would do worse: a push-pull data line at about 0.5 V
    sinking 3.7 mA would leave about 1.3 V. That is why the owner reads
    the marking as 22 ohm.
  - To confirm on a 48XP (measure one resistor, or the low level at the
    logic).
- **The other interface's 74HCT07 on the control lines**, if that is
  where it sits, is open drain too: a wired AND with the board's
  outputs, no damage, but a line it held low would look like a strobe
  to the 48XP. The cable-inserted detect (pin 18) presumably releases
  it.

## The software side

Source: the owner (2026-12-11), from the 32-bit code, unless marked
otherwise. Names are the driver interface spec's (section 3 and the
transfer type tables).

### Driver and plug-ins

- Still WinDriver 5.05.
- The kernel plug-ins are now **LTKPBn.sys** and **LTKPEn.sys**, n = 1..3
  (the LT48's were LTKPn). Both drive the same hardware; they differ in
  the port modes they support:
  - LTKPBn: the port in IEEE 1284 "Byte" mode (commonly called
    bidirectional).
  - LTKPEn: the port in EPP mode (assumed, not yet verified).
  - The plug-ins switch the port into their mode themselves, through
    the ECP Extended Control Register (ECR); it need not be set up in
    the BIOS. They do not check whether the mode is there: LTKPBn sets
    bidirectional mode and (presumably) LTKPEn EPP mode, blindly (owner,
    2026-12-12). On a port without that mode the write has no effect, or
    a wrong one, and nothing tells the application. For the shim this
    changes nothing: the FX2 makes the EPP cycles itself, whatever mode
    the application asks for.
- Version string (owner, 2026-12-11), from TT 2Fh (Kernel Plugin
  Version, driver interface spec 4.1.3) through VersionInfoPtr: number
  163 (decimal), text "LTKPB1 Driver V1.63 for ADVANTECH EQUIPMENT
  CORP." (the LT48's: 158, "LTKP1 Driver V1.58 ..."). The E plug-in's
  text: "LTKPE1 Driver V1.63 for ADVANTECH EQUIPMENT CORP." (owner,
  2026-12-12), number 163 too: the same but for the name. Ours: a shim for the
  48XP would answer with the name of the plug-in the application opened
  (LTKPBn or LTKPEn).
- **The application opens both plug-ins at start-up** (first run below):
  KP_OPEN `LTKPE1`, then `LTKPB1`, both kept open until it ends. So the
  choice between them is made later, by the hKernelPlugIn each transfer
  (KP_CALL) carries, not by which one opens.
- T.B.D.: what decides which of the two it then uses. There is no user
  setting for it (owner, 2026-12-12). Ways to find out, all at the
  behaviour level (ours; written before the first run):
  - **Through the shim, no 48XP needed:** the shim logs the name of every
    KP_OPEN, whatever it is (`usb2lt48_run --log FILE`). With the adapter
    unplugged the open fails (Ignore in the box), so the log shows the
    first name the application tries, and whether it tries the other
    one, or another n, after a failure.
  - **On a PC with the real driver:** a pass-through capture ("Finding
    out more", below) shows the name in normal use.
  - **What it could depend on:** a file the application or its installer
    writes (as the LT48's port setting, `LptNum.dat`, findings), a
    registry value, the Windows version, which plug-ins are installed,
    or the port address. Process Monitor (file and registry activity at
    start-up) would show what it reads; changing that one thing and
    looking at the KP_OPEN name again would confirm it.

### LtTransfer_t

Same fields as the LT48's, but **BufferPtr is 64 bits**, so every field
after it is 4 bytes further on. Offsets (ours, from the driver spec's
layout; the 48XP column follows from the owner's description):

| Field | LT48 | 48XP |
|---|---|---|
| ConfigTimeout_BaseAddr | 00h | 00h |
| VersionInfoPtr (32 bits, unchanged) | 04h | 04h |
| ReturnData_ResumeData | 08h | 08h |
| PaddingByte .. ParamByte_3, unused_20 | 0Ch..20h | 0Ch..20h |
| BufferPtr | 24h, 32 bits | 24h, 64 bits |
| TestVecSize | 28h | 2Ch |
| RequestSize | 2Ah | 2Eh |
| CheckFailed | 2Ch | 30h |
| CheckBitsActual | 30h | 34h |
| CheckBitsIgnore | 31h | 35h |

- In the 32-bit code the upper 32 bits of BufferPtr are not used.
- BufferPtr at 24h is not on an 8-byte boundary, so the structure is
  packed (ours: a deduction from the offsets).
- Presumed by the owner (TENTATIVE): on 64-bit systems
  ReturnData_ResumeData is also the upper 32 bits of VersionInfoPtr.
- ReturnData_ResumeData seems to be used more often than on the LT48.

### Transfer types

- **Only second-generation transfer types** are implemented (1Dh..45h
  on the LT48; the first generation, 01h..1Ch, is gone).
- Five new ones:

| TT | What it does (owner) |
|---|---|
| 46h | vectored write with a single-bit test, similar to 34h (the difference is not known yet) |
| 47h | resume for 46h |
| 48h | fixed length: send the opcode, return the status register image |
| 49h | fixed length: send ParamByte_1, return the status register image |
| 4Ah | return the status register image |

Details to follow (owner).

**Two kinds of status image** (owner, 2026-12-13):

- The transfer types carried over from the LT48 return a status register
  image as the LT48's driver did, but built from the low nibble of a
  data byte read in an EPP cycle: an image composed to look like the
  LT48's, not read from the port.
- TT 48h..4Ah read the **real status register**: the 48XP drives
  signals on the status lines themselves, and these return what is on
  them.

What this means for us (ours):

- The board is not affected: pins 10, 11, 12, 13 and 15 already go
  straight to PD6, PD7, PD5, PD4, PD3 ("Status lines from the 48XP",
  below), so the FX2 can sample them at any time.
- The USB2LT48 packets cannot carry it today: every InByte is a data
  byte read from the data lines (on the LT48 through BackMux). Returning a
  real status image needs a new kind of read in the extension and a way
  to ask for it in the packet, a change to the packet format (shim spec
  section 4), to be decided by the owner before anything is written.
- Open: when the status is sampled. For 48h and 49h after the byte's
  cycle has ended (ready seen) or at a fixed time after the strobe; 4Ah
  sends nothing, so it is a plain sample. Which lines matter, and
  whether they change on their own (Intr), is not known yet.

**Literal status: where to ask for it** (owner's ideas, 2026-12-13).

**Decided (owner, 2026-12-13): nn = 10 means the real status
register.** Nothing is lost: no transfer type asks for the high nibble
alone, and if one ever did, the shim would read both nibbles and pass on
the high one. The shim spec and the extension change when 48XP support
is written, not before.

- Ways named by the owner: give the "most significant nibble alone"
  value of the Receive Nibble options (nn = 10) the meaning "the real
  status register"; or a configuration option; or a ChangeOperatingMode
  bit switching on a "literal status" mode. Also: OverlappedSkip could
  be made from FinalRead with no strobes (the over byte) plus FinalSkip,
  freeing a schedule code.
- Ours: nn = 10 is never sent by the shim (TT 27h and 28h read the low
  nibble), and on the 48XP board, which reads whole bytes, the nibble
  choice has no meaning. Per operation it needs no state to cache or
  restore after a resync, and the schedule already says when the read
  happens (the open question above). On the LT48 board the same
  definition would read Busy and BackData as a PC status register shows
  them, so it could mean the same on both boards.
- Ours: PD7..PD3 are pins 11, 10, 12, 13, 15, the status register's bits
  7..3 in order, so the image is IOD with bit 7 inverted (unless the
  GPIF variant crosses pins 10 and 12).

**Resending after a timeout** (owner, 2026-12-13): on an EPP port a
timed-out cycle is cancelled, so the byte may not have been taken. The
48XP's driver keeps the byte it sent in ReturnData_ResumeData
(ResendData) and sends it again on a resume. For the vector transfer
types the same field also holds the resume position, so the resend byte
overwrites it: a bug in the original driver, which cannot work as
implemented.

- **Decided (owner, 2026-12-13):** the shim does not store a resend
  byte. On a resume it takes the byte from the application's buffer at
  the position that timed out (buffered transfer types), or from
  OpcodeByte / ParamByte_1..3 (fixed ones); the low WORD keeps only the
  position. The owner thinks the resend byte is private to the plug-in
  (TENTATIVE: the application has not been looked at).
- Not the high WORD: the LT48's application sets it for its own use
  (commit 7b76291, 2026-12-09), and the 48XP's may too.
- Ours: with the 48XP board the firmware can know whether a byte was
  taken (nWait answered or not), so a resend need only ever repeat a
  byte the 48XP did not take; to be designed with the strobe that ends
  on nWait.
- **LTKPEn's wait loop** (owner, 2026-12-13): it tests three status
  bits and goes on when b7 = 1, b5 = 1 and b0 = 0. b0 is the port's EPP
  timeout bit: when it is 1, the plug-in writes the status register to
  clear it, so the plug-in knows a timeout happened. Whether the 48XP
  knows (a strobe that ended without its nWait answer) is not known.
  Given the ResendData bug, this path has most likely never been tested;
  only a real 48XP can show what it does (owner).
- Ours: the firmware need not copy the PC port's short cycle timeout. If
  it holds each strobe until nWait answers (with a long limit for a dead
  48XP), the untested path is never taken in normal use, and a cycle that
  runs out is a dead or unplugged 48XP, which the application already
  treats like a pulled cable.

### Finding out more

A pass-through capture on a PC with a real parallel port and the
original driver would show the calls the application makes:

```
build\usb2lt48_run.exe --passthrough --capture 48xp.pcapng <application>
```

The shim records the plug-in name from KP_OPEN as given, and each
LtTransfer_t as raw bytes too. Since 2026-12-12 it knows the 48XP's
layout above and the new transfer types, chosen by the plug-in's name
(LTKPBn / LTKPEn) or by `USB2LT48_LAYOUT=48XP` if the name in KP_OPEN
turns out different (`shim/README.md`, "The real driver, for
comparison"). For 46h and 47h it records the buffer as for 34h and 41h,
which is an assumption. The plug-in's name is logged even if the open is
refused. Builds older than this decode the fields after BufferPtr 4 bytes
off and cut off the last two. (Pass-through has so far been tried only with
`\\.\NUL` standing in for the driver.)

### First run of the 48XP's software through the shim (2026-12-12)

The owner ran an old version (`WDATA48XP.exe`) on Windows 10, with no
original driver, no pass-through and the shim answering in record-only
mode. This version refuses newer Windows and goes into its demo mode
(owner), so no hardware transfer was made. What it did, from the log and
the capture:

1. Opens `\\.\WINDRVR` twice, IOCTL_51 (license) on the second, closes
   that one; then the WinDriver version.
2. Card lock on 378h (8 bytes) and 778h (3 bytes), both exclusive.
3. Reads the control register (37Ah) and the ECR (77Ah). At the end it
   writes 00h to both, which is what the shim had answered: it looks
   like a save and restore.
4. KP_OPEN `LTKPE1`, then `LTKPB1`, no path, timeout 20000.
5. TT 2Fh on each plug-in, twice.
6. 22 s later, at exit: KP_CLOSE on both, the two port writes, card
   unlock.

What follows from it (ours):

- The calls are the LT48's, with the same IOCTL codes and WinDriver
  device name: **the driver interface emulation carries over**. It
  accepted the shim's answers (framework 505, plug-in 163, our own text).
- The plug-in names are as the owner gave them, with n = 1 here.
- A shim for the 48XP must keep two plug-ins open at once and may take
  the port mode from the handle of each transfer.
- LtTransfer_t's layout is **not** confirmed by this: TT 2Fh uses only
  VersionInfoPtr, which is at the same place in both layouts.

### Second run: the first hardware transfers (2026-12-12)

The same program and the same record-only shim, started with Windows'
XP SP3 compatibility layer. It still went into demo mode (owner), but
later made 39,193 hardware transfers, every one answered with a first-wait
timeout (dwResult 2). Opcode names are the LT48's (parallel spec,
section 8):

| Time | TT | Bytes | As an LT48 command |
|---|---|---|---|
| 171.8 s, for 1 s | 36h, 8144 times | 4C 55 | Echo Single Byte, 55h |
| 172.8 s, once | 1Dh, 25h x 3, 29h, 2Eh | 51, AA, 55, 00, then reads | Firmware Version String |
| 209.6 s, for 2 s | 36h, 15815 times | 3E 40 30 01 | EEPROM Read, 2 bytes |
| 211.6 s, for 2 s | 36h, 15228 times | 3F AA 55 40 30 01 | EEPROM Write, 2 bytes |

What it shows:

- **The LtTransfer_t layout is confirmed for RequestSize**: 2Eh holds
  exactly the length of the command at BufferPtr (2, 4, 6), and the four
  bytes after BufferPtr's lower half are 0. TestVecSize and the fields
  after RequestSize were not used, so they are not confirmed.
- **The command set looks like the LT48's**: the same opcodes, parameters
  and AA 55 confirmations, for four commands. That they do the same on
  the 48XP is not shown.
- **Transfer types 1Dh, 25h, 29h, 2Eh and 36h are used as on the LT48.**
- **Every hardware transfer went to LTKPB1** (handle 2), none to LTKPE1.
  The shim had answered 00h for the ECR; other values: below.
- **An echo command helps the timing work**: step 3 of "Measuring the
  timing without a scope" needs a command that shows every byte arrived.
- **Caution (ours):** after the EEPROM read failed, the program went on
  to the EEPROM write, with the same address. A driver that half works
  could let it write to a real 48XP's EEPROM: first tests on a 48XP use
  our own test program, not the application.

**The ECR value does not choose the plug-in** (runs 3 and 4, same day).
With `USB2LT48_ECR` the shim reported 15h (standard mode), then 95h (EPP
mode). In both every hardware transfer went to LTKPB1 again, in the same
order as above. The program wrote the same value back at exit, so the
save and restore is confirmed. One difference: in both, the echo came
0.1 s after the plug-ins were opened, where the first run (ECR 00h) made
no hardware transfer and the second only after 172 s. Whether the ECR value
caused that is not known (a setting or the compatibility layer may have
changed between the runs).

Not ruled out (ours, guesses): this version always uses B; a saved
setting; or B is used to find the programmer and E only once one has
answered, which a shim that times everything out never shows.

The program cannot leave the demo mode with a shim that times everything
out, whatever the Windows version.

### The 48XP's software on a real LT48 (2026-12-12)

Owner's idea. `USB2LT48_XP_ON_LT48=1`, ECR 95h, LT48 firmware 2.20; only
harmless commands are sent (`shim/u48_guard.h`). What the software did:

| Time | Transfer | Result |
|---|---|---|
| 1.24 s | TT 36h `4C 55`, TT 37h 1 byte | the LT48's echo, 55 |
| 1.24 s | TT 25h, Default Mode byte 02 | not sent (FPGA byte); retried for 1.0 s |
| 2.25 s | 51h, AA, 55, 00, length, text | "LabTool-48 Firmware Version 2.20" |
| 22.47 s | `3E 40 30 01`, TT 37h 4 bytes | 64 39 00 00 (14692) |
| 22.47 s | `3F AA 55 40 30 01` | not sent (EEPROM write); retried for 2.0 s |
| 24.56 s | KP_CLOSE for both plug-ins | a normal exit |

- With no echo (the runs above) the Default Mode byte did not come: it
  follows a good echo. On the LT48 it would be socket pin 1, state 2 (an
  input, parallel spec section 6); what it means to a 48XP is not known.
- Its timeout did not stop the software from asking for the version.
- After the version nothing was sent for 20 s, until the two EEPROM
  transfers just before the exit. The program was still in demo mode
  (owner). Next: the same with the FPGA bytes let through (owner; the ZIF
  socket is empty).
- **Every hardware transfer still went to LTKPB1**, with a programmer
  that answers and the ECR at 95h. LTKPE1 got only configuration (TT 2Fh).
- The LT48's two EEPROMs were the same before and after (all 128 bytes).

**Second run, FPGA bytes let through** (same day): the start-up test is
four rounds of echo and one Default Mode byte: 55 / 02, AA / 06, 00 / 0A,
FF / 0E. All four echoes were right. On the LT48 the four bytes are socket
pins 1..4, state 2 (inputs); their replies are not read, only Busy is
waited for. Then the version string twice: as before, and as TT 36h
`51 AA 55`, TT 37h 1 byte (the length), TT 37h 33 bytes. The last was
wrongly refused by our guard, which did not take the length from a
buffer, and so was everything after it (fixed); the run says nothing
about what the software does with two good version strings.

**Third run, guard fixed** (same day): every start-up transfer succeeded,
the four echo rounds and both version strings, all done 10 ms after the
first echo. Then nothing was sent until the exit 2.2 s later (EEPROM read,
and the EEPROM write, refused). So the software found a working programmer
and went no further by itself. The version text, "LabTool-48 Firmware
Version 2.20", is the last thing it read: most likely it is not the model
it wants (TENTATIVE; the text a 48XP returns is not known). Still only
LTKPB1.

**Public reports agree** (forum.dataman.com, read 2026-12-12): with later
software (8.3) an LT48 that answers "LabTool-48 firmware version 2.20"
gets a message to upgrade the hardware to XP/UXP (viewtopic.php?p=10875,
2015; p=20767, 2017, similar). Support there: the 48XP needs software 8.32
or above and does not work with 4.67; firmware 1.9 is a 48, 2.0 and above
a 48LV. So the software tells the models apart; by the version text or by
something else is not known. No report of a 48XP's own text was found.

**Next:** `USB2LT48_VERSION_TEXT` (shim/README.md) gives the software
another version text; "LabTool-48XP Firmware Version 2.20" is a guess.

**Fourth run, "LabTool-48XP Firmware Version 2.20"** (same day): the
software read that text twice and then did exactly as in the third run:
nothing more until the exit. So this text alone does not take it further.
Either the text is still not the right one, or what stops it is not the
text (the Windows version, the owner's explanation for demo mode, is one
candidate).

The owner, watching the screen: still demo mode. The software seems to do
no more with the version text than show it (the DataMan edition with
"LabTool" replaced by "DataMan"). So the text is not what keeps it in
demo mode there (it does matter in the search for a programmer: eighth
run, below). Next: the Windows
XP compatibility layer again, this time with a programmer that answers
(in the second run of the software every transfer timed out, so it could
not have left demo mode whatever Windows it saw).

**Fifth run, not the test it was meant to be** (same day): started with
`__COMPAT_LAYER=WINXPSP3`, still demo mode (owner), but the log shows none
of our settings: record only, nothing answered. Measured on Windows 10
with a small program of ours: WINXPSP3, WINXPSP2 and WIN98 need an
elevated start (CreateProcess error 740). Windows then starts the launcher
again as administrator with a fresh environment, most likely without
`__COMPAT_LAYER` too, so the program probably saw the real Windows. The
second run of the software may have had the same fault. Layers that need
no elevation and keep our settings, also through the launcher:

| `__COMPAT_LAYER` | Version functions | Registry `CurrentVersion` |
|---|---|---|
| (none) | 6.2 | 6.3 |
| WinXPSp3VersionLie | 5.1 SP3 | 6.3 |
| WIN2000 | 5.0 | 5.0 |

### Sixth run: past the Windows check, the search for a programmer (2026-12-12)

With `__COMPAT_LAYER=WIN2000` the software did not complain about the
Windows version (owner). It searched for its programmer, then said
"Dataman-48XP/UXP not found" and went into demo mode. The search works on
the port's registers directly, with no transfer (TT). At each of 378h,
3BCh and 278h it makes three attempts:

| Attempt | ECR | Control register, in order | Then |
|---|---|---|---|
| 1 | 94h (mode 100, EPP) | E4 EE EA EE E4, C4 | polls the status register, writes E4 4 times between the polls |
| 2 | 35h (mode 001, byte mode) | E4 EE EA EE E4, C4 | polls the status register |
| 3 | 14h (mode 000, standard) | 00 02 00 | waits 0.9 s, polls the status register |

Each poll lasted about 0.24 s. The shim answered every status read with
00h, so nothing could be found. After the first attempt's E4 it also
writes 01h to the status register (the usual clearing of an EPP timeout).

The control register values as pin levels (bits 0, 1 and 3 are inverted
on the pins; names as an EPP port's):

| Value | nWrite (1) | nDStrb (14) | nInit (16) | nAStrb (17) | Held for |
|---|---|---|---|---|---|
| E4 | high | high | high | high | 0.1 s |
| EE | high | **low** | high | **low** | 0.1 s |
| EA | high | **low** | **low** | **low** | 0.3 s |
| EE | high | **low** | high | **low** | 0.1 s |
| E4 | high | high | high | high | 0.1 s, then 0.3 s to C4 |

C4 is E4 with bit 5 (direction) clear: the data lines driven.

- So **the reset is most likely made with both strobes and nInit low**
  (open question 3). Confirmed on a 48XP on 2026-12-24: all three are
  needed ("The reset sequence and the XP board", below).
- Attempt 3 is the LT48's own reset (parallel spec, section 3): 02 is
  nReset (pin 14) low, for 0.2 s, with nCommand (pin 16) low. It looks
  for an LT48 there (seventh run).
- The LEDs blinked because the shim takes control bit 1 going to 1 for
  the LT48's nReset and resets it: nine times here.
- The echo test and the version string came only after the message, at
  the last port (278h): as in the earlier runs, part of the demo mode.

Next: `USB2LT48_STATUS=A0`, the status register reads bits 7 and 5 set,
the owner's condition for ready.

### The reset sequence and the XP board (2026-12-23)

**Answered on a real 48XP (2026-12-24): the reset needs pins 14, 17 and 16
low at the same time**, in any order. Results and the proposed change to
the board: below.

**What the software does** (its port writes, sixth run, above): nInit is
pulsed for 0.3 s inside a 0.5 s pulse on both strobes; the strobes fall
and rise in one port write; nWrite stays high, so no byte is written.

**On an LT48 or 48LV the same sequence is a valid reset** (owner's
question): pin 14 is nReset, whose falling edge starts it, and by the end
of the 0.5 s the LT48 has restarted (Busy cleared about 326 ms after the
edge; findings, "Hard reset of the LT48"). Pins 16 (nCommand) and 17
(BackMux) do nothing without a strobe on pin 1.

**Before the test it was not proven to be aimed at the 48XP.** For it: EPP cycles
follow it, which an LT48 does not understand; the LT48 has its own
attempt (attempt 3); and the nInit pulse does nothing on an LT48. The
software's message names the 48XP and the 48UXP together, so it may be for
either.

**What the control bits do in EPP mode** (owner's question, 2026-12-23).
Attempt 1 writes the ECR (94h, EPP) first, so its reset is made in EPP
mode. Bits 0, 1 and 3 are 0 at every EPP access (C4, E4); bits 1 and 3 are
1 only during the reset (EE, EA), where no EPP register is accessed. Two
datasheets:

- National PC87332 (May 1995): the bits directly control the pins, and
  must be 0 before the EPP registers are accessed, because the hardware
  drives those pins during an access. (Its ECR has mode 100 as reserved:
  EPP is chosen elsewhere, so the software expects another kind of chip.)
- SMSC FDC37C672: in EPP mode with no cycle running, the outputs are as
  set by the control port. For EPP 1.7 the same rule for bits 0, 1 and 3.
  During a cycle, bit 0 set forces nWrite low; nothing is said about
  bits 1 and 3.

So on such chips EE pulls pins 14 and 17 low in EPP mode too, as in the
table above. The log shows register writes only; no pin was measured.

**The test:** `tools/xp_reset_test/` is a Python script for someone with a
48XP and a real parallel port, under Linux (`/dev/port`, nothing to
install). It pulls each pin alone, the pairs, all three, then the
software's sequence.
Watching Busy alone would show nothing: on the LT48 a
reset raises Busy only through a byte sent soon after it. So the script
leaves an Echo command half sent (4Ch) and sees afterwards whether the
programmer still waits for the rest. It assumes the 48XP's Echo and byte
mode work as its software uses them (seventh run). It also records the
status register while each strobe is held low, a first look at nWait.
The Linux version has been tried against a simulated programmer only.

**The result (2026-12-24, a 48XP owner).** Run on Windows 10 with the
tester's own Windows variant of the script (InpOut32 for the port; not in
the repository; the same tests, bytes and times). Port 378h with an ECR,
in byte mode; every echo correct.

| Pins low | Status while low | Reset? |
|---|---|---|
| none | EF | no |
| 16 | EF | no |
| 14 | 6F | no |
| 17 | 6F | no |
| 14 + 17 | 6F | no |
| 14 + 16 | 6F | no |
| 17 + 16 | 6F | no |
| 14 + 17 + 16, in one port write | AF | **yes** |
| the software's sequence | 6F, AF, EF | **yes** |

nWrite was high during every pulse (control bit 0 was 0 in every value
written: E4 with only bits 1, 2 and 3 changed) and the port's data lines
were inputs, both as in the software's sequence. So a strobe looked like a
read to the 48XP. Whether the reset needs nWrite high was not tried.

What it shows:

- **All three low reset it; nothing less does; the order does not
  matter.** The likely reason for the strobes (ours): both are never low
  in a normal cycle, so a stray nInit cannot reset the 48XP.
- **The 48XP drives nWait:** pin 11 is low at rest and high while a strobe
  is low (status bit 7, inverted, 1 to 0), as the EPP handshake needs
  (working assumption of 2026-12-19). Only the levels: read 0.3 s after
  the strobe, so nothing about its speed.
- **During the reset** pins 11 (nWait) and 10 (Intr) are low. With nInit
  high again and the strobes still low, nWait stays low and Intr is high.
  The stand-in can copy this.
- **Echo and reads work in byte mode**, as the software makes them.
- After a reset the first reply was A5h, the byte of the echo before the
  test: the reset does not clear the 48XP's reply latch. The next reply
  was the new echo's 5Ah.

**The first XP board (December 22, git tag `xp-board-20261222`) cannot make
this reset.** RnW_DnA steers the one strobe to nAStrb or to nDStrb, so the two
are never low together. The decision of 2026-12-23 to leave the board as
it is rested on nInit alone being enough, and no longer holds. **Don't
order that board.**

**The new reset circuit (owner's design, 2026-12-24; netlist checked by
us, not simulated or built).** It is in the new version of the board, which
replaced the first one in `driver_board_xp/` on 2026-12-26, laid out and
routed. Pin 16 is now **active low** (owner): the stock firmware drives it
high, a PC port's idle level, and that must mean "no reset". Its net on
the FX2 side is **nInitSel**; Init is an internal net, nInit the 48XP's
line.

| Net | Made by | Meaning |
|---|---|---|
| nStb | OR(nStb_nReset, nOE) | low = a strobe while enabled (was ng) |
| nWOE | OR(nOE, RnW) | low = write drive on (as before) |
| iDS | NAND(nInitSel, OR(nStb, WnR_AnD)) | nDStrb low: a data strobe, or nInitSel low |
| iAS | NAND(nInitSel, OR(nStb, RnW_DnA)) | nAStrb low: an address strobe, or nInitSel low |
| Write | NOR(RnW, nOE (R8) or nStb (R9)) | nWrite low (as before) |
| Init | RnW_DnA through R18 (100K), held low by Q6 while nInitSel is high | nInit low: nInitSel low and RnW_DnA high |

WnR_AnD, OE and the direction latch are as before, and so are the clamps
on iDS and iAS. Normal cycles (nInitSel high) are unchanged.

The reset, with the software's stages; nStb_nReset and nOE stay high
all the time (no clamp on the strobe drivers; the data and nWrite
drivers and the 74LVC541A off):

| Step | nInitSel | RnW_DnA | nDStrb, nAStrb | nInit | As the software's | Held for |
|---|---|---|---|---|---|---|
| idle | 1 | 0 | high | high | E4 | |
| 1 | 0 | 0 | **low** | high | EE | 0.1 s |
| 2 | 0 | 1 | **low** | **low** | EA | 0.3 s |
| 3 | 0 | 0 | **low** | high | EE | 0.1 s |
| 4 | 1 | 0 | high | high | E4 | |

- RnW_DnA only moves the direction latch meanwhile (it is transparent
  while nOE is high); the next cycle sets it again.
- **Q6 is a transistor, not a gate, on purpose** (owner): it must hold
  Init low without a glitch while the board's supply rises, and a gate's
  output is not defined then. Q6 (BSS138, gate on nInitSel through R17,
  1K) is driven by the FX2, which always has power.
- **R18 makes Init slow** (a few us, estimate), so the edges of nInit may
  chatter; the strobes do not depend on it. 10K would be about ten times
  faster and cost 0.33 mA from PA3 while RnW_DnA is high. Kept at 100K so
  far.
- **R15 (10K to ground) is on nInitSel**, for the 5 V protection of the
  CLKOUT net (below). It pulls towards *active*: the FX2 must drive pin 16
  high whenever the board has power.
- **Board without power:** nothing pulls the 48XP's lines, whatever the
  pins do. That covers the stock firmware's idle (pin 16 high, pin 17
  low, so Init is held off as well), USB suspend, and the time before the
  board type is known.
- **Firmware rules:** nInitSel high and RnW_DnA low, with the hold on,
  before PD1 is switched on or off. nInitSel low only for the reset,
  never in the hold (the clamps would keep the strobes high).
- Lost: nInit low without the strobes, which does nothing (table above).
- **Parts:** 3 x 74LVC02A, 1 x 74LVC00A, 1 x 74LVC32A, 1 x 74LVC1G02,
  2 x 74LVC06A, 1 x 74LVC541A; no gate spare. New: Q6, R17, R18.
- **The emulator board** must drive its J1 pin 16 from a GPIO: GP27,
  since 2026-12-27 ("Buffered through a second XP board", below).

An earlier proposal of ours (two FETs on the strobe lines, their gates on
an active-high Init) was wrong: the stock firmware's idle would have held
both strobes low, even with the board unpowered.

Until then a user can switch the 48XP off and on.

Without a parallel port: short the pins to ground at the connector, with
pin 18 grounded (the cable detect), and watch the LEDs. Weaker: whether
the LEDs show a reset is not known, and ground must be found with a meter
first.

### Seventh run: the 48XP's bus protocol, register by register (2026-12-12)

With the status register reading A0h every poll ended at its first read,
and each attempt went on to an echo test (4C, Di, 00, then read Do; Di =
55, AA, 00, FF), still with direct port accesses. The shim did not pass
these on, so every read gave 00 and the software again found nothing
(owner). It does not stop at the first wrong echo. What it does:

**Attempt 1, EPP mode** (ECR 94h). Before each access it polls the status
register for ready.

| Step | Port accesses |
|---|---|
| Command Mode byte | control C4, EPP address register (base + 3) written |
| Default Mode byte | control C4, EPP data register (base + 4) written |
| Read the reply | control E4 (data lines in), poll, EPP data register read |

**Attempt 2, byte mode** (ECR 35h): the same bus cycles made by hand.

| Step | Port accesses | Pins |
|---|---|---|
| Command Mode byte | C4; data register; CD; C4 | CD: nWrite and nAStrb low |
| Default Mode byte | C4; data register; C7; C4 | C7: nWrite and nDStrb low |
| Read the reply | E4; E6; data register read; E4 | E6: nDStrb low, nWrite high |

**Attempt 3, standard mode** (ECR 14h): the LT48's protocol: 00 / 01 a
Command Mode strobe, 04 / 05 a Default Mode strobe, then the reply as two
status reads with BackMux (0C, then 04).

What this confirms or adds:

- The owner's description (Protocol, above): address write = Command
  Mode, data write = Default Mode, data read = the reply; ready is status
  bits 7 and 5 set, polled **before** each access. The software never
  reads the EPP address register.
- In byte mode **nWrite falls and rises in the same port write as the
  strobe**, with the data put out one port write earlier, and nWrite is
  high between strobes. So the 48XP takes a byte with no nWrite setup
  before the strobe. A board whose nWrite is low all the time the data
  lines are driven only makes it earlier.
- The read comes after the last strobe and is no strobe of its own to the
  command interpreter: an echo is three strobes and a read, as on the
  LT48.
- The direction bit is turned in a port write of its own before the read
  strobe, and turned back after it.
- The search uses no transfer (TT) at all.

The shim now passes the EPP registers on to the LT48 through the guard
(`USB2LT48_XP_ON_LT48`; echo tried on the LT48), and its status register
reads A0h by itself.

### Eighth run: the version text decides (2026-12-12)

With the EPP registers reaching the LT48, the first attempt at each port
passed all four echoes. The software then wrote the ECR (94h) again, read
the Firmware Version String through the registers (51 AA 55 00, the
length, then one 00 strobe and one read per byte), and after its last
byte closed the port at once, without attempts 2 and 3, and went on to
the next port. The same at 378h, 3BCh and 278h, then "not found" again
(owner). Nothing comes between the last byte of the text and giving up,
so **the search rejects the LT48 by its version text** (or by its
length). Which text it accepts is not known.

`USB2LT48_VERSION_TEXT` now works on this path too, with a text for each
port ("A|B|C": 378h, 3BCh, 278h), three guesses in one run.

### Ninth run: accepted as a 48XP, and LTKPE1 used (2026-12-12)

With "LabTool-48XP Firmware Version 2.20" at the first port, the software
stopped searching and reported an XP/UXP programmer with firmware 2.20
(owner). It was found by attempt 1, EPP mode.

- **From then on every hardware transfer went to LTKPE1**, the plug-in
  opened first; LTKPB1 got only configuration (TT 2Fh). So in demo mode
  it uses B, and with a programmer found in EPP mode E. With one found in
  byte mode (attempt 2) presumably B (TENTATIVE). This settles what the
  second run left open.
- What it sent, with the opcodes' LT48 names:

| Time | Transfer | Result |
|---|---|---|
| 3.30 s | TT 36h `39 AA 55 00 B0 13 00`: write 20 bytes to XMem B000h | refused by our guard, retried for 1 s |
| 4.22 s | TT 2Eh, read 1 byte | refused (the command before it was), retried for 1 s |
| 5.24 s | version string, EEPROM read (3Eh), the four echo rounds, version string twice | all right |
| 17.2 s | EEPROM read, EEPROM write (3Fh) | the write refused, as before |

- So right after finding the programmer it writes 20 bytes to the
  programmer's RAM and then reads one byte back. What lies between (more
  commands, perhaps a call of what it wrote) it skipped once the write
  had failed. B000h is RAM on the LT48 too (parallel spec, section 9).
- Nothing else of the 48XP's protocol differed from the LT48's so far.
- The LT48's EEPROMs are still the same as before all runs.

Settings of this run: `__COMPAT_LAYER=WIN2000`, `USB2LT48_XP_ON_LT48=1`,
`USB2LT48_ECR=95`, `USB2LT48_VERSION_TEXT`.

If the write is let through, what it writes may be the vendor's program
code: look at addresses, lengths and commands only, never at the bytes
(clean room).

### Tenth run: the 20 bytes are a small program (2026-12-12)

With writes to the data RAM (4800h..BFFFh) let through (owner; running
code still refused), right after finding the programmer:

1. TT 36h: 39h (XMem Write Array), B000h, 20 bytes; then TT 36h with the
   20 bytes, both right.
2. TT 36h: 3Bh (Call Address), 5 bytes with its address: refused by our
   guard, retried for 1 s.
3. TT 2Eh: 1 byte read, refused once.

So the software loads a 20-byte program, calls it and reads one byte it
returns. What the program does and what the byte means is not known (its
bytes were not looked at: clean room). Guess: it tells models apart, the
48XP from the 48UXP for example. Without the answer the software went on
as before, with an XP/UXP programmer found (ninth run).

### Eleventh run: the whole start-up, the program included (2026-12-12)

The owner looked at the 20 bytes: safe to run, a small challenge to the
FPGA, perhaps against clones (owner's guess). The guard can now run one
program approved by its fingerprint (`USB2LT48_XP_RUN`, shim/README.md);
the same program came again, so it does not change from run to run.

- The LT48 ran it and returned 00h, in step afterwards. Nothing was
  refused until the EEPROM write at the exit. "Worked fine" (owner).
- **The LT48 passed the check.** The program branches back when the check
  fails (owner): it waits for something, or more likely hangs on purpose.
  Here it returned at once, so the check held; 00h is what it returns
  then.
- Another reading (owner, 2026-12-13): the check may just be a presence
  test of the top board's FPGA. A missing top board would not need a
  hang, though, so the hang itself looks deliberate (owner).
- A programmer that failed would stay in the loop with Busy high, so every
  later transfer would time out until a reset (a deduction, not seen). The
  ninth and tenth runs do not show that case: there the program never
  ran, and the LT48 went on answering.
- The start-up ends there: no FPGA image, voltage or relay command until
  a device is worked on.
- The LT48's EEPROMs are unchanged.

### Where the experiment stopped (owner, 2026-12-12)

Paused here by the owner, confident that the rest will work.

- **The Top Board is probably the LT48's** (owner, TENTATIVE): it holds
  the FPGA and all the driving and sensing of the ZIF socket. It fits
  that the FPGA check passed on the LT48, and what the vendor's support
  wrote on forum.dataman.com: the UXP upgrade kit replaces the lower
  board (viewtopic.php?p=20767), and an LT48 with the 48LV's top board
  can take it (p=11224).
- **Next, when taken up again:** let the guard pass the FPGA image
  (LABTOOL_OP_38; the owner agrees), then pick an EPROM with the ZIF
  socket empty and read it. Voltages, relays and routing stay refused.

### Twelfth run: a device selected and read, FPGA image loaded (2026-12-12)

Taken up again the same day, with the FPGA image and test vectors of FPGA
bytes let through, the ZIF socket empty. Everything the software sent
after its start-up, by command (the contents of programs and the image
were not looked at):

| Time | Commands | Result |
|---|---|---|
| 23.4 s | the start-up checks again | right |
| 23.4 s | 39h: 600 bytes to B000h, 3Bh: call it | the call refused (another program), retried for 2 s |
| 25.4 s | Default Mode bytes CC, 91, then 13 bytes read | refused with it |
| 25.4 s | 49h (safe state), version string | right |
| 25.4 s | 39h six times: 5000h (226 bytes), 6000h (181), 7800h (275), 8000h (425), 7000h (245), 9000h (254) | right |
| 25.4 s | 47h, Gentle Sense Socket Pins | refused, retried for 1 s |
| 33.1 s | 38h and the FPGA image, 2778 bytes (0ADAh) | right, 29 ms |
| 33.1 s | 0Fh 0Fh, pull-up DAC at its highest | refused, retried for 1 s |
| 34.1 s | the start-up checks again, 49h | right |
| 37.0 s | 40h 04, the green LED | right |

- **The FPGA image has the LT48's length**, and the LT48 went on working
  with it loaded (echo, version string). That supports the same FPGA and
  Top Board (owner, above); it does not prove the image works.
- Every command is again one of the LT48's, with the LT48's parameters.
  It puts programs into the MCU's RAM at fixed addresses, presumably its
  device algorithms, and calls the one at B000h with 3Bh.
- The owner saw a dialog with garbled text, where a message about the ID
  was expected. By its time it belongs to the refused pin check (47h): the
  software waited 6.6 s after the last retry, then went on. With 47h let
  through (thirteenth run) there was no dialog, although the 13-byte read
  was still refused.
- The LT48 is unharmed: EEPROMs unchanged, test_shim_hw passes.

### Thirteenth run: pin check and pull-ups let through (2026-12-12)

The guard now passes 47h (Gentle Sense Socket Pins), 0Fh and 11h (pull-up
level and enable). The same seven programs as in the twelfth run
(fingerprints), no dialog, "Timeout error" on the main screen (owner).

- **The pin check replied as if a chip were in the socket:** 00 FE FF FF
  DF 00, 00 00 80 00 00 00. With bit 0 of the first byte as socket pin 1,
  the first six bytes are pins 10..37, 39 and 40: a 32-pin chip in pins
  9..40 without its pins 1 and 30. The last six are socket pin 24, the
  chip's pin 16. That is the SST 29EE010's pinout (1 and 30 not connected,
  16 ground), and that chip was in the socket (owner). So the software got
  a true answer about a real chip. Before and after the run, with the
  socket empty, it read all zeros.
- Then the FPGA image, 0Fh 0Fh, and 31 FPGA bytes in one transfer (22h,
  26h, 2Ah, ...), all accepted.
- **Stopped at 1Dh, Route GND "Relay GND"**: refused, retried for 10 s,
  then the timeout error. The pin is not known, as the parameter comes in
  the next transfer. No supply command had been sent before it.
- Closing: start-up checks, 49h (safe state), green LED, as before. The
  LT48's EEPROMs are unchanged.

**Allowed next (owner, 2026-12-12):** 1Dh, the ground relays; the other
relays, the supply DACs and the unchecked programs stay refused. Tested
on the LT48 with a disconnect of pin 24 (1D 2E), socket empty; it adds to
a relay cycle counter (usb2lpt-findings.md, "Relay cycle counters").

### Fourteenth run: a read with the socket empty (2026-12-12)

On the screen (owner): "No device on socket!", "Timeout Error", "Read
aborted". The log has a first, short session too, start-up only.

- 47h (pin check) returned twelve zeros, and the software reported that
  there is no device: it uses the LT48's reply, and reads it rightly for
  a chip (thirteenth run) and for none.
- 2.8 s later, presumably after the owner's answer to that message: 4Fh
  with 64 00 (a 10 ms delay), right, then 54 54 (54h, "if over-current
  has occurred, return to safe state", twice), refused by the guard and
  retried for 1 s. That is the timeout error.
- Then the start-up checks, 49h (safe state) and the green LED.
- No FPGA image, pull-up or relay command this time: with an empty
  socket the software does not get as far as 1Dh.

### Fifteenth run: the ground relay connected (2026-12-12)

54h let through as well; the SST 29EE010 in the socket. After the pin
check (the same 12 bytes as in the thirteenth run), the FPGA image, 0Fh 0Fh
and the 31 FPGA bytes:

- **1D 2F: "Relay GND" connected to socket pin 24**, the chip's pin 16,
  its ground. Sent as two TT 1Dh, the parameter in the opcode field.
- **Stopped at 1Eh, Route GND "Virtual GND"** (its pin not known: the
  parameter comes in the next transfer), refused and retried for 10 s:
  "Timeout error". No supply command before it.
- Then the start-up checks, 49h and the green LED, as before.
- Relay cycle counter 30h went up by one, as the owner's table has it
  for GND pin 24 (usb2lpt-findings.md, "Relay cycle counters").

### Sixteenth run: up to the supply relay (2026-12-12)

1Eh let through as well; the SST 29EE010 in the socket, Read pressed. On
the screen (owner): "Timeout Error" and a dialog "Device ID unmatched".

| Time | Sent | Result |
|---|---|---|
| 23.33 s | pin check, FPGA image, 0F 0F, 31 FPGA bytes | as before |
| 23.36 s | 1D 2F, 1E 2F: both grounds to pin 24 | right |
| 23.39 s | 54 54, TT 3Dh (status, nothing sent), 4F 64 00 (10 ms); four rounds | right; status 87h |
| 23.43 s | 56 0A 01, current limit DAC 10 and enable | refused, 1 s |
| 24.44 s | 40 01 (LED), FPGA bytes 99 7D 75 9D | right |
| 24.44 s | 1Ch, Route VCCP "Relay VCC" | refused, 10 s |
| 34.46 s | start-up checks, 49h; then the dialog | |
| 47.92 s | after the dialog: delay, 54 54, status, FPGA byte 9E, 1Ch | 1Ch refused, 10 s |
| 57.94 s | the FPGA image again, 49h, green LED | right |

- Read as the default logic-map's P2 bytes (the vendor's image may differ),
  99 7D 75 9D put pins 39, 32, 30 and 40 high: the chip's WE#, OE#, CE#
  and VCC. 9E would then release pin 40 before the relay takes over.
- The relay's pin is not known (it comes in the next transfer); 40, the
  chip's VCC, is expected.
- The dialog does not say that the chip is wrong: it had no supply, and no
  ID was read from it.
- No supply DAC command before the relay. With the DACs at 0 the VCCP rail
  is at about 1.1 V (usb2lpt-findings.md, "The four rail DACs"), so letting
  1Ch through alone would leave the chip at 1.1 V with inputs at 5 V until
  the software gives up: 1Ch and the VCCP DAC belong together.
- Relay cycle counter 30h went up by one again (42421), no other.

**Allowed next (owner, 2026-12-12): power for the chip**, with
`USB2LT48_XP_SUPPLY=40` (shim/README.md): the current limit (56h), the
VCCP DAC (10h, 12h, 13h for Vn 0, at most 5.5 V) and the VCCP relay to pin
40 only; no ground to that pin. VHH, the other pins and the unchecked
programs stay refused. Any refusal or failure with the supply on, and the
end of the session, switch everything off with 49h, or with an LT48 reset
if that cannot be sent. Tried on the LT48, socket empty: relay closed with
VCCP at 5 V, echo right, and all relay bits (RAM 28h..2Fh) 0 after the
close. The reset way is not tried on the LT48.

### Seventeenth run: the chip powered, and the read starts (2026-12-12)

With the supply allowed for pin 40; the SST 29EE010 in the socket, Read
pressed. "Timeout error", and a relay clicked (owner). After the steps of
the sixteenth run:

| Time | Sent | Result |
|---|---|---|
| 24.329 s | 56 0A 01, current limit; 40 01 (LED) | right |
| 24.330 s | FPGA bytes 99 7D 75 9D | right |
| 24.332 s | 1C 4F: VCCP relay to pin 40; FPGA byte 9E | right |
| 24.354 s | 10 00 64: VCCP to 5.0 V; over-current check, 10 ms | right; status 87h, as before |
| 24.355 s | FPGA bytes C4 00, C8 00, CC 00 | right |
| 24.367 s | **3B AA 55 00 50: call the program at 5000h** | refused; the guard switched everything off |
| 38.22 s | the software's own switch-off: VCCP 0, 9E, 1C 4E, the 31 FPGA bytes, 1D 2E, 1E 2E, FPGA image, 49h | right |

- The supply order: ground, current limit, inputs high, VCCP relay, then
  the DAC. The chip had 5 V for about 13 ms.
- C4 00, C8 00, CC 00 have the form of a register number and a value,
  perhaps the first address; a guess, the vendor's FPGA image decides.
- **The read itself is done by the program at 5000h** (226 bytes,
  fingerprint C5EB99CD4C8EBB45, the same in every run so far).
- Afterwards all relay bits were 0 and the LT48 answered. Counters: 28h up
  by two (the VCCP connect, the GND disconnect), 30h by one (the GND
  connect), as the findings have it.

**Allowed next (owner, 2026-12-12): the program at 5000h**, by its
fingerprint, not looked at by the owner ("I'm sure it's fine"). The other
programs stay refused. While an allowed program may be running, a refusal
or failure switches everything off with an LT48 reset, as the program
could take a 49h as its own data; tried on the LT48 with a program of our
own, VCCP on, socket empty: reset confirmed, relays off, in step.

### Eighteenth run: the program at 5000h called (2026-12-12)

"Timeout again" (owner). Two attempts in the log, the second about 5 s
after the first had failed:

| Time | Sent | Result |
|---|---|---|
| 23.504 s | 3B AA 55 00 50 | right: the program runs |
| 23.505 s | 05h, one Command Mode byte | refused: the guard took it for an opcode (the LT48 has no 05h); everything off with an LT48 reset, confirmed |
| 38.41 s | again from the FPGA image on, VCCP at 5.0 V, then FPGA bytes 7C 7D and a 1 ms delay | right |
| 38.540 s | **3B AA 55 00 60: the program at 6000h** (181 bytes, fingerprint 63C0F1440861A021 in all six runs) | refused, everything off |

- So the software also gives its programs parameters with nCommand low.
  The guard now passes such a byte while an allowed program runs if it is
  no opcode of the LT48's; one that is an opcode is still taken as one.
- Perhaps 5000h reads the ID and 6000h the data: the second attempt, after
  the failed ID, went straight to 6000h. A guess.
- 7C 7D, as P2 bytes of the default logic-map: pin 32, the chip's OE#, low
  and high again.
- The LT48 is unharmed: relay bits 0, version string right.

### Nineteenth run: a whole chip read (2026-12-12)

The program at 6000h let through as well (owner, by fingerprint, not
looked at). The LabTool-48XP's software read the SST 29EE010 on the LT48:
"Worked exactly like the old program - maybe a little faster" (owner).

- **131,072 bytes**, in 100 transfers of 1,310 and one of 72 (TT 2Eh), in
  1.50 s: 85 KB/s, 11.4 us per byte. 338 transfers, no errors; refused
  were only the 600-byte program at selection and the EEPROM write at the
  exit.
- **The ID:** the program at 5000h takes 05h (Command Mode) and then 90 F0
  74 7C (Default Mode), and two bytes are read: 93 FB. Those are also the
  first two bytes of the chip's data, so the chip gave data, not its ID:
  most likely why the software reports a mismatch.
- **The data is not checked yet.** It looks like random data (as the chip
  was given), 16-bit byte sum 5CA9h, SHA-256 a0bb965c...; it is not the
  data of 8 December's Windows run, but the chip was programmed on Linux
  afterwards with other random data. To compare: the sum the LT48's own
  software shows for the same chip.
- The supply was switched off by the software itself after each step, and
  the relay bits were 0 at the end.

## Driver board: requirements

To be derived from the description above. Questions it must answer:

- Which lines are outputs, inputs, or both, and at what levels.
- The data lines are bidirectional (owner, 2026-12-11): direction
  control, and a handover with no contention (the LT48 board's 74LVC07A
  outputs are open collector, one direction only). See below.
- Detection and power, as PD0/PD2/PD1 do for the LT48 board (hardware
  description section 5), and nothing driven into an unpowered device.
- 5 V tolerance and current into the adapter's 3.3 V rail
  (`usb2lpt-findings.md`, "The 3.3 V rail and current fed into it").
- Whether one board can serve both the LT48 and the 48XP, or two boards
  are simpler.

What the description already says about the driver board:

- The data lines are bidirectional, and the direction changes at every
  switch between reads and writes. The LT48 board's 74LVC07A data
  drivers work in one direction only, so the new board needs a transceiver
  with direction control, driven so that the board, the FX2 and the
  48XP never drive the lines against each other.
- The FX2 sets its data pins to inputs before nDStrb goes low (read,
  step 1), which leaves a window in which the board's direction can turn
  first.
- How the 48XP drives the data lines, push-pull or open collector, is
  not known (owner, 2026-12-11). Open collector with stiff pull-ups would
  be the safe choice if contention ever occurred. (Our note, to check
  against IEEE 1284 itself: as we recall, its Level 2 drivers are
  push-pull with a defined output impedance, so the standard may not
  settle it.)

Direction control (owner, 2026-12-11). Three options were weighed:

1. The board takes its direction from the strobes and nWrite. Set aside:
   the board cannot see when the FX2 turns its own data pins around.
2. A separate direction line from the FX2. Set aside: the board has no
   more pins, and the pins whose use on the 48XP is not known (10, 13, 15,
   16) are not to be assumed free.
3. **Chosen direction (owner's leaning):** the FX2 sends recoded signals
   on its control outputs, and the board decodes them into nWrite,
   nDStrb, nAStrb and its own transceiver direction.

### The FX2 to board encoding (owner, 2026-12-11)

The three control lines from the FX2 get new meanings on the board's
FX2 side; the board makes the 48XP's signals from them. nInit (pin 16,
PA2) passes through unchanged.

| DB25 pin | FX2 pin | EPP name at the 48XP | Meaning between FX2 and board |
|---|---|---|---|
| 17 | PA3 | nAStrb | Direction/Address |
| 14 | PA1 | nDStrb | OurOutputEnable |
| 1 | PA0 | nWrite | nStrobe |

- **OurOutputEnable inactive:** Direction/Address gives the direction.
  The board's data drivers are off.
- **OurOutputEnable becoming active:** the direction is latched and the
  drivers for that direction turn on.
- **OurOutputEnable active:** Direction/Address is the Address signal.
  - nStrobe low with Address true: nAStrb low (Command Mode).
  - nStrobe low with Address false: nDStrb low (Default Mode).
  - nWrite goes low with the strobe only in the write direction.
    Changed 2026-12-12: nWrite is low for as long as OurOutputEnable is
    active in the write direction ("nWrite follows the data drivers",
    below).
- **Every nStrobe pulse lies entirely inside an OurOutputEnable active
  pulse:** OurOutputEnable becomes active before nStrobe falls and
  becomes inactive only after nStrobe has risen again.

So a write is: direction "write", OurOutputEnable active, Address, data,
nStrobe low and high (repeated for more bytes, Address changing between
strobes as needed), OurOutputEnable inactive. A read is: FX2 data pins to
inputs, direction "read", OurOutputEnable active, Address false, nStrobe
low, sample, nStrobe high, OurOutputEnable inactive.

### Our notes on the encoding (ours, for the owner to decide)

- **Every step changes one line.** Direction is set while
  OurOutputEnable is inactive, the latch closes on one edge, Address
  changes only while nStrobe is high, the strobe is one line. Skew
  between the lines cannot decode as a strobe nobody sent, provided the
  FX2 keeps these orders (it writes them one at a time).
- **A transparent latch, not an edge-triggered one.** If the latch
  follows Direction/Address while OurOutputEnable is inactive and holds
  when it becomes active, the transceiver's direction has settled before
  its outputs are enabled. An edge-triggered flip-flop would change the
  direction on the same edge that enables the drivers, with a few
  nanoseconds of the old direction driving. The FX2 keeps
  Direction/Address steady for the latch's hold time after the edge.
- **Senses (degree of freedom, owner 2026-12-11):** chosen when the
  logic is fitted, whichever needs fewer parts. Starting proposal:
  OurOutputEnable active low, so the idle and
  unpowered level (high) leaves the drivers off. Direction/Address low
  = write and Command Mode, high = read and Default Mode. Then the usual
  pattern needs no extra changes: a write starts with a Command Mode
  opcode (low, already the latched "write"), and reads are Default Mode
  (high, already the latched "read"). This also matches the LT48's
  nCommand (low = command interpreter).
- **Address read:** read direction with Address true would give nAStrb
  alone, an EPP address read, which the 48XP's software never makes.
  Let through or blocked (nAStrb only in the write direction): a degree
  of freedom (owner, 2026-12-11), whichever fits the logic better.
- **Strobes only while enabled:** since nStrobe pulses always lie
  inside OurOutputEnable pulses (above), the decoding can also need
  OurOutputEnable active, so a stray nStrobe alone never reaches the
  48XP. Optional, like the senses.
- **Detection still works:** pin 1 is still a strobe from the FX2 that
  rests high, so the 100K to PD0 (hardware description, section 5) can
  stay.
- **Decode logic:** a latch, about four gates and the transceiver's
  enable; parts to be chosen with the electrical questions (5 V
  tolerance, unpowered 48XP).

### Status lines from the 48XP (ours, 2026-12-11)

Pins 10, 11, 12, 13 and 15 go straight to the FX2 (PD6, PD7, PD5, PD4,
PD3), with no buffers, as the LT48's Busy and BackData do on the LT48
board (hardware description, pin table: column OC "N"):

- PD3..PD7 are port pins on no net with an output-only pin, so they take
  the 48XP's 5 V as inputs (hardware description, footnote 1).
- The board passes them through, powered or not, so the FX2 can read
  them before PD1 is on.
- The FX2 never drives them: they stay inputs in the pin mode, as on the
  LT48. Their use on the 48XP is partly unknown (Intr, Select, nError),
  but they are status inputs on every PC port, so the 48XP can only be
  driving them or leaving them alone.
- **Current into the 3.3 V rail**: these five lines also sit on the
  adapter's 4.7K common node, as the LT48's do. The worst case worked
  out for the LT48 (all five high: at most 530 uA into the rail,
  `usb2lpt-findings.md`, "Worked out: the current into the rail in USB
  suspend") is also the worst case here, and this adapter stays safe.
  At rest the 48XP holds pin 12 high (ready) where the LT48 held its
  Busy low, but pin 11 (nWait) is low then, which pulls the node down
  as the LT48's Busy did, if the 48XP drives it (not known).

### Board constraints (owner, 2026-12-11)

- **Every driver towards the 48XP is open collector.** The board is
  powered from PD1 as the LT48 board is (hardware description, section
  5), and PD1 cannot supply the current that drivers pulling the 48XP's
  lines high would need. The 48XP's own pull-ups make the highs
  (TENTATIVE: assumed as on the LT48, parallel spec section 3).
- **The 48XP is almost certainly 5 V logic.**
- **The FX2's limits from the LT48 work still apply:** 5 V tolerance per
  net (PA0..PA3 nets are not tolerant), current fed into the 3.3 V rail,
  the PA7 pull-up transistor off in the pin mode (hardware description,
  footnotes 1 to 5).

### Parts proposal (ours, 2026-12-11; nothing built or tried)

The **preferred design** is the variant with 74LVC06A inverting
open-drain drivers, a 74LVC541A and five 74LVC02A NOR gates below
(owner, 2026-12-11). The two-74LVC07A design and the open-drain NAND
version are kept for comparison.

FX2-side lines, with senses picked to fit the logic (degrees of freedom
above): nS = nStrobe (pin 1, rests high, low = strobe, so the 100K to PD0
detection stays), nE = OurOutputEnable (pin 14, active low, rests high),
D = Direction/Address (pin 17: 1 = read / Default Mode, 0 = write /
Command Mode). Address reads are let through (no extra gate).

Decode logic (L = latched direction, 1 = read):

| Signal | Logic | Part |
|---|---|---|
| L | D, transparent while nE high, held while nE low | 74LVC1G373 (LE = nE, OE tied low) |
| s | NOT nS | NOR gate |
| nD | NOT D | NOR gate |
| nL | NOT L | NOR gate |
| W (write drive) | NOR(nE, L) = enabled and write | NOR gate |
| X (read drive) | NOR(nE, nL) = enabled and read | NOR gate |
| read buffer nOE | NOT X | NOR gate |
| nInit in | NOT PA2 | NOR gate (7 of the 8 in two 74LVC02A) |

Open-drain outputs to the 48XP, each a 2-input NAND with an open-drain
output (low when both inputs are high):

| 48XP pin | Inputs | Low when |
|---|---|---|
| nWrite (1) | s, W | strobe in the write direction |
| nAStrb (17) | s, nD | strobe with Address (D = 0) |
| nDStrb (14) | s, D | strobe with D = 1 |
| nInit (16) | NOT PA2, NOT PA2 | PA2 low, as on the LT48 board |
| AD0..AD7 (2..9) | NOT data bit, W | writing a 0 |

Twelve open-drain NANDs. The FX2 puts the data out **inverted** on PB
(or the shim inverts it before sending; to decide), since a NAND pulls
low only when both inputs are high.

Read path: a 74LVC244A from the 48XP's data lines to PB, enabled by
"read buffer nOE". It drives PB only while enabled and reading, when the
FX2's data pins are inputs (read step 1) and W is 0, so the open-drain
data drivers are off and cannot copy the 48XP's bytes back onto its
lines.

Why it is free of glitches:

- W and X change only with nE. When nE falls, the latch has been
  transparent and L has settled; it closes as the drivers turn on.
- When nE rises, nE alone forces W and X to 0; L can change only after
  that (the latch reopens), through one more gate for nL.
- The strobes are not gated by nE: nS pulses always lie inside nE
  pulses (owner), and D changes only while nS is high.

Candidate parts and what to confirm before choosing:

| Function | Candidate | Checked | To confirm |
|---|---|---|---|
| Latch | 74LVC1G373 (TI) | single D latch, Q follows D while LE high, OE active low, 1.65..5.5 V, 10 uA ICC max | Ioff |
| Open-drain NAND | 74LVC2G38 (dual) or 74LVC1G38 (single) | open-drain NAND, inputs to 5.5 V; TI states Ioff for the 1G38 | Ioff and 5.5 V on the output of the vendor chosen |
| Open-drain NAND, quad | 74LVC03A | not found in a search | whether it is still made; else 6 x 2G38 |
| NOR | 74LVC02A | already on the LT48 board | |
| Read buffer | 74LVC244A (Nexperia, TI) | inputs to 5.5 V, Ioff (partial power-down) stated | (power-up settled, below) |

So about 10 packages with dual open-drain gates (1G373, 2 x LVC02A,
6 x LVC2G38, LVC244A), or 6 with a quad open-drain NAND. Supply current
is the parts' static current (micro-amps) plus switching; the open-drain
outputs sink the 48XP's pull-up current to ground, not from PD1.

Checks for later: every part needs Ioff, since the 48XP holds its lines
at 5 V while PD1 is off; the 74LVC244A at power-up (settled, below);
the open-drain output's
low level at the 48XP's pull-up current; and the read timing (48XP data
valid after nDStrb, the latch and gate delays: a few ns each against an
FX2 cycle of 83 ns).

### Earlier choice: two 74LVC07A, as on the LT48 board (ours, 2026-12-11)

Asked by the owner, since open-drain NAND gates may be hard to find. The
two hex 74LVC07A give exactly the twelve open-drain outputs needed (8
data, nWrite, nAStrb, nDStrb, nInit). A 74LVC07A pulls low when its
input is low and cannot gate, so the gating moves in front of it, into
ordinary push-pull gates powered from PD1 (they drive only CMOS inputs).

Same FX2-side lines and senses as above (L = latched direction, 1 =
read). Each 74LVC07A input is low exactly when its 48XP line must be
low:

| 74LVC07A input | Logic | Low when |
|---|---|---|
| nWrite | OR(nS, L) | strobe in the write direction |
| nAStrb | OR(nS, D) | strobe with Address (D = 0) |
| nDStrb | OR(nS, NOT D) | strobe with D = 1 |
| nInit | PA2 directly | PA2 low (no gate) |
| AD0..AD7 | OR(data bit, nW), nW = OR(nE, L) | writing a 0 |
| (read buffer nOE) | OR(nE, NOT L) | 74LVC244A on while enabled and reading |

Thirteen 2-input OR gates and two inverters (NOT D, NOT L).

What changes against the open-drain NAND version:

- **No inverted data.** The data goes out of the FX2 as it is (an OR
  passes a 0 when writing), so neither the extension nor the shim
  inverts anything.
- **nInit needs no gate**: PA2 drives its 74LVC07A directly, as on the
  LT48 board.
- **One more gate delay** on every line (the OR in front of the
  74LVC07A), a few ns against an FX2 cycle of 83 ns.
- **The read loop stays broken:** while reading, nW is high, so every
  data input of the 74LVC07A is high and its outputs are off whatever
  the 74LVC244A puts on PB.
- **Glitches as before:** nW and the read buffer's nOE change only with
  nE, nE alone forces both off when it rises, L and D change only while
  the lines that use them are forced high.

Parts, all common:

| Function | Part | Count |
|---|---|---|
| Direction latch | 74LVC1G373 | 1 |
| NOT D, NOT L | 74LVC2G04 (dual inverter) | 1 |
| 13 OR gates | 74LVC32A (quad OR) | 4 (3 spare gates) |
| Open-drain drivers | 74LVC07A (hex) | 2 |
| Read buffer | 74LVC244A | 1 |

Nine packages, against about ten with dual open-drain NANDs. The same
checks for later apply (Ioff on every part that meets a 48XP line,
pull-ups on the 48XP). Only the 74LVC07A and the
74LVC244A meet the 48XP's lines; the latch, inverters and OR gates see
only the FX2 and the board, so Ioff matters less for them (the FX2's
pins are inputs or driven while PD1 is off: to check).

**The 74LVC244A at power-up: settled (owner, 2026-12-11).** Its outputs
drive only the FX2's data pins, and the FX2 itself switches PD1 on, so
it keeps PB as inputs while PD1 rises (and until nE and the latch have
settled). If the 74LVC244A drives PB for a moment then, nothing drives
against it: no contention, and no pull-up on its OE is needed. Its
outputs reach at most the PD1 level (about 3.45 V), within the FX2's
limits.

### Preferred: inverting open-drain drivers, a 74LVC541, 74LVC02 NOR gates and a 74LVC00 NAND (ours; chosen by the owner, 2026-12-11; NAND 2026-12-13; senses 2026-12-15)

Package assignment as in the owner's schematic (KiCad, 2026-12-15;
checked against the datasheets' pinouts): U1/U2 74LVC06A, U3 74LVC00A,
U4..U7 74LVC02A, U8 74LVC541A.

**The supply** (owner's schematic, 2026-12-15): R1 (100R) from PD1
(J1 pin 22) to the board's 3.3 V rail; C1..C8 100 nF, one per IC; C9
1 uF bulk: 1.8 uF in all. The rest of the board (R3 for pin 18 among
it) is on that rail. Ours, calculated, not measured:

- **Inrush:** R1 limits PD1's current to 3.3 V / 100R = 33 mA at the
  first instant, falling with the RC. The LT48 board has no resistor
  there and drew roughly 30 mA for tens of us (hardware description,
  section 5, the CAUTION on quick switching); here the peak is bounded
  by R1 whatever the FX2's driver does.
- **Ramp:** 100R x 1.8 uF = 180 us time constant (plus the FX2
  driver's own resistance), so the rail is within 1 % after about
  0.9 ms (LT48 board: settled about 300 us after PD1, measured). The
  2 ms the firmware allows after switching PD1 still covers it; the
  hold covers the ramp in any case (below). Falling, the capacitors
  discharge through R1 into PD1 with the same time constant. To
  measure.
- **Drop across R1:** the steady current is small: R2 and R3 take
  33 uA each, only in idle or the hold; the open-drain outputs sink the
  48XP's pull-up current into ground, not from the rail. So the rail
  sits millivolts below PD1; switching current comes from the
  capacitors.
- **R1 does not protect PD1 from a plain parallel device**, which
  grounds pin 22 with no board in between: the detection checks remain
  the protection there.

**Pulldowns on the four nets that are not 5 V tolerant** (owner,
2026-12-18): R13 (pin 1, nStb_nReset), R14 (pin 14, nOE), R15 (pin 16,
Init) and R16 (pin 17, RnW_DnA), 10K each to ground, on the FX2 side
of the board. These are the nets that carry CTL0..2 and CLKOUT,
output-only pins limited to VCC + 0.5 V while tri-stated, about
3.94..4.03 V on this adapter's 3.44..3.53 V rail (hardware description,
section 4, footnotes 3 and 4). Ours, calculated, not measured:

- **Worst case: the PA7 pull-up transistor on, the pin not driven**
  (the stock firmware's Feature byte 05h turns it on): 4.7K from 5 V
  against 10K to ground gives 5.25 V x 10 / 14.7 = 3.57 V at the top of
  USB's 5 V range. Below the limit, so the clamp diodes stay off and no
  current enters the 3.3 V rail. The adapter's 100R series resistors
  carry no current then and change nothing.
- **USB suspend in the pin mode** (transistor off, common node
  floating): even with all five status lines (pins 10, 11, 12, 13, 15)
  held at 5 V by the 48XP, the node settles near 4.0 V against the four
  14.7K paths, and these nets near 2.7 V. Weaker pull-ups in the 48XP
  only lower that.
- So on this board these four nets no longer feed the 3.3 V rail (the
  concern in the findings, "The 3.3 V rail and current fed into it", for
  adapters with fixed regulators).
- **Cost:** about 0.35 mA per pin the FX2 drives high, about 1 mA in
  idle (pins 1 and 14 high, pin 17 perhaps), about 35 mV across the
  adapter's 100R. It comes from the FX2's port pins (PA0..PA3) and so
  from the adapter's own 3.3 V regulator, not from PD1: the board never
  drives these lines, it only has inputs on them.
- **The undriven state is now defined:** nStb_nReset, nOE, RnW_DnA and
  Init low, which a powered board would take as an Address strobe while
  enabled (before, the pins floated). No sequence leaves a powered board
  with these pins undriven: the extension drives them before PD1, the
  board is switched off before a USB suspend (extension v0.29), and the
  stock firmware keeps PD1 low.

**Changed on 2026-12-24** by the new reset circuit ("The reset sequence
and the XP board", above). The rest of this section describes the first
board (git tag `xp-board-20261222`). On the new one pin 16 is nInitSel, active low
(rests high); nStb, nWOE, iAS and iDS are made by a 74LVC32A and the
74LVC00A; nInit is driven from Init, which Q6 holds low. So where the
sequences below say "Init low", the new board needs **nInitSel high and
RnW_DnA low**. With the pins undriven, a powered new board would pull both
strobes low.

The owner's challenge: two hex inverting open-drain drivers (74LVC06A),
one 74LVC541A and as many 74LVC02A as needed, internal senses free. On
2026-12-13 the owner added one 74LVC00A (quad NAND) and asked for 16 NOR
and 4 NAND gates at most.

Senses and names (owner, 2026-12-15; net names as in the owner's
schematic):

| Pin | FX2 | Net | Rests | Active |
|---|---|---|---|---|
| 1 | PA0 | nStb_nReset | high | low = strobe; low with nOE high = the hold (below) |
| 14 | PA1 | nOE | high | low = enabled |
| 17 | PA3 | RnW_DnA | either | 1 = read / Data (Default Mode), 0 = write / Address (Command Mode) |
| 16 | PA2 | Init | low | high = nInit low |

- **Both control lines active low** (owner, 2026-12-15): nOE high is the
  voltage that holds the strobes off (the hold, below), and the
  presence check on PD2 pulls the line low and sees it come back high:
  a short can pull a pin low too, so only the return to high proves the
  resistor. Before: S and E active high (2026-12-13/14), and before that
  nS and nE active low with 20 NOR gates.
- **The strobe stays on pin 1** (owner, 2026-12-14): the detection 100K
  (from PD2 on this board, below) must be on pin 1, so the firmware can
  detect a board before it knows which type it is, and the strobe is
  the steadier line (inactive except for each strobe, where the enable
  is active for whole operations).
- **Init (pin 16, PA2) is active high**: PA2 drives the nInit 74LVC06A
  input directly, so PA2 high pulls nInit low; it rests low (the LT48
  board's PA2 rests high, as nCommand). A 74LVC06A pulls its 48XP line
  low when its input is **high**.

Below, S = NOT nStb_nReset (a strobe) and E = NOT nOE (enabled).

NAND gates (74LVC00A, all four used):

| Net | NAND inputs | Meaning |
|---|---|---|
| WnR_AnD | RnW_DnA, RnW_DnA | NOT RnW_DnA |
| E | nOE, nOE | 1 = enabled; only the latch and nWOE use it |
| ng | g, g | 0 = a strobe while enabled |
| nWOE | E, WnR | NOT (E AND NOT RnW): 0 = write drive on |

NOR gates (74LVC02A, all sixteen used):

| Net | NOR inputs | Meaning |
|---|---|---|
| g | nStb_nReset, nOE | S AND E: a strobe while enabled, straight from the pins |
| Win | RnW_DnA, E | set to write, while E is low (latch open) |
| Rin | E, WnR_AnD | set to read, while E is low |
| RnW | Win, WnR | latch output: 1 = read (cross-coupled with WnR) |
| WnR | Rin, RnW | NOT RnW |
| Write | RnW, nOE (JW1) or ng (JWS) | to 74LVC06A: nWrite low; option below |
| iAS | ng, RnW_DnA | S AND E AND NOT RnW_DnA; to 74LVC06A through the clamp (below): nAStrb low |
| iDS | ng, WnR_AnD | S AND E AND RnW_DnA; to 74LVC06A through the clamp (below): nDStrb low |
| WAD1..8 | FADk, nWOE | to 74LVC06A: data line ADk low when writing a 0 |

nInit has no gate: PA2 drives its 74LVC06A input directly.

**The strobes are gated by the enable** (owner, 2026-12-13): a strobe
outside an enable pulse never reaches the 48XP. In normal running
strobes lie inside enable pulses anyway; the gate makes the hold
(nStb_nReset low, nOE high) quiet whenever the board has a proper
supply. g takes both pins as they are; ng turns it round for the two
strobe NORs.

The 74LVC541A is the read buffer. Its two enables are ANDed inside it
(both low to drive), so it needs no gate: 1nOE = nOE (the pin), 2nOE =
WnR (low while reading).

**Address reads are possible:** iAS and iDS do not look at the latched
direction, so in the read direction a strobe with RnW_DnA = 0 gives
nAStrb alone (nWrite stays high), an EPP address read, and the
74LVC541A takes whatever the 48XP puts on the data lines. The 48XP's
software never makes one, and whether the 48XP drives the lines then is
not known (the owner's guess, above: both strobes make its
nOutputEnable). Blocking them would take a gate and gain nothing: left
as they are (owner, 2026-12-12).

Sixteen NOR gates and four NAND gates: four 74LVC02A and one 74LVC00A,
none spare. Eight packages in all (2 x 74LVC06A, 1 x 74LVC541A, 4 x
74LVC02A, 1 x 74LVC00A); plus the hold's MOSFETs and resistors (below).
All NOR would take 20 gates without the nWrite option (nWOE becomes NOT
W1, a gate more) or 21 with it (owner, 2026-12-15: the NAND and the
option stay).

Gate assignment (owner's schematic): WnR_AnD, E (net OE), ng (net nStb)
and nWOE in U3, the 74LVC00A; Win, Rin, RnW, WnR (the cross-coupled pair
together) in U4; g (net Stb), Write, iAS, iDS in U7; the data gates in
U5 and U6. nWOE (write output enable, active low) was called X until
2026-12-18.

Edges, in gate delays from the nOE pin:

| | Enabling (nOE falls) | Disabling (nOE rises) |
|---|---|---|
| 74LVC541A (if reading) | on at 0 | off at 0 |
| nWrite (Write through JW1) | low at 1 | released at 1 |
| Latch (E) | closes at 1 | reopens at 1; RnW can change at 3, WnR at 4 |
| nWOE | 2 | 2 |
| Data drivers | on at 3 | off at 3 |

Checked against the same rules:

- **The latch:** transparent while nOE is high, holds one gate after
  nOE falls; RnW_DnA settles at least one FX2 cycle (83 ns) before and
  stays at least as long after, far more than the gate. While RnW_DnA
  changes with the latch open, Win and Rin can both be 1 for one gate
  delay (WnR_AnD lags), which drives RnW and WnR both low for a moment;
  harmless, as nOE is high then: the 74LVC541A is off, Write is 0
  (both options: g is 0, so ng is 1), nWOE is 1.
- **Enabling:** nWrite goes low two gates before the data drivers turn
  on, as EPP has it (nWrite, then data, then the strobe).
- **Disabling:** nOE high turns the 74LVC541A and Write off at once, and
  E low forces nWOE high at gate 2, before the reopened latch can move WnR
  at gate 4: nothing glitches on.
- **The read loop:** while reading, nWOE is 1, so every data gate is 0 and
  its driver off, whatever the 74LVC541A puts on FAD.
- **Strobes** are steered by RnW_DnA live, not the latched direction
  (RnW_DnA is the Address while enabled), and gated by nOE through g:
  strobes lie inside enable pulses, and RnW_DnA changes only while
  nStb_nReset is high. Three gates from the pin (g, ng, iAS/iDS); both
  edges alike, so the width is kept.

Parts to confirm: 74LVC06A (hex inverter, open drain: Ioff and 5.5 V
on its outputs), 74LVC541A (5.5 V inputs, Ioff) and 74LVC00A (Ioff), as
for the 74LVC07A and 74LVC244A; the hold's MOSFETs
(below).
The power-up argument settled for the 74LVC244A (above) holds for the
74LVC541A too: it drives only FAD (PB), which the FX2 keeps as inputs
while PD1 rises.

**nWrite follows the data drivers** (owner, from IEEE 1284,
2026-12-12): nWrite is low whenever the board drives the data lines,
direction = write and enabled. Until then it was low only during a
write strobe, as the owner described the 48XP software's own cycle.

- The standard (IEEE 1284-2000, EPP phases and events 56, 61 and 62): for a
  write the host asserts nWrite, drives the data, then asserts the
  strobe; it changes nWrite and the data only after the peripheral is
  ready again.
- **No race at the strobe's edges.** If the 48XP drives the data lines
  while a strobe is low and nWrite is high (the owner's guess, above), an
  nWrite arriving a little late, or leaving a little early, would look
  like a read. Now it is settled before the strobe falls and stays until
  after it has risen.
- **Over several bytes** nWrite stays low while enabled; the 48XP
  software raises it after every byte. Whether the 48XP minds is not
  known. If it does, the firmware disables between bytes, once Busy has
  cleared: no change to the board.
- **Decided (owner, 2026-12-13):** nWrite follows the output enable. It
  is truer to the intent of the EPP protocol and should avoid problems.
  The owner has heard users say "only the EPP setting works", and the
  48XP must implement enough of EPP to satisfy standard host ports.
- The software's shortcut (strobes written by the software rather than
  cycles made by the port) is, the owner now thinks (TENTATIVE), a hack
  to save time. On 2026-12-12 the owner suspected a "limp home" option
  for ports without EPP, with the application picking the E plug-in when
  EPP is available. From our side: the PC's EPP hardware
  then makes the cycles, which end on nWait (pin 11) or a timeout, so the
  48XP would be built for cycles in this order and most likely answers on
  nWait. The firmware could then end a strobe on nWait going high, with a
  time limit in case it never does. Since 2026-12-19 this is the working
  assumption (owner; Protocol, above).
- **The "race" doubted (owner, 2026-12-13):** on a real EPP port nWrite
  marks valid data; with the software's own strobes the data is still
  valid after nWrite goes high, and both work. On this board the data
  drivers follow nWOE, not nWrite, so the data stays driven until the
  enable drops in either case.
- **The option** (owner, 2026-12-14; one gate since 2026-12-15, the
  owner's): Write = NOR(RnW, Choose(nOE, ng)). JW1 (R8, 100R, default) gives
  it nOE: E AND NOT RnW, low for the whole enabled write phase. JWS
  gives it ng: S AND E AND NOT RnW, a write strobe. One fitted, never
  both (the FX2's pin and the NAND would fight). The data drivers
  follow nWOE either way; only nWrite changes. Both choices are 0 in the
  hold (nOE high, g 0), so nWrite stays unclamped as before.
- **The option's edges** (TENTATIVE, to check on the scope): with JWS,
  Write and iDS switch together, one gate after ng, but iDS reaches its
  driver through the 1K and the clamp FET's drain capacitance (about
  25 ns), Write directly. So nWrite falls about 25 ns before nDStrb
  (setup, good) and is released about 25 ns before it (nWrite high while
  the strobe is still low: the race above). A resistor in the Write
  path to its driver would narrow the release skew (no clamp
  capacitance on that side, so not to zero); the open-drain lines' rise
  times through the 48XP's pull-ups are much longer than the skew in
  either case.

**Holding the strobes off while PD1 switches** (owner's design,
2026-12-13; from nOE since 2026-12-15; ours checked). While PD1 rises
or falls, the gates have no proper supply and the strobe gates' outputs
are not defined, so a ragged strobe could reach the 48XP. The FX2 is
always powered, so the hold comes from its pins:

- **The hold state:** disabled (nOE high), strobe active (nStb_nReset
  low), Init inactive (PA2 low), RnW_DnA either. In normal running
  strobes lie inside enable pulses, so this combination never occurs
  otherwise.
- **The hold node G = nOE AND NOT nStb_nReset:** R2 (100K) from nOE (pin
  14) to G; Q1, an N-MOSFET with its gate on nStb_nReset (pin 1) through
  R4 (1K), its source on ground and its drain on G. nStb_nReset high:
  Q1 holds G low. nOE low: R2 pulls G to the pin's 0 V. Only in the hold
  is G high, through R2. (Until 2026-12-15 Q1's gate was on the enable
  through R4, and R2 came from the strobe pin.) Transistor and resistor
  numbers are the owner's schematic's.
- **R4 in Q1's gate: 1K** (owner, 2026-12-18; was 100K). Two needs pull
  against each other:
  - **Bigger protects the gate** (owner): R4 and Q1's input capacitance
    filter what reaches the gate from DB25 pin 1, a cable-end pin. The
    FX2 itself can never overstress it (3.3 V against the BSS138BKW's
    VGS limit of 20 V), so this is about ESD and other transients at the
    connector. 1K x 56 pF is about 56 ns.
  - **Smaller makes Q1 win the race** (owner): Q1 must always turn on
    before nOE can pull G high. The worst case is nStb_nReset and nOE
    going high together, from a strobe straight to idle: G starts at
    0 V (R2 held it at nOE's 0 V, Q1 off), then charges through R2 from
    nOE while Q1's gate charges through R4 from pin 1.
  - **The race, calculated** (ours, from the BSS138BKW datasheet:
    VGS(th) 0.48 / 1.1 / 1.6 V min / typ / max, Ciss 42 / 56 pF typ /
    max at VDS = 10 V, more near 0 V; TENTATIVE: to measure). Worst case Q1 at the highest threshold
    and the clamps at the lowest, with 3.3 V steps:
    - Q1 reaches 1.6 V after R4 x Ciss x ln(3.3 / 1.7) = 0.66 R4 Ciss:
      about 40 ns with 1K and 60 pF (56 pF rounded up).
    - G reaches 0.48 V after R2 x 3 Ciss x ln(3.3 / 2.82) = 0.16 R2 x
      3 Ciss: about 2 us with 100K and three gates of 42 pF (Q2, Q3,
      Q4).
    - So Q1 wins while R4 is below about 50K; 1K leaves a factor of
      about 50. Q1 needs to sink only R2's 33 uA, less than the 250 uA
      the threshold is specified at, so reaching its threshold is
      enough. When G starts to rise, Q1's Crss (4 pF) couples the edge
      onto its own gate, which helps Q1 turn on.
  - **If Q1 ever lost:** the clamps would pull the strobe driver inputs
    to 0 V, which the strobe NORs already give in idle (g is 0 with nOE
    high): no strobe. But Q4 would pull node P low and Q5 would let go
    of pin 18: a short "not present" glitch to the 48XP, until R3
    (100K) has charged Q5's gate again (several us). That glitch is the
    real cost of a big R4.
- **One clamp per strobe driver input:** Q2 (iDS) and Q3 (iAS),
  N-MOSFETs with their gates on G, sources on ground and drains on the
  74LVC06A inputs. In the hold they pull the inputs to 0 V and the
  drivers are off, however far the gates have got.
- **A series resistor (about 1K)** from each strobe NOR to its 74LVC06A
  input, so a NOR driving high while its clamp is on is not shorted.
  With the FET's drain capacitance, about 25 ns on the driver input's
  edges: small against the 670 ns strobe.
- **No path into the inputs:** the clamps' sources are on ground, so
  their body diodes would conduct only below ground, and a clamp only
  ever joins its input to ground.

| nOE | nStb_nReset | Q1 | G | Q2/Q3 | Driver inputs |
|---|---|---|---|---|---|
| high | high (idle) | on | 0 | off | the NOR's 0 |
| high | low (**hold**) | off | about 3.3 V through R2 | on | 0 V: drivers off |
| low | high (enabled, between strobes) | on | 0 (both ends of R2 low) | off | the NOR's 0 |
| low | low (strobe) | off | 0 through R2 from nOE | off | the NOR drives it high |

- **Enabled cycles are untouched:** R2 holds G at nOE's 0 V for as long
  as the enable is active, and strobes lie inside enable pulses; the
  clamps add only their drain capacitance and the series resistor.
- **Current:** 33 uA from PA1 through R2 and Q1, only in idle; none while
  enabled or in the hold.
- **Loading:** PA0 drives Q1's gate through R4 (1K), the detection 100K and
  the g NOR; PA1 drives R2 (behind it the clamp gates and Q4, pin 18,
  above), the E NAND, the g NOR, R8 (JW1) and the 74LVC541A's 1nOE.
- **Entering the hold:** G charges through R2 into three gates (Q2, Q3,
  Q4): a time constant of about 15 us with 100K (TENTATIVE: estimated
  from the gate capacitance). The firmware pulls nStb_nReset low, waits
  for G to pass the clamps' threshold with margin (several time
  constants: about 50..100 us, to measure), then switches PD1.
- **Leaving the hold:** nStb_nReset high turns Q1 on once its gate has
  charged through R4 (tens of ns), and Q1 then pulls G down at once. The
  board is disabled (nOE high) all the while, so nothing waits on it but
  pin 18's "present" (above); the first enable comes later anyway.
- **Q1** pulls G to millivolts (its RDS(on) times 33 uA): any
  logic-level FET is well below the clamps' threshold.
- **Detection** (board unpowered, nOE high, nStb_nReset toggling): G
  follows the strobe pin (slowly through R2) and the clamps may
  switch, but the driver inputs are at 0 V, so no current flows; PD2 follows
  nStb_nReset through its 100K (PD0 and PD2 swapped on this board,
  below).
- **The check before PD1:** PD2 (100K to pin 1) and PD0 (the divider
  from pin 17) must both read high before PD1 is driven. nStb_nReset is
  low in the hold, so PD2 reads low there: the firmware checks PD2 and
  PD0 in idle, then enters the hold, then switches PD1.
- **Checking the board is still there** (owner, 2026-12-15), while it
  is powered, only after detection has seen PD2 follow the toggle: with
  nStb_nReset high, the FX2 drives PD2 low for a moment, makes it an
  input again and reads it; the 100K to pin 1 pulls it back high. High
  = the board is there; still low = gone or shorted. In idle or between
  strobes, never in the hold. The pull-up is 100K into the pin's
  capacitance (about 10..20 pF: 1..2 us), so the read waits a few us
  (TENTATIVE: to measure). While PD2 is driven low, 33 uA flow from pin
  1 through the 100K.
- **nInit needs no clamp:** its driver input is PA2 itself, at a solid
  0 V through the ramp.
- **nWrite and the data lines are not clamped:** they may glitch while
  PD1 switches, but the 48XP is assumed to act on nothing without a
  strobe (TENTATIVE: to check on a real 48XP), and pin 18 says "not
  present" then (above).
- **Parts:** Q1..Q5 (Q4, Q5 for pin 18, above) BSS138BKW in SOT-323
  (owner's schematic, footprints 2026-12-18), VGS(th) at most 1.6 V;
  R2, R3 100K, R4 1K.

**The stock firmware's levels** (from the USB2LPT sources, read only):
it drives pin 1 (CTL0, nStrobe) and pin 14 (CTL1, nAutoFd) high
(released, open-collector emulation), pin 17 (CTL2, nSelectIn) low,
and PA2 (nInit) high: GpifIdleCtl 01110011b, a PC's idle control
register. On this board that reads idle: no strobe, disabled (no data
drivers, no nWrite, no 74LVC541A), with only nInit active. And the
stock firmware keeps PD1 low (PD0..PD2 are its simulated ground pins):
unpowered, the 74LVC06As are off (Ioff), and the logic inputs take the
FX2's highs and the PA7 pull-ups' 5 V (5.5 V tolerant, Ioff). The order
is still fixed, as on the LT48 board:

- **Taking over:** nStb_nReset and nOE high, Init low (and RnW_DnA set)
  before PD1; the hold only around the switching itself.
- **Handing back:** hold, PD1 off, wait for the rail to fall, then the
  pins go back to the stock firmware.

The sequences with pin 18 (above):

- **Power-up:** detection (PD1 off, toggling nStb_nReset); PD2 and PD0
  checked in idle; the hold; PD1 on; wait for the rail (still "not
  present"); release the hold (nStb_nReset high): Q1 pulls G down, Q4
  turns off, Q5 grounds pin 18: "present"; wait for the 48XP to release
  its other interface (T.B.D.); first cycle.
- **Power-down:** hold ("not present", the board off the lines); PD1
  off; the 48XP's other interface may take over while the rail falls,
  and Ioff keeps the board off its lines.

A four-package version (16 NOR gates) is possible if E only latches the
direction and the drivers follow the latched direction alone, but then
no state has both the FX2 and the board off PB, and every turnaround
relies on the FX2 and the 74LVC541A both putting FFh on PB at the
switch, and on the 48XP not driving its data lines outside a read
strobe. Not proposed.

Detection (TENTATIVE, from the working assumption): **PD0 and PD2 are
swapped against the LT48 board** (owner, 2026-12-14, as drawn in the
schematic; next section): the 100K to pin 1 on the FX2 side goes to PD2
(23), and **the power sense (100K / 200K divider) goes to PD0 (21) from
pin 17, nAStrb, on the 48XP side** (pin 17: owner, 2026-12-12): pin 1 (nWrite) is now low for whole write phases, also while
the firmware waits for Busy, and would read as a 48XP switched off.
nAStrb is low only during a Command Mode strobe (high through data
writes and reads), and the monitoring runs only while nStb_nReset is
high. It
needs the 48XP to pull pin 17 up, as the partial schematic suggests.
**The design rests on the 48XP's pull-ups** (owner, 2026-12-11: proceed
as if they are there; a partial schematic since shows 1K to 5 V on most
signals, Electrical section). Without them it falls apart: the board's only
power comes through the connector pins from the FX2 (PD1), which cannot
supply pull-ups or high-side drivers. The only way round would be a new
board holding the driver and the USB2LPT as one unit. A first thing to
check on a 48XP.

### Telling the boards apart: PD0 and PD2 swapped (owner's idea, 2026-12-12; adopted 2026-12-14)

The 48XP board swaps the two detection lines, so that the firmware
can tell it from the LT48 board before switching PD1 on (adopted in the
preferred design, owner, 2026-12-14):

| FX2 pin (DB25) | LT48 board | 48XP board |
|---|---|---|
| PD0 (21) | 100K to nStrobe, FX2 side | divider from pin 17 (nAStrb), programmer side |
| PD2 (23) | divider from pin 1, programmer side | 100K to nStrobe, FX2 side |

Worked through (ours; not tried):

- **The detection toggles nStrobe with the board unpowered**, so only the
  100K line follows it. The divider line stays still: high with a powered
  programmer, low without. The line that follows names the board.
- **A wrong pairing is refused both ways, with PD1 off.** The LT48
  extension as it is now needs PD0 to follow, so it answers
  NO_DRIVER_BOARD on a 48XP board; a 48XP build that needs PD2 to follow
  does the same on an LT48 board. Either could test both lines and
  report "the other board" instead.
- **The protection stays:** both pins beside PD1 must still read high
  before PD1 is driven. The currents when the stock firmware drives
  PD0..PD2 low are the same, only on the other pin.
- **Monitoring** swaps the same way: the 48XP build checks the board
  on PD2 and reads the programmer's power on PD0. nStb_nReset rests
  high, like nStrobe on the LT48 board, so it pulls PD2 low for a moment
  and sees the 100K bring it back high (owner, 2026-12-15; hold section
  above).
- **It names the board, not the programmer** on its far side: an LT48 on
  a 48XP board, or a 48XP on an LT48 board, still looks right.

### Choosing the board in ChangeOperatingMode (owner's idea, 2026-12-12)

A new ChangeOperatingMode flag could say which board, and so which
parallel protocol, the shim wants. The FX2 checks the board it finds
against it and refuses the wrong one with a new ReturnCode. A proposal
only: the shim spec is not changed.

Worked through (ours):

- **Flag:** bit 6 is the next free one: 0 = LT48 board, 1 = 48XP board.
  0 keeps every existing shim and tool working. An extension without
  48XP support already rejects bit 6 with BAD_PARAMETER and changes
  nothing (shim spec 4.4.1, reserved bits).
- **ReturnCode:** 0Ch is the next free one; name open (HARDWARE_MISMATCH,
  owner's suggestion, or WRONG_DRIVER_BOARD, since only the board is
  known). It means "the other board was found"; with no board at all it
  stays NO_DRIVER_BOARD. As after that one, PD1 is off.
- **The flag is needed before the pins are taken over:** the idle levels
  differ (pins 1, 14 and 16 rest high as the LT48's nStrobe, nReset
  and nCommand, low as the 48XP board's S, E and Init).
- **A change of the flag while the board is powered** must power it down
  and detect again; today a re-entry keeps a powered board without
  detection.
- **Later detections** (after a USB suspend, monitoring) use the board
  chosen at entry.
- **LT48_RESET with the flag:** BAD_PARAMETER until the 48XP's reset is
  known. **LOOPBACK:** no board, so nothing to check.
- **One image or two:** the flag works with either. The protocol can be
  chosen once per operation, where the pin loops are entered, so one
  image need not cost anything per strobe. Room: the code ends at 356Dh
  of at most 3FFFh, about 2.6 KB free, all in the second page.

### The GPIF option (ours, 2026-12-12; untried)

The owner: the FX2's GPIF can make the EPP handshake in its state
machine (untried), so the board might carry real EPP cycles with the
handshake; and if the 48XP works with a standard EPP port it must at
least fake the handshake. Even for the 48XP's pseudo-EPP cycles the GPIF
could give faster turnarounds.

- **It fits the encoding:** CTL0..2 are on the same DB25 pins as the
  encoded lines (pin 1 nStb_nReset, pin 14 nOE, pin 17 RnW_DnA; hardware description,
  section 4), and the GPIF's 8-bit bus is PB0..7. A waveform can put RnW_DnA
  out, pull nOE low, pulse nStb_nReset, wait on RDY0 (pin 11, nWait) and sample PB;
  the board is unchanged.
- **Gains:** GPIF states step at the interface clock (about 21 ns at 48
  MHz, against 83 ns per CPU cycle), a strobe can end on a real nWait
  edge, and a single-byte transaction is one register write.
- **Limit:** the 48XP's Busy (PError, pin 12) reaches only PD5, not a
  ready input, so the wait between bytes stays a CPU poll; unless the
  signals are swapped (below). Where Busy is long (about 5 us per FPGA
  byte on the LT48) the GPIF gains little.
- **A real handshake is not proven** by the 48XP working with a standard
  EPP port: if nWait never answers, the port ends the cycle on its own
  timeout (around 10 us) and the byte still arrives. (Since 2026-12-19
  the working assumption is that it answers: Protocol, above.) But the
  plug-in's wait loop wants pin 11 low, EPP's "ready for the next
  cycle". The Busy
  probe build (`tools/busy_probe.py`) samples PD7, which on the 48XP is
  pin 11: unchanged, it would show whether and when nWait answers a
  strobe.
- **Cautions:** CTL0..2 and PA0/PA1/PA3 drive the same pins: hand over
  with idle levels set in both places, never both enabled. IFCLK shares
  pin 16 (nInit): the GPIF must run from the internal clock with the
  IFCLK output off (IFCONFIG). CTL0..2 are not 5 V tolerant; they only
  ever drive the board's 3.3 V logic.

### Busy on a GPIF ready input: a swap on the board (ours, 2026-12-12)

The 56-pin FX2 has two ready inputs, RDY0 (FX2-side pin 11, with PD7)
and RDY1 (pin 10, with PD6). nWait already lands on RDY0. To let the GPIF
poll Busy as well, the board crosses two status lines between its
connectors (they run straight through, so it is wiring only):

| 48XP side | Signal | FX2 side | FX2 input |
|---|---|---|---|
| pin 12 | PError (Busy) | pin 10 | PD6 / RDY1 |
| pin 10 | Intr | pin 12 | PD5 |
| pin 11 | nWait | pin 11 | PD7 / RDY0 |

- Intr is the one to give up: the application's wait loop tests only
  pins 11 and 12 (status bits 7 and 5).
- The whole wait condition (pin 11 low and pin 12 high) is then one
  GPIF decision point on RDY0 and RDY1 with the logic function
  "not A and B" (from memory of the Technical Reference Manual: to be
  checked).
- TT 48h..4Ah return the status register image: bits 5 and 6 must be
  swapped back (firmware or shim).

### A bench harness for the GPIF (owner's idea, 2026-12-19; untried)

A first step in the 48XP's software: exercise the GPIF on the adapter
alone, to design the waveforms for the access types and see them on
the CRO, before any board or 48XP is involved. A throwaway hack: none
of it goes into the final board, only the experience (owner).

**The harness: one BC547 soldered to a DB25 plug** on the adapter's
own connector, so it sees the FX2-side encoding (pin 1 nStb_nReset, pin
14 nOE, pin 17 RnW_DnA). Every access type uses the one strobe on pin
1, so one transistor answers them all:

- Base to pin 1, collector to pin 11 (nWait, RDY0), emitter to pin 18.
  Not pins 21..23: they are PD0..PD2, which the FX2 drives. Pin 16
  (nInit, IFCLK, CLKOUT) stays open.
- The adapter's own pull-ups on (PA7 low; PA6, bridged to PA7, an
  input), so no resistors: a released pin 1 feeds the base about
  (5 V - 0.7 V) / 4.7K = 0.9 mA, and pin 11's 4.7K needs about 10 uA
  of it.
- Pin 1 must be **open-drain** (CTL0 open-drain in GPIFCTLCFG; the
  stock firmware writes 10000111b there for its open-collector mode,
  so the bits are per CTL output). Idle is released: the transistor is
  on and nWait low. A strobe drives pin 1 low: the transistor turns off
  and nWait rises. Driven high instead, pin 1 would push tens of mA
  into the base.
- The base clamps pin 1 at about 0.8 V, so the CRO shows nWait for the
  timing, not pin 1. The transistor turns off fast (the pin pulls the
  base down hard) and on through 4.7K: tens to perhaps a couple of
  hundred ns, to be measured once.
- The working assumption is that the 48XP answers on nWait (owner,
  2026-12-19; Protocol, above), so the waveforms end each strobe on
  nWait. The harness answers at once, the best case; each wait on
  nWait still needs a time limit, so a dead or missing 48XP ends the
  cycle instead of holding the GPIF.
- An even simpler stand-in: a wire from pin 1 to pin 11. nWait then
  follows the strobe with the opposite sense; a GPIF decision point
  branches either way, so only the branch targets change.

**Conditions** (a harness-only build, never with the XP board):

- With the pull-ups on, every driven-high pin feeds about 0.36 mA into
  the 3.3 V rail (hardware description, footnote 5), a few mA in all.
  While the FX2 is awake it draws tens of mA and the rail cannot rise;
  only in USB suspend (about 0.5 mA) could it. So **the FX2 must not
  be allowed to sleep**: keep the adapter in use, or turn off USB
  selective suspend for its port (owner: the rail, not the pins' 5 V
  tolerance, is the risk).
- The other control pins (14, 16, 17) are driven at all times.
- On the XP board a released pin 1 has only the 10K pulldown: it reads
  as nStb_nReset low, the hold, or a strobe with nOE low. The open-drain
  setting must never meet the board.

**The GPIF on this adapter** (ours; register details from memory of
the Technical Reference Manual, to be checked):

- The stock firmware is built without its GPIF code (its `Gpif` switch
  is 0): it uses only GPIFIDLECTL and GPIFCTLCFG for the CTL0..2
  levels. The harness firmware sets the GPIF up itself and restores
  everything on leaving.
- IFCONFIG: internal clock, 48 MHz, IFCLK output off (pin 16), GPIF
  mode. In GPIF mode port B is the GPIF data bus and `mov IOB` no
  longer reaches the pins: restore IFCONFIG before the stock firmware
  or the extension uses port B.
- Waveforms in WAVEDATA (E400h, four descriptors of 32 bytes);
  GPIFWFSELECT assigns them to single write, single read, FIFO write
  and FIFO read. Command Mode and Default Mode writes differ only in
  RnW_DnA once nOE is low, and there is one single-write slot: put one
  of them in the FIFO-write slot, or branch on INTRDY inside one
  waveform.
- Start: wait for GPIFTRIG bit 7 (DONE). A single write starts when
  the byte is written to XGPIFSGLDATLX (E6F1h; SFR BEh). A single read
  starts when XGPIFSGLDATLX is read, which returns the previous read's
  byte; after DONE, XGPIFSGLDATLNOX (E6F2h; SFR BFh) gives the new one
  without starting another. FIFO transactions (GPIFTCB0..3, GPIFTRIG)
  wait: EP2 and EP6 belong to the stock firmware and the extension.
- **Simulated Busy: INTRDY** (GPIFREADYCFG bit 7, a ready input the CPU
  sets and clears). The waveform's first state is a decision point that
  loops until INTRDY is 1; the transfer is started at once and holds
  there; the Timer 0 interrupt (free in the stock firmware) sets INTRDY
  when the simulated Busy ends; the firmware clears it before the next
  transfer. On the XP board nBusy reaches RDY1 (Busy on a GPIF ready
  input, above; in the schematic), so going live is changing that
  decision point's input from INTRDY to RDY1. With the harness, RDY1
  (pin 10) floats high on its pull-up: always ready. GPIFREADYSTAT
  shows the RDY pins.
- Waveform bytes are written by hand in our own assembly; Cypress's
  GPIF Designer may be used to look at waveforms, but its generated
  files are Cypress's and stay out of the repository.

### A 48XP stand-in on an RP2350 board (ours, 2026-12-19; untried)

The owner plans to test the XP board's 48XP side before recruiting
testers: a DB25 breakout and a small, cheap microcontroller board
(owner: probably an RP2350 board from AliExpress, not a Pico 2)
standing in for the 48XP. The RP2350's PIO state machines answer the
strobes and time them. The pin groups, their sizes, the input
synchroniser and IN_COUNT below were checked against the Pico SDK's
source on 2026-12-21; the rest of the PIO rules and erratum E9 are
still to be checked against the RP2350 datasheet. The 5 V tolerance was
checked there by the owner on 2026-12-22: the ADC pins (GP26, GP27,
GP28) are not 5 V tolerant.

**PIO pin rules that decide the map:**

- Each state machine maps four groups, each a base pin and a count of
  consecutive GPIOs (wrapping from 31 to 0): OUT (and the pin
  directions) and IN up to 32 pins, SET and side-set up to 5. Bit 0 is
  at the base pin.
- `jmp pin` tests one pin, any GPIO, chosen per state machine. `wait
  pin` counts from the IN base; `wait gpio` takes an absolute number.
- Three PIO blocks, 32 instructions each, shared by their four state
  machines. Inputs pass a 2-flop synchroniser (2 clocks, about 13 ns
  at 150 MHz), which can be bypassed per pin for timing.
- GPIOBASE (a PIO block seeing GPIO 16..47) exists only on the 48-GPIO
  RP2350B; the map below stays inside GPIO 0..31 and needs none.

**The map** (DB25 pins on the 48XP side of the board):

| GPIO | Signal | DB25 | Direction (from the stand-in) | Why there |
|---|---|---|---|---|
| GP0..GP7 | AD0..AD7 | 2..9 | both | one OUT/IN group, bit 0 = AD0: `out pins, 8`, `in pins, 8` and the pin directions on one byte |
| GP8 | nAStrb | 17 | in | the strobes follow the data ... |
| GP9 | nDStrb | 14 | in | |
| GP10 | nWrite | 1 | in | |
| GP11 | nInit | 16 | in | |
| GP12 | nWait | 11 | out | side-set base: the instruction that takes a byte can also drive nWait, without an extra cycle |
| GP13 | Busy inverted | 12 | out | side-set or SET group |
| GP14 | Intr | 10 | out | |
| GP15 | Select | 13 | out | |
| GP16 | nError | 15 | out | |
| GP17.. | spare | | | a scope trigger; more outputs |
| ground | Ground | 18 | | the 48XP's cable-inserted detect |

- With the IN base at GP0, one `in pins, 12` samples the data and all
  four strobes: a second state machine can record them at the system
  clock, a 12-bit logic analyser.
- nAStrb, nDStrb and nWrite side by side give an 8-way jump on the
  strobe state. A state machine has only one IN base, so with base GP8
  its `in pins, 8` would no longer read the data. Either IN base GP0
  and `mov osr, pins`, `out null, 8`, `out pc, 3` (about 3 cycles), or
  IN base GP8 without the `out null`, and a second state machine takes
  the data. The jump overwrites the OSR, so an answer byte is pulled
  after it. `out pc` jumps to absolute addresses, so the program must
  be loaded at a known offset.
- Only GP0..GP12 must stay in one row. The other status outputs can
  move to any free GPIO as long as they do not need to share a SET or
  side-set group with nWait.

**Checks on the chosen board** (not every board brings out GP0..GP16):

- The chip: many cheap boards carry the RP2040, with the same PIO rules
  but **no 5 V tolerance at all** (pull-ups then to 3.3 V only).
- For an RP2350, the stepping: erratum E9 on A2 (a pin with its input
  enabled and only the internal pull-down can sit at about 2.2 V; use
  an external pull-down of 8.2K or less, or none), fixed in A4.
- Which GPIOs reach the pads. "Zero"-style boards often bring out
  GP0..GP15 on the edge and the rest on pads underneath; on some,
  GP16 drives an RGB LED (then nError moves to GP17 or later).
- GPIOs the board uses itself: an LED, a button, PSRAM (on RP2350B
  boards its chip select can be on GP8 or GP19). GP0/GP1 are the
  default stdio UART: free when stdio goes over USB.
- On the Pico 2 (for comparison): GP23, GP24, GP25 and GP29 are the
  SMPS power save, VBUS sense, LED and VSYS/3, not on the header;
  GP26..28 are the ADC pins, not 5 V tolerant.

**Electrical:**

- The RP2350's ordinary GPIOs are 5 V tolerant only while it is
  powered: never pull a pin to 5 V while the stand-in is off.
- The XP board only pulls the data lines and the strobes low and
  relies on the 48XP's pull-ups, so the stand-in must supply them.
  **1K to 5 V, as on the 48XP** (owner, 2026-12-19; partial schematic,
  Electrical, above), from the dev board's USB 5 V: the RP2350 and the
  pull-ups then come and go together. Pin 17's pull-up also feeds the
  board's power-sense divider (100K/200K to PD0) as a real 48XP would.
- With 5 V pull-ups the stand-in **never drives a pin high**: every
  output is open drain, made in the PIO by switching the pin direction
  with the output level held at 0 (low = output, high = input, released
  to the pull-up). A pin driven high at 3.3 V against 1K to 5 V would
  push about 1.7 mA into the RP2350's 3.3 V rail, and the 5 V tolerance
  (checked in the datasheet, above) holds for an input or a
  pin driving low. The status outputs and the data in the read
  direction both work this way; the side-set and OUT groups drive pin
  directions as easily as levels.
- Not with an RP2040 board (no 5 V tolerance): there, 3.3 V pull-ups,
  and PD0 gets only about 2.2 V from the divider.

**Buffered through a second XP board** (owner's idea, 2026-12-20;
untried): the stand-in's data goes through a second XP board, FX2 side
to the RP2350, 48XP sides joined to the board under test. Checked
against the gate tables above:

- **With the new XP board, pin 16 must be held high** (2026-12-24): the
  second board's R15 pulls nInitSel low, which would hold both strobes
  low all the time. The emulator board drives it from GP27, push-pull
  (since 2026-12-27; unconnected before), not a fixed pull-up: the
  owner wants the board to be able to play **either end of the link**,
  and as the adapter it must be able to make the reset. High before
  DrvPwr (GP26) goes on. GP27 is not 5 V tolerant, but nothing on the
  XP board puts 5 V on this net.
- **The second board never drives the strobes:** JWS fitted on it, and
  pin 1 (nStb_nReset) held high. Then g = 0 and ng = 1, so iAS = iDS =
  0 and Write = NOR(RnW, ng) = 0. (With JW1, nWrite would be low
  through the whole write phase.) nStb high never enters the hold
  either.
- **The data bus is buffered:** the RP2350 drives the second board's
  nOE (pin 14) and RnW_DnA (pin 17) as the FX2 does: RnW_DnA set while
  nOE is high (latch open), then nOE low. Write direction: its
  74LVC06As put the stand-in's answer on the 48XP side. Read direction:
  its 74LVC541A (Ioff) passes the board under test's bytes back, so the
  RP2350's data pins see 3.3 V levels only and are protected while it
  is unpowered; they drive push-pull, as the FX2's do. Both boards are
  open drain on the data lines: if both drive, a wired AND, no
  contention.
- **The RP2350 powers the second board** on its PD1 pin (DB25 pin 22,
  through R1) and drives its pin 1 high (the 10K pulldown would pull it
  low).
- **Direct, with 5 V on the RP2350's pins:** three wires soldered to
  the 48XP-side strobe lines (nWrite, nDStrb, nAStrb; inputs only); a
  fourth for nInit (pin 16) if the stand-in should see the reset, with
  the second board's own FX2-side pin 16 kept inactive (low on the
  first XP board, high on the new one, above) so its
  driver stays off. The status lines pass straight through the board,
  so the RP2350 still drives them open drain itself, crossed as on the
  board: 48XP pin 12 (Busy inverted) is FX2-side pin 10, 48XP pin 10
  (Intr) is FX2-side pin 12; nWait is pin 11 on both sides.
- **The pull-ups:** neither board has the 48XP's, so the 1K to 5 V
  resistors go where the two 48XP sides meet, fed from the RP2350
  board's VBUS.
- **The map:** GP0..GP7 the data (to the second board), GP8..GP11 the
  strobe and nInit wires, GP12..GP16 the status lines (with the 10/12
  cross), and the second board's control lines, as on the emulator
  board (below).

**The candidate: Waveshare RP2350-Plus** (owner, 2026-12-20; from
Waveshare's product page and wiki pinout, read the same day; not
bought or tried):

- RP2350A (stepping not stated: check the chip's marking for E9),
  520 KB SRAM, 4 MB or 16 MB flash, USB-C. Also a Li-ion charger, a
  battery connector and a buck-boost converter: leave the battery off.
- **The header is the Pico 2's, pin for pin**: GP0..GP22 and GP26..28
  on the header, so the map above (GP0..GP16) fits unchanged. **VBUS
  on pin 40** is the USB 5 V for the 1K pull-ups (not VSYS, which can
  come from the battery). SWD on three pads at the bottom edge.
- **Firmware in:** the drive it presents is the RP2350's boot ROM
  (BOOT held while plugging in): a `.uf2` dropped on it is written to
  flash and run. `picotool` does the same from the command line, and
  firmware that supports it can be sent back to the boot ROM by the
  host (usually the 1200 baud touch on its serial port), so the button
  is needed only once.
- **Test data in and out:** the running firmware presents its own USB
  device on the same cable. A CDC serial port (Pico SDK, TinyUSB
  underneath) needs no driver on Windows or Linux; full speed, about
  1 MB/s in practice. A run: a script in (answers, Busy times, when to
  raise Intr), the XP board's cycles captured into RAM (data, strobes
  and a timestamp, about 100,000 samples), the capture out afterwards.
  A vendor bulk interface only if serial proves too slow (it needs
  WinUSB on Windows).
- Debugging, if needed: a second RP2350 board as a debug probe on the
  SWD pads.
- Plug it and the FX2 adapter into the same PC; their grounds also meet
  at DB25 pin 18.

**The emulator board** (owner, 2026-12-21; two KiCad projects in
`emulator_board/`, laid out, not built; one PCB with breakaway tabs until
2026-12-27): the RP2350-Plus and the 48XP's front end, for use with the second XP board. GP0..GP12 are as
in the map above; the rest:

| GPIO | Signal | Second XP board, FX2 side | Direction (from the RP2350) |
|---|---|---|---|
| GP13 | nBusy | 10 | out, open drain |
| GP14 | Intr | 12 | out, open drain |
| GP15 | UD3 (Select) | 13 | out, open drain |
| GP16 | UD2 (nError) | 15 | out, open drain |
| GP17 | nOE | 14 | out |
| GP18 | RnW_DnA | 17 | out |
| GP19 | nStb_nRst | 1 | out, kept high |
| GP20 | PeerSense | 21 (PD0) | in |
| GP21 | DrvSense | 23 (PD2) | in |
| GP22 | nPresent | none (front end) | in |
| GP26 | DrvPwr | 22 (PD1) | out |
| GP27 | nInitSel | 16 | out, kept high (low only to make the reset) |
| GP28 | spare | none (probe point) | a scope trigger |

The allocation, checked 2026-12-21 (ours; nothing run yet):

- **One state machine can run a whole cycle:** OUT group GP0..GP7 (data
  and its directions), side-set GP12 on pin directions (nWait, open
  drain), SET group GP17/GP18 (nOE, RnW_DnA). nBusy (GP13) can join
  nWait's side-set group. A second state machine can record GP0..GP26
  with one `in pins, 27`.
- **Turning the data round** in a read cycle: nOE high, RnW_DnA to the
  write direction, the data pins to outputs, then nOE low; the reverse
  afterwards. Otherwise the RP2350 and the second board's 74LVC541A
  drive the same lines.
- **Start-up:** nStb_nRst, nOE and nInitSel high before DrvPwr goes on,
  or the second board's pulldowns look like an address strobe, and its
  pin 16 pulls both strobes low.
- **Erratum E9 (A2)** also concerns PeerSense and DrvSense: they come
  through the XP board's 100K/200K divider and 100K resistor, far above
  8.2K, so once high they could stay at about 2.2 V and read high. No
  board change: the firmware enables those two input buffers only while
  it reads them.
- GP26 is not 5 V tolerant, and only drives DrvPwr. Every 5 V line is on
  GP8..GP16 or GP22.

**Examples** (searched 2026-12-21): no RP2040 or RP2350 project was
found that is an EPP peripheral, with PIO or without. The nearest:

- PicoGUS (github.com/polpo/picogus, `sw/isa/isa_io.pio`): an ISA card;
  PIO programs answer the bus reads and writes, stall the PC with a
  side-set wait line and turn the data pins round. The best model.
- ITE-EC-Pico-USB-Parallel-ISP (github.com/bernTP): real EPP cycles, but
  as the host and in plain C; data on GP0..GP7, strobes from GP8.
- LPTstore (github.com/ZXMicroJack/lptstore): a peripheral on a PC's
  parallel port, with a nibble handshake in software.

### An EPP host to test the stand-in against (2026-12-23; nothing bought or tried)

The owner's idea: develop the RP2350's EPP side against an off-the-shelf
host first, then our FX2 (CPU loops, then GPIF) against the RP2350. If
both ends were only ever tested against each other, a mistake in our
reading of EPP would pass on both.

**The hosts considered:**

| Host | Use |
|---|---|
| USB printer cable (owner's choice, to get first) | see below |
| Old PC with a built-in parallel port, EPP in its BIOS | the best reference, if one turns up. Also runs `tools/xp_reset_test/`, the XP build, and the original driver for a pass-through capture |
| CH341A module | EPP, as the converted cable below; takes as long to get as the PCBs (owner) |
| USB2LPT with its stock firmware | makes EPP cycles that wait for nWait, but it is one person's reading of the standard (owner): a check of the wiring, not a reference. Not into J5 with the 5 V pull-ups on: its control pins are not 5 V tolerant |

None of them shows how a 48XP behaves. The rules to judge a recorded cycle
by, order and timing, come from IEEE 1284-2000 itself, the same for every
host, ours included.

**The printer cable as it is:** the PC can only hand it bytes to print; the
chip decides what the pins do. So no address cycles, no reads and no
nWait. It still tests, against hardware that is not ours:

- the recorder and the data pins;
- catching a strobe (on a CH341 about 1 us, or 0.5 us in its high-speed
  mode);
- Busy and nAck as open-drain outputs, and whether the host waits while
  Busy is held;
- the wiring at 5 V. Power the RP2350 first; GP26..28 stay off the bus.

An RP2350-Plus, the cable and a DB25 breakout on a breadboard are enough,
before the PCBs arrive. A cable with a DB25 socket fits the breakout; one
with the 36-pin printer plug does not.

**A cable with a CH341 inside could be made an EPP host** (from WCH's CH341
datasheet, version 3C; not tried). Its printer and EPP signals share the
chip's pins, and fall on the EPP pins of the DB25:

| DB25 pin | CH341 pin | Printer mode | EPP mode | 48XP signal |
|---|---|---|---|---|
| 2..9 | 22..15 | D0..D7, out | D0..D7, both ways | AD0..AD7 |
| 1 | 25 | STB# | WR# | nWrite |
| 14 | 4 | AFD# | DS# | nDStrb |
| 17 | 3 | SIN# | AS# | nAStrb |
| 16 | 26 | INI# | RST# | nInit |
| 11 | 27 | BUSY | WAIT# | nWait |
| 10 | 7 | ACK# | INT# | Intr |

- **The mode is a strap:** SDA joined to SCL is the printer port (USB
  product ID 5584h); SDA to ground with SCL open is EPP/MEM (5512h). One
  cut and one wire, if the plug can be opened and there is no
  configuration EEPROM. The product ID shows what is inside before
  opening it. EPP then needs WCH's own driver.
- **It may not be the full EPP handshake.** The datasheet calls the mode
  "similar to EPP V1.7 or EPP V1.9" and WAIT# a request to wait, active low,
  with a built-in pull-up. That reads as if a cycle ends by itself when
  nobody answers and the device can only stretch it (ours, to be
  measured). It gives no EPP timing; that is in a second manual, not
  read.
- **To measure with the RP2350 on WAIT#:** leave it alone (does the cycle
  end?); answer late by different amounts (does the strobe stretch?);
  never answer (is there a timeout?); answer as EPP requires.
- Run from 3.3 V, nothing connected to the chip may be above 3.3 V
  (datasheet); a cable made for 5 V printers should run it from 5 V (to
  check).

### Not a general IEEE 1284 port: nibble mode and negotiation (ours, 2026-12-18)

The board is made for the 48XP's EPP cycles. Whether it could serve
other parallel devices comes down to what the FX2's four control lines
can put on the 48XP side (the IEEE 1284 sequence below is from memory
of the standard: to be checked against it):

| 48XP pin | Board output (SPP name) | Can be low when |
|---|---|---|
| 1 | nWrite (nStrobe) | JW1: the whole enabled phase in the write direction; JWS: only during a strobe in the write direction |
| 14 | nDStrb (nAutoFd) | only during a strobe with RnW_DnA = 1 |
| 17 | nAStrb (nSelectIn) | only during a strobe with RnW_DnA = 0 |
| 16 | nInit | any time (straight from Init); on the new board (2026-12-24) only together with both strobes |
| 2..9 | data | driven only in the write direction; open drain, highs from the peripheral's pull-ups |
| 10..13, 15 | status | straight through to the FX2 (10 and 12 crossed, above) |

Four lines encode three strobes, so pin 14 is low only during a strobe,
and pin 1 cannot fall on its own: with the write direction latched, a
strobe that pulls nDStrb low pulls nWrite low too.

- **Nibble mode's data phase works:** with the read direction latched
  and the board enabled, pulses on nStb_nReset with RnW_DnA = 1 toggle
  nAutoFd (HostBusy) alone, with nSelectIn and nStrobe high and the data
  lines released. The nibbles and nAck come back on the status lines,
  which reach the FX2 directly.
- **The 1284 negotiation does not:** the host puts the extensibility
  byte on the data lines (00h for nibble mode, 40h for EPP), takes
  nSelectIn high and nAutoFd low, and after the peripheral answers
  pulses nStrobe low while nAutoFd stays low. The first step needs
  nAutoFd low with nStrobe high and the data driven, which no setting
  gives:
  - JW1: driving the data means nWrite low;
  - JWS: nAutoFd low means a strobe, which in the write direction pulls
    nWrite low;
  - read direction latched: nWrite stays high, but the data is not
    driven (it floats high, not 00h);
  - and changing direction takes nOE high, which releases nAutoFd
    early, out of the handshake's order.
- **So:** a peripheral that must be negotiated into nibble mode or EPP
  mode (a 1284-compliant device) cannot be driven by this board. EPP
  cycles without negotiation (EPP 1.7-style devices, the 48XP as
  described) can, with the strobes ended on nWait (pin 11, PD7/RDY0).
- **Pull-ups:** the board only ever pulls the data lines and the three
  strobes low. A general peripheral that expects a push-pull host and
  has no pull-ups of its own would see its lines float; the board has
  no 5 V to add them from.
- **SPP printers (compatibility mode):** every nStrobe pulse also
  pulses nSelectIn or nAutoFd, which a printer may take as deselect or
  auto line feed.
- A general 1284 host would need nStrobe and nAutoFd settable
  independently, the data drive apart from the strobe encoding, and
  push-pull or pulled-up lines: a different board. None of this limits
  the 48XP.

### The 48XP board with the LT48 and 48LV (ours, 2026-12-12)

**Worked out before nWrite changed to W1** (2026-12-12, preferred design):
pin 1 no longer follows nS, and the power sense is on pin 17. Since
2026-12-13 Init is active high from PA2, since 2026-12-15 the strobe
and enable are nStb_nReset and nOE (active low, a new hold), the
strobes are gated by Enable and clamped, and a 74LVC00A is added. It would have to be worked
through again.

The LabTool-48 and 48LV share the main PCB and the parallel interface,
as far as the owner knows; the LV upgrade kit turns a LabTool-48 into a
48LV by swapping the top board and keeping the main board (owner,
2026-12-12).

Not needed (owner): the LT48 board serves both, and it is much simpler.
One point for it all the same: a board that works with every LT48
parallel port would spare a user the question "which board do I
choose?". The preferred 48XP board could serve both, with limits:

| LT48 signal | Pin | On the 48XP board | For the LT48 |
|---|---|---|---|
| Data 1..8 | 2..9 | open drain while E is active, write direction | works |
| nStrobe | 1 | nWrite: nS low, write direction | works |
| nCommand | 16 | nInit, from PA2 | works; no nCommand latch |
| nReset | 14 | nDStrb: nS low with D = 1 | a pulse only |
| BackMux | 17 | nAStrb: nS low with D = 0 | low only while nS is low |
| Busy, BackData | 11, 15, 13, 12, 10 | straight through | works |
| Detection | 1 | 100K to PD0, PD2 divider | works: the LT48 pulls pin 1 up |

- Every write-direction strobe must have D = 0: with D = 1 it would pull
  nReset low as well. D = 0 also takes BackMux low during the strobe,
  which the shipped high-nibble loop already does.
- nReset alone: read direction (nWrite and the data drivers off), D = 1,
  a pulse on nS. Enough for LT48_RESET (one pulse).
- BackMux must be low when the FX2 samples, after Busy falls: an
  address read cycle (read direction, D = 0, nS held low). Reading both
  nibbles then turns the direction around on every byte: slower read
  loops. Writes and the low nibble alone are unaffected (BackMux rests
  high, bits 3..0).
- No nCommand latch (parallel spec 5.2, optional): nCommand may change
  only while Busy is low, with its setup before the strobe; the head
  start (version 0.12) goes.
- With the Busy/Intr swap, BackData 4 and 3 (pins 10, 12) swap too.
- Needs a second set of pin-mode loops, and a way to know the device:
  detection cannot tell them apart (a setting, or the plug-in name the
  application opens).

So one board could serve all three, at the cost of two-nibble read speed
and of a board on which a wrong strobe can reach nReset. The LT48 board
stays the better one for the LT48.

### A universal board with a switch (owner's idea, 2026-12-12)

**Worked out before nWrite changed to W1** (2026-12-12, preferred design):
pin 1 no longer follows nS, and the power sense is on pin 17. Since
2026-12-13 Init is active high from PA2, since 2026-12-15 the strobe
and enable are nStb_nReset and nOE (active low, a new hold), the
strobes are gated by Enable and clamped, and a 74LVC00A is added. It would have to be worked
through again.

**A consideration only, not planned** (owner, 2026-12-12): probably not
worth the complexity, as very few people would need it. Two separate
boards stay the plan. The glitch question below concerns the 48XP board
all the same.

A switch on the 48XP board selects LT48 / 48LV or 48XP. Worked out on
paper (ours; nothing built): it removes the limits of the section above,
for two more ICs and the switch.

**Four signals differ**, which is one quad 2:1 multiplexer (74LVC157A,
always enabled, select = the switch). Net names as in the preferred
design:

| Where the output goes | 48XP position | LT48 position |
|---|---|---|
| driver of pin 14 | iDS | nEi: the pin follows PA1 (nReset) |
| driver of pin 17 | iAS | nD: the pin follows PA3 (BackMux) |
| the Lr input of the iWR and W1 gates | Lr | 0: always the write direction |
| 74LVC541A 2nOE | Lb | 1: read buffer always off |

- In the LT48 position every control line passes straight through, as on
  the LT48 board. The data lines do too, except that they are released
  (high) while nReset is low, when no strobe is made.
- Checked by a truth table of the gates (static levels only, not the
  switching): right for every input combination in both positions.
- **The nCommand latch** (parallel spec 5.2) takes a sixth 74LVC02A, gated
  by pin 11. On the 48XP pin 11 is low when it is ready, so the latch is
  open then, and nInit stays high in any case. With it the LT48 loops need no
  change; without it nCommand may only change after Busy falls.
- **Ten ICs**: 6 x 74LVC02A, 2 x 74LVC06A, 74LVC541A, 74LVC157A. The LT48
  board has three.

**The switch is two ganged poles** (one DPDT slide switch, so the two can
never disagree): the multiplexer's select, and where the 100K of PD0 goes:

| Position | 100K from PD0 to | PD2 divider |
|---|---|---|
| LT48 | pin 1 (nStrobe), as the LT48 board | unchanged |
| 48XP | pin 16 (PA2, nInit; rests high) | unchanged |

- The FX2 sees which of the two lines PD0 follows while the board is
  unpowered. This replaces the PD0/PD2 swap above, which would take a
  third pole.
- In the LT48 position the board looks like an LT48 board, so the present
  extension should run on it as it is. In the 48XP position it answers
  NO_DRIVER_BOARD.
- The monitoring of PD0 works in both positions while the line it
  follows rests high (not during an nInit pulse, if that turns out to be
  the 48XP's reset).

**Against it, or open:**

- **The Busy/Intr swap for the GPIF** must be left out, or the LT48's
  BackData 3 and 4 arrive crossed and its read loops have to change.
- **Glitches when PD1 switches.** The 74LVC06A pulls low on a high input,
  so a gate or multiplexer output that goes high for a moment as the
  supply rises or falls is a low pulse at the programmer: on pin 1 a
  strobe nobody sent. The LT48 board is simpler here: its 74LVC07A get
  nStrobe from the FX2 directly, already high. This concerns the preferred 48XP
  board as well. To check on the scope before anything else, as for the
  LT48 board (findings, "No glitches on nReset or nStrobe"), USB suspend
  included, where the board goes off and on with no reset after it.
- **The switch can be wrong.** Set for the other software: caught
  (ChangeOperatingMode flag, above). Set to match the software, but with
  the other programmer plugged in: not caught.

## Measuring the timing without a scope (ours, proposal, 2026-12-11)

No 48XP is at hand, and a scope may not be (owner). The FX2 can time its
own pins: one instruction cycle is 83 ns, and a sweep of firmware
variants or delay values, one sample per run (as `tools/timing_sweep.py`
does for the LT48), resolves a crossing to about one cycle. Three
steps, each usable without a scope:

1. **A loopback plug, no 48XP** (to build and check the board and the
   firmware first). A DB25 plug on the board's 48XP side that stands in
   for the 48XP's line: per line 22 ohm in series, then 1K to 5 V and a
   chosen capacitor (100 pF .. 2.2 nF, to cover the unknown bypass
   capacitors). The 5 V comes from outside (a USB supply), never from
   the board. The control outputs and one data line are wired back to
   the five status pins (10, 11, 12, 13, 15), which reach the FX2
   directly. The FX2 pulls a line low, releases it and finds the cycle
   at which the status input first reads high: rise time to the FX2's
   VIH (2.0 V) for each capacitor, and the board's own fall times. It
   also exercises the decode, the latch and the turnaround with real
   pull-ups. No strobe reaches anything that could act on it.
2. **The data lines' capacitance on a real 48XP, no strobes.** Through
   the 74LVC541A the board can read the 48XP's data lines back: write
   direction, all data bits 0, then turn the board around (E inactive:
   the drivers let go; D = 1; E active: the 74LVC541A reads). Sweep the
   delay from the release to a single sample and find when each bit
   first reads 1. With an RC rise towards 5 V, the time t to the
   74LVC541A's threshold Vt (about half its supply, 1.7 V) gives
   RC = t / ln(5 / (5 - Vt)), about t / 0.42, and C = RC / 1K. Rough
   (the threshold is not exact), but enough for the 150 % margin rule.
   No strobe is made, so the 48XP takes no byte (assuming, as on the
   LT48, that it ignores the data lines without a strobe). The control
   lines are not read back; they presumably carry the same parts.
3. **Round trips on a real 48XP** (the owner's idea). The FX2 times the
   strobe's release to Busy (PError low) and back to ready (PError
   high), the 48XP's own response, and a margin sweep shortens each
   delay until bytes are lost or changed. That needs a command whose
   result shows that every byte arrived as sent (on the LT48: echo and
   the test handlers, soft opcodes 71h/72h). Whether the 48XP's command
   interpreter has such commands: at least the single-byte echo, 4Ch
   (second run through the shim, above), though not tried on a 48XP.

Tried on the LT48 (2026-12-12; findings, "The Busy round trip, measured
by the FX2"): the release to Busy rising, step 3's first half, with
`tools/busy_probe.py`, 1.8 m cable. Busy rose between 5 and 6 cycles
(417..500 ns) after the release in every sample (the scope: about
550 ns), and cleared after 4.6..5.6 us. At 0 m: 167..250 ns, the
same brackets as the scope's.

Step 2 gives the one unknown that cannot be read off the board (the
bypass capacitors) without risk; step 1 needs no 48XP at all; step 3
sets the final delays.

## Testing with someone else's 48XP (owner, 2026-12-11)

Everything above is tentative, but the owner thinks it can be made to
work. Without a 48XP on the owner's desk, the timing would be found by
giving 48XP owners a range of firmware builds with different timings and
asking which works best.

What that needs (ours, for later):

- **One program that runs the whole test unattended** and writes one
  report to send back: the board checks, the data lines' capacitance
  (step 2 above), then each timing variant in turn, with pass or fail
  and counts. Testers do not build anything: the variants ship
  prebuilt, as `tools/timing_sweep.py` builds them for the LT48, or one
  test build takes its delays as values at run time (slower loops are
  fine for a test).
- **Safe for the tester's 48XP:** generous delays first and shorter
  ones after, a stop at the first sign of a byte out of step, the ZIF
  socket empty, and only bytes that are harmless if a strobe is lost or
  doubled (as the LT48 sweep's contact check).
- **Reports at the behaviour level**, which fits the clean-room
  principle: pass/fail per variant, measured times and counts, the
  capture file if asked for (`USB2LT48_CAPTURE`).
- **Or remotely:** a tester could run lt48d with the 48XP and let the
  owner run the sweep over the network, the use the LT48 server over
  the network was meant for (`broader-platform-support.md`, "Over the
  network"; nothing of that is built: the LT48 server listens on
  127.0.0.1 only).

## Open questions

From the owner's description (2026-12-11):

1. **Busy:** answered (owner, 2026-12-11): the LT48's Busy, inverted on
   PError (high = ready); the wait ends on status bits 7 and 5 both 1.
2. **The other status pins:** nWait: working assumption (owner,
   2026-12-19) that it is the EPP handshake; its levels confirmed on a
   48XP (2026-12-24: high while a strobe is low), its timing not; Intr, Select, nError: used, and how?
3. **Reset:** answered on a 48XP (2026-12-24): nAStrb, nDStrb and nInit
   low together ("The reset sequence and the XP board", above). The new
   XP board makes this reset (designed, not built). Open: how short the pulse may be, and how long the
   48XP takes to restart (it answered 1 s after the release).
4. **COMMAND_MODE and DEFAULT_MODE:** answered (owner, 2026-12-11): the
   LT48's Command Mode and Default Mode; an EPP address byte is Command
   Mode, a data byte Default Mode.
5. **Reads:** owner's guess (TENTATIVE): the strobes combined form the
   48XP's nOutputEnable (Protocol, above). Open: whether nWrite gates
   it, how long after nDStrb falls the data is valid (where the read in
   step 3 may sample), and how long after it rises the 48XP lets go.
6. **Timing:** strobe width, data setup before the strobe and hold after
   it, the time from the end of a read to the next write turning the
   data lines into outputs, and any time limit on Busy.
7. **Electrical:** in part (partial schematic, owner, 2026-12-11): 1K
   pull-ups to 5 V on the logic side, RF bypass capacitors, SP720
   protection arrays and series resistors marked "220" (22 ohm, owner's
   reading, TENTATIVE) on most or all lines. Open: confirm 22 ohm; each
   line's capacitance (from its rise time on a 48XP; the values reported,
   220 pF and 390 pF, are indicative, and the second may be 39 pF); the 48XP's own data drivers.
8. **Detection and power:** in part: with a 1K pull-up on pin 17 (nAStrb)
   the power-sense divider works. Open: confirm pin 17 has one.
9. **The connector and cable:** DB25; pin 18 is a cable-inserted detect
   (47K to 5 V in the 48XP) and must be grounded by the PC side. Open:
   what that logic switches, and whether the other ground pins are
   plain grounds.
10. **The encoding:** answered (owner, 2026-12-11): the senses and
    address reads are degrees of freedom, set when the logic is fitted.
