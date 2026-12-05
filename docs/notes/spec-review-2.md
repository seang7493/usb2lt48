# Spec review, round 2

Second pass over `docs/specs/` (state of 2026-11-23, after the Jungo renames,
ChangeOperatingMode, CM discovery, OVERLAPPED and decoupled-read tests).
Three parts:

1. Status of every round-1 item (`spec-review.md`).
2. New issues found this round.
3. Text that reads as implementation notes rather than specification, with
   a proposed new home.

Nothing in the specs has been changed by this review. Part 3 needs your OK
before any of your spec text is moved.

Severity tags as in round 1: **[SAFETY]** · **[DESIGN]** · **[FIX]** ·
**[GAP]** · **[Q]**.

---

## 1. Round-1 items: status

| # | Item | Status |
|---|---|---|
| 1.1 | PD0–PD2 driven low by stock firmware | **Done.** Hardware description §5 (100 kΩ, ~33 µA); shim §4.4.1 step 1 makes port D inputs. |
| 1.2 | CTLx or PA for STB/AF/SEL | **Done.** Port A, footnote 3 + §4.4.1 step 3, forbidden-opcode table. |
| 1.3 | Reading PD0/PD2 needs DirectIo | **Done** implicitly: the extension reads the ports itself and §4.4.1 step 5 says the feature register is never written. |
| 1.4 | Hardware description details, 48 MHz | **Done.** Shim §2 now says 48 MHz. |
| 2.1 | Wait T_rise + T_send (~1.1 µs) before first Busy sample | **Open.** Not in any spec. See 2.9 below. |
| 2.2 | FX2 can match LT48 speed | Informational, nothing to do. |
| 2.3 | Notes (data idle high, latch, nReset, T.B.C.) | Idle-high **done** (§4.4.1 step 2). Timings still **T.B.C.** (parallel spec FIXME) — waits for the extension and the scope. |
| 3.1 | IOCTL_03 code, IOCTL_1B, LTPortSpec order, KPOpen field | **Done.** Initializer is now `( 0x378, 20000 )`, handle field is `hKernelPlugIn`. Round-1 question 5 is answered. |
| 3.2 | RequestSize WORD | **Done.** |
| 3.3 | Jungo structures | **Done** (renamed; WD_TRANSFER order note added). WD_TRANSFER order **resolved 2026-11-29 by a capture** (DataMan-48's IOCTL_02 calls: cmdTrans first, then dwPort; review 1, 3.3). |
| 3.4 | Old timeout is an iteration count | **Decided** 2026-11-24: original units from the shim, scaling in the FX2. See 2.6. |
| 3.5 | Shim notes: hooks process-wide, resume data, status image bits 2..0 | Hooks: **not in the shim spec** (the spec never says how the shim is attached; see 2.11). Resume data: covered by the reply's StrobeCount. Status bits 2..0: **open** (question 7). |
| 4.1 | IOCTL table | **Done.** |
| 4.2 | OutIn behaviour | **Done 2026-11-24** (OutIn paragraph rewritten as rules). Was: **Open [FIX].** The OutIn paragraph in shim §2 (the one starting "The usb2lpt.sys driver implements the IOCTLs…") still says an oversized OUT buffer fails with STATUS_INVALID_PARAMETER and that a short IN buffer drops bytes ("??"). Both are wrong (limit is 65535; a short buffer is a data overrun). OVERLAPPED part is done. |
| 4.3 | Packet rules | **Partly.** Read-buffer rules are in. "One OutIn = one USB packet" is not stated explicitly. Rule 3 (every packet must produce a reply) is **obsolete** with decoupled reads — but see 2.1, which replaces it. |
| 4.4 | Opcode 20h; 21h–2Fh; HID; feature register warning | 20h: table fixed, but §3.1 prose still says "number of 4us increments" **[FIX]**. 21h–2Fh: spec doesn't say the extension answers them with BAD_OPCODE **[GAP]**. HID "8 bytes" still there (minor). Feature-register warning only in the forbidden table, not at the register table (minor). |
| 4.5 | Gaps | Board power/detect: **done** (0x31 bit 1); a status query is still not defined (minor). Reply size vs StrobeCount: **open**, and worse than thought (2.3). Assertion counter persists across operations/packets: **open**. Timeout location: **done** (reply StrobeCount = strobes produced). Discarded packets: **open**, but changed by the decoupled design (2.2). Long Busy waits block the main loop: implementation note (part 3). |
| 4.6 | TT mapping | TT 12/2E with no OutBytes: **open** (question 8). "Every operation first waits for not-Busy": covered by the "over" column of the Receive Schedule table. |
| 5.x | Driver board | **Done**, except the DB25Harness README (5.6, optional) and a sentence that J2 pins 21–23 are grounded on purpose (5.5, optional). |

Round-1 question **7** (status-image bits 2..0) decided 2026-11-25: the
shim sets bits 2..0 to '1' (shim spec §5.5). Question **8** (TT 12/2E
without OutBytes) decided 2026-11-25: the shim re-sends its last data byte
(shim spec §5.6).

---

## 2. New issues

### 2.1 [DESIGN] Replies can't be matched to requests unless every reply carries a sequence number
**Decided 2026-11-24:** (a) adopted: configuration request = Opcode,
SequenceNumber, LSB, MSB; reply = ReturnCode, SequenceNumber. (b) not
adopted: USB2LPT operations may stay mixed into USB2LT48 packets (unless
forbidden in the mode); their contract is unchanged, and the shim parses
replies in request order. Written into shim spec §4.4 and §4.7.

The adopted design posts IN-only reads and matches replies by
SequenceNumber. That works for data-transfer replies, but:

- **Configuration replies** (§4.7.1) are a bare ReturnCode byte, with no
  SequenceNumber.
- **Stock read opcodes** (10h–1Fh) put raw bytes in the same IN packet.
- A USB packet with only stock writes or configuration produces either no IN
  packet or one with no sequence number.

So the shim can't always tell which OUT packet an IN packet belongs to.
Options (both change a structure layout, so your call):

- **(a)** Give configuration operations a SequenceNumber in request and
  reply (request `Opcode, Seq, LSB, MSB`; reply `ReturnCode, Seq`).
- **(b)** Rule: the first operation of every USB packet must be a
  data-transfer or configuration operation that carries a SequenceNumber,
  and stock read opcodes are never mixed with USB2LT48 operations in one
  packet. The shim then parses the rest of the reply in request order.

I'd do both: (a) makes every reply self-describing, and the "no stock reads
in a USB2LT48 packet" rule removes the only replies that can't carry a
header. Stock reads stay available in packets of their own (the reply length
is then known exactly).

### 2.2 [DESIGN] Abort and discard rules need tightening
**Decided 2026-11-25:** configuration opcodes now carry the opcode "a" bit
(0011afff). §4.3 rewritten: the opcode "a" bit applies to every USB2LT48 operation;
the FX2 keeps an expected a, toggles it on any non-SUCCESS ReturnCode and
discards the rest of the USB packet; discarded operations send no reply.

- **Which "a" bit is "current".** §4.3 says the FX2 discards packets "with the
  same a bit as the aborted operation". State it as FX2 state: the FX2 keeps
  an *expected* a; an operation whose a differs is discarded; on any error
  the FX2 toggles its expected a. (Same behaviour, but unambiguous.)
- **Configuration operations have no a bit.** If one arrives in a packet
  being discarded, is it executed? Suggest: an operation that follows a
  discarded operation in the same USB packet is also discarded (the rest of
  the packet is dropped), whatever its type.
- **Errors in configuration operations** (BAD_OPCODE, BAD_PARAMETER) "signal
  an abort". Say that they toggle the expected a too, so the shim treats
  every non-SUCCESS ReturnCode the same way.
- **Discarded operations produce no reply.** With decoupled reads this is
  now fine (round-1 rule 3 no longer applies). The shim learns what was
  discarded from the sequence numbers that never came back. Worth one
  sentence in §4.3.

### 2.3 [FIX] A single operation's reply can overflow PacketLength
**Decided 2026-11-25:** fitting replies stays the sender's responsibility;
the FX2 checks before executing and returns BAD_PACKING (no strobes,
StrobeCount 0, standard abort). Written into shim spec §4.6 and §4.7.2.

Reply PacketLength is one byte and counts StrobeCount + InBytes, so InBytes
≤ 254. But a request with StrobeCount = 255 and Receive Schedule ArrayRead
reads 255 bytes (254 "mid" + 1 "last"), and OverlappedWait with 255 strobes
reads "over" + 254 "mid" = 255. Suggest: the FX2 returns **BAD_PACKING** if
the operation could return more than 254 bytes, or simply limit
StrobeCount to 254 for schedules that read. And define BAD_PACKING for
the per-USB-packet limit too (sum of all replies > one IN packet), which is
still only "care must be taken" in §4.7.2.

### 2.4 [GAP] Unknown opcodes: what reply, and what happens to the rest of the packet
**Decided 2026-11-25:** 21h–2Fh are assumed to follow 20h's layout (one
parameter byte, no reply); the extension skips them as no-ops, no error.
Undefined configuration opcodes (36h, 37h, 3Eh, 3Fh) have the configuration
layout and reply BAD_OPCODE with their SequenceNumber (§4.4, standard abort).

The undefined opcodes 21h–2Fh and 36h–3Fh reach the extension (anything
≥ 21h does). The FX2 can't know their
length, so it can't skip them. Suggest: reply `BAD_OPCODE` (in the
configuration reply format, with the opcode echoed or Seq = 0), drop the
rest of the USB packet, toggle the expected a.

### 2.5 [Q] Configuration opcodes outside USB2LT48_MODE
**Decided 2026-11-25:** ChangeOperatingMode and HighOrderWordForNext are
accepted at any time (the latter allows 32 mode flag bits later); every
other USB2LT48 opcode gets BAD_MODE outside the mode (rest of packet
discarded, no a state). Shim spec §4.4, §4.4.1, §4.6.

BAD_MODE is defined for opcodes ≥ 40h only. Should 30h and 32h–35h be
accepted in SIMPLE_MODE? Entering the mode resets them to defaults
(§4.4.1 step 6), so setting them earlier achieves nothing. Simplest rule:
only ChangeOperatingMode (31h) is accepted outside the mode; the others
return BAD_MODE.

### 2.6 [DESIGN → decided] BusyDurationTimeout units (shim §4.1 FIXME)
**Decided 2026-11-24:** the shim sends the application's value unchanged, in
the original units, so all protocol layers share the same range. The FX2
multiplies it by a small integer constant BUSY_TIMEOUT_SCALE (T.B.D.,
probably 2 or 4) and times it in real microseconds. Written into shim §4.1;
typo "BustDurationTImeout" fixed.

### 2.7 [FIX] Small things in the shim spec (first three done 2026-11-24)
- §3.1 prose: opcode 20h "number of 4us increments" → refer to the table
  (~1.33 µs per pass).
- §3.2: "Higher-Level Functions (opcode 0x20..??)" → only 0x20 exists.
- §2 method 3: HID report ID 8 carries 62 bytes on the FX2, not 8 (we don't
  use HID, so either fix or drop the number).
- §2: "USB\VID_16C0&PID_06B3&MI_00" — the hardware ID the discovery checks
  is `USB\VID_16C0&PID_06B3&REV_4620/4621`. MI_00 belongs to the composite
  child; say which one is meant or drop it.
- §4.4.1 entry steps 2 and 3: the idle levels in step 2 must be set in
  *both* places (GPIF idle control, still driving, and IOA, about to drive)
  before step 3 swaps them, so the pins don't glitch low during the
  hand-over. One phrase.

### 2.8 [FIX] `docs/specs/README.md`
**Done 2026-11-25:** table filled in with links and descriptions; top-level
README brought up to date as well.

The file table still says "_to add_" for all four specs and has no file
names. Either fill it in or delete the table.

### 2.9 [DESIGN] Busy-sampling delay (round-1 2.1) needs a home
**Done 2026-11-25:** hardware description §5.2. Timings stay referenced to
the LT48 connector; §5.2 explains how board and cable shift them and leaves
the values to measurement.

After releasing nStrobe, the FX2 must wait about T_rise_0 + T_send
(≈ 830 + 200 ns, round up to ~1.1 µs) before sampling Busy, because of the
driver board's slow rising edge into the LT48's 1 kΩ + 180 pF. This is an
electrical requirement of the driver board, so I'd put one paragraph in the
hardware description §5 (a new "5.2 Timing through the Driver Board"), and
the instruction-cycle detail in the extension source.

### 2.10 [GAP] Assertion counter persistence
**Decided 2026-11-25:** configuration values persist in the FX2's
environment (across operations, packets and aborts) until changed or reset
by entering the mode; the assertion counter is one of them. Written into
shim spec §4.2 and §4.4.

State in §4.2 that **AssertionCheckCounter persists across operations and
USB packets** (only ChangeOperatingMode entry and AssertionCheckPeriod reset
it). Long vectors are split into many 255-strobe operations, so the shim
depends on it.

### 2.11 [GAP] The shim side is not specified
**Done 2026-11-25:** new shim spec section 5 (TENTATIVE): layers, shim and
normal-DLL modes, NUL handles, no OVERLAPPED, open items.

The shim spec describes the USB protocol well, but not the DLL itself: how
it is injected, which calls it intercepts (CreateFileA on `\\.\WINDRVR`,
DeviceIoControl, CloseHandle, process-wide so the device-library DLLs are
covered too), what it does at open/close (discovery, load check,
ChangeOperatingMode on/off), and how it maps errors back to WinDriver
results. Not urgent for the firmware work; worth a section stub so it isn't
forgotten.

### 2.12 [FIX] `usb2lpt-findings.md` is out of date in places
- Header: "Not yet confirmed on hardware unless noted" — most of it now is.
- "Rules for calling OutIn" rule 2 ("ask for exactly as many IN bytes as
  the packet produces") contradicts the adopted 512-byte read rule.
- "~6 µs each" vs the later fit of ~5.4 µs + 26 µs per packet.
**Done 2026-11-24.**

---

## 3. Implementation notes in the specs

These passages describe how we found something out, how to code it, or
test results. The requirement in each can stay in the spec as one or two
sentences; the rest would move. Proposed homes:

- **`docs/notes/usb2lpt-findings.md`** (exists): facts about the stock
  driver and firmware, measurements, test results.
- **`docs/notes/extension-notes.md`** (new): how the FX2 extension should be
  written (cycle counts, timers, register tricks, things to watch).
- **Source comments**: details that only matter at one place in the code.

| Where | Passage | Keep in spec | Move to |
|---|---|---|---|
| Shim §2 | The documented LPT1..9 loop, the property-page `CM_Get_Device_ID` code, the `Devguid.h` / `Cfgmgr32.h` fragments (before "USB2LT48 method (adopted…)") | Nothing; superseded by the adopted method | findings ("how the USB2LPT tools open the device") or delete |
| Shim §2 | Discovery: "implemented in tools/usb2lpt_probe", the LPT3-vs-LPT1 anecdote, "Confirmed on the development adapter: REV_4621" | The 5 steps and the error-message requirement | findings |
| Shim §2 | FAT-date sample code from [3] | One sentence: date at 0x0006 is a FAT date | findings, or the probe's source |
| Shim §2 | "Addresses from 0x000B upward are interrupt vectors…" | — | extension-notes |
| Shim §2 | OutIn paragraph (wrong, see 1/4.2) | Rewrite as short rules: one call = one packet; OUT-only and IN-only calls allowed; read buffer = one max packet | — |
| Shim §2 | OVERLAPPED depth/throughput table, the 26 µs + 5.4 µs fit, "pack full, 2–4 in flight" | "OVERLAPPED supported; replies in submission order" | findings (already there) |
| Shim §2 | No cancel routine, AbortPipe bugs, the stuck-request test narrative, "handle close hangs" | Rule: finish outstanding reads with AbortPipe(1) and a 4-byte dummy output buffer; never pass a pipe index other than 0/1 | findings (narrative) + comment on the shim's AbortPipe wrapper |
| Shim §2 | Decoupled reads: "Test result: a pool of 4 reads…" | The design (OUT-only writes, posted reads, match by Seq) and the read-buffer rules | findings (test result) |
| Shim §3.1 table | "(measured; the USB2LPT source comments say 1us or 4us)" | "~1.33 µs per pass" | findings |
| Shim §4.4.1 | Step 3 "CTL0..2 and PA0/1/3 are wired to the same pins…"; step 5 "both were found set on the development adapter" | The steps themselves | extension-notes / source comments |
| Shim §4.4.1 | Forbidden-opcode table reasons | Keep — the shim must obey them, and the reasons are one line each | — |
| HW §4 fn 3 | Why port A (speed, GPIF useless) | "DECIDED: PA0/1/3; never drive together with CTL0..2; ChangeOperatingMode does the hand-over" | extension-notes |
| HW §5.1 | Power-up sequence | Keep (electrical requirement); shim §4.4.1 already points here | — |

New `extension-notes.md` would also collect from round 1 and the findings:
Busy-sampling delay in cycles, use a hardware timer not loop counting
(20h measured 16 cycles/pass), set bits with `setb/clr IOA.n`, backpatch the
reply PacketLength in the EP6 buffer, long Busy waits starve the main loop
(EP0, SOF/LEDs, suspend) and a later `usr36` state machine, LEDs glow under
stock firmware (`setb Led`), hook contract (A = opcode, XAutoDat1/2,
decrement ep2lh:ep2ll per argument byte, C = 0 continue / 1 discard, bank 0
belongs to the firmware).

Your own text I would not move: the parallel spec, the driver spec (its
notes on the poll-loop timing and the relay bug are behaviour of the
original system, which is what that spec documents), footnotes 1 and 2 and
the FIXME lines.

---

## 4. Decisions needed

1. ~~Part 3: move the passages~~ **done 2026-11-24**: shim spec §2/§3/§4.4.1
   and hardware description footnote 3 trimmed; evidence moved to
   `usb2lpt-findings.md`, programming notes to the new `extension-notes.md`.
2. ~~2.1~~ decided: sequence numbers in configuration operations; stock
   operations may stay mixed in.
3. 2.2: rest of the packet dropped after a discarded operation; config
   errors toggle the expected a?
4. 2.3: BAD_PACKING for > 254 reply bytes, or limit StrobeCount?
5. 2.5: only 31h accepted outside USB2LT48_MODE?
6. ~~2.6: timeout units~~ decided: original units, FX2 scales (BUSY_TIMEOUT_SCALE, T.B.D.).
7. Round-1 questions 7 (status bits 2..0) and 8 (TT 12/2E without OutBytes).

## Later decisions

- **RECOVERY_RESYNC weight (2026-11-25):** heavy resync, i.e. the full
  re-initialization, but a powered Driver Board is not power-cycled. Shim
  spec §4.4.1 corner cases.
- **Hardware IDs (2026-11-25):** step 3 of discovery compares whole hardware-ID
  strings against tables (accepted, user extras via USB2LT48_ACCEPT_HWID,
  known other chips); nothing is parsed. Confirmed on the development
  adapter: `USB\VID_16C0&PID_06B3&REV_4621&MI_00` and
  `USB\VID_16C0&PID_06B3&MI_00`. Closes the MI_00 part of 2.7.
- **Hand-over (2026-11-25):** entry step 2 sets idle levels in both the GPIF
  idle state and IOA; steps 3 (entry and exit) swap in consecutive
  instructions; exit restores port D only after the CTL outputs drive again.
  Closes 2.7. **All round-2 items are now resolved.**
