# FX2 extension: implementation notes

How the USB2LT48 firmware extension should be written. These are notes
for the programmer, not specification: the behaviour is defined in the
shim spec (§4) and the hardware description. Collected from the round-1
and round-2 reviews and from `usb2lpt-findings.md`.

## Memory layout and loading

- Code goes in XRAM from 2800h (v0.15; before, 0039h–0FFFh). The stock
  firmware uses 0000h–0007h, 002Fh–0036h and 1000h–1DE4h (code, then its
  8-byte EP0 reply buffer); 2800h leaves a gap of about 2.5 KB above it
  and is a 2 KB page boundary. ACALL/AJMP reach only within their 2 KB
  page, so the code must stay below 3000h or use long calls across the
  page; the assembler checks it. RAM ends at 3FFFh. Code and XDATA share
  the FX2's RAM, so vendor request A3h (IOCTL_VLPT_XramWrite) loads code
  at run time. Nothing is flashed.
- The vector area stays free (owner, 2026-11-29): only the version block,
  the hooks and the opcode hook's LJMP go there, all in the unused tails
  of vector slots, never on an interrupt entry point (0003h, 000Bh, ...,
  0063h on the FX2).
- Version WORD at 0008h, check byte at 000Ah (shim spec §2).
- The opcode hook at 002Fh has 2 bytes (0031h is the stock EP0 hook), so
  it is an AJMP to an LJMP at 0026h–0028h (tail of the UART0 slot). The
  main-loop hook at 0036h is an LJMP (0037h–0038h are unused). Two jumps
  on the way in cost 4 cycles more per opcode than the old single AJMP.
- 0008h–002Dh is not initialised by the stock firmware (random at
  power-up; changes slightly across power cycles), hence the check byte.
- Load order: code, then version and check byte, the LJMP at 0026h, the
  main-loop hook, then patch 002Fh last. Until 002Fh is patched, the stock stub
  `D3 22` (SETB C; RET) discards opcodes >= 21h.

## Hook contract (stock firmware, `usr2f` at 002Fh)

- Called for every opcode >= 21h, bulk and HID paths. A = opcode.
- Read arguments with `XAutoDat1` (auto-increment pointer, MPAGE:R0
  as set up by the firmware); decrement `ep2lh:ep2ll` for every extra
  argument byte consumed.
- Write reply bytes to `XAutoDat2` (EP6 buffer). The firmware commits the
  IN packet at the end of the OUT packet.
- Return C = 0 to continue with the next opcode, C = 1 to discard the rest
  of the packet.
- Register bank 0 belongs to the firmware. 08h–1Fh (banks 1–3) are free.
  So is 60h–7Fh: the stock variables end at 5Fh (`I2C_PMask`), its stack
  starts at 80h (SP = 7Fh at reset) and its EP1 HID buffer is C0h–FFh
  (indirect). 20h–29h are stock variables; 2Ah–2Dh look unused but stay
  untouched.
- No operation may straddle a USB packet: the firmware gives the hook one
  packet at a time.
- Other hooks: `usr31` at 0031h (unknown EP0 requests), `usr36` at 0036h
  (every main-loop pass, stub `RET`).

## Reply headers

- The reply header (ReturnCode, SequenceNumber, PacketLength, StrobeCount)
  is written before the InBytes, but PacketLength and StrobeCount are only
  known at the end (an abort can cut the operation short). Keep the
  header's address in the EP6 buffer and backpatch it, rather than
  buffering InBytes elsewhere.
- Check the reply-size limits before running an operation (per operation:
  254 InBytes; per USB packet: one IN packet). See review 2, item 2.3.
- The space left in the reply packet is the max packet size (512 at high
  speed, 64 at full speed; USBCS.HSM) less autopointer 2's distance from
  EP6FIFOBUF. The stock HID SetReport path also calls the hook, but its
  reply goes into `AnswerBuf`, 8 bytes inside the stock image: v0.3 gives
  data transfers no room there (BAD_PACKING). Several configuration
  replies in one HID report can still overrun those 8 bytes; the shim
  never uses HID.
- The bytes left in the packet come from the stock count ep2lh:ep2ll
  ("double djnz" form, still including the opcode): count =
  (ep2lh - 1) * 256 + ep2ll, with ep2ll = 0 meaning 256.

## Pins

- In USB2LT48_MODE: nStrobe = PA0, nReset = PA1, nCommand = PA2,
  BackMux = PA3, data = port B, Busy = PD7, BackData = PD3..PD6.
- BackMux, measured on the LT48: pin 17 high selects bits 3..0, low
  selects bits 7..4 (`usb2lpt-findings.md`). v0.5 reads the low nibble
  with BackMux at its idle high level, then the high one, and leaves it
  high.
- Reading IOx returns the pins, and so do read-modify-write instructions
  (`setb`, `clr`, `cpl`, `anl`, `orl`, `mov bit,C` on IOx): unlike the
  8051, the FX2 writes the PIN level of every input of the port back into
  its latch (measured 2026-11-30, `usb2lpt-findings.md`, "The adapter's
  LEDs"). An input pin's latch therefore cannot hold a level: set a pin's
  latch bit explicitly (`setb`/`clr` of that bit, or `anl`/`orl` with it
  in the mask) in the instruction right before making it an output. An
  output reads its own driven level, so it keeps its latch, as long as
  the pin is not pulled across the input threshold. A snapshot of the
  stock port state taken with `mov` holds pin levels for input pins;
  restoring it changes only latches of inputs, which has no effect.
- Use `setb`/`clr IOA.n`: one 2-cycle bit instruction per edge. The stock
  firmware drives these lines from GPIF CTL0–2 via `GPIFIDLECTL` (a MOVX
  with A loaded, about twice as slow, and no single-pin changes without a
  shadow copy). Port A was chosen for speed; the GPIF state machine is no
  use either, since reading a byte from the LT48 is too complex for it.
- CTL0–2 and PA0/1/3 share the DB25 pins. Entry: GPIFIDLECTL = 00h (CTL
  output enables off) first, then OEA |= 0Bh. Exit: OEA &= ~0Bh first, then
  restore GpifIdleCtl. Set the idle (high) levels in both places before the
  hand-over so the pins don't glitch.
- Open-collector emulation (feature register bits OCData, OCControl; 05h on
  the development adapter) works by toggling output enables: a '1' bit
  floats. In USB2LT48_MODE drive OEB = FFh and the control-line enables
  directly, push-pull. Never write the feature register: every change is
  burned into the boot EEPROM (`SaveFeature`, ~5 ms) and changing DirectIo
  also flips IOD.7.
- LEDs: PA4/PA5, active low, supplied from 5 V. Off = input (OEA bit
  cleared), never output high (3.3 V leaves ~1.7 V across the LED). The
  stock firmware does drive them high (`setb Led`), so they may glow faintly
  under stock firmware.
- LEDs in the pin mode (v0.20): the stock firmware only writes IOA.4/IOA.5
  levels (seven bit instructions, `usb2lpt_stock.inc`), so with the pins
  made inputs it went on blinking into nothing and the LEDs stayed dark.
  `leds_take` gives those instructions the bit operands of LED_SHADOW and
  LED2_SHADOW (2Fh.0/.1, a bit-addressable byte the stock firmware does not
  use), holds IOA.4/5 at 0 and lets `show_leds` (main-loop hook) set
  OEA.4/5 = NOT shadow: open drain, never high. Changing the operands is
  what the stock firmware does itself for revision-2 boards (`PatchCode`),
  and the EEPROM comparison already skips them. Taken only when all seven
  opcodes and operands are the known ones (or already the shadow ones,
  after a reload in the mode); `leds_give` restores them when the pins go
  back. During a transfer the main loop does not run, so the LEDs hold.
  The routines are in the second code page (the first was full); a
  main-loop pass costs 18 cycles more. `show_leds` clears the IOA.4/5
  latches every time, right before setting the enables: the first v0.20
  cleared them only once, and the next `orl IOA` (idle levels) wrote the
  high pin level of the off LED back into its latch, so PA4 drove high.
  For the same reason `leds_give` writes both LED levels with one plain
  `mov IOA, A` (two bit writes would each reset the other input's latch),
  and with the LEDs not taken restores them from `saved_ioa`. The
  emulator now models read-modify-write as reading the pins; it reports
  the first v0.20 as "an LED pin drives high".
- Stock opcode 11h (IN status) forces bits 2..0 to 1 unless DirectIo is
  set, so the extension reads port D itself for the driver-board detect.

## Timing

- CPU: 48 MHz core clock (CPUCS = 10h), about 12 MIPS.
- Use a hardware timer for timing, not instruction counting. Stock opcode
  20h measured at ~1.33 µs per loop pass (16 cycles), not the 12 the source
  comment assumes.
- After releasing nStrobe, wait about T_rise + T_send (≈ 830 + 200 ns,
  use ~1.1 µs) before the first Busy sample: the driver board's open
  collector into the LT48's 1 kΩ + 180 pF rises slowly, so an early sample
  can still see the previous "not busy". Use a fixed delay, not "wait for
  Busy high": Busy can be very short.
- Per byte: write port B, strobe low ≥ T_strobe (500 ns + fall time),
  release, wait ~1.1 µs, poll Busy, then read the nibbles (switch BackMux,
  wait T_mux / T_back). Roughly 3–5 µs per byte, close to T_fpga (4.5 µs).
- Driver board detect: PD0 sees nStrobe through 100 kΩ; allow ≥ 10 µs
  before sampling, and test both levels several times (a floating PD0 can
  read right once by chance).
- Driver board power: PD1 charges 1.3 µF; wait ≥ 2 ms (hardware
  description §5.1).
- BusyDurationTimeout: count × BUSY_TIMEOUT_SCALE (T.B.D., 2 or 4) real
  microseconds, from a hardware timer.

### Busy wait and Timer 0 (v0.4)

- The stock firmware never uses the 8051 timers, and CKCON = 0 (stock
  init), so Timer 0 in mode 1 counts at CLKOUT/12 = 4 MHz. The extension
  starts it on entering USB2LT48_MODE and stops it on leaving. Its
  interrupt stays off.
- Only TH0 is read: one step = 64 µs, wraps after 16.4 ms. A wait counts
  TH0 steps since its last poll, so it can last any time as long as polls
  are less than 16 ms apart. Counting in steps keeps the poll loop at 8
  cycles; a precise µs count is not needed for a timeout.
- Timeout steps = count / 16 + 1 (scale 4), computed once when the value
  is set. The wait times out after more than that many steps: at least
  count × 4 µs, at most 128 µs more. The timeout runs from the start of
  each Busy wait, not from the strobe; for a real LT48 the difference is
  the strobe and settling time.
- Measured on the adapter: a 25000-count timeout took 100 ms and 5 × 60 ms
  simulated Busy took 300 ms by the PC's clock, so the timer clock and
  the scale are as intended.
- For the pin loop: test the Busy pin first and only start the step
  counting if Busy is still high, so a byte that is ready at once costs no
  timer work.
- Loopback with v0.4 is slower per strobe (every read opportunity now
  calls the Busy wait): about 10.6 µs per strobe instead of 7.7.

### The byte loop on the pins (v0.5)

- One loop for loopback and the pins (`execute_operation`), with a branch
  per strobe, per Busy wait and per byte read. Simple, but about 20 µs per
  strobe with a fast LT48 (measured 19 µs with Echo Many Bytes): calls,
  mode tests and one routine per read opportunity. The LT48's own limit
  is T_fpga = 4.5 µs. To get close: one tight loop per Receive Schedule,
  without the calls and with only the nibbles that are asked for.
- With this much overhead the delays STROBE_LOW, BUSY_SAMPLE and BACK_MUX
  are currently not the limit: the emulator shows the same timing at the
  LT48 with all three set to 1. They matter again once the loop is fast.
- nCommand is set with the data before each strobe. The Driver Board's
  latch holds it while Busy is high, so T_chold needs no extra wait.
- USB suspend: the stock `HandleUsbSleep` sets OEA, OEB and OED to 0 and
  restores them on wake (pops OED, OEB, OEA). PD1 floating does not switch
  the Driver Board off (its capacitors hold it for the microseconds
  measured), but the floating control lines strobed the LT48 (findings,
  "The phantom strobe of a USB suspend"). Since v0.29 `suspend_watch` in
  the main-loop hook switches the board off first: the hook runs before
  the stock main loop reads USBIRQ, so it sees SUSP set before the stock
  firmware acts on it, and it reads USBIRQ without clearing it. SUSP alone
  is not enough: it can be set between the hook's read and the stock
  firmware's read later in the same pass, and on the adapter that let 1
  handover in 3..6 through. The SOF gap (USBFRAMEL unchanged for 2.5 ms,
  0.5 ms before SUSP) is what catches it, and it needs USBCS.NOSYNSOF:
  with NOSYNSOF clear the FX2 makes up the missing SOFs, frame numbers
  included, and the gap never shows (on the adapter: no switch-off by the
  gap in any handover until NOSYNSOF was set; then every one). The stock
  firmware writes USBCS only at start-up, so `suspend_watch` sets it on
  every pass (a USB reset might clear it) and `release_pins` clears it.
  The time since the last pass is added up from TH0 on every pass
  (`sof_idle`, saturating), so TH0's wrap every 16.4 ms does not matter.
  Not covered: a data operation that runs over the start of a suspend
  ends inside the stock main loop, which reads USBIRQ before the hook
  runs again. Not seen so far; closing it would mean calling
  `suspend_watch` at the end of every data operation (FIXME, owner to
  decide).

### The byte loop on the pins (v0.7): the critical path

The path that sets the transfer rate runs from Busy going low to the next
nStrobe rising edge. At 83 ns per FX2 cycle every instruction counts
(about 0.17 µs). `firmware/test/measure_turnaround.py` measures it in the
emulator per schedule.

- One tight loop per "mid" action (wait, read, ArrayTest) in
  `strobes_on_pins`; loopback keeps the general loop.
- Everything that is not needed before the strobe is done right after
  the release, in the 13 cycles (T_rise + T_send) the FX2 has to wait
  before sampling Busy anyway: storing the byte just read, counting the
  strobe, fetching the next byte, setting data (after T_hold) and nCommand
  (Busy is high by then, so the Driver Board's latch holds the old level).
- Busy is polled 3 times per round (4 cycles apart, 7 across the round's
  djnz); after 8 rounds (10 µs) the timed wait with its Driver Board checks
  takes over, so BusyDurationTimeout starts up to 10 µs late.
- Busy low: nStrobe goes low at once and, for a read, the nibbles are
  read while it is low; the release follows the second nibble. The nibbles
  are put together after the release.
- ArrayTest: a due test must be decided before nStrobe goes low (a failed
  test ends the operation without another strobe), so it cannot overlap
  the strobe.
- The delays (strobe low, T_back, T_mux) are about twice the LT48's
  minimum each until measured on a scope; they are now most of what is
  left on the path.

Emulator, LT48 busy 4.5 µs per byte, Busy low to release / period per
strobe:

| Schedule | v0.6 | v0.7 |
|---|---|---|
| wait only | 9.2 / 14.6 µs | 1.7 / 7.2 µs |
| read (both nibbles) | 15.2 / 20.7 µs | 3.7 / 9.2 µs |
| ArrayTest, test every byte | 17.1 / 22.5 µs | 6.4 / 11.8 µs |

The period includes T_rise + T_send/2 + 4.5 µs at the LT48. On the real
LT48 Echo Many Bytes through the DLL (500 strobes, USB round trips
included) went from 9.5 ms to 5.1 ms.

### The byte goes out while nStrobe is low (v0.9)

On a 10 m cable a data line falling next to nStrobe pulled it down by up
to 2.4 V while it rose slowly through the LT48's pull-up after a release
(`docs/notes/usb2lpt-findings.md`, "Crosstalk in the 10 m cable"); v0.7
put the next byte out in exactly that window, 2.7..2.95 µs after the
release. Since v0.9 the work after the release only fetches the next
byte into R3; the byte and its nCommand level go out right after
`clr PIN_NSTROBE`, while the 74LVC07A holds nStrobe at ground and
crosstalk cannot move it.

- Free on the critical path: nStrobe still falls first, and the 6 cycles
  (`DATA_OUT_CYCLES`) come out of the strobe-low wait (`STROBE_LOW_WAIT`)
  and, in the read loop, out of T_back (`BACK_DATA_WAIT`). The same 6
  cycles are spent after the release (`SEND_WAIT`), so the first Busy
  sample stays 25 cycles after the release. `measure_delays.py` and
  `measure_turnaround.py` give exactly the v0.8 figures.
- Setup: the byte is out about 0.5 µs before the release (T_setup
  100 ns). Hold: it changes a whole Busy cycle after the previous rising
  edge. nCommand changes after Busy fell (T_chold), and the Driver
  Board's latch passes it on.
- The cost was on long cables: a data line going high started rising
  only at the strobe and had the strobe-low time plus nStrobe's rise to
  the LT48's threshold to reach a valid high (about 2.5 µs at 10 m, where
  D0 needed 2.5 µs). v0.10 gives those lines a head start (below).
- The timing sweep's `SET_STROBE_LOW` and `SET_BACK_DATA` keep their
  meaning (the cycles from the strobe's start to the release or to the
  first nibble); values below 6 now all give the shortest pulse.
- The emulator records data and nCommand changes while nStrobe is
  released and powered (`sim_hw.released_changes`); `test_extension.py`
  checks that the wait, read and ArrayTest loops make none (v0.8 made
  one per byte).
- Still after a release: the first OutByte not sent pre-conditions the
  data lines after the last strobe of an operation (protocol spec 4.5).

### Head start for the data lines going high (v0.10)

Only falling data edges (driven by the 74LVC07A) couple strongly into
the pulled-up neighbours; rising edges are slow and barely do. So after
each release, once the next byte is fetched, the loops write
`old byte OR new byte` to port B (`mov A,R3 / orl A,IOB / mov IOB,A`,
`HEAD_START_CYCLES` 5): the bits that go high are released at once and
rise during the LT48's busy time; the bits that go low still wait for
the strobe. The first strobe of an operation does the same just before
nStrobe goes low.

- Hold: the write comes 25 cycles after the release less the poll set-up,
  about 2 µs; Busy (which latches the data in the LT48) rose 0.25 µs after
  the release at 0 m, 2.0 µs at 10 m. A rising line still near 0 V when
  Busy rises reads as the old 0.
- Free: `SEND_WAIT` is 5 cycles shorter, so the first Busy sample stays at
  25 cycles; the loops' turnaround and periods are as in v0.9; an
  operation starts 5 cycles (0.4 µs) later.
- The emulator records the bits released while nStrobe is high
  (`sim_hw.early_rises`); `test_extension.py` checks the head start and
  that no data bit falls while nStrobe is released.

### The ArrayTest loop: count and test cheaply (v0.21)

All work after a release must fit into the LT48's Busy time, or the first
Busy sample comes late. FPGA bytes are busy only about 4.8 µs, Echo Many
bytes about 2 µs. A cycle trace (`measure_turnaround.py`, Busy 4.8 µs)
of v0.20 with a test on every byte: 6.75 µs of work after the release, of
which about 3 µs was the count (a call into `count_array_test_strobe`,
then a 16-bit compare with the period), and the test assembled the byte
(rotate, swap, mask, fill) before deciding.

- Count (until v0.27, see below): `test_loop_setup` turns AssertionCheckCounter into `test_count` =
  counter − period; each strobe is one `inc` and a zero test (a 16-bit
  carry only every 256 strobes); at 0 the test is due and `test_count`
  starts again from `minus_period`. `test_counter_back` gives the counter
  back on every exit (last strobe, failed test, timeout). The counter is
  below the period on entry: the "over" opportunity of ArrayTest has
  already reset it.
- Test: each nibble is tested as read from port D, ORed with a mask in the
  BackData layout (bit j of a nibble on PD(j+3); 1s for ignored bits, for
  a nibble not read and on the other port D bits): pass if
  `(lo | mask_lo) & (hi | mask_hi)` is FFh. Only a failed byte is put
  together. T_back and the BackMux wait are the same cycles as before.
- Emulator, Busy 4.8 µs: test every byte 11.08 → 9.67 µs per strobe
  (turnaround 5.35 → 3.94 µs); test every 8th byte 7.42 → 7.25 µs, the
  same as the plain wait loop.
- What remains over the read loop (about 1.1 µs) is the order a test
  needs: T_back, both nibbles and the decision before nStrobe goes low;
  the read loop reads while nStrobe is low.
- `test_extension.py` covers ignore bits in either nibble, the nibble
  options, the errant byte, a period above 256 and a timeout; the same
  checks pass on v0.20.

### Pin timing in FX2 cycles (test plan 7.4)

What the LT48 and the cable need, in FX2 cycles (4 clocks at 48 MHz,
83.3 ns) between the moments the FX2 changes or samples its pins.
**Margin rule (owner, 2026-12-01): 150 % of the average analog reading
on the owner's unit, then rounded up to whole cycles** (too many variables
to account for one by one). For a guaranteed minimum (T_persist) the
reading is divided by 1.5 instead. Where only a tested value exists (the
strobe width and the setup: nothing narrower than the FX2's 2 cycles
could be tried), 150 % of that value. One LT48, firmware 2.20 (findings,
"Timing characterisation at 0 m, and per metre of cable"); 2 m, the
longest cable supported, by a straight line through the two lengths.

| From -> to | Reading 0 m / 1.8 m | Boundary found (no margin) 0 m / 1.8 m | With margin 0 m / 1.8 m / 2 m | Shipped v0.21 |
|---|---|---|---|---|
| nStrobe low -> released (strobe width) | 2 cycles tested | 2 works / 2 works | **3 / 3 / 3** | 8 |
| data change -> nStrobe released (setup) | 2 cycles tested | 2 works / 2 works | **3 / 3 / 3** | byte out while nStrobe is low |
| nStrobe released -> next data change (hold) | Busy rises 256 / 555 ns after | 3 / 7 (2 / 6 fail) | **5 / 10 / 11** | next strobe; rising bits about 3 us |
| nStrobe released -> first Busy sample | the same | | **5 / 10 / 11** | 25 |
| Busy seen low -> bits 3..0 valid | data 94..99 ns before Busy | 0: the same read of port D | **0 / 0 / 0** | 12 |
| BackMux low -> read bits 7..4 | 18 / 42 ns | | **1 / 1 / 1** | 9 |
| BackMux released -> the LT48 on bits 3..0 again | about 85 / 150 ns | | **2 / 3 / 3** | released before the next strobe |
| nReset low -> first strobe that counts | trigger at rest after 47 ms | strobes lost to 33..41 ms | **71 ms** | 74 ms since v0.22 (66 ms before); a lost NOP is retried (covers about 148 ms) |

The hold, the latch point and the first Busy sample grow by about 2.5
cycles per metre before the margin. Not measured: nCommand's setup and
hold (taken as the data lines', behind the Driver Board's latch).

### The byte loops per kind of read (v0.23)

`strobes_on_pins` (first page) only jumps to `pins_first_strobe` in the
second page, where the loops are (owner's design, 2026-12-01):

- **nCommand out of the loops.** The first strobe of an operation (often
  the only command byte) is made in `pins_first_strobe` with its own
  nCommand level; a hold time after its release nCommand is set once to
  the level for the rest (it only stays or rises: "cc"), then the loop
  for the mid action runs with nCommand fixed.
- **One loop per kind of read:** `send` (mid wait), `low` (bits 3..0 or
  none), `high` (bits 7..4), `both`, and `test` (ArrayTest: a due test
  decides before the strobe; the strobes in between as in `send`).
- **Bits 3..0 with the Busy sample:** the read loops poll with
  `mov A,IOD` / `jnb ACC.7`, so the read that sees Busy low holds bits
  3..0 (T_back 0, parallel spec 5.1). Bits 7..4: BackMux low while
  nStrobe is low, one read; BackMux high again after the release.
- **Inline fetch and store:** R0 stays on XAUTODAT1, R1 on XAUTODAT2;
  `take_out_bytes` takes the OutBytes off the packet count once, before
  the loop. No calls in the loops but `wait_on_pins` after the fast poll.
- **Pin timing** from the FX2-cycle table above (150 %, 2 m): the pads
  (`LOOP_SETUP_PAD` and so on) add only what the instructions around them
  do not give; the emulator's LT48 model now checks those limits from the
  FX2's own pin changes and counts `mov A,IOD` as a Busy sample.
  `measure_delays.py`: strobe 5, Busy low to bits 3..0 0, BackMux low to
  bits 7..4 2, release to the first Busy sample 18 cycles.
- The setup/hold sweep variants of 7.4 were in the v0.22 wait loop and
  are gone; assembling with them stops with an error.

Emulator periods per strobe (`measure_turnaround.py`), v0.22 -> v0.23:

| Loop | Busy 2.0 us | Busy 4.8 us |
|---|---|---|
| wait | 4.75 -> 3.67 us | 7.25 -> 6.50 us |
| read, bits 3..0 | 8.56 -> 4.09 | 8.58 -> 6.59 |
| read, both nibbles | 8.56 -> 4.34 | 8.58 -> 7.34 |
| test every byte | 9.00 -> 6.43 | 9.67 -> 8.17 |
| test every 8th | 5.78 -> 3.95 | 7.25 -> 6.68 |

The turnaround includes the poll's latency (a jnb samples, then takes its
4 cycles to branch).

**v0.24, ArrayTest at short Busy times.** A cycle trace at Busy 2 us
showed the work after the release ending 3.75 us after it (count, fetch,
head start, the due check and the reload), 1.2 us after Busy had fallen.
Now: AssertionCheckPeriod 1 runs `loop_every`, which counts nothing and
sets check_counter only on the way out (1 after the last strobe, then
tested by "last"; 0 after a failed test or a timeout); other periods
leave "due" in C while counting, which the fetch and the head start keep;
the test masks bits 3..0 from the poll's read while BackMux settles (17
cycles from Busy seen low to the decision, was 19); `append_errant` puts
a failed byte together for both. Test every byte: Busy 2.0 us 6.43 ->
5.44 us, Busy 4.8 us 8.17 -> 7.92 us per strobe; the work after the
release now ends 1.67 us after it.

### The ArrayTest reply byte (v0.26)

Every executed ArrayTest returns one byte (shim spec 4.2): the byte of its
last test as received, or 00h. Kept in `array_test_byte`, which
`data_transfer_done` appends for every ArrayTest (an operation rejected
before it starts goes through `data_error_reply` and has none). The generic
test (`read_opportunity`, loopback and the "over" and "last" opportunities
on the pins) stores the assembled byte. In `loop_test` / `loop_every` the
port D read with bits 3..0 (the Busy sample) stays in R7, and the read with
bits 7..4 is stored in `array_test_byte` after the release (2 cycles); on
every way out of the loops `test_byte_back` puts the two together (R7 bit 7
is Busy, 0 in a test's sample; FFh, set by `test_loop_setup`, means no test
yet). A failed test keeps them the same way (`keep_errant`), so the errant
byte is now the one actually tested, from the Busy sample, instead of bits
3..0 read again after BackMux went high (`append_errant`).

Cost (emulator, `measure_turnaround.py`): one cycle before the strobe
(`mov R7, A`) and two after the release, per tested byte. Test every byte at
Busy 2.0 us 5.44 -> 5.69 us per strobe (the work after the release is
past Busy there); averaged over Busy 3.0..5.6 us the turnaround is 0.05 us
longer; period 8 unchanged within the poll's jitter. `array_test_byte` is at 7Eh
(only 7Fh is left above 60h); 1Fh, the last byte below 20h, stays free.

### SequenceNumbers and one ArrayTest count (v0.27)

- `expected_seq` is compared after the opcode "a" bit, in `configuration` and
  `data_transfer`, and set to 0 by `finish_operation` on every error. A
  request accepted outside the mode sets it as well, so the numbers carry
  on from the request that enters the mode. ChangeOperatingMode with
  RECOVERY_RESYNC skips the comparison whatever its a bit.
- The ArrayTest count is kept as `strobes_left` = period - counter, as a
  djnz count (low = LOW(n), high = HIGH(n - 1) + 1; both 0 = due), from the
  moment AssertionCheckPeriod or AssertionCheckCounter arrives. Every path
  counts with `djnz low, next / djnz high, next`, and restarts from
  `period_reload`. `check_counter`, `test_count`, `minus_period` and
  `test_counter_back` are gone, and `test_loop_setup` only makes the masks.
- Gain (emulator, period 8, 100 strobes): 3.78 -> 3.50 us per strobe at
  Busy 1.0 and 1.5 us, 4.03 -> 4.00 us at 2.0 us. From 3 us on the count
  is hidden in the Busy time, and an operation is about 2 us shorter.

### For the byte-loop optimisation (after test plan 7.4)

To look at when the loops are reworked, once the timings are measured:

- **BackMux (NibbleMux) order** (owner, 2026-12-01): read with BackMux
  high (its resting level) first, then pull it low, which is a fast
  driven edge, and read again; let it relax high only while the LT48 is
  busy. The loops already read in that order, but release BackMux before
  nStrobe: the read loop just before its release (2 cycles of strobe
  low), the test loop right after the second read. Release it after the
  nStrobe release instead; the test loop's failure exit must then release
  it too. The LT48 sees BackMux high at about 1.1..1.3 V, about 0.1 us
  after release (findings, "Timing characterisation at 1.8 m").
- **The first nibble comes with Busy** (owner, 2026-12-01): the CPLD
  loads the back data register and clears Busy in one operation, so
  BackData are valid when Busy falls (parallel spec 5.1, T_back 0; on the
  pins the data is there about 0.1 us before Busy, at 0 m and 1.8 m: both
  are push-pull from the LT48 through the same path). Busy (PD7) and
  BackData 4..1 (PD6..PD3) are on one port: the poll's own read of port D
  that sees Busy low already holds bits 3..0 (BackMux rests high). Poll
  with `mov A,IOD` and keep A instead of `jnb PIN_BUSY`; the T_back wait
  and the first nibble read go away, only BackMux low, T_mux and the
  second read remain.
- The BackMux-low wait, from the measured values (15..44 ns) and a margin
  rule instead of the spec's guess.
- Specialised loops per mid action with the byte fetch and store inlined
  (the work after a release ran past short Busy times).

### Adjustable delays at no cost

Longer cables may need longer delays (test plan §7.2), but the path from
not-busy to the next strobe must stay fast. FX2 cycle counts (1 cycle =
4 clocks = 83.3 ns):

- `mov Rn,#data` and `mov Rn,direct` both take 2 cycles, and
  `djnz Rn,rel` takes 3 cycles per pass.
- So a delay loop whose count is loaded from a RAM variable costs exactly
  the same as one with a fixed count. Every delay longer than a few NOPs
  is a loop anyway (~1.1 µs = 13 cycles), so making it adjustable is free.
- Only very short delays written as NOPs would get slower, because the
  shortest loop is 5 cycles (417 ns).
- Alternative with zero cost even there: code runs from XRAM, so the
  extension can patch the `#data` operand of each `mov Rn,#data` when the
  delays are configured (self-modifying code). Probably not needed.

Decision: write the delays parametric from the start, with defaults for
no cable, and find the real values by experiment (margin test, test plan
§7.2).

### Exact cycle counts: DELAY_CYCLES

The three pin delays are now cycle counts, `STROBE_LOW_CYCLES`,
`BACK_DATA_CYCLES` and `BACK_MUX_CYCLES`, spent by the macro
`DELAY_CYCLES n`: up to 4 cycles as NOPs, from 5 cycles `mov R1,#k` +
`djnz R1,$` + 0..2 NOPs, so every n from 0 is exact. The defaults (8, 11,
8) give the same code as the old loop counts (2, 3, 2), byte for byte.

For the margin test the assembler sets them from the command line:
`ASEMW ... /DEFINE:SET_STROBE_LOW:4`. (ASEM-51 cannot test with IFNDEF a
symbol the source itself defines: it is defined by pass 2, so the result
differs between the passes. Hence the separate `SET_...` names.)

At the FX2's pins (emulator, `firmware/test/measure_delays.py`) each
delay adds a fixed number of cycles of surrounding code: strobe low =
STROBE_LOW_CYCLES + 2; the Busy sample that saw Busy low to the first
nibble read = BACK_DATA_CYCLES + 6 in the read loop (at least 12 since
v0.9) and BACK_DATA_CYCLES + 4 for a due ArrayTest; BackMux low to the
second nibble read = BACK_MUX_CYCLES + 6. Shipped since v0.11: 10, 12
(10 for ArrayTest) and 9 cycles; before, 10, 17 (15) and 14.

A run-time setting would need a variable-length delay on the critical
path (a jump into a NOP ladder costs ~6 cycles even at zero), so a
measured value for a cable is better built in, or chosen by the shim from
a few prebuilt values (T.B.D. once cables have been measured).

## Abort bit check

Compare each USB2LT48 opcode's a bit (bit 3) with the expected a before
dispatching. On a match, go straight on: RECOVERY_RESYNC needs no test in
the main path, because a request that already matches is simply executed.
Only on the mismatch path, which has to step over the operation anyway
(configuration: 3 more bytes; data transfer: PacketLength more bytes),
check whether it is ChangeOperatingMode (opcode bits 2..0 = 001) with
RECOVERY_RESYNC (bit 3 of the parameter's low byte). If so, copy its a bit
to the expected a and execute it normally; otherwise discard it. This
keeps the exception handling out of the main-line code.

## Driver board and LT48 monitoring

Shim spec §4.4.1 ("Monitoring while powered"), hardware description §5.1.

**v0.5 does the check in one go** (`monitor_if_due`): when 1 ms has passed
since the last check it pulls PD0 low for 3 cycles, waits 10 µs, reads
PD0 and PD2. About 12 µs, once a millisecond, called from the main-loop
hook (0036h), before every data transfer on the pins, and on every timer
step while waiting for Busy. Simpler than the state machine below, and
safe for the reason the state machine was meant to give: the check only
runs while nStrobe rests high, and its 10 µs wait lets PD2 (the LT48's
nStrobe through the divider) recover from the last strobe before it is
read. The cost is at most 12 µs added to a Busy wait per millisecond. The
state machine below stays the plan if that ever matters.

The original plan: a small **state machine**, not a subroutine that runs the
whole test and waits inside it. Each call does at most one step and returns
at once, so it can be called from the `usr36` main-loop hook and from inside
the Busy-wait loops without stretching either.

States (one byte of state, plus a timer reading):

1. **WAIT** – nothing to do until the monitoring interval (~1 ms) has passed
   since the last test. Then, if nStrobe is resting high, go to 2.
2. **PULLED** – PD0 is driven low. On the next call: make PD0 an input
   again, note the time, go to 3.
3. **RELEASED** – once the settling delay (a few µs, T.B.D.) has passed,
   read PD0 and PD2 and act on them:
   - PD0 low → driver board gone: PD1 off, signals idle, set the
     "board lost" flag.
   - PD2 low → set the "LT48 unpowered" flag, otherwise clear it.
   Go back to 1.

Rules:
- An operation that starts strobing must first put the machine back to WAIT,
  releasing PD0 if it was in PULLED, so PD0 is never held low while nStrobe
  moves. Simplest: the byte loop calls a one-instruction "monitor reset"
  before its first strobe.
- The data-transfer code only looks at the two flags (one bit test each), so
  the main path stays fast: if "board lost" is set, fail with NO_DRIVER_BOARD;
  if "LT48 unpowered" is set, fail with LT48_UNPOWERED.
- Time comes from a free-running hardware timer, not from counting calls,
  because the call rate differs between the main loop and the Busy wait.

## Code check (CHECK_EXTENSION, v0.8)

ChangeOperatingMode bit 4 makes the extension check its own code before
the request does anything else (shim spec 4.4.1). The CRC is CRC-16 with
the CCITT polynomial 1021h, MSB first, initial value FFFFh, no final XOR,
computed bit by bit (`crc_bytes`: about 130 cycles per byte).

- What is covered: the version block (0008h..000Ah), the hook jumps
  (002Fh..0030h, 0026h..0028h, 0036h..0038h) and the code from 2800h up to and
  including `extension_crc`, the last two bytes of the code. Variables are
  in internal RAM and not covered.
- The assembler can't compute a CRC over its own output, so the build runs
  `tools/add_crc.py` after ASEM: it puts the CRC of everything before
  `extension_crc` there, high byte first. The CRC over everything including
  the stored CRC is then 0000h, which is what the firmware tests: no
  compare against a stored value. `timing_sweep.py` does the same for its
  variants. Nothing may follow `extension_crc` in the code.
- 1.9 KB (v0.8) take 21 ms, emulator and adapter alike.
- On a mismatch only a few instructions run: PD1 off, signals idle, the
  DRIVER_POWER flag cleared, reply EXTENSION_CORRUPT. The leave-mode
  routines are not trusted.
- Limits: damage in the code a ChangeOperatingMode request runs itself
  (the opcode hook, `on_opcode`, the configuration dispatch, the CRC
  routine) can crash or misreport before or during the check; the
  emulator tests therefore flip bits only elsewhere. Everything else (the
  byte loops, the monitoring, the version block, the main-loop hook, the
  stored CRC) is caught for any 1- or 2-bit error and any burst up to 16
  bits.

## Long waits

While the extension waits for Busy (up to ~6.5 s for LABTOOL_OP_4F, longer
with a large timeout), the stock main loop doesn't run: EP0 requests,
SOF/LED handling and suspend are not serviced. Acceptable for v1 as long
as the shim sends no EP0 requests (XramRead etc.) while transfers are in
flight. Later option: a non-blocking state machine driven from the `usr36`
main-loop hook.

## Assembler

ASEM-51 v1.3. Include names are case-sensitive on Linux (lowercase copies
`ezusbfx2.mcu`, `makros.i51`); the MCU include path is given with `-i`.
The stock `USB2LPT2.A51` assembles byte-identical to `USB2LPT2.IIC`.
