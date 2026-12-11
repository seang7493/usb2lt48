# LabTool-48XP: scoping note

Status: scoping only (owner, 2026-12-11). The 48XP is outside the
project for the moment; this note collects what supporting it would take.
Nothing written or tried. **Nothing will be built until there is
evidence that the 48XP really works as described here** (owner,
2026-12-11).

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
| Driver interface emulation (`\\.\WINDRVR`, IOCTLs), import hooks, launcher, setup | T.B.D. | depends on the 48XP software's WinDriver version and the calls it makes |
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
| 11 | Busy | nWait | PD7 | in | must be low to end the wait loop; function unknown (below) |
| 10 | nAck | Intr | PD6 | in | T.B.D. |
| 13 | Select | (user defined) | PD4 | in | T.B.D. |
| 15 | nError | (user defined) | PD3 | in | T.B.D. |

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
- The PC does not wait for nWait before ending a strobe: there is no
  EPP handshake. Whether nWait does anything is not known.
- The PC's wait polling loop ends when status register bits 7 and 5
  are both 1.

At the pins (from the standard PC status register, parallel spec
section 4: bit 7 is pin 11 inverted, bit 5 is pin 12 as it is): the
loop ends when **pin 11 (nWait) is low and pin 12 (PError) is high**.
So PError is high when the 48XP is ready: it carries the LT48's Busy
inverted (an nBusy), with the LT48's timing. Pin 11 low is EPP's
"ready" level for nWait. Whether the 48XP drives it or it just rests
there is not known.

Reset (owner, 2026-12-11): one of the pins probably connects to the
48XP's reset circuit, as nReset does on the LT48. Which one is not
known. nInit is used by EPP itself, which would argue against it, but
the 48XP does not keep strictly to EPP, so it cannot be ruled out.

From our side (a deduction, not the owner's): nInit is the only PC
control output the description leaves unassigned (pins 1, 14 and 17 are
the strobes). If the reset is a plain PC output, it is nInit; otherwise
it would be a combination of the strobes that a normal transfer never
makes (nAStrb and nDStrb low together, say) or something on the data
lines. Until it is known, the board drives nInit high at all times and
never pulses it.

Also T.B.D.: how the PC knows the 48XP is there.

### Timing

T.B.D.: minimum and maximum times the device needs or guarantees.

### Electrical

Almost certainly 5 V logic (owner, 2026-12-11). Whether its data
outputs are push-pull or open collector is not known (driver board
section). Pull-ups on its inputs: assumed as on the LT48 (TENTATIVE;
the board design depends on them, driver board section). T.B.D.: input
thresholds, behaviour while unpowered.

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
- T.B.D.: the driver names passed in KP_OPEN, and how the application
  picks B or E.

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

### Finding out more

A pass-through capture on a PC with a real parallel port and the
original driver would show the calls the application makes:

```
build\usb2lt48_run.exe --passthrough --capture 48xp.pcapng <application>
```

The shim records the plug-in name from KP_OPEN as given, and each
LtTransfer_t as raw bytes too, but decodes it with the LT48's layout:
for the 48XP, fields after BufferPtr would be decoded 4 bytes off until
the capture code knows the layout above. (Pass-through has so far been tried only with
`\\.\NUL` standing in for the driver.)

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

### Preferred: inverting open-drain drivers, a 74LVC541 and 74LVC02 NOR gates (ours; chosen by the owner, 2026-12-11)

Package assignment (the schematic itself is to be drawn by the owner;
pin numbers to be checked against each datasheet): U1..U5 74LVC02A,
U6/U7 74LVC06A, U8 74LVC541A; R1..R4 detection as on the LT48 board; one 100 nF per IC (0.8 uF), bulk capacitance T.B.D.
(keep the total near the LT48 board's 1.3 uF, which PD1 charges with no
current limit; e.g. 470 nF).

The owner's challenge: two hex inverting open-drain drivers (74LVC06A),
one 74LVC541A and as many 74LVC02A as needed, internal senses free.

Senses: nS (pin 1) low = strobe, rests high (detection unchanged).
**E (pin 14) is active high** here (1 = enabled; it was active low),
because the NOR latch needs it that way. D (pin 17): 1 = read / Default
Mode, 0 = write / Command Mode. PA2 as on the LT48 board. A 74LVC06A
pulls its 48XP line low when its input is **high**, and a NOR is high
only when both inputs are low, which is what makes every gate below a
single NOR.

| Net | NOR inputs | Meaning |
|---|---|---|
| nD | D, D | NOT D |
| Sin | nD, E | D, while E is low (latch open) |
| Rin | D, E | NOT D, while E is low |
| Lr | Rin, Lb | latch output: 1 = read (cross-coupled with Lb) |
| Lb | Sin, Lr | NOT Lr: 0 = read |
| nEi | E, E | NOT E |
| W1 | nEi, Lr | enabled and writing |
| X | W1, W1 | 0 = write drive on |
| iWR | nS, Lr | to 74LVC06A: nWrite low on a write strobe |
| iAS | nS, D | to 74LVC06A: nAStrb low on a strobe with D = 0 |
| iDS | nS, nD | to 74LVC06A: nDStrb low on a strobe with D = 1 |
| iINIT | PA2, PA2 | to 74LVC06A: nInit low when PA2 is low |
| i0..i7 | bit k, X | to 74LVC06A: data line low when writing a 0 |

The 74LVC541A is the read buffer. Its two enables are ANDed inside it
(both low to drive), so it needs no gate: 1nOE = nEi (low while
enabled), 2nOE = Lb (low while reading).

Twenty NOR gates: exactly five 74LVC02A. Eight packages in all (2 x
74LVC06A, 1 x 74LVC541A, 5 x 74LVC02A), against nine for the preferred
design. One gate is freed if the FX2 drives PA2 inverted (nInit then
straight from PA2 into a 74LVC06A input).

Gate assignment: nD, Sin, Rin, nEi in one package; Lr, Lb (the
cross-coupled pair together), W1, X in the next; the four strobe and
nInit gates in the third; the data gates in the last two.

Checked against the same rules:

- **The latch:** transparent while E is low, holds when E rises; D
  settles at least one FX2 cycle (83 ns) before. While D changes with
  the latch open, Sin and Rin can both be 1 for one gate delay (nD lags
  D), which drives Lr and Lb both low for a moment; harmless, as E is
  low then, so the data drivers and the 74LVC541A are off and nS is
  high.
- **E rising:** Lr has settled; nEi falls one gate later, turning on
  either W1 (write) or the 74LVC541A (read).
- **E falling:** nEi rises after one gate delay and turns both off; the
  reopened latch can change Lr only after two delays (Sin or Rin, then
  Lr), and each of its changes pushes W1 and the 74LVC541A's enable the
  same way (off), so nothing glitches on.
- **The read loop:** while reading, X is 1, so every data gate is 0 and
  its driver off, whatever the 74LVC541A puts on PB.
- **Strobes** use Lr and D without E: nS pulses lie inside E pulses, and
  D changes only while nS is high.

Parts to confirm: 74LVC06A (hex inverter, open drain: Ioff and 5.5 V
on its outputs) and 74LVC541A (5.5 V inputs, Ioff), as for the
74LVC07A and 74LVC244A.
The power-up argument settled for the 74LVC244A (above) holds for the
74LVC541A too: it drives only PB, which the FX2 keeps as inputs while
PD1 rises.

A four-package version (16 NOR gates) is possible if E only latches the
direction and the drivers follow the latched direction alone, but then
no state has both the FX2 and the board off PB, and every turnaround
relies on the FX2 and the 74LVC541A both putting FFh on PB at the
switch, and on the 48XP not driving its data lines outside a read
strobe. Not proposed.

Detection (TENTATIVE, from the working assumption): if the 48XP pulls
its nWrite input (pin 1) up as the LT48 pulls nStrobe up, the LT48
board's divider to PD2 works unchanged on the 48XP side of the board.
**The design rests on the 48XP's pull-ups** (owner, 2026-12-11: proceed
as if they are there). Without them it falls apart: the board's only
power comes through the connector pins from the FX2 (PD1), which cannot
supply pull-ups or high-side drivers. The only way round would be a new
board holding the driver and the USB2LPT as one unit. A first thing to
check on a 48XP.

## Open questions

From the owner's description (2026-12-11):

1. **Busy:** answered (owner, 2026-12-11): the LT48's Busy, inverted on
   PError (high = ready); the wait ends on status bits 7 and 5 both 1.
2. **The other status pins:** what nWait does (checked in the wait loop,
   never waited for during a strobe); Intr, Select, nError: used, and
   how?
3. **Reset:** which pin or pin combination resets the 48XP (not
   known; nInit is the only free output; Protocol, above), and its
   timing.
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
7. **Electrical:** 5 V logic? Input thresholds, pull-ups on the 48XP
   side, and what the 48XP does with its inputs while unpowered.
8. **Detection and power:** is there a pin that reads high only when a
   powered 48XP is connected, as the LT48's nStrobe pull-up does for
   PD2?
9. **The connector and cable:** the same DB25 and grounds as the LT48?
10. **The encoding:** answered (owner, 2026-12-11): the senses and
    address reads are degrees of freedom, set when the logic is fitted.
