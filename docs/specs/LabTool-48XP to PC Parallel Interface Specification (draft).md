# LabTool-48XP to PC Parallel Interface Specification (draft 0.1, TENTATIVE)
USB2LT48 Project. Sean Gallagher. 2026.

**Status: TENTATIVE draft (2026-12-24).** One LabTool-48XP has been tested,
once, by its owner, in byte mode. No timing has been measured. Every
statement is marked with where it comes from (section 1.2).

This document has been produced by observing the behaviour of the
LabTool-48XP and of its software, and is not in any way an official
specification. This information is provided as-is, on a best-guess basis.
No fitness for any purpose is implied and no legal liability is assumed.

## 1. Introduction

The **LabTool-48XP** ("48XP") is a chip programmer, a later model than the
LabTool-48 and 48LV ("LT48"). This document describes its parallel port as
seen at the connector: pins, byte transfers, reset, and what is known of
its commands. The LT48's own interface is a different one and has its own
specification, [1].

Out of scope: any other interface of the 48XP, the LabTool-48UXP, and the
design of the hardware that connects to the 48XP. The history behind this
document, and the driver board, are in [2].

### 1.1. Compared with other interfaces

- The transfers have the form of the Enhanced Parallel Port (EPP) cycles
  of IEEE Std 1284: an address write, a data write and a data read. (D, S)
- It is not a complete IEEE 1284 device: there is no mode negotiation (IEEE
  1284 section 7.4), address reads are not used, and one status pin carries
  a signal of its own, **nBusy**. (D)
- As on the LT48, each byte sent goes to one of two targets: the command
  interpreter (**Command Mode**) or the FPGA (**Default Mode**). The LT48
  selects the target with its nCommand pin, the 48XP by which strobe is
  used. (D, S)
- Unlike the LT48, a reply is a whole byte on the data lines, read with a
  strobe of its own. (C)

### 1.2. Where each statement comes from

| Mark | Meaning |
|---|---|
| **C** | Confirmed on a real 48XP (one unit, 2026-12-24, byte mode) |
| **S** | Seen from the 48XP's software: what it does at the port. The other end was no 48XP but a simulated port or an LT48 |
| **D** | Described: the project owner's behaviour-level description, or a partial schematic by someone else, not verified |
| **A** | Working assumption, or a deduction from the statements around it |

T.B.D.: not known.

### 1.3. Conventions

"PC" is whatever drives the 48XP: a PC, or an adapter in its place. "Low"
and "high" are levels at the 48XP's connector. A name starting with "n" is
active low. Register values are hexadecimal.

## 2. Physical

A DB25 connector, wired as a PC parallel port. (D)

| Pin | 48XP | SPP | Driven by | Description | Source |
|--:|:--|:--|:--|:--|:--|
| 1 | nWrite | nStrobe | PC | Low during a write, together with a strobe. High for reads and at rest | C |
| 2..9 | Data 1..8 | Data 1..8 | both | Bytes in both directions. Data 1 is bit 0, the least significant | C |
| 10 | Intr | nAck | 48XP | Function T.B.D. Levels: section 4.4 | |
| 11 | nWait | Busy | 48XP | Low at rest, high while a strobe is low: the EPP handshake | levels C, use A |
| 12 | nBusy | PError | 48XP | High when the 48XP is ready for the next transfer. The LT48's Busy, inverted | D, S |
| 13 | (Select) | Select | 48XP | Function T.B.D. Levels: section 4.4 | |
| 14 | nDStrb | nAutoFd | PC | Data strobe: Default Mode writes, and all reads | reads C, writes S |
| 15 | (nError) | nFault | 48XP | Function T.B.D. Levels: section 4.4 | |
| 16 | nInit | nInit | PC | Used by the reset only (section 5) | C |
| 17 | nAStrb | nSelectIn | PC | Address strobe: Command Mode writes | C |
| 18 | Ground | Ground | PC | Cable detect: must be grounded by the PC side (section 3) | D |
| 19..25 | Ground | Ground | | Zero volt reference | D |

## 3. Electrical

None of this has been measured.

- 5 V logic. Anything that connects to the 48XP must tolerate 5 V. (A)
- 1000 Ohm pull-ups to 5 V on most, perhaps all, of the signals. (D)
- From the connector inwards: an RF bypass capacitor to ground and a
  series resistor, then the pull-up. The series resistors are marked "220",
  most likely 22 Ohm. (D)
- The bypass capacitors are about 220 pF (the LT48's are 180 pF). (D:
  reported on a forum, indicative only.)
- nWrite, nDStrb and nAStrb (pins 1, 14 and 17) have a further capacitor to
  ground after the series resistor, a through-hole part marked "390". (D)
  That is either 390 pF, or 39 pF if it is the three-digit code. This
  document assumes 390 pF, the slower case. (A)
- Protection diode arrays (SP720) clamp the signals to the 48XP's 5 V
  supply and to ground. (D) An unpowered 48XP therefore takes current from
  any line that is held high, so the PC side should drive with
  open-collector outputs, as for the LT48. (A)
- **Pin 18** is pulled up to 5 V through 47000 Ohm inside the 48XP, which
  takes a low level as "parallel cable connected". It probably keeps
  another interface of the 48XP off the same signals. (D)
- Input thresholds, the type of the 48XP's own outputs, and what it does
  with its outputs while unpowered: T.B.D.

## 4. Byte transfers

### 4.1. Rest state

nWrite, nDStrb, nAStrb and nInit high. (C) The data lines are not driven
by the 48XP. (A)

### 4.2. When a transfer may start

The PC starts a transfer only while **nWait (pin 11) is low and nBusy (pin
12) is high**. The 48XP's software checks both before every transfer,
reads included. (S)

nBusy behaves as the LT48's Busy, inverted ([1], section 5.1: "Busy after
strobe"): it goes low some time *after* the end of a write strobe, not
during it, and returns high when the byte has been taken. (A) So the PC
must wait after a write before it looks at nBusy; that time is T.B.D.
(section 4.6). How long nBusy may stay low depends on the command.

### 4.3. The three transfers

| Transfer | nWrite | Strobe | Data lines driven by | Target | Source |
|---|---|---|---|---|---|
| Command Mode write | low | nAStrb | PC | command interpreter | C |
| Default Mode write | low | nDStrb | PC | FPGA | S |
| Read | high | nDStrb | 48XP | (the reply byte) | C |

**Write:**

1. Wait until the 48XP is ready (section 4.2).
2. Put the byte on the data lines.
3. Take nWrite and the strobe low. They may fall together: no setup time
   of nWrite before the strobe is needed. (C for nAStrb, S for nDStrb)
4. Take nWrite and the strobe high. They may rise together. (C, S as above)

**Read:**

1. Wait until the 48XP is ready.
2. Stop driving the data lines, with nWrite high.
3. Take nDStrb low. The 48XP drives the data lines.
4. Read the byte.
5. Take nDStrb high. The 48XP stops driving the data lines.

Rules:

- **The PC must not drive the data lines while a strobe is low and nWrite
  is high**: the 48XP may be driving them. (A) That includes the reset
  (section 5). How long the 48XP takes to let go of them after the strobe
  rises is T.B.D.
- Outside the reset, never take both strobes low together.
- A read with nAStrb (an EPP address read) is not used by the software.
  (S) What it would return is T.B.D.

**Ending a strobe.** In byte mode the software ends a strobe without
looking at nWait. (S) That works on a 48XP. (C) In EPP mode the port's own
hardware makes the cycle and ends the strobe when nWait goes high. (A: that
the 48XP's nWait is this handshake. Its levels fit, C; its timing is not
measured.)

### 4.4. Status levels

Seen on one 48XP, each about 0.1..0.3 s after the change, so they show
levels and nothing about speed. An Echo command was half sent at the time,
and the 48XP was ready. (C)

| State (nWrite high) | Pin 10 Intr | Pin 11 nWait | Pin 12 nBusy | Pin 13 | Pin 15 |
|---|---|---|---|---|---|
| Rest | high | low | high | low | high |
| nInit low alone | high | low | high | low | high |
| nDStrb or nAStrb low, or both; or one of them and nInit | high | **high** | high | low | high |
| nDStrb, nAStrb and nInit low (reset) | **low** | low | high | low | high |
| Then nInit high, both strobes still low | high | low | high | low | high |

### 4.5. Replies

A read is not a transfer to the command interpreter or the FPGA: it only
fetches the byte the 48XP has put out. (C) New reply bytes are put out in
answer to writes, as on the LT48, so a command's reply needs a padding
write before it can be read (section 7, Echo). (C)

The 48XP keeps the last reply until the next one replaces it, even through
a reset. (C) Whether a byte can be read twice is T.B.D.

### 4.6. Timing

No time has been measured on a 48XP. The working assumption is that its
strobes and nBusy have the limits of the LT48's nStrobe and Busy, [1]
section 5.1; the last column names the matching limit there. (A)

| Time | Value | LT48 limit |
|---|---|---|
| Strobe low, write | T.B.D. | T_strobe |
| Data stable before the strobe rises | T.B.D. | T_setup |
| Data stable after the strobe rises | T.B.D. | T_hold |
| Strobe rising to nBusy valid | T.B.D. | T_send |
| nBusy high to reply byte ready | T.B.D. | T_back |
| nDStrb low to data valid, read | T.B.D. | none |
| nDStrb high to data lines released, read | T.B.D. | none |
| Strobe low to nWait high | T.B.D. | none |
| Strobe high to nWait low | T.B.D. | none |
| Rise time of the lines the PC releases | T.B.D. | T_rise |

The rise time follows from the pull-ups and the capacitors (section 3).
Calculated, 10..90 %, without a cable: about 0.5 us for the data lines and
nInit, and about 1.3 us for nWrite and the two strobes (0.6 us if their second
capacitor is 39 pF). (A) The strobes may therefore be slower than the
LT48's, so its limits are a starting point, not a safe choice. Waits after
a strobe should allow for the slow case; the data setup before a strobe
should not count on it, as a slow strobe gives the data extra time.

The one real 48XP took writes and gave replies correctly with each edge
made by a separate port access from a program, and 100 us between a write
strobe and the next look at nBusy. (C)

## 5. Reset

**The 48XP is reset by nDStrb, nAStrb and nInit (pins 14, 17 and 16) low
at the same time.** (C)

| Pins low, for 0.3 s | Reset? (C) |
|---|---|
| nInit | no |
| nDStrb | no |
| nAStrb | no |
| nDStrb + nAStrb | no |
| nDStrb + nInit | no |
| nAStrb + nInit | no |
| nDStrb + nAStrb + nInit, together | **yes** |
| the software's sequence, below | **yes** |

The software's sequence, which should be preferred (S, C):

| Step | nDStrb, nAStrb | nInit | Held for |
|---|---|---|---|
| 1 | low | high | 0.1 s |
| 2 | low | low | 0.3 s |
| 3 | low | high | 0.1 s |
| 4 | high | high | |

- In every case above nWrite was high and the PC did not drive the data
  lines. (C) Whether the reset works otherwise is T.B.D.; keep to it.
- The reset makes the command interpreter forget a command in progress. It
  does not clear the last reply byte. (C)
- 1 s after the release the 48XP answered commands. (C) How soon it does,
  and whether bytes are lost before then as on the LT48 ([1], T_blackout),
  is T.B.D. The software waits 0.4 s after step 4 before it looks at the
  status lines. (S)
- The shortest pulse that works is T.B.D.

## 6. PC register mapping (informative)

The mapping belongs to the PC's parallel port, not to the 48XP. The pins'
bits are the standard ones ([1], section 4). Here nWrite, nDStrb and nAStrb
are control register bits 0, 1 and 3, inverted to the pin; nInit is bit 2;
bit 5 set makes the data lines inputs. nWait is status register bit 7,
inverted from the pin, and nBusy is bit 5, so **ready is status bits 7 and
5 both 1** (mask A0).

### 6.1. The software's port modes

The software supports two modes, selected in the port's Extended Control
Register (ECR). (S)

| | Byte mode (ECR 35) | EPP mode (ECR 94) |
|---|---|---|
| Command Mode write | control C4; data register; control CD, C4 | control C4; EPP address register written |
| Default Mode write | control C4; data register; control C7, C4 | control C4; EPP data register written |
| Read | control E4, E6; data register read; control E4 | control E4; EPP data register read |
| Tried on a 48XP | Command Mode write and read (C) | no |

The reset sequence is written to the control register as E4, EE, EA, EE,
E4 in both modes. (S) The EPP address and data registers are at the port's
base address + 3 and + 4.

### 6.2. How the software finds the programmer

At each of the port addresses 378, 3BC and 278, until one succeeds (S):

1. EPP mode: the reset sequence, wait for ready, then the Echo command with
   55, AA, 00 and FF.
2. If that fails, the same in byte mode.
3. If that fails, an LT48's reset and echo with the LT48's protocol, [1].
4. When the echoes are right, it reads the firmware version string. It
   accepts "LabTool-48XP Firmware Version 2.20" and goes on searching after
   "LabTool-48 Firmware Version 2.20". What a real 48XP answers is T.B.D.

## 7. Commands

The 48XP's software uses the LT48's commands: the same opcodes, parameters
and AA 55 confirmations, and an LT48 carries them out ([1], section 8, for
the notation and each command). (S) Only Echo has been tried on a 48XP:

| Opcode | LT48 name | Source |
|---|---|---|
| 4C | Echo Single Byte | **C** |
| 0F, 11 | Pull-up DAC level, pull-up enable | S |
| 10 | Supply DAC (VCCP) | S |
| 1C, 1D, 1E | Route VCCP and GND | S |
| 38 | Configure the FPGA (2778 bytes, the LT48's length) | S |
| 39, 3B | Write to external memory, call an address | S |
| 3E, 3F | EEPROM read, write | S |
| 40 | Set LEDs | S |
| 47 | Gentle Sense Socket Pins | S |
| 49 | Return to safe state | S |
| 4F, 54, 56 | Delay, over-current check, current limit | S |
| 51 | Firmware Version String | S |

This is a list of what has been seen, not of what exists. **That the 48XP
does the same as the LT48 on any command but Echo is not shown.** Commands
that switch supplies, write the EEPROM or run code should not be tried on
the strength of this table.

**Echo** (C), an example of a command with a reply:

1. Command Mode write: 4C.
2. Command Mode write: the byte to echo.
3. Command Mode write: 00, padding. The reply is put out in answer to it.
4. Read: the byte comes back.

The 48XP's memory map, its MCU's connections, its FPGA's default
configuration and the meaning of a Default Mode byte are T.B.D.

## 8. Open points

1. All of section 4.6, nWait and nBusy first.
2. The functions of pins 10, 13 and 15.
3. EPP cycles, and Default Mode writes, on a real 48XP.
4. The reset's shortest pulse, and the time until the 48XP takes bytes.
5. Electrical: the series resistors, the capacitors (values reported, not
   checked), the type of the 48XP's outputs, and pin 18.
6. The real version string, and the commands other than Echo.

## References

- [1] LabTool-48 to PC Parallel Interface Specification 1.1, in this folder.
- [2] LabTool-48XP: scoping note, `docs/notes/lt48xp-scoping.md`. The test
  on a real 48XP: `tools/xp_reset_test/`, results in the note's section
  "The reset sequence and the XP board".
- IEEE Std 1284-2000.
