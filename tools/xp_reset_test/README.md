# 48XP reset test

A small test for someone who has a LabTool-48XP and a PC with a real
parallel port. It finds out which pins of the port reset the programmer.
We need to know this to finish the
[48XP driver board](../../driver_board_xp/README.md).

**Status:** tried only against a simulated programmer, never on a real
48XP or a real parallel port.

## What you need

- A LabTool-48XP (or a DataMan-48XP) with its parallel cable.
- A PC with a parallel port, built in or on a PCI / PCIe card. **USB to
  parallel adapters do not work.**
- Linux on that PC. A live USB stick, such as Ubuntu's, is enough; nothing
  is installed.

## What it does to your programmer

- It sends one command, Echo, which returns the byte it was given. It does
  not program, erase or change anything.
- It pulls pins 14, 16 and 17 low, one at a time and together, for up to
  half a second. The programmer's own software does the same when it looks
  for the programmer.
- **Leave the chip socket empty.**

## Running it

1. In the PC's BIOS setup, set the parallel port to "EPP", "ECP",
   "Bidirectional" or "PS/2" (not "Standard", "SPP" or "Output only"), and
   switch Secure Boot off if the PC has it.
2. With everything off, connect the programmer. Start Linux, then switch
   the programmer on and wait 5 seconds.
3. Open a terminal in the folder with `xp_reset_test.py` and run:

   ```
   sudo python3 xp_reset_test.py
   ```

   If it finds more than one port, it lists them; choose one, for example
   `sudo python3 xp_reset_test.py --port 378`.
4. It takes about 20 seconds. If the programmer's LEDs do anything, note
   during which test.
5. Send back `xp_reset_report.txt`. It holds the text you saw on the
   screen, with the Linux and Python versions, and nothing else about you
   or your PC.

Switch the programmer off and on before you use it again.

## Reading the result

Each line starts with `RESET`, `no reset` or `unclear`. The first test
pulls no pins and must say `no reset`. The last one repeats what the
programmer's own software does: pin 16 pulsed while pins 14 and 17 are
low.

The numbers after "status while low" are the port's status register at
the end of each step (bit 7 is pin 11, inverted; bit 5 is pin 12). They
show whether the programmer answers a strobe on pin 11.

## For developers

`python test_xp_reset_test.py` tests the script against a simulated port
and programmer, on any system.
