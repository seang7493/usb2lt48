# LT48 firmware errata

Known faults in the LabTool-48's own firmware, collected from the
specifications and notes (2027-01-01). Errata 1 to 7 are in both versions
looked at, 2.20 and 4.10; erratum 8 is in 4.10 only. Details such as
addresses are from 2.20. The faults were found by the owner; "Measured" says what has
been seen on the owner's LT48. Opcodes and symbols (P1, Vc, ...) are those of
the [parallel interface specification](../specs/LabTool-48%20to%20PC%20Parallel%20Interface%20Specification%20V1.0.md),
section 8 ("parallel spec" below).

| No. | Opcodes | Fault | Effect | Measured |
|---|---|---|---|---|
| [1](#1-op_1d-disconnecting-counts-at-a-leftover-eeprom-address) | 1Dh | Disconnect counts at a leftover address | Wrong EEPROM word changed, permanently | yes |
| [2](#2-p1-is-not-range-checked) | 1Eh, 20h..22h, 28h..2Ah, 30h..32h | P1 not range checked | A bit in internal RAM, or the virtual grounds or LEDs, changed | no |
| [3](#3-relay-pulses-last-22-ms-instead-of-10-ms) | 1Ch, 1Dh | Relay pulse 22 ms, not 10 ms | Timeouts on a fast PC | agrees |
| [4](#4-op_41-flawed-interrupt-routine) | 41h | Interrupt routine does not save the processor's context | The interrupted code may go wrong at any point | no |
| [5](#5-op_48-changes-the-leds-and-the-pull-up-dac) | 48h | LED and pull-up DAC state lost | Wrong LEDs and pull-up level | no |
| [6](#6-op_4a-stack-leak) | 4Ah | Leaves its return address on the stack; returns to a fixed address | 2 bytes of stack lost per use; breaks a replaced main loop | no |
| [7](#7-op_55-overflow) | 55h | Adds 5 to Vc without an overflow check | Wrong current limit with Vc above 0Ah | no |
| [8](#8-op_54-corrupts-the-leds-version-410) | 54h (version 4.10) | Not adapted to a change of 49h | LED state corrupted after an over-current | no |

## 1. OP_1D: disconnecting counts at a leftover EEPROM address

The firmware counts each relay's cycles in the bottom board's EEPROM when it
connects the relay. LABTOOL_OP_1D with state 0 (disconnect) counts too, but
without setting the address: it uses what is in internal RAM 0Ch, normally
the counter of the last relay connected, GND or VCCP. LABTOOL_OP_1C does not
have the fault.

- **Effect:** each disconnect adds one to a 32-bit value in the EEPROM. The
  relay counters are unreliable, and if 0Ch was changed, any word may be
  hit.
- **After power-on:** the bootstrap sets internal RAM 10h..2Fh but never 0Ch
  (owner). Until the first relay connect it holds whatever the RAM powered
  up with, so a disconnect before that counts at an undefined address: the
  old value with bits missing after a short time off, nearly the same value
  after a longer one (6Eh after 15 minutes, 6Ah after a night; one LT48,
  findings). A
  reset does not put it right either. Only the low 6 bits count (measured), so any
  value hits some word.
- **Measured:** yes. With 0Ch set to 38h, a disconnect took word 38h from 0
  to 1 and changed nothing else. Before that, the extra counts on 28h.
- **Avoid (the simplest way, for new programs):** let go of grounds with
  LABTOOL_OP_49 (`49 AA 55`, safe state) instead of 1Dh. It turns off all
  relays without touching the counters (owner; no counter moved when that
  was checked), so there is no false count at all. It also switches
  everything else off, which fits: the ground is usually the last thing to
  disconnect. It does not help the vendor's application, which uses 1Dh.
  Code run on the LT48 must leave 0Ch alone.
- **Workaround** (owner's idea; the second form tried, it works): set 0Ch before each 1Dh
  disconnect, so that the false count goes to a word nothing uses, e.g. 38h
  of the owner's LT48, which holds a stray value already. Either of:
  - `3D AA 55 03 75 0C 38 22`: LABTOOL_OP_3D with the program
    `mov 0Ch,#38h`, `ret`. It overwrites the buffer at 4800h.
  - `53 AA 55 0C 00 38`: LABTOOL_OP_53 (Write Internal RAM), one byte to 0Ch.
    No code is run and the buffer is left alone.

  The next relay connect sets 0Ch again, so this is needed before every
  disconnect. The count itself cannot be stopped this way, only sent
  elsewhere. `lt48_debug` does it with LABTOOL_OP_53 since 2027-01-01.
  The shim and the LT48 server write 38h there after every LT48 reset they
  make (since 2027-01-01), for all programs: a disconnect before the first
  relay connect then hits no other word, such as 3Eh and 3Fh, which may be a
  serial number. After a relay connect the extra counts go to that relay's
  counter again. If the LT48 is switched off and on while a program runs,
  nothing sets it until the next reset.
  Version 4.10 uses 0Ch as well (owner), so the workaround should work there
  too; tried on 2.20 only.
- **Source:** [findings](usb2lpt-findings.md), "Two faults in the LT48's
  firmware"; parallel spec, sections 8, 9.1 and 9.3.

## 2. P1 is not range checked

None of these opcodes checks that the pin number in P1 is at most 48. P1 from
60h up (pin number less one above 47) does harm in one of two ways.

**LABTOOL_OP_1E, 20, 21, 28, 29, 30 and 31** look P1 up in a table that ends at
pin 48. Past it they change a bit somewhere in internal RAM.

- **Effect:** depends on the bit. Internal RAM holds the address of erratum
  1, the copies of the supply and relay registers, and the stack. A later
  command may then switch something nobody asked for.
- **Not affected:** a pin of the wrong parity for VHH1A or VHH1B is
  harmless.

**LABTOOL_OP_22, 2A and 32** (VHH2) use no table: they write to the peripheral
register of the pin. The registers after those of pin 48 (F82Fh) belong to
others: the virtual grounds (F830h..F837h), then the pull-up DAC and LEDs
(F838h).

- **Effect:** the virtual ground routing, or the LEDs and pull-ups, may be
  changed. By the memory map (one register per pin from F800h, not checked in
  the code), P1 60h..6Fh reaches the virtual grounds and 70h, 71h the LEDs
  and pull-ups. Each virtual ground register serves six pins, so a ground may
  be lost, or connected to a pin that has a supply.

For all of them:

- **Measured:** no.
- **Avoid:** never send P1 above 5Fh. A PC out of step with the LT48 can do
  it by accident: the padding byte D0h, taken as P1, is pin 105.
- **Source:** as erratum 1; for 22h, 2Ah and 32h the owner, 2027-01-01, and
  parallel spec, section 9.4.

## 3. Relay pulses last 22 ms instead of 10 ms

The relay setting code makes the activation pulse 22 ms long; 10 ms was
intended.

- **Effect:** the strobe after the command finds Busy high for longer than
  the application's default timeout, 20 ms, so a transfer may time out on a
  fast PC. Starting the transfer again succeeds.
- **Measured:** agrees. Busy stayed high for about 20 ms after a 1D 2E, and
  the 48XP software's VCCP connect took 22 ms until the next command
  ([48XP scoping note](lt48xp-scoping.md), seventeenth run).
- **Avoid:** allow more than 22 ms after 1Ch and 1Dh.
- **Source:** [device driver interface specification](../specs/LabTool-48%20to%20PC%20Device%20Driver%20Interface%20Specification.md),
  ConfigTimeout_BaseAddr.

## 4. OP_41: flawed interrupt routine

LABTOOL_OP_41 starts and stops an oscillator on pins 2b, 2c and 2d, run by an
interrupt routine. The routine writes DPTR, A, R0 and TL1 without any
apparent saving of what was in them (owner), so it changes DPTR, A and R0
under whatever code it interrupts.
The owner cannot see how it could work, and takes it for a forgotten work in
progress.

- **Effect:** while the oscillator runs, the command interpreter and any
  other code on the LT48 may go wrong at any point. An interrupt between
  loading DPTR and the MOVX that uses it sends the access to another address,
  and the peripherals (DACs, relays, virtual grounds) are written that way.
  R0 is that of the bank in use at the time.
- **Measured:** no. It most likely ran once by accident, with the LT48 out of
  step; LABTOOL_OP_49 and then a soft reset (50h) brought the LT48 back
  ([findings](usb2lpt-findings.md), "LABTOOL_OP_39 and 3A take Count + 1
  bytes").
- **Register banks:** the 8051 does not switch banks on an interrupt. It only
  pushes the return address; PSW, A, B, DPTR and R0..R7 are up to the
  routine. A replacement routine must save PSW and whatever it changes, and
  cannot simply switch to another bank for its R0..R7:
  - Bank 1 (08h..0Fh): its R4 is 0Ch, the relay counter's address
    ([erratum 1](#1-op_1d-disconnecting-counts-at-a-leftover-eeprom-address)).
  - Bank 2 (10h..17h): set to 0 by the bootstrap; whether the firmware uses
    it is not recorded.
  - Bank 3 (18h..1Fh): its R6 and R7 are the copies of C400h and F838h.

  Pushing the registers it uses is the safe way: here PSW, A, DPL, DPH and
  R0.
- **Avoid:** don't use it.
- **Source:** the owner, 2027-01-01; parallel spec, sections 8 and 9.3.

## 5. OP_48: changes the LEDs and the pull-up DAC

LABTOOL_OP_48 (gentle sense, 96 bytes returned) is marked "buggy - trash
LED/Pullup DAC state". Both are in the register at F838h.

- **Measured:** no.
- **Avoid:** use LABTOOL_OP_47 (12 bytes returned), or set the LEDs (40h),
  the pull-up level (0Fh) and the pull-up enable (11h) again afterwards.
- **Source:** parallel spec, sections 8 and 9.4.

## 6. OP_4A: stack leak

LABTOOL_OP_4A (burst set pin array) compiles its P2 bytes into a small program
in the buffer at 4800h: for each byte a `mov A,#value` and a
`movx @DPTR,A`, and a `ret` at the end. To run it, the handler pushes the
address of the return to the main loop onto the stack and jumps to the
program. The program's `ret` takes the pushed address; the handler's own
return address, already on the stack, is left there. The pushed address is
fixed: the one in the firmware's main loop.

- **Effect on the stack:** each use leaves 2 bytes behind. The stack starts
  at 31h and grows up, so it first overwrites the RAM that opcode handlers
  use (33h..FFh). By calculation it is full after about 100 uses and then
  goes on at 00h, over the registers, the address of erratum 1 and the
  copies of the supply and relay registers.
- **Effect on a replaced main loop:** if the PC has put its own main loop
  into the LT48's RAM, LABTOOL_OP_4A returns to the firmware's main loop
  instead.
- **Measured:** no. LABTOOL_OP_57 reads the stack pointer: it should be 2
  higher after each use.
- **Avoid:** don't use it; send the pins as FPGA bytes (Default Mode). Where
  the burst's speed matters (by calculation 3 machine cycles, 1.5 us, per
  pin), send the same program with LABTOOL_OP_3D, which has no such fault on
  record (at most 256 bytes, and it must set DPTR itself).
- **Recover:** a soft reset (50h) should set the stack pointer back, as it
  runs the whole bootstrap (not tried).
- **Source:** the owner, 2027-01-01; parallel spec, sections 8 and 9.3.

## 7. OP_55: overflow

The current limit is set by a 4-bit DAC. LABTOOL_OP_55 adds 5 to Vc and does
not check the sum: Vc 0..0Ah gives DAC values 5..0Fh, and from 0Bh up the sum
no longer fits in 4 bits. That is why the parallel spec gives its Vc as
0..0Ah, and that of LABTOOL_OP_56 as 0..0Fh.

- **Effect:** the sum is cut to its low 4 bits, so it wraps: Vc 0Bh..0Fh
  gives DAC values 0..4, the lowest instead of the highest. The other bits
  of the DAC's register (C400h), the EEPROM chip selects among them, are not
  reached.
- **Measured:** no.
- **Avoid:** keep Vc at 0Ah or below, or use LABTOOL_OP_56, which also sets
  or clears a flag in the VHH1B shift register.
- **Source:** the owner, 2027-01-01; parallel spec, sections 8 and 9.4.

## 8. OP_54 corrupts the LEDs (version 4.10)

LABTOOL_OP_49 (return to the safe state) and LABTOOL_OP_54 (the same, if an
over-current has occurred) share the last part of their code. In version
4.10 LABTOOL_OP_49 was changed to leave the LEDs as they are. The change was
not carried through to LABTOOL_OP_54.

- **Effect:** if an over-current has occurred, LABTOOL_OP_54 corrupts the LED
  state. Without one it does nothing, so the fault does not show. The LEDs
  share their register (F838h) with the pull-up DAC and the pull-up enable;
  whether those are affected too is not recorded.
- **Not affected:** version 2.20, which is before the change.
- **Measured:** no. The owner's LT48 has version 2.20.
- **Avoid:** set the LEDs (40h) again after an over-current.
- **Source:** the owner, 2027-01-01.

## Not faults, but easy to trip over

- **Nothing stops two supplies on one pin.** The firmware has no check
  (parallel spec, section 8, first warning).
- **LABTOOL_OP_44 and 45** do not update the copies of the shift registers in
  internal RAM, and their first byte switches relays (parallel spec,
  section 8).
- **Counts are the number of items minus one**, and LABTOOL_OP_3E counts
  words, not bytes (parallel spec, section 8).

Not the firmware's, so not listed above:

- The hard reset's weaknesses, strobes lost during the blackout and the order
  in which the MCU and the CPLD leave reset, come from the reset circuit
  (parallel spec, section 5.3).
- Pin numbers 48..63 acting as 32..47 in FPGA bytes comes from the default
  logic-map (parallel spec, section 6).
