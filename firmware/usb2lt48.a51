; usb2lt48.a51 - USB2LT48 firmware extension for the stock USB2LPT FX2 firmware
;
; This module is loaded at run time into the free RAM of a USB2LPT 1.7 adapter
; (Cypress FX2, stock firmware USB2LPT2 of 2011-09-22) and hooks into the
; firmware's opcode handler. Nothing is flashed: unplugging the adapter
; restores the stock behaviour.
;
; The protocol is defined in
;   docs/specs/USB2LT48 Shim DLL to USB Protocol Specification V1.0.md
; Notes on how to write this code are in docs/notes/extension-notes.md.
;
; THIS BUILD (version 0.5) adds the pin mode: USB2LT48_MODE without LOOPBACK
; takes the port pins over from the stock firmware, powers the Driver Board
; on request after the detection checks, monitors it while it is powered,
; and runs data transfer operations on the real pins (strobes, Busy,
; nCommand, BackMux and the BackData nibbles). LOOPBACK is as in version 0.4.
; Timer 0 (unused by the stock firmware) runs while in USB2LT48_MODE and
; times the Busy waits, the power-up and the monitoring.
;
;   21h..2Fh  special functions: one parameter byte, skipped, no reply
;   30h/38h   HighOrderWordForNext: stored for the next operation, SUCCESS
;   31h/39h   ChangeOperatingMode (protocol spec, section 4.4.1):
;               0000h  leave USB2LT48_MODE (or stay out of it): SUCCESS
;               0001h  enter USB2LT48_MODE on the pins, Driver Board off
;               0003h  the same, then detect and power the Driver Board:
;                      NO_DRIVER_BOARD or LT48_UNPOWERED if a check fails;
;                      the mode is then entered with the board unpowered
;               0005h  enter USB2LT48_MODE with LOOPBACK: no pins touched,
;                      last sent byte = FFh
;               bit 3  RECOVERY_RESYNC with any of the above
;               bit 4  CHECK_EXTENSION with any of the above: first a
;                      CRC-16 over the extension's fixed bytes; if it
;                      does not match, EXTENSION_CORRUPT, the Driver
;                      Board switched off, nothing else done (version 0.8)
;               anything else BAD_PARAMETER. Entering resets the
;               configuration values and sets the expected a.
;   32h..35h, 3Ah..3Dh  BusyDurationTimeout, AssertionCheckIgnoreBits,
;             AssertionCheckPeriod, AssertionCheckCounter: stored in
;             USB2LT48_MODE, BAD_MODE outside it. Only BusyDurationTimeout
;             takes a HighOrderWordForNext; the others answer
;             BAD_PARAMETER to a non-zero one.
;   36h/3Eh   LoopbackBusyDuration: simulated Busy per strobe in
;             microseconds, FFFFh = never clears; BAD_PARAMETER unless in
;             loopback (BAD_MODE outside USB2LT48_MODE)
;   37h, 3Fh  undefined configuration opcode: BAD_OPCODE
;   40h..FFh  data transfer: BAD_MODE outside USB2LT48_MODE. Inside it:
;             OutBytes and StrobeCount, all eight Receive Schedules, Receive
;             Nibble options, assertion tests, BusyDurationTimeout
;             (BUSY_TIMEOUT), and on the pins the Command Mode "cc".
;             With StrobeCount 0, FinalTest and FinalRead test or read the
;             "over" byte (version 0.6). On the pins, tight loops per mid
;             action from Busy low to the next strobe (version 0.7);
;             each byte goes out while nStrobe is held low (version 0.9),
;             the bits going high already after the previous strobe
;             (version 0.10). T_back and BackMux delays trimmed (0.11).
;             nCommand going high also released after the previous
;             strobe, out of the strobe-low path (version 0.12).
;             Strobe low trimmed to 8 cycles (version 0.13). The
;             loops' error exits are ajmp, so the timing sweep's long
;             delays assemble (version 0.14). The code moved above the
;             stock firmware (2800h); in the vector area only the version
;             block, the hooks and the opcode hook's LJMP (version 0.15).
;             LT48_RESET (mode bit 5): nReset pulsed, the restart of the
;             LT48's MCU confirmed by Busy after a NOP (version 0.16).
;             One nReset pulse per attempt: the reset starts on the
;             falling edge, more pulses add nothing (version 0.17).
;             An LT48 switched on again counts as unpowered until PD2
;             has been high for 500 ms (version 0.18).
;             The ArrayTest loop tests the nibbles as read and counts
;             with one increment per strobe (version 0.21).
;             LT48_RESET waits 74 ms before its NOP (T_blackout with
;             the 150 % margin; version 0.22, was 66 ms).
;             New byte loops on the pins: nCommand fixed after the first
;             strobe, one loop per kind of read, bits 3..0 with the Busy
;             sample, pin timing from the measurements (version 0.23).
;             ArrayTest: period 1 without counting, the count's "due"
;             in C, a shorter test (version 0.24).
;             Less work between operations: the Driver Board check
;             waits 3.2 us for PD0 (150 % rule), no Busy wait for an
;             "over" wait when Busy is low, the reply header inline
;             (version 0.25).
;             ArrayTest returns one InByte in every reply of an executed
;             operation: the byte of its last test, as received, or 00h
;             if it made none (version 0.26).
;             SequenceNumbers must count up, else SEQUENCE_ERROR; the
;             ArrayTest count is one djnz count throughout (version 0.27).
;             A DISCON written by the PC is cleared again after 100 ms,
;             as a replug would be (version 0.28).
;             In LOOPBACK as in version 0.4. On the pins: NO_DRIVER_BOARD
;             unless the Driver Board is powered, LT48_UNPOWERED while the
;             LT48 is off; both are also checked while waiting for Busy.
;             BAD_PACKING (before any strobe) if PacketLength is 0, if
;             there are strobes but no OutBytes, if the OutBytes run past
;             the USB packet, if the operation could return more than 254
;             InBytes, or if its largest reply would not fit in the rest of
;             the reply packet (512 bytes at high speed, 64 at full speed;
;             no room at all on the HID path).
;
; The main-loop hook checks the powered Driver Board about once a
; millisecond (section 4.4.1, "Monitoring while powered").
;
; In USB2LT48_MODE every USB2LT48 opcode's a bit (bit 3) is checked against
; the expected a (protocol spec, section 4.3). An operation with the wrong a
; bit is stepped over without a reply, except ChangeOperatingMode with
; RECOVERY_RESYNC. The SequenceNumber must be one more than the last one, or
; a packet has been lost: SEQUENCE_ERROR, and nothing is executed. Any error
; reply in USB2LT48_MODE toggles the expected a and starts the numbers again
; at 0; every error reply discards the rest of the USB packet.
;
; Assemble with ASEM-51:  asemw usb2lt48.a51 usb2lt48.hex usb2lt48.lst
; Load with:              tools\usb2lt48_load

$INCLUDE (fx2.inc)
$INCLUDE (usb2lpt_stock.inc)

; =============================================================================
; Constants
; =============================================================================

EXT_VERSION     EQU     001Dh   ; version 0.29 (high byte major, low byte minor)

; ReturnCode values (protocol spec, section 4.6)
RC_SUCCESS      EQU     00h
RC_ASSERT_FAILED EQU    01h
RC_BAD_OPCODE   EQU     02h
RC_BAD_PARAMETER EQU    03h
RC_BAD_PACKING  EQU     04h
RC_BUSY_TIMEOUT EQU     05h
RC_BAD_MODE     EQU     06h
RC_NO_DRIVER_BOARD EQU  07h
RC_LT48_UNPOWERED EQU   08h
RC_EXTENSION_CORRUPT EQU 09h
RC_LT48_RESET_FAILED EQU 0Ah
RC_SEQUENCE_ERROR EQU  0Bh

; Opcode ranges and fields (protocol spec, section 4.5)
FIRST_CONFIG_OPCODE EQU 30h     ; 0011afff: configuration operations
FIRST_DATA_OPCODE   EQU 40h     ; cc != 00: data transfer operations
CONFIG_OPTION_MASK  EQU 07h     ; the "fff" bits of a configuration opcode
ABORT_BIT           EQU 08h     ; the "a" bit of every USB2LT48 opcode
RECEIVE_SCHEDULE_MASK EQU 07h   ; the "rrr" bits of a data transfer opcode
TEST_OR_READ_MASK   EQU 06h     ; "rrr" bits that tell FinalTest/FinalRead apart
FINAL_TEST_OR_READ  EQU 02h     ; ... from the other schedules: 01x

; Configuration options (the "fff" field)
OPT_HIGH_ORDER_WORD EQU 0       ; HighOrderWordForNext
OPT_CHANGE_MODE     EQU 1       ; ChangeOperatingMode
OPT_BUSY_TIMEOUT    EQU 2       ; BusyDurationTimeout
OPT_IGNORE_BITS     EQU 3       ; AssertionCheckIgnoreBits
OPT_CHECK_PERIOD    EQU 4       ; AssertionCheckPeriod
OPT_CHECK_COUNTER   EQU 5       ; AssertionCheckCounter
OPT_LOOPBACK_BUSY   EQU 6       ; LoopbackBusyDuration
OPT_FIRST_UNDEFINED EQU 7       ; option 7 is undefined

; ChangeOperatingMode flags (protocol spec, section 4.4.1). The bit numbers
; are used with "jb ACC.n" after loading the flags into A.
MODE_USB2LT48       EQU 01h     ; bit 0: in (or enter) USB2LT48_MODE
MODE_DRIVER_POWER   EQU 02h     ; bit 1: Driver Board powered
MODE_LOOPBACK       EQU 04h     ; bit 2: diagnostic loopback, no pins
MODE_RECOVERY_RESYNC EQU 08h    ; bit 3: take this request's a bit and
                                ; SequenceNumber
MODE_CHECK_EXTENSION EQU 10h    ; bit 4: check the CRC first
MODE_LT48_RESET     EQU 20h     ; bit 5: hard-reset the LT48 (with bits 0, 1)
MODE_RESERVED_MASK  EQU 0C0h    ; bits 7..6 of the low byte must be 0
BIT_USB2LT48        EQU 0       ; bit numbers of the flags above
BIT_DRIVER_POWER    EQU 1
BIT_LOOPBACK        EQU 2
BIT_RECOVERY_RESYNC EQU 3
BIT_CHECK_EXTENSION EQU 4
BIT_LT48_RESET      EQU 5

; CRC-16 over the extension's fixed bytes (CHECK_EXTENSION): CCITT
; polynomial, MSB first, initial value FFFFh, no final XOR. The build
; (tools\add_crc.py) stores the CRC of everything before it, high byte
; first, at extension_crc, the last two bytes of the code; the CRC over
; the bytes including the stored CRC is then 0000h.
CRC_POLYNOMIAL      EQU 1021h
CRC_INITIAL         EQU 0FFFFh

; A strobe count in the form "djnz low, next / djnz high, next" counts down,
; as the stock firmware's packet count: low = LOW(n), high = HIGH(n - 1) + 1.
; Both are 0 exactly when the count has run out (for n up to 65535).
DJNZ_HIGH       MACRO n, reg
        mov     reg, #LOW(HIGH((n) - 1) + 1)
        ENDM

; Configuration defaults, set on entering USB2LT48_MODE (protocol spec,
; section 4.4.1, step 6).
; BusyDurationTimeout: 20000, the timeout the LT48 application itself uses
; by default (driver interface spec, ConfigTimeout), in the same units.
DEFAULT_BUSY_TIMEOUT_LOW  EQU 20000     ; bits 15..0 of the 32-bit count
DEFAULT_BUSY_TIMEOUT_HIGH EQU 0         ; bits 31..16
DEFAULT_IGNORE_BITS EQU 0FEh    ; only bit 0 is a pass/fail bit (section 4.2)
DEFAULT_CHECK_PERIOD EQU 1      ; test every byte read
DEFAULT_CHECK_COUNTER EQU 0
DEFAULT_STROBES_LEFT EQU DEFAULT_CHECK_PERIOD - DEFAULT_CHECK_COUNTER
DEFAULT_LOOPBACK_BUSY EQU 0     ; no simulated Busy
IDLE_DATA_BYTE      EQU 0FFh    ; idle level of the data lines

; Timing of the Busy waits (protocol spec, sections 4.1 and 4.4.1).
; Timer 0 runs free in 16-bit mode from CLKOUT / 12 = 4 MHz (48 MHz CPU
; clock, CKCON.T0M = 0). Its high byte TH0 therefore counts steps of 64 us
; and wraps after 16.4 ms. A wait reads TH0 on every poll and counts the
; steps that have passed, so it can last any time as long as each poll
; comes within 16 ms of the last one.
TIMER_STEP_US       EQU 64      ; microseconds per TH0 step
TMOD_T0_MASK        EQU 0Fh     ; the timer 0 bits of TMOD
TMOD_T0_16BIT       EQU 01h     ; timer 0: mode 1 (16 bits), internal clock
CKCON_T0M           EQU 08h     ; CKCON: 1 = timer 0 from CLKOUT / 4
; The effective Busy timeout is BusyDurationTimeout x BUSY_TIMEOUT_SCALE
; microseconds. The scale is still T.B.D. in the protocol spec ("probably
; 2 or 4"); 4 is used until it is measured. In TH0 steps that is
; count x 4 / 64 = count / 16, a shift right by 4.
BUSY_TIMEOUT_SCALE  EQU 4
BUSY_TIMEOUT_SHIFT  EQU 4       ; 64 us / 4 = 16 = 2^4 counts per step
        IF (1 SHL BUSY_TIMEOUT_SHIFT) * BUSY_TIMEOUT_SCALE <> TIMER_STEP_US
        $ERROR (BUSY_TIMEOUT_SHIFT does not match BUSY_TIMEOUT_SCALE)
        ENDIF
LOOPBACK_BUSY_SHIFT EQU 6       ; microseconds to TH0 steps: 2^6 = 64
LOOPBACK_BUSY_NEVER EQU 0FFFFh  ; LoopbackBusyDuration: Busy never clears

; Port pins in USB2LT48_MODE (hardware description, section 4). Port A has
; the bit layout of a PC printer port's control register, port D that of its
; status register, without the inversions. BackData 1..4 are PD3..PD6: one
; nibble of the LT48's reply, selected by BackMux: measured on the LT48, pin
; 17 high selects bits 3..0 and low selects bits 7..4.
PIN_NSTROBE     BIT     IOA.0   ; nStrobe, DB25 pin 1
PIN_NRESET      BIT     IOA.1   ; nReset, pin 14: high except in lt48_reset
PIN_NCOMMAND    BIT     IOA.2   ; nCommand, pin 16 (low = command byte;
                                ; latched by Busy on the Driver Board)
PIN_BACKMUX     BIT     IOA.3   ; BackMux, pin 17
PIN_DETECT      BIT     IOD.0   ; Driver Board detect: 100K to nStrobe
PIN_DRIVER_POWER BIT    IOD.1   ; Driver Board supply
PIN_LT48_POWER  BIT     IOD.2   ; the LT48's nStrobe input through a
                                ; divider: high = LT48 powered
PIN_BUSY        BIT     IOD.7   ; Busy, pin 11 (high = busy)

OEA_CONTROL_LINES  EQU  0Fh     ; PA0..PA3: nStrobe, nReset, nCommand, BackMux
OEA_SHARED_WITH_CTL EQU 0Bh     ; PA0, PA1, PA3: the same pins as CTL0..CTL2
OEA_NCOMMAND       EQU  04h     ; PA2
OEA_LEDS           EQU  30h     ; PA4, PA5: LEDs; off = input, never high
OEA_LED            EQU  10h     ; PA4: the stock firmware's Led
OEA_LED2           EQU  20h     ; PA5: its Led2
OEA_PULLUPS        EQU  0C0h    ; PA6, PA7: the pull-up transistor (PA7 driving
                                ; low switches 4.7K pull-ups to 5V onto every
                                ; FX2 connector pin but the simulated grounds;
                                ; PA6 is bridged to PA7). Both inputs in the
                                ; pin mode: the transistor off (version 0.29)
OED_DETECT         EQU  01h     ; PD0
OED_DRIVER_POWER   EQU  02h     ; PD1
IDLECTL_LEVELS     EQU  07h     ; GPIFIDLECTL: CTL0..CTL2 high
        IF MODE_DRIVER_POWER <> OED_DRIVER_POWER
        $ERROR (enter_pin_mode copies MODE_DRIVER_POWER into OED)
        ENDIF

; Delays on the pins, in exact FX2 cycles (83 ns each) spent in
; DELAY_CYCLES, on top of the instructions around them. The defaults are for
; the Driver Board plugged straight into the LT48 (hardware description,
; section 5.2, and the LT48 timings T_... of the parallel interface spec,
; section 5.1). Each can be set from the command line for the timing sweep
; (tools/timing_sweep.py): ASEMW ... /DEFINE:SET_STROBE_LOW:4
; T_back and BackMux: trimmed (version 0.11), strobe low (version 0.13),
; to 1.5..2 times the spec, after the scope and the timing sweep showed far
; more margin at 0 m and 1.8 m (docs/notes/usb2lpt-findings.md; the cable
; is at most 2 m, hardware description 5.2). The first Busy sample has no
; padding left (SEND_EXTRA_CYCLES 0): it is set by the work after the
; release.
        IFDEF SET_STROBE_LOW
STROBE_LOW_CYCLES   EQU SET_STROBE_LOW
        ELSE
STROBE_LOW_CYCLES   EQU 6       ; nStrobe low: 8 cycles, 0.67 us (T_strobe
        ENDIF                   ; 500 ns; the slow rising edge only
                                ; lengthens the pulse at the LT48: about
                                ; 0.76 us at 1.5 V at 0 m)
; nStrobe released to the first Busy sample: at least 13 cycles, 1.08 us
; (T_rise + T_send = 1.03 us), from the work done after each release
; (strobes_on_pins); the emulator checks it. SEND_EXTRA_CYCLES adds to it,
; for long cables, whose slow rising edge reaches the LT48 later: before
; the first Busy sample after a release, and on entering wait_on_pins.
        IFDEF SET_SEND_EXTRA
SEND_EXTRA_CYCLES   EQU SET_SEND_EXTRA
        ELSE
SEND_EXTRA_CYCLES   EQU 0       ; none: the work is enough at 0 m
        ENDIF
FAST_POLL_ROUNDS    EQU 8       ; Busy polled in a tight loop for 8 rounds of
                                ; 3 samples (15 cycles, 1.25 us each), then
                                ; the timed wait with its Driver Board checks
        IFDEF SET_BACK_DATA
BACK_DATA_CYCLES    EQU SET_BACK_DATA
        ELSE
BACK_DATA_CYCLES    EQU 6       ; Busy seen low to the first BackData
        ENDIF                   ; sample (T_back 500 ns): 12 cycles, 1.0 us
                                ; in the read loop, 10 cycles, 0.83 us for a
                                ; due ArrayTest (measure_delays.py). The LT48
                                ; had the data out before Busy fell. BackMux
                                ; rose again at the end of the previous read,
                                ; a whole strobe cycle before
        IFDEF SET_BACK_MUX
BACK_MUX_CYCLES     EQU SET_BACK_MUX
        ELSE
BACK_MUX_CYCLES     EQU 3       ; BackMux low to the second sample: 9
        ENDIF                   ; cycles, 0.75 us (T_fall 400 ns + T_mux
                                ; 100 ns; measured about 50 ns)
BACK_MUX_TEST_WAIT  EQU BACK_MUX_CYCLES + 1   ; the due ArrayTest has 5 cycles of
                                ; its own after BackMux low, the read loop 6

; The next byte goes out while nStrobe is held low (version 0.9), not after
; the release: a data line falling next to the
; released nStrobe, still on its slow rise through the pull-up, pulls it
; down by up to 2.4 V on a 10 m cable, close to a second strobe at the
; LT48 (docs/notes/usb2lpt-findings.md, "Crosstalk in the 10 m cable").
; Held low by the 74LVC07A, nStrobe cannot be moved. Putting the byte out
; takes DATA_OUT_CYCLES of the strobe-low time (and of T_back in the read
; loop), so those waits are that much shorter and the pulse widths stay as
; they were. The same cycles are spent after the release instead, so the
; first Busy sample also stays where it was. Values of the SET_ delays
; below DATA_OUT_CYCLES give the shortest pulse.
; The first strobe of an operation also puts its nCommand level out while
; nStrobe is low (strobes_on_pins); the later strobes' level goes out with
; the head start below (version 0.12).
DATA_OUT_CYCLES     EQU 2       ; mov IOB,R3
        IF STROBE_LOW_CYCLES > DATA_OUT_CYCLES
STROBE_LOW_WAIT     EQU STROBE_LOW_CYCLES - DATA_OUT_CYCLES
        ELSE
STROBE_LOW_WAIT     EQU 0
        ENDIF
; Head start for the data lines going high (version 0.10): once the LT48
; has latched the byte (Busy rose), the bits that go high in the next byte
; are released at once (HEAD_START: old byte OR new byte), so their slow
; rise through the pull-ups runs during the LT48's busy time. Only the
; bits that go low wait for the strobe; rising edges barely couple into
; the neighbouring lines (docs/notes/cable-length.md).
; nCommand gets the same head start (version 0.12): within an operation it
; only ever goes from low (the first strobe, a command byte) to high (the
; rest), never back ("cc": 00/01 high-high, 10 low-high, 11 low-low), so
; putting the later strobes' level (R6 = command_rest) out after each
; release is old OR new: never a falling edge while nStrobe rises. The
; Driver Board's latch keeps it from the LT48 while Busy is high; it
; reaches the LT48 when Busy falls, well before the next release. Measured
; before (version 0.11): released only 3..4 cycles before nStrobe, 50..100
; ns over T_setup at the LT48 (docs/notes/usb2lpt-findings.md, test plan
; 7.3 A3).
; The first Busy sample comes 3 cycles later than in version 0.11 (the four
; nCommand cycles moved here, SEND_WAIT's one cycle gone): 43 cycles after
; the release in the FinalWait loop with an OutByte to fetch, was 40
; (emulator).
HEAD_START_CYCLES   EQU 9       ; mov A,R3 / orl A,IOB / mov IOB,A /
                                ; mov A,R6 / rrc A / mov PIN_NCOMMAND,C
SEND_WAIT           EQU SEND_EXTRA_CYCLES
        IF BACK_DATA_CYCLES > DATA_OUT_CYCLES
BACK_DATA_WAIT      EQU BACK_DATA_CYCLES - DATA_OUT_CYCLES
        ELSE
BACK_DATA_WAIT      EQU 0
        ENDIF
; The byte loops on the pins (version 0.23, second code page): pin timing
; from the measurements with the 150 % margin at 2 m, in FX2 cycles
; (docs/notes/extension-notes.md, "Pin timing in FX2 cycles"): strobe width
; >= 3, data or nCommand change -> release >= 3, release -> next data or
; nCommand change >= 11, release -> first Busy sample >= 11, BackMux low ->
; bits 7..4 >= 1. The pads below are what the instructions around them do
; not already give (the emulator's LT48 model checks every one).
        IFDEF SET_STROBE_LOW
LOOP_SETUP_PAD      EQU 1 + SET_STROBE_LOW  ; sweep: a wider strobe
        ELSE
LOOP_SETUP_PAD      EQU 1       ; the byte -> release: 1 + setb's 2 cycles
        ENDIF
FIRST_SETUP_PAD     EQU 1       ; the first strobe's nCommand -> release
FIRST_HOLD_WAIT     EQU 0       ; first release -> nCommand for the rest
SEND_HOLD_PAD       EQU 0       ; release -> head start (the hold), the
READ_HOLD_PAD       EQU 0       ; work after the release gives enough
TEST_HOLD_PAD       EQU 0
        IFDEF SET_BACK_MUX
BACK_MUX_EXTRA      EQU SET_BACK_MUX
        ELSE
BACK_MUX_EXTRA      EQU 0
        ENDIF
BACK_MUX_WAIT       EQU 1 + BACK_MUX_EXTRA  ; loop_high: BackMux low ->
                                ; bits 7..4 (loop_both and loop_test have
                                ; mov B,A in between: 2 cycles)
; The setup and hold sweep variants of test plan 7.4 (setup, late, hold,
; narrow) were in the version 0.22 wait loop; the new loops have none.
        IFDEF SET_SETUP
        $ERROR (setup variant: only in version 0.22)
        ENDIF
        IFDEF SET_LATE
        $ERROR (late variant: only in version 0.22)
        ENDIF
        IFDEF SET_HOLD
        $ERROR (hold variant: only in version 0.22)
        ENDIF
        IFDEF SET_NARROW
        $ERROR (narrow variant: only in version 0.22)
        ENDIF

; -----------------------------------------------------------------------------
; DELAY_CYCLES n, Rx - spend exactly n FX2 cycles, 0 <= n <= 767.
; Up to 4 cycles as NOPs (1 cycle each); from 5 cycles "mov Rx,#k" (2)
; plus "djnz Rx,$" (3 per pass) plus 0..2 NOPs.
; Uses: Rx (from 5 cycles)
; -----------------------------------------------------------------------------
DELAY_CYCLES MACRO n, rx
        IF (n) < 0 OR (n) > 767
        $ERROR (DELAY_CYCLES: 0..767 cycles)
        ENDIF
        IF (n) < 5
        REPT (n)
        nop
        ENDM
        ELSE
        mov     rx, #((n) - 2) / 3
        djnz    rx, $
        REPT ((n) - 2) MOD 3
        nop
        ENDM
        ENDIF
        ENDM
; Driver Board detection, power-up and monitoring (hardware description,
; section 5)
DETECT_TOGGLES      EQU 4       ; nStrobe low/high pairs that PD0 must follow
DETECT_SETTLE_LOOPS EQU 80      ; 242 cycles, 20 us through the 100K resistor
MONITOR_SETTLE_LOOPS EQU 12     ; 38 cycles, 3.2 us for PD0 to come back high:
                                ; 150 % of the 2.0 us measured to the FX2's
                                ; high level (findings, PD0's return; was
                                ; 10 us before version 0.25)
                                ; FIXME measure (hardware description, 5.1)
POWER_SETTLE_STEPS  EQU 33      ; timer steps: at least 32 x 64 us = 2 ms for
                                ; the supply to settle or discharge
MONITOR_INTERVAL_STEPS EQU 16   ; check the powered board every 16 x 64 us
; USB suspend (protocol spec, section 4.4.1, "USB suspend"): the board is
; switched off before the stock firmware goes to sleep, which makes every
; port pin an input for a moment and would strobe the LT48. Off when the
; FX2 requests a suspend (the bus idle 3 ms), or already when no SOF has come
; for SOF_GAP_STEPS: SOFs come every millisecond, so that is two missed.
SOF_GAP_STEPS       EQU 40      ; timer steps: at least 39 x 64 us = 2.5 ms
; Test builds only: SET_SUSPEND_TRACE counts suspend_watch's actions in XRAM
; at SUSPEND_TRACE (one byte each, wrapping): +0 off on the suspend request,
; +1 off on the SOF gap, +2 on again in the main loop, +3 on again from a
; data transfer, +4 power-ups that failed, +5 IOB at the last switch-off.
SUSPEND_TRACE       EQU 3F20h
TRACE_COUNT     MACRO   OFFSET          ; count one action (test builds only;
        IFDEF SET_SUSPEND_TRACE         ; keeps every register)
        push    ACC
        push    DPL
        push    DPH
        mov     DPTR, #SUSPEND_TRACE + OFFSET
        movx    A, @DPTR
        inc     A
        movx    @DPTR, A
        pop     DPH
        pop     DPL
        pop     ACC
        ENDIF
        ENDM
; Test builds only: SET_BUSY_PROBE:N samples Busy once after every strobe
; of loop_send (data transfers with mid = wait, so FPGA bytes with the Final
; schedules), exactly N FX2 cycles after nStrobe is released (from the end
; of the setb to the start of the mov C,PIN_BUSY that samples; on the chip
; +/- 1 cycle, as measure_delays.py says of every sample), and counts the
; samples and those that saw Busy high: two 32-bit little-endian counts in
; XRAM at BUSY_PROBE (+0 samples, +4 Busy high), cleared by the PC. A sweep
; of N (tools/busy_probe.py) gives the time from the release to Busy rising
; at the FX2: the round trip through the cable and the LT48, without a
; scope (docs/notes/lt48xp-scoping.md, "Measuring the timing without a
; scope"). The first strobe of an operation is not sampled. The counting
; lengthens each strobe cycle; the pin timing is otherwise as shipped.
BUSY_PROBE          EQU 3F30h
        IFDEF SET_BUSY_PROBE
BUSY_PROBE_HIGH     BIT     2Fh.4   ; the sample being counted
        ENDIF
; After PD2 comes back high (the LT48 switched on again), the LT48 still
; counts as unpowered until PD2 has been high at every check for at least
; 500 ms (TENTATIVE; protocol spec 4.4.1): strobes in its first ~40 ms are
; lost without Busy rising, and it boots for ~0.3 s after that (parallel
; interface spec, section 5.3). Checks come at least 15 timer steps
; (960 us) apart, so 521 checks are at least 500 ms.
        IFDEF SET_POWER_GOOD_CHECKS     ; for experiments
POWER_GOOD_CHECKS   EQU SET_POWER_GOOD_CHECKS
        ELSE
POWER_GOOD_CHECKS   EQU 521
        ENDIF

; Reconnecting (protocol spec, section 4.4.1, "Reconnecting"): after the PC
; sets DISCON in USBCS, the adapter stays off the bus for at least 100 ms
; (TENTATIVE), then connects again. The hub sees the detach at once; the time
; only has to let the PC finish with the old device.
        IFDEF SET_RECONNECT_HOLD_STEPS  ; for experiments
RECONNECT_HOLD_STEPS EQU SET_RECONNECT_HOLD_STEPS
        ELSE
RECONNECT_HOLD_STEPS EQU 1564   ; timer steps: at least 1563 x 64 us = 100 ms
        ENDIF

; LT48 hard reset (ChangeOperatingMode LT48_RESET; parallel interface spec,
; section 5.3). nReset may reset the LT48's peripherals without its MCU, so
; each attempt is confirmed: a NOP after the pulses must keep Busy high
; while the MCU boots. Measured on the LT48 (docs/notes/usb2lpt-findings.md,
; "Hard reset of the LT48"): a strobe in the first 33..41 ms after the
; pulses is lost (the peripherals are still in reset; Busy stays low), and
; Busy clears about 326 ms after the pulses. Each attempt's Busy time is
; kept at RESET_DIAG for the PC to read.
        IFDEF SET_RESET_ATTEMPTS        ; for experiments, as SET_RESET_PULSES
RESET_ATTEMPTS      EQU SET_RESET_ATTEMPTS
        ELSE
RESET_ATTEMPTS      EQU 3
        ENDIF
        IFDEF SET_RESET_PULSES          ; for experiments: /DEFINE:SET_RESET_PULSES:n
RESET_PULSES        EQU SET_RESET_PULSES
        ELSE
RESET_PULSES        EQU 1       ; nReset low/high pairs per attempt (1..65535):
                                ; the falling edge starts the LT48's reset
                                ; cycle, which ends by itself ~79 us later
                                ; (scope, findings "The reset circuit on
                                ; the scope"); more pulses add nothing
        ENDIF
        IFDEF SET_RESET_PULSE_LOOPS
RESET_PULSE_LOOPS   EQU SET_RESET_PULSE_LOOPS
        ELSE
RESET_PULSE_LOOPS   EQU 40      ; 122 cycles, 10 us per phase (T_rstmin
        ENDIF                   ; 5.3 us; the rise through the pull-up
                                ; takes about 1 us); 0 = 256 loops, 64 us
        IFDEF SET_RESET_SETTLE
RESET_SETTLE_UNITS  EQU SET_RESET_SETTLE
        ELSE
RESET_SETTLE_UNITS  EQU 18      ; after the last pulse, wait 18 x 4.1 ms
        ENDIF                   ; = 74 ms for the LT48's peripherals to
                                ; come out of reset before the NOP
                                ; (1..255 units of 64 steps): T_blackout
                                ; 71 ms, 150 % of the 47 ms measured
                                ; (parallel spec 5.1; version 0.22, was
                                ; 66 ms).
                                ; An LT48 that stays in reset longer (RC
                                ; tolerance) loses this NOP; the next
                                ; attempt's pulse does not restart its
                                ; reset, so that NOP (~148 ms) is confirmed
                                ; in the same boot. Do not lengthen: at
                                ; 100 ms the second NOP comes too late for
                                ; Busy to last RESET_MIN_STEPS (findings,
                                ; "The reset blackout and component
                                ; tolerance")
RESET_IDLE_STEPS    EQU 16      ; then Busy must be low within 1 ms
RESET_STROBE_LOOPS  EQU 8       ; 26 cycles, 2.2 us: the NOP's strobe low,
                                ; and from its release to the first Busy
                                ; sample and to the data going idle
RESET_MIN_STEPS     EQU 2344    ; TENTATIVE: Busy at least 150 ms (261 ms
        IFDEF SET_RESET_MAX     ; measured) and at most 450 ms, then given up
RESET_MAX_STEPS     EQU SET_RESET_MAX
        ELSE
RESET_MAX_STEPS     EQU 7032
        ENDIF
LT48_OP_NOP         EQU 00h     ; LABTOOL_OP_00, sent with nCommand low
LT48_OP_SOFT_RESET  EQU 50h     ; LABTOOL_OP_50, then its two confirmation
SOFT_RESET_KEY1     EQU 0AAh    ; bytes with nCommand high (parallel spec,
SOFT_RESET_KEY2     EQU 055h    ; section 7)
SOFT_MIN_STEPS      EQU 2344    ; TENTATIVE: the NOP after the soft reset
                                ; must keep Busy high at least 150 ms (T_sreset
                                ; 240 ms measured), at most RESET_MAX_STEPS
; Diagnostics in XRAM, above the code and outside the CRC: written by every
; LT48_RESET, read by the PC (IOCTL_VLPT_XramRead).
RESET_DIAG          EQU 3F00h   ; +0 attempts made, +1 ReturnCode,
                                ; +2.. a WORD per attempt (little-endian):
                                ; Busy time in 64 us steps after the NOP
                                ; (RESET_MAX_STEPS or more: gave up), or
                                ; FFFFh: Busy was high before the NOP
                                ; then a WORD: Busy time after the soft
                                ; reset's NOP, of the last attempt that got
                                ; that far (0: none), or FFFEh: one of the
                                ; soft reset's bytes was not taken
RESET_DIAG_LEN      EQU 4 + 2 * RESET_ATTEMPTS
RESET_DIAG_SOFT     EQU RESET_DIAG + 2 + 2 * RESET_ATTEMPTS
RESET_BUSY_BEFORE   EQU 0FFFFh
RESET_BYTE_REFUSED  EQU 0FFFEh

; Data transfer replies (protocol spec, section 4.7.2)
REPLY_HEADER_SIZE   EQU 4       ; ReturnCode, SequenceNumber, PacketLength, StrobeCount
MAX_IN_BYTES        EQU 254     ; PacketLength is one byte and counts StrobeCount
HIGH_SPEED_PACKET   EQU 512     ; largest bulk packet at high speed
FULL_SPEED_PACKET   EQU 64      ; and at full speed

; What to do at a read opportunity (protocol spec, section 4.5, "rrr")
ACT_WAIT            EQU 0       ; wait for not Busy, nothing read
ACT_SKIP            EQU 1       ; do not wait
ACT_READ            EQU 2       ; read the byte, append it to InBytes
ACT_TEST            EQU 3       ; assertion test; append the byte if it fails
ACT_TEST_IF_DUE     EQU 4       ; ArrayTest: test when the counter reaches the period

; Largest number of InBytes a Receive Schedule can return
MAX_IN_NONE         EQU 0       ; none
MAX_IN_AT_LEAST_ONE EQU 2       ; StrobeCount, but at least one
MAX_IN_ONE          EQU 3       ; one
MAX_IN_STROBES      EQU 4       ; StrobeCount

; =============================================================================
; Variables (internal RAM 08h..1Fh, register banks 1..3, unused by the stock
; firmware; the stock firmware clears them at power-up). They survive
; reloading the extension, so a new build must not assume they are zero:
; the loader's self-test starts with a RECOVERY_RESYNC "leave the mode".
; =============================================================================

        DSEG AT 08h
high_word_pending:  DS  2       ; set by HighOrderWordForNext (LSB, MSB)
high_word:          DS  2       ; the value that applies to this operation
mode_flags:         DS  1       ; MODE_* flags in force; 0 = SIMPLE_MODE
expected_a:         DS  1       ; 00h or ABORT_BIT; only used in USB2LT48_MODE
expected_seq:       DS  1       ; SequenceNumber of the next operation
                                ; (checked in USB2LT48_MODE; version 0.27)
busy_timeout:       DS  4       ; BusyDurationTimeout count, little-endian
ignore_bits:        DS  1       ; AssertionCheckIgnoreBits (low byte only)
check_period:       DS  2       ; AssertionCheckPeriod, little-endian
strobes_left:       DS  2       ; AssertionCheckPeriod - AssertionCheckCounter:
                                ; strobes until the next ArrayTest test, as a
                                ; djnz count (DJNZ_HIGH); 0, 0 = due
last_sent_byte:     DS  1       ; loopback: the byte every read returns
; Per data transfer operation
strobe_count:       DS  1       ; StrobeCount of the request
over_action:        DS  1       ; ACT_* for the "over" read opportunity
mid_action:         DS  1       ; ACT_* between two strobes
last_action:        DS  1       ; ACT_* after the last strobe
receive_fill:       DS  1       ; 1 bits for the nibbles not read
; The ArrayTest loop on the pins, set by test_loop_setup
test_mask_lo:       DS  1       ; 1 bits where bits 3..0 are not tested, in
test_mask_hi:       DS  1       ; the BackData layout (bit j on PD(j+3)), and
                                ; on the other port D bits; the same for 7..4
variables_end:                  ; must stay at or below 20h
        IF variables_end > 20h
        $ERROR (variables overflow register banks 1..3)
        ENDIF

; More variables in internal RAM 60h..7Fh. The stock firmware's variables end
; at 5Fh and its stack starts at 80h (SP = 7Fh), so this area is unused.
        DSEG AT 60h
busy_timeout_steps: DS  4       ; BusyDurationTimeout in TH0 steps, at least
loopback_busy_steps: DS 2       ; LoopbackBusyDuration in TH0 steps; 0 = none,
                                ; LOOPBACK_BUSY_NEVER = never clears
busy_pending:       DS  1       ; loopback: 1 = a strobe has set Busy
; Per Busy wait
wait_busy_left:     DS  2       ; loopback: steps until Busy clears
wait_timeout_left:  DS  4       ; steps until BUSY_TIMEOUT
last_timer_step:    DS  1       ; TH0 at the last poll
; Pin mode
saved_ioa:          DS  1       ; the stock firmware's port state, kept when
saved_oea:          DS  1       ; the pins are taken over and restored when
saved_iob:          DS  1       ; they are handed back
saved_oeb:          DS  1
saved_iod:          DS  1
saved_oed:          DS  1
saved_idle_ctl:     DS  1       ; GPIFIDLECTL
monitor_stamp:      DS  1       ; TH0 at the last Driver Board check
lt48_unpowered:     DS  1       ; 1 = PD2 was low at the last check, or
                                ; has not been high for the hold yet
lt48_power_hold:    DS  2       ; checks left before a re-powered LT48
                                ; counts as powered (LSB, MSB)
command_rest:       DS  1       ; nCommand level for the strobes after the
                                ; first one (0 = command byte)
period_reload:      DS  2       ; AssertionCheckPeriod as a djnz count:
                                ; strobes_left after each test
; Per ArrayTest operation
array_test_byte:    DS  1       ; the byte of the last test this operation
                                ; performed, 00h if none (the reply's one
                                ; InByte, version 0.26)
; USB suspend (version 0.29)
sof_frame:          DS  1       ; USBFRAMEL at the last pass that saw it change
sof_idle:           DS  1       ; timer steps since then, added up pass by
                                ; pass (TH0 wraps every 16 ms); stops at 255
more_variables_end:             ; must stay at or below 80h
        IF more_variables_end > 80h
        $ERROR (variables overflow into the stock firmware's stack)
        ENDIF

; Bits in internal RAM 2Fh (bit-addressable, unused by the stock firmware;
; usb2lpt_stock.inc). In the pin mode the stock firmware's LED instructions
; are pointed at LED_SHADOW and LED2_SHADOW instead of PA4 and PA5 (see
; leds_take), so it blinks into RAM and show_leds puts the result on the
; pins without ever driving them high. Like the variables, these survive
; reloading the extension.
LED_SHADOW_BYTE EQU     2Fh
LED_SHADOW      BIT     2Fh.0   ; the stock Led level: 0 = on
LED2_SHADOW     BIT     2Fh.1   ; the stock Led2 level: 0 = on
LEDS_TAKEN      BIT     2Fh.2   ; 1 = the LED instructions point at the
                                ; shadow bits and show_leds drives the LEDs
PASS_STAMP      DATA    2Eh     ; TH0 at the last pass of suspend_watch
                                ; (2Eh: also unused by the stock firmware)
SUSPEND_OFF     BIT     2Fh.3   ; 1 = the Driver Board was switched off for a
                                ; USB suspend: on again when the bus is back

; =============================================================================
; Version block, read by the shim to see whether the extension is loaded
; =============================================================================

        CSEG AT EXT_VERSION_ADDR
        DB      LOW(EXT_VERSION)                ; version, little-endian
        DB      HIGH(EXT_VERSION)
        DB      LOW(EXT_VERSION) XOR 0A5h       ; check byte

; =============================================================================
; The opcode hook. The loader writes this jump last, after everything else
; is in place.
; =============================================================================

        CSEG AT HOOK_OPCODE
        AJMP    HOOK_OPCODE_LJMP        ; only 2 bytes here: on to the LJMP

; The opcode hook's way up to the code. Written before the hook itself.
        CSEG AT HOOK_OPCODE_LJMP
        LJMP    on_opcode

; The main-loop hook. The loader writes it just before the opcode hook.
        CSEG AT HOOK_MAIN_LOOP
        LJMP    on_main_loop

; =============================================================================
; Code
; =============================================================================

        CSEG AT EXT_CODE_START

; -----------------------------------------------------------------------------
; on_opcode - entry from the stock firmware for every opcode >= 21h.
; In:  A = opcode; see usb2lpt_stock.inc for the full calling convention.
; Out: C = 0 to carry on with the packet, C = 1 to discard the rest of it.
; Uses: A, B, DPTR, R0..R7.
; -----------------------------------------------------------------------------
on_opcode:
        mov     R7, A                   ; R7 = opcode, for the whole operation

        ; HighOrderWordForNext extends only the operation right after it.
        ; Take its value for this operation and clear it, so it never
        ; reaches a later one.
        mov     high_word, high_word_pending
        mov     high_word+1, high_word_pending+1
        mov     high_word_pending, #0
        mov     high_word_pending+1, #0

        ; Dispatch on the opcode range, data transfers (the most) first.
        cjne    A, #FIRST_DATA_OPCODE, check_range_1
check_range_1:
        jnc     dispatch_data           ; 40h..FFh
        cjne    A, #FIRST_CONFIG_OPCODE, check_range_2
check_range_2:
        jc      special_function        ; 21h..2Fh
        ajmp    configuration           ; 30h..3Fh
dispatch_data:
        ajmp    data_transfer

; -----------------------------------------------------------------------------
; special_function - opcodes 21h..2Fh.
; Like opcode 20h, these take one parameter byte and return nothing. None is
; implemented yet: the parameter is skipped and nothing else happens
; (protocol spec, section 3.1).
; -----------------------------------------------------------------------------
special_function:
        acall   read_argument           ; skip the parameter byte
        ret                             ; C = 0 normally; C = 1 if the packet
                                        ; ended early, which discards it

; -----------------------------------------------------------------------------
; on_main_loop - entry from the stock firmware's main loop, on every pass.
; If the PC has set DISCON, connects the adapter again after a while
; (reconnect, second page; protocol spec, section 4.4.1, "Reconnecting").
; In the pin mode puts the stock firmware's LED states on the pins, switches
; the Driver Board off for a USB suspend and on again after it
; (suspend_watch, second page), and checks the powered board about once a
; millisecond (protocol spec, section 4.4.1, "USB suspend" and "Monitoring
; while powered").
; Uses: A, B, DPTR, R0, R6, R7 (the stock main loop keeps nothing in them
; from one pass to the next)
; Time: 18 cycles plus the return outside the pin mode (9 of them for the
; DISCON check), 18 more for the LEDs,
; 13 more while no check is due, plus about 25 for suspend_watch while
; powered; a check takes about 5 us.
; -----------------------------------------------------------------------------
on_main_loop:
        mov     DPTR, #USBCS
        movx    A, @DPTR
        jnb     ACC.BIT_DISCON, main_loop_leds
        ljmp    reconnect               ; in the second page
main_loop_leds:
        jnb     LEDS_TAKEN, main_loop_board
        lcall   show_leds               ; in the second page
main_loop_board:
        mov     A, mode_flags
        jb      ACC.BIT_DRIVER_POWER, main_loop_watch
        jnb     SUSPEND_OFF, main_loop_done
main_loop_watch:
        lcall   suspend_watch           ; in the second page
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, main_loop_done
        ajmp    monitor_if_due
main_loop_done:
        ret

; -----------------------------------------------------------------------------
; configuration - opcodes 30h..3Fh.
; Request: Opcode, SequenceNumber, ParameterLSB, ParameterMSB
; Reply:   ReturnCode, SequenceNumber
; In:  R7 = opcode
; -----------------------------------------------------------------------------
configuration:
        acall   read_argument
        jc      config_truncated_without_sequence
        mov     R6, A                   ; R6 = SequenceNumber
        acall   read_argument
        jc      config_truncated
        mov     R2, A                   ; R2 = parameter LSB
        acall   read_argument
        jc      config_truncated
        mov     R3, A                   ; R3 = parameter MSB

        ; In USB2LT48_MODE the opcode "a" bit and the SequenceNumber must be the
        ; expected ones (protocol spec, section 4.3), except for
        ; ChangeOperatingMode with RECOVERY_RESYNC, which sets both and is
        ; executed normally.
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, config_accepted
        mov     A, R7
        anl     A, #CONFIG_OPTION_MASK
        cjne    A, #OPT_CHANGE_MODE, config_check
        mov     A, R2
        jnb     ACC.BIT_RECOVERY_RESYNC, config_check
        mov     A, R7
        anl     A, #ABORT_BIT
        mov     expected_a, A
        sjmp    config_accepted
config_check:
        acall   check_abort_bit
        jc      config_discard          ; wrong a bit: no reply
        mov     A, R6
        cjne    A, expected_seq, config_sequence_error
        sjmp    config_accepted
config_discard:
        clr     C                       ; carry on with the packet
        ret
config_sequence_error:
        mov     A, #RC_SEQUENCE_ERROR
        sjmp    configuration_done

config_accepted:                        ; outside the mode too: the numbers
        mov     expected_seq, R6        ; carry on from the request that
        inc     expected_seq            ; enters it
        mov     A, R7
        anl     A, #CONFIG_OPTION_MASK

        ; Accepted in any mode
        cjne    A, #OPT_HIGH_ORDER_WORD, not_high_order_word
        mov     high_word_pending, R2   ; applies to the next operation only
        mov     high_word_pending+1, R3
        mov     A, #RC_SUCCESS
        sjmp    configuration_done
not_high_order_word:
        cjne    A, #OPT_CHANGE_MODE, not_change_mode
        acall   change_operating_mode
        sjmp    configuration_done

        ; The other options: undefined, or only accepted in USB2LT48_MODE
not_change_mode:
        cjne    A, #OPT_FIRST_UNDEFINED, check_defined
check_defined:
        jc      defined_option
        mov     A, #RC_BAD_OPCODE       ; options 6 and 7
        sjmp    configuration_done
defined_option:
        mov     R4, A                   ; R4 = option
        mov     A, mode_flags
        jb      ACC.BIT_USB2LT48, set_option
        mov     A, #RC_BAD_MODE
        sjmp    configuration_done
set_option:
        acall   set_configuration_value
        ; fall through

; A = ReturnCode, R6 = SequenceNumber.
; Send the reply. After an error, discard the rest of the packet.
configuration_done:
        acall   write_reply_byte        ; ReturnCode
        mov     R2, A                   ; keep it for finish_operation
        mov     A, R6
        acall   write_reply_byte        ; SequenceNumber
        mov     A, R2
        ajmp    finish_operation

; The packet ended inside a configuration operation, which the protocol
; forbids (operations never cross a USB packet boundary). In USB2LT48_MODE
; a cut-off operation with the wrong a bit is discarded like any other one.
config_truncated_without_sequence:
        mov     R6, #0                  ; no SequenceNumber to echo
config_truncated:
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, config_bad_packing
        acall   check_abort_bit
        jnc     config_bad_packing
        ajmp    discard_packet          ; wrong a bit: no reply
config_bad_packing:
        mov     A, #RC_BAD_PACKING
        sjmp    configuration_done

; -----------------------------------------------------------------------------
; change_operating_mode - ChangeOperatingMode (protocol spec, section 4.4.1).
; In:  R7 = opcode, R3:R2 = flags 15..0, high_word = flags 31..16
;      In USB2LT48_MODE the opcode "a" bit has already been checked (and taken over
;      for RECOVERY_RESYNC).
; Out: A = ReturnCode. After BAD_PARAMETER nothing has changed. After
;      NO_DRIVER_BOARD or LT48_UNPOWERED the FX2 is in USB2LT48_MODE on the
;      pins with the Driver Board unpowered. After EXTENSION_CORRUPT the
;      Driver Board is unpowered and nothing else has changed.
; Uses: A, B, DPTR, R0, R1, R3, R4, R5
; -----------------------------------------------------------------------------
change_operating_mode:
        ; Reserved flags 31..5 must all be zero.
        mov     A, R2
        anl     A, #MODE_RESERVED_MASK
        orl     A, R3
        orl     A, high_word
        orl     A, high_word+1
        jnz     mode_bad_parameter
        ; LT48_RESET needs USB2LT48_MODE and DRIVER_POWER (not LOOPBACK,
        ; which excludes DRIVER_POWER).
        mov     A, R2
        jnb     ACC.BIT_LT48_RESET, mode_flags_valid
        anl     A, #(MODE_USB2LT48 OR MODE_DRIVER_POWER)
        cjne    A, #(MODE_USB2LT48 OR MODE_DRIVER_POWER), mode_bad_parameter
mode_flags_valid:

        ; CHECK_EXTENSION: the CRC first, before anything is changed.
        mov     A, R2
        jnb     ACC.BIT_CHECK_EXTENSION, mode_checked
        acall   check_extension
        jc      extension_corrupt
mode_checked:
        mov     A, R2
        jb      ACC.BIT_USB2LT48, enter_mode

        ; Leave USB2LT48_MODE: DRIVER_POWER and LOOPBACK need bit 0.
        anl     A, #(MODE_DRIVER_POWER OR MODE_LOOPBACK)
        jnz     mode_bad_parameter
        acall   leave_mode
        mov     A, #RC_SUCCESS
        ret

mode_bad_parameter:
        mov     A, #RC_BAD_PARAMETER
        ret

; The CRC does not match: some of this code is damaged, so run as little
; of it as possible. A powered Driver Board is switched off at once, as
; when it has gone (driver_board_gone, written out here); the routines
; that leave the mode are not trusted.
extension_corrupt:
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, corrupt_reply
        clr     PIN_DRIVER_POWER
        mov     IOB, #IDLE_DATA_BYTE
        orl     IOA, #OEA_CONTROL_LINES
        anl     mode_flags, #(0FFh XOR MODE_DRIVER_POWER)
corrupt_reply:
        mov     A, #RC_EXTENSION_CORRUPT
        ret

; -----------------------------------------------------------------------------
; check_extension - CRC-16 over the extension's fixed bytes: the version
; block, the opcode hook's AJMP and LJMP, the main-loop hook's LJMP, and the code from
; EXT_CODE_START up to and including the stored CRC (see CRC_POLYNOMIAL).
; Out: C = 0 if the CRC matches (the result is 0000h), C = 1 if not
; Uses: A, DPTR, R0, R1, R3, R4, R5
; Time: about 130 cycles (11 us) per byte; about 20 ms for 1.8 KB.
; -----------------------------------------------------------------------------
check_extension:
        mov     R4, #LOW(CRC_INITIAL)
        mov     R5, #HIGH(CRC_INITIAL)
        mov     DPTR, #EXT_VERSION_ADDR
        mov     R0, #3                  ; version, check byte
        mov     R3, #1
        acall   crc_bytes
        mov     DPTR, #HOOK_OPCODE
        mov     R0, #2                  ; AJMP HOOK_OPCODE_LJMP
        mov     R3, #1
        acall   crc_bytes
        mov     DPTR, #HOOK_OPCODE_LJMP
        mov     R0, #3                  ; LJMP on_opcode
        mov     R3, #1
        acall   crc_bytes
        mov     DPTR, #HOOK_MAIN_LOOP
        mov     R0, #3                  ; LJMP on_main_loop
        mov     R3, #1
        acall   crc_bytes
        mov     DPTR, #EXT_CODE_START
        mov     R0, #LOW(CHECKED_CODE_BYTES)
        mov     R3, #HIGH(CHECKED_CODE_BYTES - 1) + 1
        acall   crc_bytes
        mov     A, R4
        orl     A, R5
        add     A, #0FFh                ; C = 1 unless the CRC is 0000h
        ret

; -----------------------------------------------------------------------------
; crc_bytes - add bytes of the extension to the CRC (see CRC_POLYNOMIAL).
; In:  DPTR = first byte; R0 = LOW(count), R3 = HIGH(count - 1) + 1 (a
;      "double djnz" count of 1..65536 bytes); R5:R4 = CRC so far
; Out: R5:R4 = CRC; DPTR past the last byte
; Uses: A, DPTR, R0, R1, R3, R4, R5
; Time: 15 cycles per byte plus 12 per bit, 6 more for each bit that
;       takes the polynomial: about 130 cycles per byte.
; -----------------------------------------------------------------------------
crc_bytes:
        movx    A, @DPTR
        inc     DPTR
        xrl     A, R5                   ; the byte goes into the high byte
        mov     R5, A
        mov     R1, #8
crc_next_bit:
        mov     A, R4                   ; CRC left by one bit
        add     A, R4
        mov     R4, A
        mov     A, R5
        rlc     A                       ; C = the bit shifted out
        jnc     crc_bit_done
        xrl     A, #HIGH(CRC_POLYNOMIAL)
        xch     A, R4
        xrl     A, #LOW(CRC_POLYNOMIAL)
        xch     A, R4
crc_bit_done:
        mov     R5, A
        djnz    R1, crc_next_bit
        djnz    R0, crc_bytes
        djnz    R3, crc_bytes
        ret

enter_mode:
        jnb     ACC.BIT_LOOPBACK, enter_pin_mode
        ; LOOPBACK excludes DRIVER_POWER. Coming from the pins, leave them
        ; first: the Driver Board is powered down and the pins are handed
        ; back before loopback starts (protocol spec, corner cases).
        jb      ACC.BIT_DRIVER_POWER, mode_bad_parameter
        acall   leave_mode
        acall   start_mode
        mov     last_sent_byte, #IDLE_DATA_BYTE
        mov     mode_flags, #(MODE_USB2LT48 OR MODE_LOOPBACK)
        mov     A, #RC_SUCCESS
        ret

; Entering on the pins: steps 1 to 7, then the power-up if asked for.
; Re-entering repeats the initialization but keeps the pins. A powered
; Driver Board stays powered if DRIVER_POWER is asked for again, and is
; powered down otherwise.
enter_pin_mode:
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, take_over_pins
        jb      ACC.BIT_LOOPBACK, take_over_pins
        jnb     ACC.BIT_DRIVER_POWER, pins_ready
        mov     A, R2
        jb      ACC.BIT_DRIVER_POWER, pins_ready        ; stays powered
        acall   power_down
        sjmp    pins_ready
take_over_pins:
        acall   leave_mode              ; nothing on the pins to undo here
        acall   take_pins               ; steps 1 to 5
pins_ready:
        ; Steps 1, 2 and 4 again, for a re-entry: signals idle, port D all
        ; inputs except PD1 while it powers the board, the LEDs as the
        ; stock firmware wants them (off if they could not be taken).
        acall   set_idle_levels
        lcall   show_leds               ; in the second page
        mov     A, mode_flags
        anl     A, #MODE_DRIVER_POWER
        mov     OED, A                  ; OED_DRIVER_POWER if still powered
        orl     A, #MODE_USB2LT48
        mov     mode_flags, A
        acall   start_mode              ; steps 6 and 7
        mov     lt48_unpowered, #0
        mov     lt48_power_hold, #0
        mov     lt48_power_hold+1, #0
        mov     monitor_stamp, TH0
        mov     A, mode_flags
        jb      ACC.BIT_DRIVER_POWER, pin_mode_powered  ; kept powered
        mov     A, R2
        jnb     ACC.BIT_DRIVER_POWER, pin_mode_ready
        acall   power_up                ; A = ReturnCode
        jnz     pin_mode_done
pin_mode_powered:
        mov     A, R2
        jnb     ACC.BIT_LT48_RESET, pin_mode_ready
        ljmp    lt48_reset              ; A = ReturnCode (second page)
pin_mode_ready:
        mov     A, #RC_SUCCESS
pin_mode_done:
        ret

; -----------------------------------------------------------------------------
; start_mode - steps 6 and 7 of entering USB2LT48_MODE: configuration
; defaults and the expected a; also starts timer 0 and the SOF watch.
; In:  R7 = opcode, R2 = flags 7..0
; Uses: A, B, DPTR
; -----------------------------------------------------------------------------
start_mode:
        acall   set_configuration_defaults      ; step 6
        mov     busy_pending, #0
        acall   start_timer
        clr     SUSPEND_OFF
        mov     DPTR, #USBFRAMEL
        movx    A, @DPTR
        mov     sof_frame, A
        mov     sof_idle, #0
        mov     pass_stamp, TH0
        ; Step 7: expected a = 0, or with RECOVERY_RESYNC this request's a.
        mov     A, R2
        anl     A, #MODE_RECOVERY_RESYNC
        jz      set_expected_a          ; A = 0
        mov     A, R7
        anl     A, #ABORT_BIT
set_expected_a:
        mov     expected_a, A
        ret

; -----------------------------------------------------------------------------
; leave_mode - return to SIMPLE_MODE (protocol spec, section 4.4.1, "Leaving
; USB2LT48_MODE"). From the pins: signals idle, the Driver Board powered
; down (2 ms), the pins handed back to the stock firmware. Does nothing if
; not in USB2LT48_MODE. Timer 0 is stopped, as the stock firmware left it.
; Uses: A, B, DPTR, R0, R1
; -----------------------------------------------------------------------------
leave_mode:
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, mode_left
        jb      ACC.BIT_LOOPBACK, mode_left
        acall   release_pins
mode_left:
        mov     mode_flags, #0
        clr     SUSPEND_OFF
        clr     TR0
        ret

; -----------------------------------------------------------------------------
; start_timer - start timer 0 free-running at 4 MHz (see TIMER_STEP_US).
; The stock firmware does not use timer 0 or its interrupt; the interrupt
; stays disabled (ET0 = 0). The timer may already be running (re-entering
; the pin mode), so TMOD is written once, never passing through another mode.
; Uses: A
; -----------------------------------------------------------------------------
start_timer:
        anl     CKCON, #(0FFh XOR CKCON_T0M)   ; CLKOUT / 12
        mov     A, TMOD
        anl     A, #(0FFh XOR TMOD_T0_MASK)
        orl     A, #TMOD_T0_16BIT
        mov     TMOD, A
        setb    TR0
        ret

; -----------------------------------------------------------------------------
; take_pins - take the pins over from the stock firmware (protocol spec,
; section 4.4.1, entering, steps 1 to 5). Keeps the stock port state for
; release_pins.
; Uses: A, B, DPTR, R0, R1
; -----------------------------------------------------------------------------
take_pins:
        mov     saved_ioa, IOA
        mov     saved_oea, OEA
        mov     saved_iob, IOB
        mov     saved_oeb, OEB
        mov     saved_iod, IOD
        mov     saved_oed, OED
        mov     DPTR, #GPIFIDLECTL
        movx    A, @DPTR
        mov     saved_idle_ctl, A
        ; Step 1: port D all inputs. The stock firmware drives PD0..PD2 low
        ; as simulated grounds, so PD1 powers nothing yet.
        clr     PIN_DRIVER_POWER
        mov     OED, #0
        ; Step 2: idle levels in both places that can drive the control
        ; lines: port A (about to drive) and the GPIF idle state (driving).
        acall   set_idle_levels
        orl     A, #IDLECTL_LEVELS      ; A = GPIFIDLECTL, enables unchanged
        movx    @DPTR, A
        ; Step 3: CTL0..CTL2 off, then PA0, PA1, PA3 on, in consecutive
        ; instructions: the two never drive at the same time.
        mov     A, #IDLECTL_LEVELS      ; output enables off
        movx    @DPTR, A
        orl     OEA, #OEA_SHARED_WITH_CTL
        ; Step 4: LEDs off (inputs), then taken over: open drain, following
        ; the stock firmware's LED states (leds_take).
        anl     OEA, #(0FFh XOR OEA_LEDS)
        lcall   leds_take               ; in the second page
        ; Step 5: data lines and nCommand push-pull (the stock open-collector
        ; emulation would only drive them low).
        orl     OEA, #OEA_NCOMMAND
        mov     OEB, #0FFh
        ; The pull-up transistor off (PA6, PA7 inputs): every line is driven
        ; now, and its pull-ups would feed 5V into pins driving high and lift
        ; the FX2's 3.3V rail (hardware description, section 4, footnote 5).
        ; The stock setting comes back with saved_oea in release_pins.
        anl     OEA, #(0FFh XOR OEA_PULLUPS)
        ret

; -----------------------------------------------------------------------------
; release_pins - hand the pins back to the stock firmware (protocol spec,
; section 4.4.1, leaving, steps 1 to 4).
; Uses: A, B, DPTR, R0, R1
; -----------------------------------------------------------------------------
release_pins:
        acall   set_idle_levels         ; step 1
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, release_control_lines
        acall   power_down              ; step 2, with its 2 ms
release_control_lines:
        ; Step 3: CTL0..CTL2 back with high levels and PA0, PA1, PA3 off, in
        ; consecutive instructions.
        mov     A, saved_idle_ctl
        orl     A, #IDLECTL_LEVELS
        mov     DPTR, #GPIFIDLECTL
        anl     OEA, #(0FFh XOR OEA_SHARED_WITH_CTL)
        movx    @DPTR, A
        ; Step 4: the rest of the stock state. Port A's control lines are
        ; all high now, so clearing the stock's low ones is one write.
        ; Port D last: the stock firmware drives PD0 low, which reaches
        ; nStrobe through the Driver Board's 100K resistor, and nStrobe is
        ; driven again by now.
        mov     A, saved_idle_ctl
        movx    @DPTR, A
        mov     IOB, saved_iob
        mov     OEB, saved_oeb
        mov     A, saved_ioa
        orl     A, #(0FFh XOR OEA_CONTROL_LINES)
        anl     IOA, A
        lcall   leds_give               ; LED and PA6/PA7 levels as the stock
                                        ; wants them
        mov     OEA, saved_oea
        mov     IOD, saved_iod
        mov     OED, saved_oed
        ; SOFs made up again for missed ones, as the stock firmware has it
        ; (suspend_watch sets NOSYNSOF in the pin mode).
        mov     DPTR, #USBCS
        movx    A, @DPTR
        anl     A, #(0FFh XOR USBCS_NOSYNSOF)
        movx    @DPTR, A
        ret

; -----------------------------------------------------------------------------
; set_idle_levels - every signal towards the LT48 to its idle level: data
; FFh; nStrobe, nReset, nCommand and BackMux high.
; Uses: nothing
; -----------------------------------------------------------------------------
set_idle_levels:
        mov     IOB, #IDLE_DATA_BYTE
        orl     IOA, #OEA_CONTROL_LINES
        ret

; -----------------------------------------------------------------------------
; power_up - detect the Driver Board and a powered LT48, then power the
; board (protocol spec, section 4.4.1, "Powering the Driver Board";
; hardware description, section 5). Pin mode, board unpowered, port D all
; inputs.
; Out: A = ReturnCode: RC_SUCCESS (DRIVER_POWER set in mode_flags), or
;      RC_NO_DRIVER_BOARD / RC_LT48_UNPOWERED with the power left off
; Uses: A, B, R0, R1
; -----------------------------------------------------------------------------
power_up:
        ; Step 1: PD0 must follow nStrobe through the 100K resistor, both
        ; ways and several times (a floating PD0 can read right by chance).
        ; The board is unpowered, so these strobes do not reach the LT48.
        mov     R1, #DETECT_TOGGLES
detect_next:
        clr     PIN_NSTROBE
        acall   detect_settle
        jb      PIN_DETECT, no_driver_board
        setb    PIN_NSTROBE
        acall   detect_settle
        jnb     PIN_DETECT, no_driver_board
        djnz    R1, detect_next
        ; Step 2: a powered LT48 pulls its nStrobe input high, seen on PD2.
        jnb     PIN_LT48_POWER, lt48_not_powered
        ; Step 3: power on, then let the supply settle.
        setb    PIN_DRIVER_POWER        ; output latch first, then drive
        orl     OED, #OED_DRIVER_POWER
        orl     mode_flags, #MODE_DRIVER_POWER
        mov     B, #POWER_SETTLE_STEPS
        acall   wait_timer_steps
        mov     monitor_stamp, TH0
        mov     A, #RC_SUCCESS
        ret
no_driver_board:
        setb    PIN_NSTROBE
        mov     A, #RC_NO_DRIVER_BOARD
        ret
lt48_not_powered:
        mov     A, #RC_LT48_UNPOWERED
        ret

detect_settle:
        mov     R0, #DETECT_SETTLE_LOOPS
        djnz    R0, $
        ret

; -----------------------------------------------------------------------------
; power_down - switch the Driver Board off (hardware description, section
; 5.1): signals idle, PD1 low, then 2 ms for the supply to discharge.
; Uses: A, B
; -----------------------------------------------------------------------------
power_down:
        acall   set_idle_levels
        clr     PIN_DRIVER_POWER        ; PD1 stays an output: drives low
        anl     mode_flags, #(0FFh XOR MODE_DRIVER_POWER)
        mov     B, #POWER_SETTLE_STEPS
        ajmp    wait_timer_steps


; -----------------------------------------------------------------------------
; monitor_if_due - check the powered Driver Board if the last check was at
; least MONITOR_INTERVAL_STEPS ago (protocol spec, section 4.4.1,
; "Monitoring while powered"; hardware description, section 5.1).
; Only called while the board is powered and nStrobe rests high: from the
; main loop, before a data transfer on the pins, and while waiting for Busy.
; Out: if the board has gone: switched off, signals idle, DRIVER_POWER
;      cleared in mode_flags. lt48_unpowered = 1 if PD2 is low, and stays 1
;      until PD2 has been high for POWER_GOOD_CHECKS checks; else 0.
; Uses: A, R0
; Time: 13 cycles plus the return if no check is due; a check takes 5 us.
; -----------------------------------------------------------------------------
monitor_if_due:
        mov     A, TH0
        clr     C
        subb    A, monitor_stamp
        add     A, #(256 - MONITOR_INTERVAL_STEPS)      ; C = 1 if due
        jc      monitor_check
        ret
monitor_check:
        mov     monitor_stamp, TH0
        ; Pull PD0 low for a moment. With the board there, the 100K
        ; resistor brings it back to nStrobe's high level within a few us.
        clr     PIN_DETECT              ; output latch 0; PD0 is an input
        orl     OED, #OED_DETECT
        anl     OED, #(0FFh XOR OED_DETECT)
        mov     R0, #MONITOR_SETTLE_LOOPS
        djnz    R0, $
        jnb     PIN_DETECT, driver_board_gone
        ; The LT48's power on PD2: only reported, nothing is endangered.
        ; Once it is back, it counts as powered only after the hold.
        jb      PIN_LT48_POWER, lt48_power_seen
        mov     lt48_unpowered, #1
        mov     lt48_power_hold, #LOW(POWER_GOOD_CHECKS)
        mov     lt48_power_hold+1, #HIGH(POWER_GOOD_CHECKS)
        ret
lt48_power_seen:
        mov     A, lt48_power_hold
        orl     A, lt48_power_hold+1
        jz      lt48_power_good
        mov     A, lt48_power_hold      ; one check less (16-bit)
        jnz     lt48_hold_low
        dec     lt48_power_hold+1
lt48_hold_low:
        dec     lt48_power_hold
        ret                             ; still counts as unpowered
lt48_power_good:
        mov     lt48_unpowered, #0
        ret
driver_board_gone:
        ; Another device may hold pin 22 (PD1) at ground: off at once.
        clr     PIN_DRIVER_POWER
        acall   set_idle_levels
        anl     mode_flags, #(0FFh XOR MODE_DRIVER_POWER)
        ret

; -----------------------------------------------------------------------------
; wait_timer_steps - wait until timer 0 has made B steps of 64 us: at least
; (B - 1) x 64 us, since the first step can come at once.
; In:  B = steps (1..255); timer 0 running
; Uses: A, B
; -----------------------------------------------------------------------------
wait_timer_steps:
        mov     last_timer_step, TH0
wait_next_step:
        mov     A, TH0
        clr     C
        subb    A, last_timer_step
        jz      wait_next_step
        xch     A, B                    ; A = steps to go, B = steps passed
        clr     C
        subb    A, B
        jc      wait_steps_done
        jz      wait_steps_done
        xch     A, B                    ; B = steps to go, A = steps passed
        add     A, last_timer_step
        mov     last_timer_step, A
        sjmp    wait_next_step
wait_steps_done:
        ret

; -----------------------------------------------------------------------------
; set_configuration_defaults - reset every configuration value (protocol
; spec, section 4.4.1, step 6).
; Uses: A, B
; -----------------------------------------------------------------------------
set_configuration_defaults:
        mov     busy_timeout,   #LOW(DEFAULT_BUSY_TIMEOUT_LOW)
        mov     busy_timeout+1, #HIGH(DEFAULT_BUSY_TIMEOUT_LOW)
        mov     busy_timeout+2, #LOW(DEFAULT_BUSY_TIMEOUT_HIGH)
        mov     busy_timeout+3, #HIGH(DEFAULT_BUSY_TIMEOUT_HIGH)
        mov     ignore_bits, #DEFAULT_IGNORE_BITS
        mov     check_period,    #LOW(DEFAULT_CHECK_PERIOD)
        mov     check_period+1,  #HIGH(DEFAULT_CHECK_PERIOD)
        mov     period_reload,   #LOW(DEFAULT_CHECK_PERIOD)
        DJNZ_HIGH DEFAULT_CHECK_PERIOD, period_reload+1
        mov     strobes_left,    #LOW(DEFAULT_STROBES_LEFT)
        DJNZ_HIGH DEFAULT_STROBES_LEFT, strobes_left+1
        mov     high_word_pending, #0   ; already 0 here; kept for clarity
        mov     high_word_pending+1, #0
        IF DEFAULT_LOOPBACK_BUSY <> 0
        $ERROR (the default LoopbackBusyDuration must be 0: no steps)
        ENDIF
        mov     loopback_busy_steps, #0
        mov     loopback_busy_steps+1, #0
        ajmp    set_busy_timeout_steps

; -----------------------------------------------------------------------------
; set_configuration_value - options 2..6, in USB2LT48_MODE.
; In:  R4 = option (OPT_BUSY_TIMEOUT..OPT_LOOPBACK_BUSY),
;      R3:R2 = parameter, high_word = HighOrderWordForNext (0 if none)
; Out: A = ReturnCode. Nothing is changed unless it is RC_SUCCESS.
; Uses: A, B, R2, R3
; -----------------------------------------------------------------------------
set_configuration_value:
        mov     A, R4
        cjne    A, #OPT_BUSY_TIMEOUT, not_busy_timeout
        ; BusyDurationTimeout: 32 bits, any value.
        mov     busy_timeout, R2
        mov     busy_timeout+1, R3
        mov     busy_timeout+2, high_word
        mov     busy_timeout+3, high_word+1
        acall   set_busy_timeout_steps
        mov     A, #RC_SUCCESS
        ret

not_busy_timeout:
        ; The other options are word values: a non-zero HighOrderWordForNext
        ; is not supported (protocol spec, section 4.4).
        mov     A, high_word
        orl     A, high_word+1
        jnz     value_bad_parameter
        mov     A, R4
        cjne    A, #OPT_IGNORE_BITS, not_ignore_bits
        ; AssertionCheckIgnoreBits: only the low byte means anything; the
        ; parameter's high byte is ignored (section 4.2).
        mov     ignore_bits, R2
        mov     A, #RC_SUCCESS
        ret

not_ignore_bits:
        cjne    A, #OPT_LOOPBACK_BUSY, not_loopback_busy

        ; LoopbackBusyDuration: only in loopback. Also ends a simulated Busy
        ; that is still pending.
        mov     A, mode_flags
        jnb     ACC.BIT_LOOPBACK, value_bad_parameter
        acall   set_loopback_busy_steps
        mov     busy_pending, #0
        mov     A, #RC_SUCCESS
        ret

not_loopback_busy:
        cjne    A, #OPT_CHECK_PERIOD, set_check_counter

        ; AssertionCheckPeriod: 1..65535; also restarts the counter.
        mov     A, R2
        orl     A, R3
        jz      value_bad_parameter
        mov     check_period, R2
        mov     check_period+1, R3
        acall   set_strobes_left        ; the whole period to go
        mov     period_reload, strobes_left
        mov     period_reload+1, strobes_left+1
        ret

set_check_counter:
        ; AssertionCheckCounter: 0..AssertionCheckPeriod.
        ; What is kept is period - counter, the strobes until the next test;
        ; it borrows if counter > period.
        clr     C
        mov     A, check_period
        subb    A, R2
        mov     R2, A
        mov     A, check_period+1
        subb    A, R3
        mov     R3, A
        jc      value_bad_parameter
        ; fall through

; strobes_left = R3:R2 strobes, as a djnz count (DJNZ_HIGH). A = RC_SUCCESS.
set_strobes_left:
        mov     strobes_left, R2
        mov     A, R2
        jz      strobes_left_high
        inc     R3
strobes_left_high:
        mov     strobes_left+1, R3
        mov     A, #RC_SUCCESS
        ret

value_bad_parameter:
        mov     A, #RC_BAD_PARAMETER
        ret

; -----------------------------------------------------------------------------
; set_busy_timeout_steps - convert BusyDurationTimeout into TH0 steps:
; count x BUSY_TIMEOUT_SCALE us / TIMER_STEP_US, plus one step, because the
; first step of a wait can come at once. The wait therefore lasts at least
; count x BUSY_TIMEOUT_SCALE microseconds, and at most 128 us longer.
; In:  busy_timeout
; Out: busy_timeout_steps
; Uses: A, B
; -----------------------------------------------------------------------------
set_busy_timeout_steps:
        mov     busy_timeout_steps,   busy_timeout
        mov     busy_timeout_steps+1, busy_timeout+1
        mov     busy_timeout_steps+2, busy_timeout+2
        mov     busy_timeout_steps+3, busy_timeout+3
        mov     B, #BUSY_TIMEOUT_SHIFT
shift_timeout_right:
        clr     C
        mov     A, busy_timeout_steps+3
        rrc     A
        mov     busy_timeout_steps+3, A
        mov     A, busy_timeout_steps+2
        rrc     A
        mov     busy_timeout_steps+2, A
        mov     A, busy_timeout_steps+1
        rrc     A
        mov     busy_timeout_steps+1, A
        mov     A, busy_timeout_steps
        rrc     A
        mov     busy_timeout_steps, A
        djnz    B, shift_timeout_right
        ; Plus one; cannot overflow after the shift.
        mov     A, busy_timeout_steps
        add     A, #1
        mov     busy_timeout_steps, A
        mov     A, busy_timeout_steps+1
        addc    A, #0
        mov     busy_timeout_steps+1, A
        mov     A, busy_timeout_steps+2
        addc    A, #0
        mov     busy_timeout_steps+2, A
        mov     A, busy_timeout_steps+3
        addc    A, #0
        mov     busy_timeout_steps+3, A
        ret

; -----------------------------------------------------------------------------
; set_loopback_busy_steps - store LoopbackBusyDuration as TH0 steps.
; 0 (no Busy) and LOOPBACK_BUSY_NEVER are kept as they are. Any other D
; becomes D / 64 + 2 steps: one for the part of D below a whole step, one
; because the first step of a wait can come at once. Busy then stays high
; at least D microseconds, and less than D + 192.
; In:  R3:R2 = LoopbackBusyDuration in microseconds
; Out: loopback_busy_steps
; Uses: A, B, R2, R3
; -----------------------------------------------------------------------------
set_loopback_busy_steps:
        mov     A, R2
        orl     A, R3
        jz      store_loopback_busy     ; 0: no simulated Busy
        mov     A, R2
        anl     A, R3
        cpl     A
        jz      store_loopback_busy     ; FFFFh: never clears
        mov     B, #LOOPBACK_BUSY_SHIFT
shift_loopback_busy_right:
        clr     C
        mov     A, R3
        rrc     A
        mov     R3, A
        mov     A, R2
        rrc     A
        mov     R2, A
        djnz    B, shift_loopback_busy_right
        mov     A, R2                   ; plus two; at most 1025 in all
        add     A, #2
        mov     R2, A
        mov     A, R3
        addc    A, #0
        mov     R3, A
store_loopback_busy:
        mov     loopback_busy_steps, R2
        mov     loopback_busy_steps+1, R3
        ret

; -----------------------------------------------------------------------------
; data_transfer - opcodes 40h..FFh.
; Request: Opcode, SequenceNumber, PacketLength, StrobeCount, OutBytes...
; Reply:   ReturnCode, SequenceNumber, PacketLength, StrobeCount, InBytes...
; In:  R7 = opcode
; Outside USB2LT48_MODE: BAD_MODE. In USB2LT48_MODE with the wrong a bit:
; stepped over without a reply. Otherwise checked (BAD_PACKING; on the pins
; also NO_DRIVER_BOARD and LT48_UNPOWERED) and then executed.
; Every error found before executing has StrobeCount 0 in its reply. Every
; error discards the rest of the packet.
; -----------------------------------------------------------------------------
data_transfer:
        acall   read_argument           ; SequenceNumber
        mov     R6, A
        jc      data_truncated_without_sequence
        mov     A, mode_flags
        jb      ACC.BIT_USB2LT48, data_in_mode
        mov     A, #RC_BAD_MODE
        sjmp    data_error_reply

data_truncated_without_sequence:
        mov     R6, #0                  ; no SequenceNumber to echo
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, data_bad_packing
        acall   check_abort_bit
        jnc     data_bad_packing
        ajmp    discard_packet          ; wrong a bit: no reply

data_in_mode:
        acall   check_abort_bit
        jnc     data_check
        ; Wrong a bit: step over PacketLength and the bytes it counts.
        acall   read_argument           ; PacketLength
        jc      data_discard
        mov     R4, A
        ajmp    skip_arguments          ; C = 1 if the packet ended first
data_discard:
        ajmp    discard_packet

        ; ---- Checks before anything is executed (section 4.7.2) ----
data_check:
        mov     A, R6                   ; the numbers count up (section 4.3)
        cjne    A, expected_seq, data_sequence_error
        inc     expected_seq
        acall   read_argument           ; PacketLength: StrobeCount + OutBytes
        jc      data_bad_packing
        jz      data_bad_packing
        dec     A
        mov     R4, A                   ; R4 = number of OutBytes
        acall   read_argument           ; StrobeCount
        jc      data_bad_packing
        mov     strobe_count, A
        ; Strobes need at least one OutByte: once they are used up, the
        ; last one is sent again (next_out_byte). Only an operation without
        ; strobes may come without OutBytes.
        jz      out_bytes_ok
        mov     A, R4
        jz      data_bad_packing
out_bytes_ok:
        acall   check_arguments_left    ; all OutBytes in this USB packet?
        jc      data_bad_packing
        acall   get_receive_schedule    ; the three read actions, max InBytes
        jc      data_bad_packing        ; more than 254 InBytes
        acall   check_reply_space
        jc      data_bad_packing
        mov     A, mode_flags
        jnb     ACC.BIT_LOOPBACK, data_on_pins
        ajmp    execute_operation

        ; On the pins the Driver Board must be powered and the LT48 on.
data_on_pins:
        jnb     SUSPEND_OFF, data_power_check
        TRACE_COUNT 3
        lcall   power_up_after_suspend  ; a packet: the bus is back (second
        mov     A, mode_flags           ; page; keeps R0, R1, B)
data_power_check:
        jnb     ACC.BIT_DRIVER_POWER, data_no_driver_board
        acall   monitor_if_due
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, data_no_driver_board
        mov     A, lt48_unpowered
        jnz     data_lt48_unpowered
        ajmp    execute_operation
data_no_driver_board:
        mov     A, #RC_NO_DRIVER_BOARD
        sjmp    data_error_reply
data_lt48_unpowered:
        mov     A, #RC_LT48_UNPOWERED
        sjmp    data_error_reply

data_sequence_error:
        mov     A, #RC_SEQUENCE_ERROR   ; a packet before this one was lost
        sjmp    data_error_reply

data_bad_packing:
        mov     A, #RC_BAD_PACKING
        ; fall through

; A = ReturnCode, R6 = SequenceNumber. Reply with StrobeCount 0.
data_error_reply:
        mov     R2, A
        acall   write_reply_byte        ; ReturnCode
        mov     A, R6
        acall   write_reply_byte        ; SequenceNumber
        mov     A, #1
        acall   write_reply_byte        ; PacketLength: just the StrobeCount
        clr     A
        acall   write_reply_byte        ; StrobeCount: no strobes produced
        mov     A, R2
        ajmp    finish_operation

; -----------------------------------------------------------------------------
; execute_operation - run a checked data transfer operation, on the pins or
; in LOOPBACK (protocol spec, sections 4.5 and 4.7.2; 4.4.1 "Loopback").
; In loopback no pin is touched: each strobed byte becomes the last sent
; byte, every read returns it, and each strobe sets the simulated Busy.
; In:  R7 = opcode, R6 = SequenceNumber, R4 = number of OutBytes (all in the
;      packet), strobe_count, over/mid/last_action, receive_fill set
; Out: reply written; C as for finish_operation
; Uses: A, B, R0..R6, DPTR
;
; Registers while running:
;   R5 = strobes still to produce   R4 = OutBytes not read yet
;   R3 = byte being sent            R2 = InBytes in the reply
;   R6 = nCommand level for the next strobe (pins only)
;   DPTR = the reply header, backpatched at the end
; -----------------------------------------------------------------------------
execute_operation:
        ; Reply header. PacketLength and StrobeCount are only known at the
        ; end (an abort cuts the operation short), so keep the header's
        ; address and fill it in last.
        mov     DPL, AUTOPTRL2
        mov     DPH, AUTOPTRH2
        mov     R0, #LOW(XAUTODAT2)     ; (write_reply_byte, inline)
        mov     A, #RC_SUCCESS
        movx    @R0, A                  ; ReturnCode (backpatched)
        mov     A, R6
        movx    @R0, A                  ; SequenceNumber
        movx    @R0, A                  ; PacketLength (backpatched)
        movx    @R0, A                  ; StrobeCount (backpatched)
        mov     R2, #0
        mov     R5, strobe_count
        mov     R3, #IDLE_DATA_BYTE
        mov     array_test_byte, #0     ; ArrayTest: no test yet

        ; nCommand levels from the Command Mode options "cc" (nCommand low =
        ; command byte): the first strobe is a command byte with
        ; One_Command_Byte (10) and All_Command_Bytes (11), the others only
        ; with All_Command_Bytes.
        mov     A, R7
        rl      A                       ; cc's high bit -> bit 0
        cpl     A
        anl     A, #1
        mov     R6, A                   ; first strobe: high for 00 and 01
        mov     A, R7
        anl     A, #0C0h
        mov     command_rest, #1        ; later strobes: high but for 11
        cjne    A, #0C0h, command_levels_set
        mov     command_rest, #0
command_levels_set:

        ; "over": the byte readable before the first strobe. A plain wait
        ; on the pins with Busy already low has nothing more to do
        ; (version 0.25).
        mov     A, over_action
        cjne    A, #ACT_WAIT, over_opportunity
        mov     A, mode_flags
        jb      ACC.BIT_LOOPBACK, over_opportunity
        jnb     PIN_BUSY, over_done
over_opportunity:
        mov     A, over_action
        acall   read_opportunity
        jc      data_transfer_done      ; A = ReturnCode
over_done:
        mov     A, R5
        jz      operation_strobes_done
        mov     A, mode_flags
        jb      ACC.BIT_LOOPBACK, operation_strobe
        ajmp    strobes_on_pins         ; the pins: the tight loops below

        ; Loopback: one strobe at a time, every read opportunity through
        ; read_opportunity.
operation_strobe:
        acall   next_out_byte
        mov     last_sent_byte, R3      ; the simulated LT48 takes the byte
        mov     busy_pending, #1        ; and is busy with it
        acall   count_array_test_strobe
        djnz    R5, operation_mid
last_strobe_sent:
        ; "last": after the final strobe
        mov     A, last_action
        acall   read_opportunity
        jc      data_transfer_done
        sjmp    operation_strobes_done
operation_mid:
        ; "mid": between two strobes of this operation
        mov     A, mid_action
        acall   read_opportunity
        jc      data_transfer_done
        sjmp    operation_strobe

operation_strobes_done:
        ; The first OutByte not sent pre-conditions the data bus, without a
        ; strobe (in loopback it does not become the last sent byte). Any
        ; others are ignored.
        mov     A, R4
        jz      operation_completed
        acall   read_argument
        dec     R4
        mov     R3, A
        mov     A, mode_flags
        jb      ACC.BIT_LOOPBACK, skip_extra_out_bytes
        mov     IOB, R3
skip_extra_out_bytes:
        acall   skip_arguments
operation_completed:
        mov     A, #RC_SUCCESS
        sjmp    data_transfer_done

; -----------------------------------------------------------------------------
; data_transfer_done - backpatch the reply header and finish.
; In:  A = ReturnCode, DPTR = reply header, R2 = InBytes written,
;      R5 = strobes not produced, strobe_count
; Out: C as for finish_operation
; Uses: A, R1, DPTR
; -----------------------------------------------------------------------------
data_transfer_done:
        mov     R1, A
        mov     A, over_action          ; ArrayTest: one InByte, always
        cjne    A, #ACT_TEST_IF_DUE, done_header
        mov     A, array_test_byte
        acall   append_in_byte
done_header:
        mov     A, R1
        movx    @DPTR, A                ; ReturnCode
        inc     DPTR
        inc     DPTR
        mov     A, R2
        inc     A
        movx    @DPTR, A                ; PacketLength = StrobeCount + InBytes
        inc     DPTR
        mov     A, strobe_count
        clr     C
        subb    A, R5
        movx    @DPTR, A                ; StrobeCount actually produced
        mov     A, R1
        ajmp    finish_operation

; -----------------------------------------------------------------------------
; next_out_byte - the byte for the next strobe: the next OutByte, or the
; last one again once they are used up.
; In:  R3 = the previous byte, R4 = OutBytes not read yet
; Out: R3 = byte, R4 updated
; Uses: A, R0
; Time: 14 cycles with an OutByte left, 11 without, including the call.
; -----------------------------------------------------------------------------
next_out_byte:
        mov     A, R4
        jz      next_out_same
        acall   read_argument           ; cannot fail: checked before
        mov     R3, A
        dec     R4
next_out_same:
        ret

; -----------------------------------------------------------------------------
; strobes_on_pins - the strobes of an operation on the pins: the byte loops
; in the second code page (pins_first_strobe, version 0.23).
; -----------------------------------------------------------------------------
strobes_on_pins:
        ljmp    pins_first_strobe

; -----------------------------------------------------------------------------
; read_back_byte - the byte the LT48 returns, read on the pins right after
; Busy went low: wait T_back, read bits 3..0 (BackMux at its idle high
; level), then bits 7..4 with BackMux low; BackMux is left high. Nibbles not
; asked for are filled with 1 bits (receive_fill).
; Out: A = byte
; Uses: A, B, R1
; Time: 42 cycles (3.5 us) including the call and the return.
; -----------------------------------------------------------------------------
read_back_byte:
        DELAY_CYCLES BACK_DATA_CYCLES, R1   ; T_back after Busy low
        mov     A, IOD                  ; BackData 4..1 on PD6..PD3
        clr     PIN_BACKMUX
        rl      A
        swap    A
        anl     A, #0Fh
        mov     B, A                    ; bits 3..0
        DELAY_CYCLES BACK_MUX_CYCLES, R1    ; T_fall + T_mux
        mov     A, IOD
        setb    PIN_BACKMUX
        rl      A
        anl     A, #0F0h                ; bits 7..4
        orl     A, B
        orl     A, receive_fill
        ret

; -----------------------------------------------------------------------------
; read_opportunity - act on one read opportunity (protocol spec, 4.5 "rrr").
; Every action except "skip" first waits for Busy to clear.
; In:  A = ACT_* action, R2 = InBytes so far
; Out: C = 0 to carry on
;      C = 1 and A = ReturnCode to end the operation: a ReturnCode from
;      wait_for_not_busy (nothing read), or RC_ASSERT_FAILED (the errant
;      byte has been appended)
; Uses: A, B, R0, R1, R2
; -----------------------------------------------------------------------------
read_opportunity:
        cjne    A, #ACT_SKIP, wait_then_act
        clr     C
        ret
wait_then_act:
        mov     R1, A                   ; keep the action
        acall   wait_for_not_busy
        jnc     busy_low
        ret                             ; A = ReturnCode
busy_low:
        mov     A, R1
        cjne    A, #ACT_READ, not_read_action
        acall   received_byte
        acall   append_in_byte
        clr     C
        ret
not_read_action:
        cjne    A, #ACT_TEST, not_test_action
        sjmp    assertion_test
not_test_action:
        ; ACT_WAIT: nothing more to do
        cjne    A, #ACT_TEST_IF_DUE, nothing_read
        ; ArrayTest: test only when AssertionCheckCounter has reached
        ; AssertionCheckPeriod (section 4.2), then start counting again.
        mov     A, strobes_left
        orl     A, strobes_left+1
        jnz     nothing_read
        mov     strobes_left, period_reload
        mov     strobes_left+1, period_reload+1
        ; The byte tested becomes the reply's one InByte, passed or not
        ; (appended by data_transfer_done; section 4.2, version 0.26).
        acall   received_byte
        mov     array_test_byte, A
        sjmp    test_the_byte
assertion_test:
        ; Pass if every pass/fail bit (a 0 in AssertionCheckIgnoreBits)
        ; is 1. The errant byte is returned unmasked.
        acall   received_byte
        mov     B, A
        orl     A, ignore_bits
        cpl     A
        jz      nothing_read            ; all bits 1: passed
        mov     A, B
        acall   append_in_byte
        sjmp    assertion_failed
test_the_byte:                          ; ArrayTest: A = the byte, kept
        orl     A, ignore_bits
        cpl     A
        jz      nothing_read
assertion_failed:
        mov     A, #RC_ASSERT_FAILED
        setb    C
        ret
nothing_read:
        clr     C
        ret

; -----------------------------------------------------------------------------
; wait_for_not_busy - wait until Busy is low, or until BusyDurationTimeout
; has passed (protocol spec, section 4.1).
; On the pins, the powered Driver Board is also checked while Busy stays
; high (section 4.4.1, "Monitoring while powered").
; In loopback Busy is the simulated one (section 4.4.1): a strobe sets
; busy_pending; the wait then sees Busy high for loopback_busy_steps TH0
; steps (never, with LOOPBACK_BUSY_NEVER). After a timeout busy_pending stays
; set, so the next wait starts again, as with a hung LT48.
; Out: C = 0: Busy is low.
;      C = 1 and A = ReturnCode: RC_BUSY_TIMEOUT; on the pins also
;      RC_NO_DRIVER_BOARD or RC_LT48_UNPOWERED.
; Uses: A, B, R0
; Time on the pins: 13 cycles plus the return if Busy is already low.
; While Busy is high it is sampled every 13 cycles (1.1 us).
; -----------------------------------------------------------------------------
wait_for_not_busy:
        mov     A, mode_flags
        jnb     ACC.BIT_LOOPBACK, wait_on_pins

        ; ---- Loopback ----
        mov     A, busy_pending
        jz      busy_is_low             ; no strobe since the last wait
        mov     A, loopback_busy_steps
        orl     A, loopback_busy_steps+1
        jz      busy_cleared            ; LoopbackBusyDuration 0

        ; Busy is high: start counting steps.
        mov     wait_busy_left,   loopback_busy_steps
        mov     wait_busy_left+1, loopback_busy_steps+1
        acall   start_wait_timeout

poll_busy:
        ; B = steps since the last poll (TH0 wraps after 256 steps, 16 ms)
        mov     A, TH0
        clr     C
        subb    A, last_timer_step
        jz      poll_busy
        mov     B, A
        add     A, last_timer_step
        mov     last_timer_step, A

        ; The simulated Busy clears when its steps are used up, unless it
        ; never clears.
        mov     A, loopback_busy_steps
        anl     A, loopback_busy_steps+1
        cpl     A
        jz      count_timeout           ; LOOPBACK_BUSY_NEVER
        clr     C
        mov     A, wait_busy_left
        subb    A, B
        mov     wait_busy_left, A
        mov     A, wait_busy_left+1
        subb    A, #0
        mov     wait_busy_left+1, A
        jc      busy_cleared            ; passed zero
        orl     A, wait_busy_left
        jz      busy_cleared            ; reached zero
count_timeout:
        acall   count_timeout_steps
        jnc     poll_busy
        mov     A, #RC_BUSY_TIMEOUT     ; C = 1, Busy still high
        ret

busy_cleared:
        mov     busy_pending, #0
busy_is_low:
        clr     C
        ret

        ; ---- On the pins ----
wait_on_pins:
        DELAY_CYCLES SEND_EXTRA_CYCLES, R0    ; long cables only
        jnb     PIN_BUSY, busy_pin_low  ; usually low at once
        acall   start_wait_timeout
poll_busy_pin:
        jnb     PIN_BUSY, busy_pin_low
        mov     A, TH0
        cjne    A, last_timer_step, busy_pin_step
        sjmp    poll_busy_pin
busy_pin_step:
        clr     C
        subb    A, last_timer_step
        mov     B, A                    ; steps since the last step seen
        add     A, last_timer_step
        mov     last_timer_step, A
        acall   count_timeout_steps
        jc      busy_pin_timed_out
        ; Busy is high, so nStrobe has been resting high: check the board.
        acall   monitor_if_due
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, busy_board_gone
        mov     A, lt48_unpowered
        jz      poll_busy_pin
        mov     A, #RC_LT48_UNPOWERED
        setb    C
        ret
busy_board_gone:
        mov     A, #RC_NO_DRIVER_BOARD
        setb    C
        ret
busy_pin_timed_out:
        mov     A, #RC_BUSY_TIMEOUT     ; C = 1
        ret
busy_pin_low:
        clr     C
        ret

; -----------------------------------------------------------------------------
; start_wait_timeout - start a Busy wait: BusyDurationTimeout in TH0 steps.
; Uses: nothing
; -----------------------------------------------------------------------------
start_wait_timeout:
        mov     wait_timeout_left,   busy_timeout_steps
        mov     wait_timeout_left+1, busy_timeout_steps+1
        mov     wait_timeout_left+2, busy_timeout_steps+2
        mov     wait_timeout_left+3, busy_timeout_steps+3
        mov     last_timer_step, TH0
        ret

; -----------------------------------------------------------------------------
; count_timeout_steps - take the steps passed off the wait's timeout.
; In:  B = TH0 steps since the last count
; Out: C = 1 when BusyDurationTimeout has run out
; Uses: A
; -----------------------------------------------------------------------------
count_timeout_steps:
        clr     C
        mov     A, wait_timeout_left
        subb    A, B
        mov     wait_timeout_left, A
        mov     A, wait_timeout_left+1
        subb    A, #0
        mov     wait_timeout_left+1, A
        mov     A, wait_timeout_left+2
        subb    A, #0
        mov     wait_timeout_left+2, A
        mov     A, wait_timeout_left+3
        subb    A, #0
        mov     wait_timeout_left+3, A
        ret

; -----------------------------------------------------------------------------
; received_byte - the byte the LT48 returns, with the Receive Nibble options
; applied (nibbles not read are filled with 1 bits). Busy is low.
; On the pins both nibbles are read (reading has no side effects in the
; LT48): read_back_byte.
; Out: A = byte
; Uses: A, B, R1
; -----------------------------------------------------------------------------
received_byte:
        mov     A, mode_flags
        jb      ACC.BIT_LOOPBACK, received_in_loopback
        ajmp    read_back_byte
received_in_loopback:
        mov     A, last_sent_byte
        orl     A, receive_fill
        ret

; -----------------------------------------------------------------------------
; append_in_byte - add A to the InBytes of the reply.
; Uses: R0, R2. A is preserved.
; -----------------------------------------------------------------------------
append_in_byte:
        acall   write_reply_byte
        inc     R2
        ret

; -----------------------------------------------------------------------------
; count_array_test_strobe - in an ArrayTest operation, count a strobe
; (strobes_left). Other operations leave the count alone. It never counts
; past 0, because every read opportunity of ArrayTest restarts it there.
; Uses: A
; -----------------------------------------------------------------------------
count_array_test_strobe:
        mov     A, over_action
        cjne    A, #ACT_TEST_IF_DUE, not_array_test
        djnz    strobes_left, not_array_test
        djnz    strobes_left+1, not_array_test
not_array_test:
        ret

; -----------------------------------------------------------------------------
; get_receive_schedule - decode the opcode's Receive Schedule and Receive
; Nibble options, and work out the largest number of InBytes the operation
; can return.
; In:  R7 = opcode, strobe_count
; Out: over_action, mid_action, last_action, receive_fill set
;      R1 = largest number of InBytes
;      C = 1 if that is more than MAX_IN_BYTES
; Uses: A, R1, DPTR
; -----------------------------------------------------------------------------
get_receive_schedule:
        ; Receive Nibble options "nn": fill the nibbles not read with 1s.
        mov     A, R7
        swap    A
        anl     A, #03h
        mov     DPTR, #nibble_fill_table
        movc    A, @A+DPTR
        mov     receive_fill, A

        ; Receive Schedule "rrr": four table bytes per schedule.
        mov     A, R7
        anl     A, #RECEIVE_SCHEDULE_MASK
        rl      A
        rl      A
        mov     R1, A
        mov     DPTR, #schedule_table
        movc    A, @A+DPTR
        mov     over_action, A
        inc     R1
        mov     A, R1
        movc    A, @A+DPTR
        mov     mid_action, A
        inc     R1
        mov     A, R1
        movc    A, @A+DPTR
        mov     last_action, A

        ; StrobeCount 0: the "over" byte is also the "last" one. FinalTest
        ; and FinalRead wait for it (as every Final schedule does) and then
        ; test or read it; FinalSkip and FinalWait only wait, as before.
        mov     A, strobe_count
        jnz     schedule_actions_done
        mov     A, R7
        anl     A, #TEST_OR_READ_MASK
        cjne    A, #FINAL_TEST_OR_READ, schedule_actions_done
        mov     over_action, last_action
schedule_actions_done:
        inc     R1
        mov     A, R1
        movc    A, @A+DPTR              ; A = MAX_IN_* rule

        ; Largest number of InBytes, from the rule and StrobeCount.
        mov     R1, #0
        cjne    A, #MAX_IN_ONE, max_in_not_one
        sjmp    max_in_is_one
max_in_not_one:
        cjne    A, #MAX_IN_STROBES, max_in_not_strobes
        mov     R1, strobe_count
        sjmp    max_in_check
max_in_not_strobes:
        cjne    A, #MAX_IN_AT_LEAST_ONE, max_in_check   ; MAX_IN_NONE
        mov     R1, strobe_count
        mov     A, R1
        jnz     max_in_check
max_in_is_one:
        mov     R1, #1
max_in_check:
        mov     A, R1
        add     A, #(255 - MAX_IN_BYTES)        ; C = 1 if R1 > MAX_IN_BYTES
        ret

; Fill for nibbles not read, indexed by "nn"
nibble_fill_table:
        DB      0FFh                    ; 00 Receive Nothing
        DB      0F0h                    ; 01 least significant nibble
        DB      00Fh                    ; 10 most significant nibble
        DB      000h                    ; 11 whole byte

; Receive Schedules, indexed by "rrr": over, mid, last, largest InBytes.
; Every assertion failure ends the operation, so test schedules return at
; most one byte.
schedule_table:
        DB      ACT_WAIT, ACT_WAIT, ACT_SKIP, MAX_IN_NONE               ; FinalSkip
        DB      ACT_WAIT, ACT_WAIT, ACT_WAIT, MAX_IN_NONE               ; FinalWait
        DB      ACT_WAIT, ACT_WAIT, ACT_TEST, MAX_IN_ONE                ; FinalTest
        DB      ACT_WAIT, ACT_WAIT, ACT_READ, MAX_IN_ONE                ; FinalRead
        DB      ACT_READ, ACT_READ, ACT_SKIP, MAX_IN_AT_LEAST_ONE       ; OverlappedSkip
        DB      ACT_READ, ACT_READ, ACT_WAIT, MAX_IN_AT_LEAST_ONE       ; OverlappedWait
        DB      ACT_TEST_IF_DUE, ACT_TEST_IF_DUE, ACT_TEST_IF_DUE, MAX_IN_ONE   ; ArrayTest
        DB      ACT_WAIT, ACT_READ, ACT_READ, MAX_IN_STROBES            ; ArrayRead

; -----------------------------------------------------------------------------
; check_reply_space - does the largest reply fit in what is left of the
; reply packet (protocol spec, section 4.7.2)?
; In:  R1 = largest number of InBytes
; Out: C = 1 if the header plus R1 InBytes do not fit
; Uses: A, B, DPTR
; Only the bulk path (reply in EP6FIFOBUF) has room for data transfers. The
; stock HID path writes its reply into an 8-byte buffer elsewhere, so a data
; transfer arriving that way always fails here.
; -----------------------------------------------------------------------------
check_reply_space:
        mov     A, AUTOPTRH2
        clr     C
        subb    A, #HIGH(EP6FIFOBUF)
        jc      no_reply_space          ; not in EP6FIFOBUF: HID path
        mov     B, A                    ; bytes used so far, high byte
        mov     DPTR, #USBCS
        movx    A, @DPTR
        jb      ACC.BIT_HSM, high_speed_room
        mov     DPTR, #(FULL_SPEED_PACKET - REPLY_HEADER_SIZE)
        sjmp    subtract_used
high_speed_room:
        mov     DPTR, #(HIGH_SPEED_PACKET - REPLY_HEADER_SIZE)
subtract_used:
        ; DPTR = room for InBytes in an empty packet, less what is used
        clr     C
        mov     A, DPL
        subb    A, AUTOPTRL2
        mov     DPL, A
        mov     A, DPH
        subb    A, B
        mov     DPH, A
        jc      no_reply_space
        clr     C
        mov     A, DPL
        subb    A, R1
        mov     A, DPH
        subb    A, #0
        ret                             ; C = 1 if R1 does not fit
no_reply_space:
        setb    C
        ret

; -----------------------------------------------------------------------------
; check_arguments_left - are R4 more argument bytes in the packet?
; In:  R4 = number of bytes needed (0..254)
; Out: C = 1 if the packet has fewer
; Uses: A
; The stock count ep2lh:ep2ll is in "double djnz" form and still includes
; the opcode: count = (ep2lh - 1) * 256 + ep2ll (ep2ll = 0 meaning 256),
; and the bytes after the current one are count - 1.
; -----------------------------------------------------------------------------
check_arguments_left:
        mov     A, ep2lh
        clr     C
        subb    A, #2
        jnc     enough_arguments        ; count >= 257
        mov     A, ep2ll
        jz      enough_arguments        ; count = 256
        clr     C
        subb    A, R4                   ; need ep2ll > R4
        jz      too_few_arguments
        ret                             ; C = 1 if ep2ll < R4
too_few_arguments:
        setb    C
        ret
enough_arguments:
        clr     C
        ret

; =============================================================================
; Helpers
; =============================================================================

; -----------------------------------------------------------------------------
; finish_operation - common end of every operation that sent a reply.
; In:  A = ReturnCode of the reply
; Out: C = 0 on RC_SUCCESS (carry on with the packet). Otherwise C = 1
;      (discard the rest of the packet) and, in USB2LT48_MODE, the expected
;      a is toggled and the SequenceNumbers start again at 0 (protocol
;      spec, section 4.3).
; Uses: A
; -----------------------------------------------------------------------------
finish_operation:
        jz      operation_succeeded
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, discard_packet
        xrl     expected_a, #ABORT_BIT
        mov     expected_seq, #0
discard_packet:
        setb    C
        ret
operation_succeeded:
        clr     C
        ret

; -----------------------------------------------------------------------------
; check_abort_bit - compare the opcode's a bit with the expected a.
; In:  R7 = opcode
; Out: C = 0 if they match, C = 1 if not
; Uses: A
; -----------------------------------------------------------------------------
check_abort_bit:
        mov     A, R7
        anl     A, #ABORT_BIT
        xrl     A, expected_a
        add     A, #0FFh                ; C = 1 if A was not zero
        ret

; -----------------------------------------------------------------------------
; skip_arguments - step over argument bytes of the current operation.
; In:  R4 = number of bytes (0..255)
; Out: C = 0 when done, C = 1 if the packet ended first
; Uses: A, R0, R4
; -----------------------------------------------------------------------------
skip_arguments:
        clr     C
        mov     A, R4
        jz      skip_done
skip_next:
        acall   read_argument
        jc      skip_done
        djnz    R4, skip_next
skip_done:
        ret

; -----------------------------------------------------------------------------
; read_argument - read the next byte of the current operation from the packet.
; Out: C = 0, A = the byte
;      C = 1 if the packet has no more bytes (A undefined)
; Uses: A, R0
; Each argument byte read is taken off the stock firmware's byte count, so
; the firmware continues after this operation when the hook returns.
; -----------------------------------------------------------------------------
read_argument:
        djnz    ep2ll, argument_available
        djnz    ep2lh, argument_available
        setb    C                       ; count reached zero: nothing left
        ret
argument_available:
        mov     R0, #LOW(XAUTODAT1)
        movx    A, @R0
        clr     C
        ret

; -----------------------------------------------------------------------------
; write_reply_byte - append A to the reply packet.
; Uses: R0. A is preserved.
; -----------------------------------------------------------------------------
write_reply_byte:
        mov     R0, #LOW(XAUTODAT2)
        movx    @R0, A
        ret

; =============================================================================
; Second code page (3000h..37FFh). ACALL/AJMP reach only within a 2 KB page,
; so the first page (EXT_CODE_START..2FFFh) holds everything on the hot
; paths and this one the rarely run LT48 reset and the LEDs. Calls between the pages
; are LCALL/LJMP. The rest of the first page is filled, so the code (and
; the CRC over it) stays one block.
; =============================================================================
first_page_end:
        IF first_page_end > EXT_CODE_START + 0800h
        $ERROR (the first code page is full: move a routine to the second)
        ENDIF
        REPT    EXT_CODE_START + 0800h - first_page_end
        DB      0FFh
        ENDM
second_page:

; -----------------------------------------------------------------------------
; test_loop_setup - before the ArrayTest loop on the pins (strobes_on_pins):
; the test masks in the BackData layout: bit j of a nibble is read on PD(j+3); a 1 where a bit is
; not tested (AssertionCheckIgnoreBits or a nibble not read, receive_fill)
; and on PD0..PD2 and PD7.
; In:  ignore_bits, receive_fill
; Out: test_mask_lo, test_mask_hi; R7 = FFh (no test made in the loops yet,
;      test_byte_back)
; Uses: A, B
; -----------------------------------------------------------------------------
test_loop_setup:
        mov     R7, #0FFh
        mov     A, ignore_bits
        orl     A, receive_fill
        mov     B, A
        anl     A, #0Fh                 ; bits 3..0 -> PD6..PD3
        rl      A
        rl      A
        rl      A
        orl     A, #87h
        mov     test_mask_lo, A
        mov     A, B
        anl     A, #0F0h                ; bits 7..4 -> PD6..PD3
        rr      A
        orl     A, #87h
        mov     test_mask_hi, A
        ret

; =============================================================================
; The byte loops on the pins (version 0.23). One loop per kind of read
; between two strobes, each with the byte fetch and the reply store inline
; and nCommand fixed for the whole loop:
;   loop_send   mid = wait: the Final schedules
;   loop_low    mid = read, bits 3..0 only (or no nibble): they come with
;               the Busy sample, one read of port D
;   loop_high   mid = read, bits 7..4 only: BackMux low during the strobe
;   loop_both   mid = read, both nibbles
;   loop_test   mid = ArrayTest: a due test decides before the strobe;
;               the strobes in between as in loop_send
; The first strobe of an operation (often the only command byte) is made
; by pins_first_strobe with its own nCommand level; the level for the
; others is set once, a hold time after its release.
;
; Pin timing (150 % of the measured averages at 2 m, in FX2 cycles;
; docs/notes/extension-notes.md, "Pin timing in FX2 cycles"):
;   strobe width >= 3, data or nCommand change -> release >= 3,
;   release -> next data or nCommand change >= 11 (hold),
;   release -> first Busy sample >= 11, Busy seen low -> bits 3..0 at once
;   (T_back 0: the same read of port D), BackMux low -> bits 7..4 >= 1.
; BackMux goes high again only after the release, while the LT48 is busy.
;
; Registers in the loops:
;   R5 = strobes still to produce     R4 = OutBytes not read yet
;   R3 = the byte for the next strobe R2 = InBytes in the reply
;   R0 = LOW(XAUTODAT1): OutBytes     R1 = LOW(XAUTODAT2): InBytes
;   R6 = poll rounds, delays, port D with bits 7..4 of a due test
;   R7 = port D with bits 3..0 of the last due test, FFh before the
;        first (the opcode is not needed any more)
;   B  = a nibble kept between reads  DPTR = the reply header (untouched)
; The packet count (ep2lh:ep2ll) is reduced once, by take_out_bytes,
; for the OutBytes the strobes take.
; Time per loop from Busy low (as seen by the FX2) to the release: see the
; emulator's measure_turnaround.py.
; =============================================================================

; -----------------------------------------------------------------------------
; pins_first_strobe - the first strobe of an operation on the pins, then the
; loop for the operation's mid action.
; In:  R5 = StrobeCount (> 0), R4 = OutBytes not read yet, R3 = the idle
;      byte, R6 = nCommand level for the first strobe, command_rest,
;      mid_action, receive_fill, ignore_bits, check_period, strobes_left
;      (not due); Busy low (the "over" opportunity waited)
; Out: all strobes sent: continues at last_strobe_sent, R5 = 0
;      ended early: continues at data_transfer_done with A = ReturnCode,
;      R5 = strobes not produced
; Uses: A, B, C, R0..R6
; -----------------------------------------------------------------------------
pins_first_strobe:
        mov     A, mid_action
        cjne    A, #ACT_TEST_IF_DUE, first_not_test
        acall   test_loop_setup
first_not_test:
        acall   take_out_bytes
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        mov     A, R4                   ; the first byte
        jz      first_byte_same
        movx    A, @R0
        mov     R3, A
        dec     R4
first_byte_same:
        mov     A, R3                   ; head start: release the bits that
        orl     A, IOB                  ; go high (Busy is low: nothing is
        mov     IOB, A                  ; being latched)
        clr     PIN_NSTROBE
        mov     IOB, R3                 ; data, while nStrobe is held low
        mov     A, R6
        rrc     A
        mov     PIN_NCOMMAND, C         ; nCommand for the first byte
        DELAY_CYCLES FIRST_SETUP_PAD, R6    ; setup after the nCommand change
        setb    PIN_NSTROBE             ; the LT48 takes the byte
        mov     A, mid_action           ; ArrayTest counts every strobe
        cjne    A, #ACT_TEST_IF_DUE, first_counted
        djnz    strobes_left, first_counted
        djnz    strobes_left+1, first_counted
first_counted:
        djnz    R5, first_more
        ljmp    last_strobe_sent
first_more:
        DELAY_CYCLES FIRST_HOLD_WAIT, R6    ; hold before nCommand changes
        mov     A, command_rest         ; nCommand for the rest: only ever
        rrc     A                       ; the same or rising (cc 10)
        mov     PIN_NCOMMAND, C
        mov     A, mid_action
        cjne    A, #ACT_READ, first_not_read
        mov     A, receive_fill
        jnz     first_one_nibble
        ajmp    both_next               ; both nibbles read
first_one_nibble:
        cjne    A, #0Fh, first_low
        ajmp    high_next               ; bits 7..4 read
first_low:
        ajmp    low_next                ; bits 3..0 read, or none
first_not_read:
        cjne    A, #ACT_TEST_IF_DUE, send_next
        mov     A, check_period+1       ; AssertionCheckPeriod 1: loop_every
        jnz     first_test
        mov     A, check_period
        cjne    A, #1, first_test
        ajmp    every_next
first_test:
        ajmp    test_first

; ---- loop_send: mid = wait --------------------------------------------------
; Critical path: Busy seen low (jnb) -> clr -> the byte -> setup -> setb.
send_busy_low:
        clr     PIN_NSTROBE
        mov     IOB, R3                 ; bits going low (the others are up)
        DELAY_CYCLES LOOP_SETUP_PAD, R6
        setb    PIN_NSTROBE             ; the LT48 takes the byte
        IFDEF SET_BUSY_PROBE            ; test builds: Busy N cycles later
        DELAY_CYCLES SET_BUSY_PROBE, R6
        mov     C, PIN_BUSY
        acall   busy_probe_count
        ENDIF
        djnz    R5, send_next
        ljmp    last_strobe_sent
send_next:
        mov     A, R4                   ; the next byte
        jz      send_same
        movx    A, @R0
        mov     R3, A
        dec     R4
send_same:
        DELAY_CYCLES SEND_HOLD_PAD, R6
        mov     A, R3                   ; head start, a hold time after the
        orl     A, IOB                  ; release: the bits going high
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6  ; long cables only (sweep)
send_poll:
        jnb     PIN_BUSY, send_busy_low
        jnb     PIN_BUSY, send_busy_low
        jnb     PIN_BUSY, send_busy_low
        djnz    R6, send_poll
        lcall   wait_on_pins            ; still busy: the full wait
        mov     R0, #LOW(XAUTODAT1)     ; (wait_on_pins uses R0)
        jnc     send_busy_low
        ljmp    data_transfer_done

; ---- loop_low: mid = read, bits 3..0 (or none) --------------------------------
; Bits 3..0 come with the Busy sample (BackMux high): A = port D.
low_busy_low:
        clr     PIN_NSTROBE
        mov     IOB, R3
        mov     B, A                    ; keep bits 3..0 (and the setup)
        setb    PIN_NSTROBE             ; the LT48 takes the next byte
        mov     A, B                    ; the byte read before the strobe
        rl      A                       ; PD6..PD3 -> bits 7..4
        swap    A
        anl     A, #0Fh
        orl     A, receive_fill
        movx    @R1, A                  ; into the reply
        inc     R2
        djnz    R5, low_next
        ljmp    last_strobe_sent
low_next:
        mov     A, R4
        jz      low_same
        movx    A, @R0
        mov     R3, A
        dec     R4
low_same:
        DELAY_CYCLES READ_HOLD_PAD, R6
        mov     A, R3                   ; head start
        orl     A, IOB
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6
low_poll:
        mov     A, IOD                  ; Busy and bits 3..0 in one read
        jnb     ACC.7, low_busy_low
        mov     A, IOD
        jnb     ACC.7, low_busy_low
        djnz    R6, low_poll
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jc      loops_failed
        mov     A, IOD                  ; Busy low: bits 3..0 valid
        sjmp    low_busy_low

loops_failed:                           ; A = ReturnCode
        ljmp    data_transfer_done

; ---- loop_high: mid = read, bits 7..4 -----------------------------------------
high_busy_low:
        clr     PIN_NSTROBE
        mov     IOB, R3
        clr     PIN_BACKMUX             ; bits 7..4
        DELAY_CYCLES BACK_MUX_WAIT, R6
        mov     A, IOD
        setb    PIN_NSTROBE             ; the LT48 takes the next byte
        setb    PIN_BACKMUX             ; back to bits 3..0 while it is busy
        rl      A                       ; PD6..PD3 -> bits 7..4
        anl     A, #0F0h
        orl     A, receive_fill
        movx    @R1, A
        inc     R2
        djnz    R5, high_next
        ljmp    last_strobe_sent
high_next:
        mov     A, R4
        jz      high_same
        movx    A, @R0
        mov     R3, A
        dec     R4
high_same:
        DELAY_CYCLES READ_HOLD_PAD, R6
        mov     A, R3
        orl     A, IOB
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6
high_poll:
        jnb     PIN_BUSY, high_busy_low
        jnb     PIN_BUSY, high_busy_low
        jnb     PIN_BUSY, high_busy_low
        djnz    R6, high_poll
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jnc     high_busy_low
        sjmp    loops_failed

; ---- loop_both: mid = read, both nibbles --------------------------------------
both_busy_low:                          ; A = port D: bits 3..0
        clr     PIN_NSTROBE
        mov     IOB, R3
        clr     PIN_BACKMUX             ; bits 7..4
        mov     B, A                    ; keep bits 3..0 (BackMux settles)
        DELAY_CYCLES BACK_MUX_EXTRA, R6
        mov     A, IOD                  ; bits 7..4
        setb    PIN_NSTROBE             ; the LT48 takes the next byte
        setb    PIN_BACKMUX
        rl      A                       ; bits 7..4 in place
        anl     A, #0F0h
        xch     A, B
        rl      A                       ; bits 3..0 in place
        swap    A
        anl     A, #0Fh
        orl     A, B
        movx    @R1, A
        inc     R2
        djnz    R5, both_next
        ljmp    last_strobe_sent
both_next:
        mov     A, R4
        jz      both_same
        movx    A, @R0
        mov     R3, A
        dec     R4
both_same:
        DELAY_CYCLES READ_HOLD_PAD, R6
        mov     A, R3
        orl     A, IOB
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6
both_poll:
        mov     A, IOD
        jnb     ACC.7, both_busy_low
        mov     A, IOD
        jnb     ACC.7, both_busy_low
        djnz    R6, both_poll
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jnc     both_resume
        ljmp    data_transfer_done
both_resume:
        mov     A, IOD
        sjmp    both_busy_low

; ---- loop_test: mid = ArrayTest ----------------------------------------------
; A due test: Busy seen low with bits 3..0 in A -> mask them while BackMux
; settles -> bits 7..4 -> test -> nStrobe low only if it passed. Each
; nibble is tested as read, ORed with 1s where nothing is tested
; (test_mask_lo/hi); the reads of the last test are kept
; for test_byte_back (version 0.26).
; The count: strobes_left; counting leaves "due" in C, which the fetch and
; the head start keep.
test_due_busy_low:                      ; A = port D: bits 3..0
        clr     PIN_BACKMUX
        mov     R7, A                   ; bits 3..0 as read (version 0.26)
        orl     A, test_mask_lo
        mov     B, A                    ; bits 3..0, masked (BackMux settles)
        DELAY_CYCLES BACK_MUX_EXTRA, R6
        mov     A, IOD                  ; bits 7..4
        mov     R6, A                   ; as read, for a failed test
        orl     A, test_mask_hi
        anl     A, B
        cpl     A                       ; 0 if every tested bit is 1
        jnz     test_failed
        clr     PIN_NSTROBE
        mov     IOB, R3
        DELAY_CYCLES LOOP_SETUP_PAD, R6
        setb    PIN_NSTROBE             ; the LT48 takes the byte
        setb    PIN_BACKMUX
        mov     array_test_byte, R6     ; the test's byte: bits 7..4 as read
        sjmp    test_released           ; (R7 bits 3..0; test_byte_back)
test_busy_low:                          ; not due: as loop_send
        clr     PIN_NSTROBE
        mov     IOB, R3
        DELAY_CYCLES LOOP_SETUP_PAD, R6
        setb    PIN_NSTROBE
test_released:
        clr     C                       ; count the strobe: due (C = 1)
        djnz    strobes_left, test_counted      ; when none are left
        djnz    strobes_left+1, test_counted
        setb    C
test_counted:
        djnz    R5, test_next
        acall   test_byte_back          ; for "last"
        ljmp    last_strobe_sent
test_first:                             ; after the first strobe (counted)
        clr     C
        mov     A, strobes_left
        orl     A, strobes_left+1
        jnz     test_next
        setb    C
test_next:                              ; C = due
        mov     A, R4
        jz      test_same
        movx    A, @R0
        mov     R3, A
        dec     R4
test_same:
        DELAY_CYCLES TEST_HOLD_PAD, R6
        mov     A, R3
        orl     A, IOB
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6
        jnc     test_not_due
        mov     strobes_left, period_reload     ; due: the count starts again
        mov     strobes_left+1, period_reload+1
test_due_poll:
        mov     A, IOD
        jnb     ACC.7, test_due_busy_low
        mov     A, IOD
        jnb     ACC.7, test_due_busy_low
        djnz    R6, test_due_poll
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jc      test_ended
        mov     A, IOD
        sjmp    test_due_busy_low
test_not_due:
        jnb     PIN_BUSY, test_busy_low
        jnb     PIN_BUSY, test_busy_low
        jnb     PIN_BUSY, test_busy_low
        djnz    R6, test_not_due
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jnc     test_busy_low
        sjmp    test_ended
test_failed:
        acall   keep_errant
        mov     A, #RC_ASSERT_FAILED
test_ended:                             ; A = ReturnCode
        acall   test_byte_back          ; A is kept
        ljmp    data_transfer_done

; ---- loop_every: ArrayTest with AssertionCheckPeriod 1 ------------------------
; Every strobe is tested, so nothing is counted: strobes_left stays at 0
; (due) from the first strobe, which is right after the last strobe too
; (the "last" opportunity tests it). After a failed test or a timeout it is
; the period again (the test that was due restarted the count). The test as
; in loop_test.
every_busy_low:                         ; A = port D: bits 3..0
        clr     PIN_BACKMUX
        mov     R7, A                   ; bits 3..0 as read (version 0.26)
        orl     A, test_mask_lo
        mov     B, A                    ; bits 3..0, masked (BackMux settles)
        DELAY_CYCLES BACK_MUX_EXTRA, R6
        mov     A, IOD                  ; bits 7..4
        mov     R6, A                   ; as read, for a failed test
        orl     A, test_mask_hi
        anl     A, B
        cpl     A                       ; 0 if every tested bit is 1
        jnz     every_failed
        clr     PIN_NSTROBE
        mov     IOB, R3
        DELAY_CYCLES LOOP_SETUP_PAD, R6
        setb    PIN_NSTROBE             ; the LT48 takes the byte
        setb    PIN_BACKMUX
        mov     array_test_byte, R6     ; the test's byte: bits 7..4 as read
        djnz    R5, every_next          ; (R7 bits 3..0; test_byte_back)
        acall   test_byte_back
        ljmp    last_strobe_sent
every_next:
        mov     A, R4
        jz      every_same
        movx    A, @R0
        mov     R3, A
        dec     R4
every_same:
        DELAY_CYCLES TEST_HOLD_PAD, R6
        mov     A, R3
        orl     A, IOB
        mov     IOB, A
        mov     R6, #FAST_POLL_ROUNDS
        DELAY_CYCLES SEND_EXTRA_CYCLES, R6
every_poll:
        mov     A, IOD
        jnb     ACC.7, every_busy_low
        mov     A, IOD
        jnb     ACC.7, every_busy_low
        djnz    R6, every_poll
        lcall   wait_on_pins
        mov     R0, #LOW(XAUTODAT1)
        mov     R1, #LOW(XAUTODAT2)
        jc      every_ended
        mov     A, IOD
        sjmp    every_busy_low
every_failed:
        acall   keep_errant
        mov     A, #RC_ASSERT_FAILED
every_ended:                            ; A = ReturnCode
        mov     strobes_left, period_reload     ; restarted by the test
        mov     strobes_left+1, period_reload+1 ; that was due
        acall   test_byte_back          ; A is kept
        ljmp    data_transfer_done

; -----------------------------------------------------------------------------
; keep_errant - after a failed test in the loops: keep the errant byte as
; read, for test_byte_back (version 0.26; before, append_errant put it into
; the reply here).
; In:  R7 = port D with bits 3..0 (the Busy sample, kept there), R6 = port
;      D with bits 7..4, BackMux low
; Out: array_test_byte = R6; BackMux high
; Uses: nothing else
; -----------------------------------------------------------------------------
keep_errant:
        setb    PIN_BACKMUX
        mov     array_test_byte, R6
        ret

; -----------------------------------------------------------------------------
; test_byte_back - on the way out of the ArrayTest loops: the last test's
; byte, from the port D reads kept in R7 and array_test_byte (if a loop
; made a test), into array_test_byte, exactly as received (put together as
; read_back_byte does: BackData 4..1 on PD6..PD3, nibbles not read filled
; with 1s).
; In:  R7 = port D with bits 3..0 (bit 7 = 1: no test in the loops; a
;      test's read has Busy low, 0), array_test_byte = port D with bits
;      7..4, receive_fill
; Out: array_test_byte; R7 = FFh
; Uses: nothing else (A and PSW are kept)
; -----------------------------------------------------------------------------
test_byte_back:
        push    ACC
        push    PSW
        mov     A, R7
        jb      ACC.7, test_byte_none
        mov     A, array_test_byte
        rl      A
        anl     A, #0F0h                ; bits 7..4
        orl     A, receive_fill
        mov     array_test_byte, A
        mov     A, R7
        rl      A
        swap    A
        anl     A, #0Fh                 ; bits 3..0
        orl     array_test_byte, A
        mov     R7, #0FFh
test_byte_none:
        pop     PSW
        pop     ACC
        ret

; -----------------------------------------------------------------------------
; take_out_bytes - before the loops: take the OutBytes the strobes will read
; (min(R4, R5); every strobe reads one while there are any) off the packet
; count ep2lh:ep2ll at once, as that many read_argument calls would. They
; are all in the packet (check_arguments_left).
; The count is in "double djnz" form: (ep2lh - 1) * 256 + ep2ll, with
; ep2ll = 0 meaning 256.
; Uses: A, B, C
; -----------------------------------------------------------------------------
take_out_bytes:
        mov     A, R4
        clr     C
        subb    A, R5
        mov     A, R4
        jc      take_count              ; fewer OutBytes than strobes
        mov     A, R5
take_count:
        jz      take_done
        mov     B, A
        mov     A, ep2ll
        jnz     take_from_low
        clr     C                       ; ep2ll = 0: 256, more than taken
        subb    A, B
        mov     ep2ll, A
        ret
take_from_low:
        clr     C
        subb    A, B
        mov     ep2ll, A
        jc      take_borrow
        jnz     take_done
take_borrow:
        dec     ep2lh                   ; through a multiple of 256
take_done:
        ret

; -----------------------------------------------------------------------------
; The adapter's LEDs in the pin mode. The stock firmware switches them by
; writing PA4/PA5 levels and drives an LED that is off high, which the pin
; mode never does (hardware description, footnote 1). So on taking the pins
; its seven LED instructions get the shadow bits as their operand: it goes
; on blinking, into RAM, and show_leds turns the shadow bits into output
; enables with the levels held at 0 (open drain: on = driving low, off =
; input). On handing the pins back the operands are restored. Nothing is
; changed unless every instruction is exactly as in the known stock build
; (usb2lpt_stock.inc), so an unknown firmware (--force-firmware) only gets
; its LEDs switched off, as before.
;
; led_instructions: per instruction the address of its opcode, the opcode,
; the stock operand and the shadow operand.
LED_ENTRY       EQU     5       ; bytes per entry
LED_COL_OPCODE  EQU     2
LED_COL_STOCK   EQU     3
LED_COL_SHADOW  EQU     4
led_instructions:
        DB      HIGH(LED_AT_1), LOW(LED_AT_1), OPC_SETB_BIT, STOCK_LED_BIT, LED_SHADOW
        DB      HIGH(LED_AT_2), LOW(LED_AT_2), OPC_CPL_BIT, STOCK_LED_BIT, LED_SHADOW
        DB      HIGH(LED_AT_3), LOW(LED_AT_3), OPC_CLR_BIT, STOCK_LED_BIT, LED_SHADOW
        DB      HIGH(LED2_AT_1), LOW(LED2_AT_1), OPC_MOV_BIT_C, STOCK_LED2_BIT, LED2_SHADOW
        DB      HIGH(LED_AT_4), LOW(LED_AT_4), OPC_CLR_BIT, STOCK_LED_BIT, LED_SHADOW
        DB      HIGH(LED2_AT_2), LOW(LED2_AT_2), OPC_SETB_BIT, STOCK_LED2_BIT, LED2_SHADOW
        DB      HIGH(LED_AT_5), LOW(LED_AT_5), OPC_SETB_BIT, STOCK_LED_BIT, LED_SHADOW
led_instructions_end:
        IF led_instructions_end - led_instructions <> STOCK_LED_INSTRUCTIONS * LED_ENTRY
        $ERROR (led_instructions must list every stock LED instruction)
        ENDIF

; -----------------------------------------------------------------------------
; leds_take - point the stock LED instructions at the shadow bits and drive
; the LEDs open drain (see above). Pin mode, from take_pins, with the LED
; pins inputs and saved_ioa holding the stock levels.
; Out: LEDS_TAKEN = 1 and the LEDs showing the stock states, or
;      LEDS_TAKEN = 0 and the LEDs off if the instructions are not the
;      known ones
; Uses: A, B, DPTR, R0, R1
; -----------------------------------------------------------------------------
leds_take:
        clr     LEDS_TAKEN
        mov     R1, #LED_COL_STOCK
        acall   leds_check
        jnc     leds_redirect
        ; Already pointing at the shadow bits: the extension was reloaded
        ; or lost while in the pin mode. The shadow bits are still current.
        mov     R1, #LED_COL_SHADOW
        acall   leds_check
        jc      leds_take_done          ; unknown: the LEDs stay off
        sjmp    leds_in_place
leds_redirect:
        mov     A, saved_ioa            ; the levels the stock firmware set
        mov     C, ACC.4
        mov     LED_SHADOW, C
        mov     C, ACC.5
        mov     LED2_SHADOW, C
        mov     R1, #LED_COL_SHADOW
        acall   leds_write
leds_in_place:
        anl     IOA, #(0FFh XOR OEA_LEDS)       ; levels 0: only ever low
        setb    LEDS_TAKEN
        acall   show_leds
leds_take_done:
        ret

; -----------------------------------------------------------------------------
; leds_give - hand the LEDs back: the stock operands restored and the stock
; levels on PA4/PA5, with both pins inputs (release_pins then restores the
; stock output enables). If the LEDs were not taken, the levels from when
; the pins were taken (saved_ioa): read-modify-writes of IOA in the mode
; have put the inputs' pin levels into those latches since. The same write
; puts back the latch levels of PA6/PA7 (the pull-up transistor, inputs in
; the mode) from saved_ioa, for the same reason.
; Uses: A, B, DPTR, R0, R1
; -----------------------------------------------------------------------------
leds_give:
        jb      LEDS_TAKEN, leds_give_taken
        mov     A, saved_ioa
        anl     A, #(OEA_LEDS OR OEA_PULLUPS)
        mov     B, A
        mov     A, IOA                  ; outputs read back their own levels
        anl     A, #(0FFh XOR (OEA_LEDS OR OEA_PULLUPS))
        orl     A, B
        mov     IOA, A                  ; one plain write
        ret
leds_give_taken:
        clr     LEDS_TAKEN
        anl     OEA, #(0FFh XOR OEA_LEDS)       ; inputs before any level rises
        mov     R1, #LED_COL_SHADOW
        acall   leds_check
        jc      leds_give_levels        ; changed by someone else: left alone
        mov     R1, #LED_COL_STOCK
        acall   leds_write
leds_give_levels:
        ; Both levels in one plain write: a bit write is a read-modify-write
        ; and would put the other LED pin's (input) level into its latch.
        mov     A, saved_ioa
        anl     A, #OEA_PULLUPS
        mov     B, A
        mov     A, IOA                  ; outputs read back their own levels
        anl     A, #(0FFh XOR OEA_PULLUPS)
        orl     A, B                    ; PA6, PA7 as the stock left them
        mov     C, LED_SHADOW
        mov     ACC.4, C
        mov     C, LED2_SHADOW
        mov     ACC.5, C
        mov     IOA, A
        ret

; -----------------------------------------------------------------------------
; leds_check - do all stock LED instructions have their opcode and the
; operand of column R1?
; In:  R1 = LED_COL_STOCK or LED_COL_SHADOW
; Out: C = 0 if all do, C = 1 if any does not
; Uses: A, B, DPTR, R0
; -----------------------------------------------------------------------------
leds_check:
        mov     R0, #0
leds_check_next:
        mov     A, #LED_COL_OPCODE
        acall   led_table_byte
        mov     B, A                    ; B = the opcode
        acall   led_address             ; DPTR = the instruction
        movx    A, @DPTR
        cjne    A, B, leds_check_failed
        mov     A, R1
        acall   led_table_byte
        mov     B, A                    ; B = the operand
        acall   led_address
        inc     DPTR
        movx    A, @DPTR
        cjne    A, B, leds_check_failed
        mov     A, R0
        add     A, #LED_ENTRY
        mov     R0, A
        cjne    R0, #(STOCK_LED_INSTRUCTIONS * LED_ENTRY), leds_check_next
        clr     C
        ret
leds_check_failed:
        setb    C
        ret

; -----------------------------------------------------------------------------
; leds_write - give all stock LED instructions the operand of column R1.
; In:  R1 = LED_COL_STOCK or LED_COL_SHADOW
; Uses: A, B, DPTR, R0
; -----------------------------------------------------------------------------
leds_write:
        mov     R0, #0
leds_write_next:
        mov     A, R1
        acall   led_table_byte
        mov     B, A
        acall   led_address
        inc     DPTR
        mov     A, B
        movx    @DPTR, A
        mov     A, R0
        add     A, #LED_ENTRY
        mov     R0, A
        cjne    R0, #(STOCK_LED_INSTRUCTIONS * LED_ENTRY), leds_write_next
        ret

; led_table_byte - A = byte A of the led_instructions entry at offset R0.
; Uses: A, DPTR
led_table_byte:
        add     A, R0
        mov     DPTR, #led_instructions
        movc    A, @A+DPTR
        ret

; led_address - DPTR = the address in the led_instructions entry at offset R0.
; Uses: A, DPTR
led_address:
        mov     A, R0
        mov     DPTR, #led_instructions
        movc    A, @A+DPTR
        push    ACC
        mov     A, R0
        inc     A
        movc    A, @A+DPTR
        mov     DPL, A
        pop     DPH
        ret

; -----------------------------------------------------------------------------
; reconnect - the PC has set DISCON in USBCS (the adapter is off the bus):
; stay off for RECONNECT_HOLD_STEPS, then connect again (protocol spec,
; section 4.4.1, "Reconnecting"). The PC uses this when its end of a bulk
; pipe is halted and its driver cannot clear the halt: the PC then builds the
; device again with new pipes. Everything else stays as it is: the extension,
; its mode and the pins.
; Holds the stock main loop while off the bus: with no SOFs the FX2 raises a
; USB suspend request, and a configured stock firmware would put the 8051 to
; sleep on it, with nothing left to clear DISCON. Before connecting again the
; stock firmware's USB state is set as after power-up (as usb_speed.a51
; does): not configured, full speed until HSGRANT, no old USB interrupt
; requests. The powered Driver Board is still checked while waiting.
; In:  entered by ljmp from on_main_loop; returns to the stock main loop
; Uses: A, B, DPTR, R0, R6, R7
; -----------------------------------------------------------------------------
reconnect:
        lcall   start_timer             ; may run already; the stock firmware
                                        ; does not use timer 0
        mov     R7, #LOW(RECONNECT_HOLD_STEPS)
        mov     R6, #HIGH(RECONNECT_HOLD_STEPS)
        mov     last_timer_step, TH0
reconnect_wait:
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, reconnect_time
        lcall   monitor_if_due
reconnect_time:
        mov     A, TH0
        clr     C
        subb    A, last_timer_step
        jz      reconnect_wait          ; no step yet
        mov     B, A                    ; steps passed
        add     A, last_timer_step
        mov     last_timer_step, A
        clr     C                       ; R6:R7 -= B
        mov     A, R7
        subb    A, B
        mov     R7, A
        mov     A, R6
        subb    A, #0
        mov     R6, A
        jc      reconnect_now
        orl     A, R7
        jnz     reconnect_wait
reconnect_now:
        mov     sof_idle, #0            ; no SOFs while off: time the gap
        mov     pass_stamp, TH0         ; from the reconnection (suspend_watch)
        mov     STOCK_CONFIGURATION, #0
        clr     STOCK_HIGH_SPEED
        mov     DPTR, #USBIRQ
        mov     A, #0FFh
        movx    @DPTR, A
        mov     DPTR, #USBCS
        movx    A, @DPTR
        anl     A, #(0FFh XOR USBCS_DISCON)
        movx    @DPTR, A
        ret

; -----------------------------------------------------------------------------
; show_leds - the LED output enables from the shadow bits: an LED that is on
; drives low, one that is off is an input. Both off (inputs) if the LEDs are
; not taken.
; The PA4/PA5 output latches are cleared every time, just before the
; enables are set: on the FX2 a read-modify-write of IOA (setb, clr, orl, anl
; on any of its bits) writes the PIN level of an input back into its latch,
; and an LED pin that is off reads high (pulled up through the LED). Found on
; the adapter (v0.20 drove PA4 high); see extension-notes.md. This routine is
; the only place an LED pin becomes an output, so neither ever drives high.
; Uses: A
; Time: 18 cycles plus the call
; -----------------------------------------------------------------------------
show_leds:
        mov     A, OEA
        anl     A, #(0FFh XOR OEA_LEDS)
        jnb     LEDS_TAKEN, show_leds_set
        anl     IOA, #(0FFh XOR OEA_LEDS)       ; levels 0 (see above)
        jb      LED_SHADOW, show_led2
        orl     A, #OEA_LED
show_led2:
        jb      LED2_SHADOW, show_leds_set
        orl     A, #OEA_LED2
show_leds_set:
        mov     OEA, A
        ret

; -----------------------------------------------------------------------------
; suspend_watch - the Driver Board and USB suspend (protocol spec, section
; 4.4.1, "USB suspend"). On a suspend request the stock firmware makes every
; port pin an input, sleeps, and makes them outputs again: the lines float
; meanwhile, and on the adapter that strobed the LT48 (findings, "The
; phantom strobe of a USB suspend"). With the board off its open-collector
; outputs are off, and the LT48 sees its own pull-ups: idle.
; Powered: switched off (power_down, 2 ms) if the FX2 requests a suspend
; (USBIRQ.SUSP, read here before the stock firmware reads and clears it) or
; no SOF has come for SOF_GAP_STEPS; SUSPEND_OFF is set.
; Off with SUSPEND_OFF: powered again (power_up, its detection checks) on the
; first pass that sees a new SOF and no suspend request, and then checked
; again at once: the power-up takes over 2 ms, during which the host may
; have suspended the bus again (seen on the adapter). A data transfer
; operation powers it up as well if it comes first (power_up_after_suspend).
; In:  called by on_main_loop in the pin mode, while DRIVER_POWER or
;      SUSPEND_OFF is set; timer 0 running
; Uses: A, B, DPTR, R0
; Time: about 25 cycles while powered and nothing changes
; -----------------------------------------------------------------------------
suspend_watch:
        ; NOSYNSOF set, or the FX2 would make up the missing SOFs (and the
        ; frame numbers) and the gap would never show (seen on the
        ; adapter). Set here on every pass: a USB reset may clear it.
        ; Cleared again in release_pins: the stock firmware never sets it.
        mov     DPTR, #USBCS
        movx    A, @DPTR
        jb      ACC.BIT_NOSYNSOF, suspend_sofs_real
        orl     A, #USBCS_NOSYNSOF
        movx    @DPTR, A
suspend_sofs_real:
        mov     B, TH0                  ; the time since the last pass, added
        mov     A, B                    ; to the time without a SOF
        clr     C
        subb    A, pass_stamp
        mov     pass_stamp, B
        add     A, sof_idle
        jnc     suspend_idle_set
        mov     A, #0FFh                ; long enough: stays there
suspend_idle_set:
        mov     sof_idle, A
        mov     B, #0                   ; B = 1 if a SOF came since the last pass
        mov     DPTR, #USBFRAMEL
        movx    A, @DPTR
        cjne    A, sof_frame, suspend_sof_seen
        sjmp    suspend_check
suspend_sof_seen:
        mov     sof_frame, A
        mov     sof_idle, #0
        inc     B
suspend_check:
        mov     DPTR, #USBIRQ
        movx    A, @DPTR
        mov     C, ACC.BIT_SUSP         ; C = 1: suspend requested
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, suspend_board_off
        jc      suspend_off_request
        mov     A, sof_idle
        add     A, #(256 - SOF_GAP_STEPS)       ; C = 1 if the gap is that long
        jnc     suspend_done
        TRACE_COUNT 1
        sjmp    suspend_power_down
suspend_off_request:
        TRACE_COUNT 0
suspend_power_down:
        IFDEF SET_SUSPEND_TRACE
        mov     A, IOB
        mov     DPTR, #SUSPEND_TRACE + 5
        movx    @DPTR, A
        ENDIF
        lcall   power_down              ; in the first page
        setb    SUSPEND_OFF
suspend_done:
        ret
suspend_board_off:
        jc      suspend_done            ; still suspended
        mov     A, B
        jz      suspend_done            ; no SOF yet
        TRACE_COUNT 2
        acall   power_up_after_suspend
        ; The power-up takes over 2 ms. The host may have suspended the bus
        ; again meanwhile, and the stock firmware reads USBIRQ right after
        ; this hook: look again before returning.
        ajmp    suspend_watch

; -----------------------------------------------------------------------------
; power_up_after_suspend - the bus is back after a USB suspend: power the
; Driver Board again, with the detection checks (power_up). If they fail, the
; board stays off as after a failed power-up: data transfers get
; NO_DRIVER_BOARD or LT48_UNPOWERED.
; In:  SUSPEND_OFF set, pin mode, board off, signals idle
; Out: SUSPEND_OFF cleared; DRIVER_POWER set in mode_flags if powered
; Uses: A, DPTR (R0, R1 and B kept: called from the data transfer path)
; -----------------------------------------------------------------------------
power_up_after_suspend:
        clr     SUSPEND_OFF
        push    B
        push    AR0
        push    AR1
        lcall   set_idle_levels         ; in the first page
        lcall   power_up                ; in the first page; A = ReturnCode
        IFDEF SET_SUSPEND_TRACE
        jz      power_up_traced
        TRACE_COUNT 4
power_up_traced:
        ENDIF
        pop     AR1
        pop     AR0
        pop     B
        ret

; -----------------------------------------------------------------------------
; lt48_reset - hard-reset the LT48 and confirm that its MCU restarted
; (protocol spec, section 4.4.1, "Resetting the LT48"; parallel interface
; spec, section 5.3). An nReset pulse may reset the LT48's peripherals but
; not its MCU, so each attempt pulses nReset (RESET_PULSES times), sends a NOP
; and times Busy: a restarted MCU leaves Busy high while it boots, one that
; kept running clears it within microseconds. Then a soft reset
; (LABTOOL_OP_50, AA, 55) runs the MCU's bootstrap once more: the MCU and
; the CPLD (which decodes the peripherals' addresses) come out of the hard
; reset in an order that depends on the unit, so the bootstrap's first
; writes to the peripherals may have gone nowhere; now the CPLD is
; certainly running. A NOP after it must again keep Busy high while the
; bootstrap runs. Up to RESET_ATTEMPTS attempts; the Busy times go to
; RESET_DIAG in XRAM.
; In:  pin mode, Driver Board powered, signals idle
; Out: A = ReturnCode: RC_SUCCESS, RC_LT48_RESET_FAILED (all attempts
;      outside the window), RC_NO_DRIVER_BOARD (board gone: switched off) or
;      RC_LT48_UNPOWERED (PD2 went low; board stays powered)
; Uses: A, B, DPTR, R0, R1, R3, R4, R5
; Time: 0.57 s when the first attempt is confirmed (0.33 s to the boot,
;       0.24 s for the soft reset); at most RESET_ATTEMPTS x (74 ms + 2 x
;       450 ms), 2.92 s
; -----------------------------------------------------------------------------
lt48_reset:
        mov     DPTR, #RESET_DIAG
        clr     A
        mov     R0, #RESET_DIAG_LEN
reset_clear_diag:
        movx    @DPTR, A
        inc     DPTR
        djnz    R0, reset_clear_diag
        mov     R1, #0                  ; R1 = attempts made
reset_attempt:
        inc     R1
        mov     R0, #LOW(RESET_PULSES)          ; double djnz count in R5:R0
        mov     R5, #HIGH(RESET_PULSES - 1) + 1
reset_pulse:
        clr     PIN_NRESET
        mov     R3, #LOW(RESET_PULSE_LOOPS)
        djnz    R3, $
        setb    PIN_NRESET
        mov     R3, #LOW(RESET_PULSE_LOOPS)
        djnz    R3, $
        djnz    R0, reset_pulse
        djnz    R5, reset_pulse
        mov     R0, #RESET_SETTLE_UNITS ; let the peripherals come out of
reset_settle:                           ; reset
        mov     B, #65                  ; at least 64 steps, 4.1 ms
        lcall   wait_timer_steps        ; in the first page
        djnz    R0, reset_settle

        ; The peripheral reset clears Busy. If it stays high, this attempt
        ; failed before the NOP.
        acall   reset_start_count
reset_wait_idle:
        jnb     PIN_BUSY, reset_send_nop
        acall   reset_count_and_monitor
        jnc     reset_idle_counted
        ajmp    reset_done              ; A = ReturnCode
reset_idle_counted:
        mov     A, R5
        jnz     reset_idle_failed
        mov     A, R4
        add     A, #(256 - RESET_IDLE_STEPS)    ; C = 1 when R4 >= IDLE
        jnc     reset_wait_idle
reset_idle_failed:
        mov     R4, #LOW(RESET_BUSY_BEFORE)
        mov     R5, #HIGH(RESET_BUSY_BEFORE)
        sjmp    reset_attempt_failed

        ; The NOP, a command byte
reset_send_nop:
        mov     A, #LT48_OP_NOP
        clr     C
        acall   reset_strobe_byte
        acall   reset_start_count
reset_wait_boot:
        jnb     PIN_BUSY, reset_booted
        acall   reset_count_and_monitor
        jc      reset_done
        clr     C
        mov     A, R4
        subb    A, #LOW(RESET_MAX_STEPS)
        mov     A, R5
        subb    A, #HIGH(RESET_MAX_STEPS)
        jc      reset_wait_boot
        sjmp    reset_attempt_failed    ; too long: given up
reset_booted:
        acall   reset_store_steps
        clr     C
        mov     A, R4
        subb    A, #LOW(RESET_MIN_STEPS)
        mov     A, R5
        subb    A, #HIGH(RESET_MIN_STEPS)
        jnc     reset_confirmed         ; long enough: the MCU booted
        sjmp    reset_next_attempt
reset_attempt_failed:
        acall   reset_store_steps
reset_next_attempt:
        cjne    R1, #RESET_ATTEMPTS, reset_attempt
        mov     A, #RC_LT48_RESET_FAILED
        sjmp    reset_done
reset_confirmed:                        ; the MCU booted: now the soft reset
        acall   reset_soft
        jc      reset_done              ; A = ReturnCode: board gone
        jnz     reset_next_attempt      ; the soft reset was not confirmed
        mov     A, #RC_SUCCESS
reset_done:
        mov     DPTR, #RESET_DIAG
        xch     A, R1
        movx    @DPTR, A                ; attempts made
        inc     DPTR
        xch     A, R1
        movx    @DPTR, A                ; ReturnCode
        ret

; -----------------------------------------------------------------------------
; reset_soft - soft reset after a confirmed hard reset (see lt48_reset)
; In:  the LT48's command interpreter waiting for an opcode, Busy low
; Out: C = 1: A = ReturnCode (board gone or LT48 unpowered);
;      C = 0: A = 0 confirmed, A = 1 not confirmed. The Busy time goes to
;      RESET_DIAG_SOFT.
; Uses: A, B, DPTR, R0, R3, R4, R5
; Time: about 240 ms (T_sreset), at most 450 ms
; -----------------------------------------------------------------------------
reset_soft:
        mov     A, #LT48_OP_SOFT_RESET
        clr     C                       ; a command byte
        acall   reset_send_and_wait
        jc      reset_soft_return
        jnz     reset_soft_not_taken
        mov     A, #SOFT_RESET_KEY1
        setb    C                       ; a parameter byte
        acall   reset_send_and_wait
        jc      reset_soft_return
        jnz     reset_soft_not_taken
        mov     A, #SOFT_RESET_KEY2
        setb    C
        acall   reset_send_and_wait
        jc      reset_soft_return
        jnz     reset_soft_not_taken
        ; The bootstrap runs now; it takes the next byte only when done.
        mov     A, #LT48_OP_NOP
        clr     C
        acall   reset_strobe_byte
        acall   reset_start_count
reset_soft_wait:
        jnb     PIN_BUSY, reset_soft_booted
        acall   reset_count_and_monitor
        jc      reset_soft_return
        clr     C
        mov     A, R4
        subb    A, #LOW(RESET_MAX_STEPS)
        mov     A, R5
        subb    A, #HIGH(RESET_MAX_STEPS)
        jc      reset_soft_wait
        sjmp    reset_soft_failed       ; too long: given up
reset_soft_booted:
        clr     C
        mov     A, R4
        subb    A, #LOW(SOFT_MIN_STEPS)
        mov     A, R5
        subb    A, #HIGH(SOFT_MIN_STEPS)
        jc      reset_soft_failed       ; too short: no bootstrap ran
        acall   reset_store_soft_steps
        clr     A
        clr     C
        ret
reset_soft_not_taken:
        mov     R4, #LOW(RESET_BYTE_REFUSED)
        mov     R5, #HIGH(RESET_BYTE_REFUSED)
reset_soft_failed:
        acall   reset_store_soft_steps
        mov     A, #1
        clr     C
reset_soft_return:
        ret

; One byte to the LT48 outside the byte loops: the byte out while nStrobe is
; held low (as in the byte loops), nCommand set while it is low, then both
; back to idle. nCommand goes high right after the release: the Driver
; Board's latch holds it from the LT48 while Busy is high.
; In:  A = byte, C = nCommand level (0: a command byte)
; Uses: R3
reset_strobe_byte:
        clr     PIN_NSTROBE
        mov     PIN_NCOMMAND, C
        mov     IOB, A
        mov     R3, #RESET_STROBE_LOOPS
        djnz    R3, $
        setb    PIN_NSTROBE
        mov     R3, #RESET_STROBE_LOOPS ; T_hold; T_rise + T_send
        djnz    R3, $
        mov     IOB, #IDLE_DATA_BYTE
        setb    PIN_NCOMMAND
        ret

; Sends a byte (reset_strobe_byte) and waits up to RESET_IDLE_STEPS for the
; LT48 to take it (Busy low).
; In:  A = byte, C = nCommand level
; Out: C = 1: A = ReturnCode (board gone or LT48 unpowered);
;      C = 0: A = 0 taken, A = 1 Busy still high
; Uses: A, B, R0, R3, R4, R5
reset_send_and_wait:
        acall   reset_strobe_byte
        acall   reset_start_count
reset_taken_wait:
        jnb     PIN_BUSY, reset_taken
        acall   reset_count_and_monitor
        jc      reset_taken_return
        mov     A, R5
        jnz     reset_not_taken
        mov     A, R4
        add     A, #(256 - RESET_IDLE_STEPS)    ; C = 1 when R4 >= IDLE
        jnc     reset_taken_wait
reset_not_taken:
        mov     A, #1
        clr     C
        ret
reset_taken:
        clr     A
        clr     C
reset_taken_return:
        ret

; Stores R5:R4 as the Busy time after the soft reset (RESET_DIAG_SOFT).
; Uses: A, DPTR
reset_store_soft_steps:
        mov     DPTR, #RESET_DIAG_SOFT
        mov     A, R4
        movx    @DPTR, A
        inc     DPTR
        mov     A, R5
        movx    @DPTR, A
        ret

; R5:R4 = 0 and the timer step noted: the start of a timed Busy wait.
reset_start_count:
        mov     R4, #0
        mov     R5, #0
        mov     last_timer_step, TH0
        ret

; Adds the timer steps passed since the last call to R5:R4 (TH0 wraps every
; 16.4 ms; the callers poll far more often), then checks the powered board.
; Out: C = 1 with A = ReturnCode if the board has gone or the LT48 is
;      unpowered; else C = 0
; Uses: A, B, R0
reset_count_and_monitor:
        mov     A, TH0
        mov     B, A
        clr     C
        subb    A, last_timer_step
        mov     last_timer_step, B
        add     A, R4
        mov     R4, A
        clr     A
        addc    A, R5
        mov     R5, A
        lcall   monitor_if_due          ; in the first page
        mov     A, mode_flags
        jnb     ACC.BIT_DRIVER_POWER, reset_board_gone
        mov     A, lt48_unpowered
        jnz     reset_lt48_unpowered
        clr     C
        ret
reset_board_gone:
        mov     A, #RC_NO_DRIVER_BOARD
        setb    C
        ret
reset_lt48_unpowered:
        mov     A, #RC_LT48_UNPOWERED
        setb    C
        ret

; Stores R5:R4 as the Busy time of attempt R1 (1..RESET_ATTEMPTS).
; Uses: A, DPTR
reset_store_steps:
        mov     A, R1
        dec     A
        add     A, ACC                  ; 2 bytes per attempt
        add     A, #LOW(RESET_DIAG + 2)
        mov     DPL, A
        mov     DPH, #HIGH(RESET_DIAG)
        mov     A, R4
        movx    @DPTR, A
        inc     DPTR
        mov     A, R5
        movx    @DPTR, A
        ret

        IFDEF SET_BUSY_PROBE
; -----------------------------------------------------------------------------
; busy_probe_count - count one Busy sample of loop_send (SET_BUSY_PROBE test
; builds only)
; In:  C = Busy as sampled
; Out: the count of samples at BUSY_PROBE + 0 one higher, and if C was set
;      the count of Busy-high samples at BUSY_PROBE + 4
; Uses: A, C (DPTR kept: the reply header)
; -----------------------------------------------------------------------------
busy_probe_count:
        mov     BUSY_PROBE_HIGH, C
        push    DPL
        push    DPH
        mov     DPTR, #BUSY_PROBE
        acall   probe_count_up          ; DPTR -> BUSY_PROBE + 4
        jnb     BUSY_PROBE_HIGH, probe_counted
        acall   probe_count_up
probe_counted:
        pop     DPH
        pop     DPL
        ret

; probe_count_up - add 1 to the 32-bit little-endian count at DPTR
; Out: DPTR four bytes on.  Uses: A, C
probe_count_up:
        setb    C                       ; addc with C set adds the 1
        REPT    4
        movx    A, @DPTR
        addc    A, #0
        movx    @DPTR, A
        inc     DPTR
        ENDM
        ret
        ENDIF

; =============================================================================
; The expected CRC: the last two bytes of the code, high byte first. Written
; by tools\add_crc.py after assembling; 0000h in the assembler's output.
; Nothing may follow it.
; =============================================================================

extension_crc:
        DW      0
CHECKED_CODE_BYTES  EQU extension_crc + 2 - EXT_CODE_START
        IF extension_crc + 2 > EXT_CODE_END + 1
        $ERROR (the extension does not fit in the free code area)
        ENDIF
        IF extension_crc + 1 > (second_page OR 07FFh)
        $ERROR (the code runs past its second 2 KB page: ACALL/AJMP would not reach)
        ENDIF

        END
