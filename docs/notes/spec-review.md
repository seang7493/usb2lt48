# Spec review, round 1

Review of the four documents in `docs/specs/` and the driver board
design in `driver_board/`, checked against each other
and against the USB2LPT sources (`USB2LPT2.A51` 2011-09-22, `Usb2lpt.c`).
Not yet checked on hardware.

Severity: **[SAFETY]** could damage hardware · **[DESIGN]** changes what we
build · **[FIX]** factual error in a spec · **[GAP]** something the specs
don't cover yet · **[Q]** question for the author.

---

## 1. Hardware: stock firmware vs. the 1.7 hardware description

### 1.1 [SAFETY → resolved] Stock firmware drives PD0–PD2 low from power-up
`main:` in `USB2LPT2.A51` does `mov IOD,#0` / `mov OED,#00000111b`
("Massepins (Rev.4) simulieren"), driving DB25 pins 21–23 low as simulated
grounds, while nStrobe idles high (CTL0). On the driver board, PD0 (pin 21)
is linked to nStrobe (pin 1).

**Resolved:** the link is a 100 kΩ resistor, so the contention current is
about 33 µA. Now recorded in the hardware description §5, together with the
PD2 divider (100 kΩ from LT48 pin 1 to pin 23, 200 kΩ to ground, ≈ 3.3 V).
The shim should still send `0D 00` (port D all inputs) early, because the
detect sequence needs PD0/PD2 as inputs anyway.

Side note: through 100 kΩ, PD0 sees nStrobe slowly (pin capacitance) and
any input leakage drops voltage across the resistor. The detect routine
should wait some tens of µs after toggling nStrobe before sampling PD0.

### 1.2 [DESIGN/SAFETY → decided] Who drives nStrobe, nReset and BackMux: CTLx or PA?
**Decided 2026-11-23: port A.** ChangeOperatingMode takes the lines over
(CTL0–2 off, then PA0/1/3 on) and restores the stock setup on exit. Recorded
in hardware description footnote 3 and shim spec §4.4.1.

On the USB2LPT 1.7 board, CTL0/1/2 and PA0/1/3 are wired to the same DB25
pins (1/14/17), with no resistor between them. The stock firmware drives
these pins from **CTL0–2** (via `GpifIdleCtl`) and keeps PA0/1/3 as
**inputs** that read back the pin levels (`in2`). Only nCommand (PA2) is
driven from port A. Your hardware description now leaves this as an open
question (footnote 3).

Why the stock firmware uses CTLx (as far as the source shows): the GPIF
CTL pins have a hardware open-drain mode (`GPIFCTLCFG`, used by the
`OCControl` feature bit) and a per-pin output enable in the upper nibble of
`GpifIdleCtl` (used for the `+406h` direction register). Port A can only do
open-drain by toggling `OEA`. Our driver board already provides open
collector, so neither feature matters to us.

For speed, **port A is better**: `setb/clr IOA.n` is one 2-cycle bit
instruction, whereas CTLx needs `MOVX` to `GPIFIDLECTL` with A loaded
(about 4–5 cycles), and the pins can't be changed one at a time without a
shadow copy. At ~12 MIPS this is 0.2 µs vs 0.4 µs per edge. Small, but it's
in the byte loop.

**Safety rule if we switch to port A:** CTLx and PA must never drive the
same pin at once. That would short two FX2 outputs directly.
- Extension init: first `GPIFIDLECTL = 00h` (CTL0–2 output enables off),
  then `OEA |= 0Bh`.
- After that, the stock opcodes **`02` (control port) and `0E` (control
  direction)** must never be sent, because they rewrite `GpifIdleCtl` and
  would switch CTLx back on. The extension can enforce this cheaply by
  having a "release" opcode that restores the stock state (`OEA &= ~0Bh`,
  then `GpifIdleCtl` as stock), and the shim calls it before closing.
  Opcodes `02`/`0E` arriving while the extension owns the pins are a shim
  bug; the firmware can't intercept them (they never reach the hook).

**Recommendation:** use port A for STB/AF/SEL (it's what your hardware
description describes and it's faster), with the init/release pair above.

### 1.3 [DESIGN] Reading PD0/PD2 needs DirectIo or the extension
Opcode `11` (IN status) forces bits 2..0 to 1 (`orl a,#7`) unless the
feature register's `DirectIo` bit is set. So the driver-board detect
sequence in §5 of the hardware description (check PD0 follows nStrobe, PD2
high) can't be done with stock opcodes in the default configuration.
Setting `DirectIo` means a write to the feature register, and **every
feature register change is burned into the boot EEPROM** (`SaveFeature`).
Recommendation: the extension reads and drives the ports directly, and we
leave the feature register alone.

### 1.4 [FIX] Hardware description details — mostly resolved
- ~~PA6/PA7 bridge reversed~~ fixed.
- ~~LEDs: "never output high"~~ explained in footnote 1 (5 V LED supply,
  3.3 V high leaves ~1.7 V across the LED). Note the stock firmware *does*
  drive them high (`setb Led`), so they may glow faintly under stock
  firmware. The extension should switch them off via `OEA` instead.
- ~~CTL2 QFN pin~~ fixed (31).
- ~~LVC04A~~ fixed: 2 × 74LVC07A + 1 × 74LVC02A, matching the BOM.
- Still open: the FX2 core runs at **48 MHz** (`CPUCS = 10h`), ≈ 12 MIPS.
  The shim spec still says 24 MHz (that's the crystal).

---

## 2. LabTool-48 to PC Parallel Interface Specification

### 2.1 [DESIGN] Busy must not be sampled too soon after releasing nStrobe
The driver board's open-collector outputs into 1 kΩ + 180 pF give a slow
rising edge (T_rise_0 ≈ 830 ns). Busy only goes high once the LT48 sees
nStrobe high. If the FX2 polls Busy immediately after releasing nStrobe, it
can still see the *previous* "not busy" and send the next byte too early.
The FX2 must wait **T_rise + T_send ≈ 1.1 µs** after releasing nStrobe
before the first Busy sample. That's about 13 instruction cycles, so it's
cheap. The extension should use a fixed delay, not watch for Busy going
high, because §5.1 says Busy can be infinitesimally short.

### 2.2 [DESIGN] The FX2 can match the LT48's own speed
Per byte on the FX2: write port B, strobe low ≥ T_strobe (500 ns + fall
time), release, wait ≈ 1.1 µs, poll Busy, then optionally read one or two
nibbles (switch BackMux, wait T_mux / T_back). That's roughly 3–5 µs per
byte, about T_fpga (4.5 µs). One USB round trip per byte would cost
≈ 125–1000 µs instead. This confirms the plan: the byte loop runs on the
FX2.

### 2.3 Notes
- Data N should idle high (§5.1). The extension should leave port B at FFh
  between transfers.
- nCommand latch on the driver board: T_chold can be ignored and nCommand
  set together with the data byte (§5.2).
- nReset isn't reliable and isn't used by the vendor app (§5.3). Low
  priority.
- Timings are marked "T.B.C." Once the extension exists, we can measure
  them on the scope with a loop opcode.

---

## 3. Device Driver Interface Specification

### 3.1 [FIX] IOCTL codes and typos
- `IOCTL_03_INOUT_PORT_MACRO` is **0x95382413**, not 0x9538240F (that's
  `_02`). The other WinDriver codes check out.
- §3.6 example calls `IOCTL_1A_KP_CLOSE`; it should be `IOCTL_1B_KP_CLOSE`.
- §3.4: `LTPortSpec_s` is declared as (PortIoBaseAddress,
  PortInitialTimeout), but the initializer is `( 20000, 0x378 )`, the
  other way round. Then `ltkp = PluginOne.ReturnCode`, but the field is
  `KPHandle`. **[Q]** Which field order is right?

### 3.2 [Q → resolved] RequestSize: WORD or DWORD?
Resolved: always accessed as a 16-bit WORD. A finished transfer returns
0xFFFF; neighbouring fields are never touched. The driver spec now says so
in §4.3 and in the TT 18/34/41 pseudocode comment.

### 3.3 Cross-check with Jungo's published structures
As far as I know, WinDriver's public headers define these (worth checking
against a 5.x header):
- `WD_KERNEL_PLUGIN { hKernelPlugin; pcDriverName; pcDriverPath; pOpenData }`
  matches `KPOpen_t`. Your `AlwaysZero` is `pcDriverPath`.
- `WD_KERNEL_PLUGIN_CALL { hKernelPlugin; dwMessage; pData; dwResult }`
  matches `KPCall_t`.
- `WD_TRANSFER` starts with the **port, then the command**
  (`dwPort; cmdTrans; ...`), and `RP_BYTE` = 10 / `WP_BYTE` = 13 match your
  0x0A / 0x0D. Your `WD_Transfer_t` has OpCode first. **[Q]** Worth
  checking against a capture.
  **Resolved 2026-11-29 by a capture:** DataMan-48 through the shim
  (`USB2LT48_LOG`, 2026-11-28) made six IOCTL_02 transfers. Read with
  cmdTrans first, they are RP_BYTE (0Ah) / WP_BYTE (0Dh) on ports 37Ah
  (control) and 77Ah (ECR): the control register and ECR read before
  KP_OPEN and written back after KP_CLOSE. With the port first they would
  be command 37Ah on port 0Ah. The driver spec's order (cmdTrans, then
  dwPort) is right; Data is used as a byte (written values carry stale
  upper bytes).
- `WD_SLEEP { dwMicroSeconds; dwOptions }` matches `WD_Sleep_t`.

### 3.4 [DESIGN] What the old timeout really meant
The KP poll loop counts only the 1 µs sleeps, not the port read and call
overhead between them. So `ConfigTimeout` is effectively an **iteration
count**, and the real wall-clock timeout was somewhere around 2–3× the
nominal value on a period PC (20000 → very roughly 40–60 ms). That fits your
note that 22 ms relay pulses cause timeouts on fast PCs. Suggestion for the
FIXME in the shim spec: the FX2 timeout is real microseconds, and the shim
sends `max(nominal × k, floor)`, with k ≈ 3 and the floor around 100 ms,
configurable. Real timeouts mean the LT48 has hung, so generous is
harmless.

### 3.5 Notes for the shim
- §2.1 opens with `FILE_FLAG_OVERLAPPED` but calls `DeviceIoControl` with
  a NULL OVERLAPPED. Harmless for us: the shim completes every call
  synchronously.
- The device libraries are separate DLLs and may call the driver
  themselves (§4, H5 notes). So patching only LT48WDR.exe's import table
  isn't enough. Hook `CreateFileA` / `DeviceIoControl` / `CloseHandle`
  process-wide instead (inline hooks, Detours/MinHook style).
- On timeouts, the gen-2 transfer types must return BufferPtr, RequestSize
  and ResumeData exactly as described, or resuming won't work. The FX2 has
  to report precisely where it stopped (see 4.5).
- Status-image reads (`5B`/`O5`: TT 16/32, 17/33, 1C/38, 3D) return the
  legacy register layout, with Busy inverted in bit 7 and bits 2..0
  undefined. These reads happen only after Busy is low, so the shim can
  build them from the low nibble:
  `0x80 | (nibble << 3) | (bits 2..0 as the app expects)`. No separate
  protocol mode needed. **[Q]** Does the app look at bits 2..0?

---

## 4. Shim DLL to USB Protocol Specification

### 4.1 [FIX] IOCTL table (§2)
Computed from `Usb2lpt.h`. The source uses **decimal** 15 and 23:

| IOCTL | Spec says | Correct |
|---|---|---|
| AbortPipe (15) | 0x00222054 | **0x0022203C** |
| GetLastError (23) | 0x0022208C | **0x0022205C** |
| RamRead (A1h) | 0x0022228A | **0x00222286** |
| RamWrite (A1h) | 0x00222289 | **0x00222285** |
| EepromRead (A2h) | 0x00222002 | **0x0022228A** |
| EepromWrite (A2h) | 0x00222001 | **0x00222289** |

The rest are correct.

### 4.2 [FIX] OutIn behaviour (§2)
- Oversized OUT buffer: the driver checks against `MaximumTransferSize`,
  which it sets to **65535**, not against the packet size. Larger buffers
  are accepted and split into packets by the USB stack (see 4.3 for why we
  still shouldn't).
- `SHORT_TRANSFER_OK` is always set on the IOCTL path. `ProcessIOCTL`
  always passes `&rlen`, whatever the caller gives as lpBytesReturned. The
  NULL case only arises for trapped port accesses.
- IN buffer smaller than the packet the device sends: that's a USB data
  overrun. The transfer fails rather than dropping bytes.
- OVERLAPPED (§2 FIXME): the driver returns STATUS_PENDING and completes
  later, with the mutex held only while submitting. So several OutIn calls
  can be in flight at once on a handle opened with `FILE_FLAG_OVERLAPPED`.
  OUT and IN URBs complete in submission order, so replies pair up with
  requests **as long as every OUT packet produces exactly one IN packet**.

### 4.3 [DESIGN] Packet rules (add to the spec)
1. **One OutIn = one USB packet** (≤ 512 bytes at high speed, ≤ 64 at full
   speed). The firmware answers per OUT packet; a short IN packet ends the
   read; replies from further packets get read by the next call.
2. **IN buffer length = exactly one max packet (512).** Larger, and a reply
   of exactly 512 bytes leaves the read waiting for more (no zero-length
   packet is sent). Smaller, and you get an overrun.
3. **Every OUT packet that asks for a reply must produce at least one reply
   byte**, or the IN read never completes. Packets with only USB2LPT write
   operations are sent with IN length 0.
4. No operation may straddle a packet boundary (the spec already says this
   for USB2LT48 operations).

### 4.4 [FIX] Smaller points
- Opcode 20h: the routine is tuned for n+1 µs; the table comment and the
  API doc say n×4 µs. The probe tool measures it.
- Opcodes 21h–2Fh also reach the extension hook (anything ≥ 21h does). The
  extension must reject them (BAD_OPCODE) rather than ignore them.
- HID: report ID 8 carries 62 bytes on the FX2 firmware, not 8. Doesn't
  matter, we don't use HID.
- Feature register (opcode 0Fh): add a warning that every change is written
  to EEPROM.

### 4.5 [GAP] Things the protocol doesn't cover yet
- **Driver board power and detection.** Add an operation (configuration
  space has room, e.g. 35h) for: port D inputs → toggle nStrobe and check
  PD0 follows → check PD2 high (LT48 powered) → PD1 high. Plus power off
  and a status query. This belongs on the FX2, so the safety interlock
  doesn't depend on USB timing.
- **Reply size vs. StrobeCount.** StrobeCount larger than the OutBytes
  length repeats the last byte, so a 5-byte request can ask for 255 reads,
  and several such operations can overflow the 512-byte reply. Rule: the
  FX2 returns BAD_PACKING if the total reply for a packet would exceed one
  packet; the shim packs within that limit.
- **Assertion counter across operations.** Vectors can be up to 7FFFh bytes
  but an operation carries at most 255 strobes. The spec should say
  explicitly that **AssertionCheckCounter persists across operations and
  packets**, so long vectors can be split.
- **Where a timeout happened.** Define StrobeCount in the reply as "strobes
  generated". BUSY_TIMEOUT with StrobeCount = 0 then means the wait before
  the first strobe timed out; StrobeCount = k means Busy never fell after
  strobe k. That's enough for the shim to pick the gen-2 error code
  (W2…WI) from the TT table and to set BufferPtr, RequestSize and
  ResumeData.
- **Discarded packets after an abort (`a` bit).** If a whole packet is
  discarded, it must still produce a reply (e.g. a new ReturnCode
  `DISCARDED`), or the shim's IN read for that packet hangs (rule 3). Also
  say whether USB2LPT operations (no `a` bit) in a discarded packet still
  run.
- **Long Busy waits block the firmware's main loop.** While the extension
  waits (up to 6.5 s for OP_4F), EP0 requests, SOF/LED handling and suspend
  aren't serviced. Acceptable for v1 if the shim never issues EP0 requests
  during a transfer. Later option: a non-blocking state machine driven
  from the `usr36` main-loop hook.

### 4.6 How the transfer types map onto the opcode encoding (sanity check)
The encoding covers the transfer types:

| TT (gen 1/2) | cc | nn | rrr | Strobes |
|---|---|---|---|---|
| 01–04 / 1D–20 | 10 One_Command_Byte | 00 | FinalWait | 1 + params |
| 05–08 / 21–24 | 10 | 11 | FinalRead | 1 + params |
| 09 / 25, 39, 3A | 01 Not_Command | 00 | FinalWait | params |
| 0A / 26, 3B, 3C | 01 | 11 | FinalRead | params |
| 0B, 0C / 27, 28 | 01 | 01 | OverlappedSkip | 0 |
| 0D / 29 | 01 | 11 | OverlappedSkip | 0 |
| 10 / 2C | 01 | 00 | FinalWait | n |
| 11 / 2D | 01 | 11 | ArrayTest, period = VS, mask = CheckBitsIgnore | n·VS |
| 12 / 2E | 01 | 11 | ArrayRead | n |
| 14 / 30 | 10 | 11 | OverlappedWait | 1 |
| 18 / 34 | 01 | 01 | ArrayTest, period 1, mask FEh | n·VS |
| 19 / 35 | 01 | 11 | OverlappedWait (OutBytes = PaddingByte) | n |
| 1A / 36 | 11 All_Command | 00 | FinalWait | n |
| 1B / 37 | 11 | 11 | ArrayRead (OutBytes = OpcodeByte) | n |
| 1C / 38 | 01 | 01 | ArrayRead | n |

Two to confirm:
- TT 12/2E "Receive bytes" doesn't load the data bus (§4.3: "the outgoing
  data register should have been loaded in a previous transfer"). The
  protocol always sends at least one OutByte. **[Q]** Is re-sending the
  last byte from the shim's cache acceptable, or must the FX2 support "no
  OutBytes, leave port B alone"?
- Every transfer type first waits for not-busy and sets the mode
  (P2/W2, A2). The encoding implies this but doesn't say it; worth one
  sentence.

---

## 5. Driver board (`driver_board/`, Rev 1V0, 2025-04-11)

Reviewed from `USB2LT48.kicad_sch` (netlist extracted programmatically),
`Schematic.pdf`, the BOM `USB2LT48.csv` and the placement file. J1 = DB25
plug to the USB2LPT, J2 = DB25 socket to the LT48.

### 5.1 Netlist summary

| J1 (FX2 side) | Net | Path | J2 (LT48 side) |
|---|---|---|---|
| 1 nStrobe (CTL0/PA0) | nSTB | U1 pin 9→8 (LVC07, OC) | 1 bnSTB |
| 14 nAutoFd (CTL1/PA1) | nRST | U1 11→10 | 14 bnRST |
| 16 nInit (PA2) | LGC/nCMD | U3 NOR latch → U1 3→4 | 16 bLGC/nCMD |
| 17 nSelectIn (CTL2/PA3) | MSN/nLSN | U2 9→8 | 17 bMSN/nLSN |
| 2–9 D0–D7 (PB0–7) | D0–D7 | U1/U2 buffers | 2–9 bD0–bD7 |
| 15, 13, 12, 10 (PD3–PD6) | N0–N3 | straight through | 15, 13, 12, 10 |
| 11 Busy (PD7) | BSY | straight through, also to latch | 11 |
| 21 (PD0) | GlueDet | R1 100K to nSTB | — (GND on J2) |
| 22 (PD1) | GluePwr | VCC of U1–U3, C1–C4 (1.3 µF total) | — (GND) |
| 23 (PD2) | LT48Det | R2 100K from bnSTB; R3+R4 200K to GND | — (GND) |
| 18–20, 24, 25 | GND | | 18–25 GND |

This matches the hardware description, the parallel interface spec's pin
table and your resistor values. All forward signals are **non-inverting**
open-collector, so the extension writes true pin levels.

### 5.2 nCommand latch: checked, correct
U3 forms a gated D latch: X = NOR(nCMD, BSY), Y = NOR(X, BSY), and U3D/U3A
are a cross-coupled NOR SR latch driven by X/Y. With BSY low, the output
follows nCMD (non-inverting). With BSY high, X = Y = 0 and the latch holds.
So the FX2 may change nCommand as soon as Busy is high, as §5.2 of the
parallel spec intends. nCommand must still be stable from T_setup before
the strobe edge until Busy actually rises (a few gate delays after the
strobe at the LT48), which the T_hold rule covers.

### 5.3 Power and safe states: good
- With GluePwr off (PD1 low, the stock firmware default), the LVC07A
  outputs are high-impedance (Ioff), so the LT48 sees all its inputs pulled
  high by its own 1 kΩ pull-ups: nStrobe/nReset/nCommand/BackMux/data all
  idle high. That's the LT48's idle state. It's also safe when the LT48 is
  powered and the adapter isn't.
- LVC inputs are 5.5 V tolerant even at VCC = 0, so BSY (5 V from the
  LT48) into U3 is fine whether or not the board is powered.
- Output drive: each OC output sinks ≈ 5 mA (1 kΩ to 5 V); the LVC07A is
  rated far beyond that. The sink current returns through the ground pins,
  not through PD1, so PD1 only supplies the chips' quiescent current.
- Inrush: switching PD1 on charges 1.3 µF straight from an FX2 pin. At the
  specified 4 mA drive that takes ≈ 1.1 ms to reach 3.3 V (my first
  estimate of ~100 µs was too optimistic). Now described in hardware
  description §5.1: idle all signals high first, PD1 high, wait ≥ 2 ms,
  optionally verify via PD2 following a strobe.

### 5.4 Detection logic: works, with timing notes
- **Board detect (PD0):** toggling nSTB moves PD0 through R1. With PD0 as
  an input, it settles in a few RC constants of 100 kΩ × pin capacitance
  (≈ 10 pF → ~1 µs τ); allow **≥ 10 µs** before sampling. Test both
  levels, several times: a floating PD0 (no board, nothing plugged in)
  could occasionally read the right value once.
- **LT48 detect (PD2):** divider gives ≈ 3.3 V when the LT48 is powered
  (5 V × 200K/300K). With the board powered, PD2 also drops whenever the
  board pulls bnSTB low, which gives a second check that U1 is driving:
  strobe low → PD2 low.
- Note the detect sequence must run with PD0–PD2 as **inputs**, so the
  first step is always `OED = 0` (stock opcode `0D 00` or extension init).

### 5.5 Minor documentation points
- BOM vs hardware description: **match.** U1, U2 = 74LVC07APW (hex
  open-collector buffer), U3 = 74LVC02APW (quad NOR), R1–R4 = 100K. The
  "200K to ground" is R3 + R4 in series. The schematic's "74LCX07" value is
  just the library symbol; the BOM is authoritative. The decoupling
  (C1–C3 100 nF, C4 1 µF on GluePwr) isn't in the description; worth a
  mention because of the power-up timing in 5.3.
- J1 pin 21–23 on the board are not grounded (correct), while J2 pins
  21–23 are (correct: they're the LT48's grounds). Worth a sentence in
  the hardware description so nobody "fixes" it.
- `report.txt` and the `.pos`/Gerber files are fabrication outputs; the
  repo only needs the KiCad sources plus `Schematic.pdf` and the BOM. The
  `USB2LT48-backups/` folder and `fp-info-cache` could go in `.gitignore`.

### 5.6 DB25Harness (`driver_board/DB25Harness/`)
This appears to be a measurement fixture: a DB25 socket with every pin
brought out to a selector header, and Kelvin (Hcur/Hpot/Lcur/Lpot)
connections for an LCR meter (footprint `BK886-LCR`). Presumably what
produced the LT48 pin numbers in the parallel spec (1 kΩ pull-ups,
180 pF). No software impact. **[Q]** Worth a one-paragraph README so its
purpose is recorded.

## 6. Answers needed

1. ~~Series resistor in the PD0 ↔ nStrobe link?~~ 100 kΩ, resolved (1.1)
2. ~~CTLx or PA for STB/AF/SEL?~~ decided: port A, via ChangeOperatingMode (1.2)
3. ~~LVC04A vs 06A/07A~~ resolved: LVC07A, non-inverting (1.4, 5.1)
4. ~~LEDs never driven high~~ resolved (1.4)
5. LTPortSpec field order, KPOpen return field (3.1)
6. ~~RequestSize WORD or DWORD~~ resolved: WORD, returns 0xFFFF (3.2)
7. Does the app use status-image bits 2..0? (3.5)
8. TT 12/2E with no OutBytes (4.6)
9. ~~LCX07 vs LVC07 naming~~ resolved: BOM is authoritative (5.5)
