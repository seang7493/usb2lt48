# FX2 firmware extension

Not written yet. Plan:

- 8051 assembly for **ASEM-51**, the assembler used by the stock USB2LPT
  firmware.
- Loaded at runtime into 0039h–0FFFh with `IOCTL_VLPT_XramWrite`
  (vendor request A3h). The `AJMP` at **002Fh** (`usr2f`) is patched last.
- Adds LT48 opcodes from 21h up, for handshake loops with timeouts that
  depend on what the LT48 answers.

Hook contract (from `USB2LPT2.A51`, `ProcessInOut`), on entry to `usr2f`:

- `A` = opcode (≥ 21h). Read arguments from `XAutoDat1`
  (`MPAGE:R0`, `R0 = LOW(XAutoDat1)`).
- For **each extra argument byte**, decrement the DJNZ-style 16-bit
  counter `ep2lh:ep2ll` (the loop has already counted the opcode byte).
- Write reply bytes to `XAutoDat2` (EP6 buffer).
- Return `C = 0` to continue with the next command, `C = 1` to discard the
  rest of the packet.
- Register bank 0 belongs to the firmware; internal RAM 08h–1Fh
  (banks 1–3) is free.
- An opcode with its arguments must not straddle a bulk packet boundary.

See `docs/notes/usb2lpt-findings.md`.
