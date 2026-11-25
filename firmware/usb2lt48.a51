; usb2lt48.a51 - USB2LT48 firmware extension for the stock USB2LPT FX2 firmware
;
; This module is loaded at run time into the free RAM of a USB2LPT 1.7 adapter
; (Cypress FX2, stock firmware USB2LPT2 of 2011-09-22) and hooks into the
; firmware's opcode handler. Nothing is flashed: unplugging the adapter
; restores the stock behaviour.
;
; The protocol is defined in
;   docs/specs/USB2LT48 Shim DLL to USB Protocol Specification V0.1.md
; Notes on how to write this code are in docs/notes/extension-notes.md.
;
; THIS BUILD (version 0.4) runs USB2LT48_MODE in LOOPBACK only, including
; data transfer operations and a simulated Busy. No port pin is ever touched
; by this build. Timer 0 (unused by the stock firmware) runs while in
; USB2LT48_MODE and times the Busy waits.
;
;   21h..2Fh  special functions: one parameter byte, skipped, no reply
;   30h/38h   HighOrderWordForNext: stored for the next operation, SUCCESS
;   31h/39h   ChangeOperatingMode:
;               0000h  leave USB2LT48_MODE (or stay out of it): SUCCESS
;               0005h  enter USB2LT48_MODE with LOOPBACK: configuration
;                      defaults, expected a = 0, last sent byte = FFh
;               bit 3  RECOVERY_RESYNC with either of the above
;               anything else BAD_PARAMETER. Entering without LOOPBACK
;               (the pins, DRIVER_POWER) is not implemented yet and is
;               also rejected with BAD_PARAMETER.
;   32h..35h, 3Ah..3Dh  BusyDurationTimeout, AssertionCheckIgnoreBits,
;             AssertionCheckPeriod, AssertionCheckCounter: stored in
;             USB2LT48_MODE, BAD_MODE outside it. Only BusyDurationTimeout
;             takes a HighOrderWordForNext; the others answer
;             BAD_PARAMETER to a non-zero one.
;   36h/3Eh   LoopbackBusyDuration: simulated Busy per strobe in
;             microseconds, FFFFh = never clears; BAD_PARAMETER unless in
;             loopback (BAD_MODE outside USB2LT48_MODE)
;   37h, 3Fh  undefined configuration opcode: BAD_OPCODE
;   40h..FFh  data transfer: BAD_MODE outside USB2LT48_MODE; inside it
;             executed in loopback (section 4.4.1): OutBytes and
;             StrobeCount, all eight Receive Schedules, Receive Nibble
;             options, assertion tests, the simulated Busy with
;             BusyDurationTimeout (BUSY_TIMEOUT). Command Mode "cc" has no
;             effect.
;             BAD_PACKING (before any strobe) if PacketLength is 0, if
;             there are strobes but no OutBytes, if the OutBytes run past
;             the USB packet, if the operation could return more than 254
;             InBytes, or if its largest reply would not fit in the rest of
;             the reply packet (512 bytes at high speed, 64 at full speed;
;             no room at all on the HID path).
;
; In USB2LT48_MODE every USB2LT48 opcode's a bit (bit 3) is checked against
; the expected a (protocol spec, section 4.3). An operation with the wrong a
; bit is stepped over without a reply, except ChangeOperatingMode with
; RECOVERY_RESYNC. Any error reply in USB2LT48_MODE toggles the expected a;
; every error reply discards the rest of the USB packet.
;
; Assemble with ASEM-51:  asemw usb2lt48.a51 usb2lt48.hex usb2lt48.lst
; Load with:              tools\usb2lt48_load

$INCLUDE (fx2.inc)
$INCLUDE (usb2lpt_stock.inc)

; =============================================================================
; Constants
; =============================================================================

EXT_VERSION     EQU     0004h   ; version 0.4 (high byte major, low byte minor)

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

; Opcode ranges and fields (protocol spec, section 4.5)
FIRST_CONFIG_OPCODE EQU 30h     ; 0011afff: configuration operations
FIRST_DATA_OPCODE   EQU 40h     ; cc != 00: data transfer operations
CONFIG_OPTION_MASK  EQU 07h     ; the "fff" bits of a configuration opcode
ABORT_BIT           EQU 08h     ; the "a" bit of every USB2LT48 opcode
RECEIVE_SCHEDULE_MASK EQU 07h   ; the "rrr" bits of a data transfer opcode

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
MODE_RECOVERY_RESYNC EQU 08h    ; bit 3: take this request's a bit
MODE_RESERVED_MASK  EQU 0F0h    ; bits 7..4 of the low byte must be 0
BIT_USB2LT48        EQU 0       ; bit numbers of the flags above
BIT_DRIVER_POWER    EQU 1
BIT_LOOPBACK        EQU 2
BIT_RECOVERY_RESYNC EQU 3

; Configuration defaults, set on entering USB2LT48_MODE (protocol spec,
; section 4.4.1, step 6).
; BusyDurationTimeout: 20000, the timeout the LT48 application itself uses
; by default (driver interface spec, ConfigTimeout), in the same units.
DEFAULT_BUSY_TIMEOUT_LOW  EQU 20000     ; bits 15..0 of the 32-bit count
DEFAULT_BUSY_TIMEOUT_HIGH EQU 0         ; bits 31..16
DEFAULT_IGNORE_BITS EQU 0FEh    ; only bit 0 is a pass/fail bit (section 4.2)
DEFAULT_CHECK_PERIOD EQU 1      ; test every byte read
DEFAULT_CHECK_COUNTER EQU 0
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
MAX_IN_ONE_IF_STROBES EQU 1     ; one if StrobeCount > 0, else none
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
busy_timeout:       DS  4       ; BusyDurationTimeout count, little-endian
ignore_bits:        DS  1       ; AssertionCheckIgnoreBits (low byte only)
check_period:       DS  2       ; AssertionCheckPeriod, little-endian
check_counter:      DS  2       ; AssertionCheckCounter, little-endian
last_sent_byte:     DS  1       ; loopback: the byte every read returns
; Per data transfer operation
strobe_count:       DS  1       ; StrobeCount of the request
over_action:        DS  1       ; ACT_* for the "over" read opportunity
mid_action:         DS  1       ; ACT_* between two strobes
last_action:        DS  1       ; ACT_* after the last strobe
receive_fill:       DS  1       ; 1 bits for the nibbles not read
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
more_variables_end:             ; must stay at or below 80h
        IF more_variables_end > 80h
        $ERROR (variables overflow into the stock firmware's stack)
        ENDIF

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
        AJMP    on_opcode

; =============================================================================
; Code
; =============================================================================

        CSEG AT EXT_CODE_START

; -----------------------------------------------------------------------------
; on_opcode - entry from the stock firmware for every opcode >= 21h.
; In:  A = opcode; see usb2lpt_stock.inc for the full calling convention.
; Out: C = 0 to carry on with the packet, C = 1 to discard the rest of it.
; Uses: A, R0, R2, R3, R4, R6, R7.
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

        ; Dispatch on the opcode range.
        cjne    A, #FIRST_CONFIG_OPCODE, check_range_1
check_range_1:
        jc      special_function        ; 21h..2Fh
        cjne    A, #FIRST_DATA_OPCODE, check_range_2
check_range_2:
        jc      configuration           ; 30h..3Fh
        ajmp    data_transfer           ; 40h..FFh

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

        ; In USB2LT48_MODE the a bit must match (protocol spec, section 4.3).
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, config_dispatch
        acall   check_abort_bit
        jnc     config_dispatch
        ; Wrong a bit: discard without a reply, unless this is
        ; ChangeOperatingMode with RECOVERY_RESYNC, which takes its a bit
        ; as the new expected a and is executed normally.
        mov     A, R7
        anl     A, #CONFIG_OPTION_MASK
        cjne    A, #OPT_CHANGE_MODE, config_discard
        mov     A, R2
        jnb     ACC.BIT_RECOVERY_RESYNC, config_discard
        mov     A, R7
        anl     A, #ABORT_BIT
        mov     expected_a, A
        sjmp    config_dispatch
config_discard:
        clr     C                       ; carry on with the packet
        ret

config_dispatch:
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
;      In USB2LT48_MODE the a bit has already been checked (and taken over
;      for RECOVERY_RESYNC).
; Out: A = ReturnCode. Nothing is changed unless it is RC_SUCCESS.
; Uses: A
; -----------------------------------------------------------------------------
change_operating_mode:
        ; Reserved flags 31..4 must all be zero.
        mov     A, R2
        anl     A, #MODE_RESERVED_MASK
        orl     A, R3
        orl     A, high_word
        orl     A, high_word+1
        jnz     mode_bad_parameter

        mov     A, R2
        jb      ACC.BIT_USB2LT48, enter_mode

        ; Leave USB2LT48_MODE: DRIVER_POWER and LOOPBACK need bit 0.
        anl     A, #(MODE_DRIVER_POWER OR MODE_LOOPBACK)
        jnz     mode_bad_parameter
        acall   leave_mode
        mov     A, #RC_SUCCESS
        ret

enter_mode:
        ; Only LOOPBACK is implemented. It excludes DRIVER_POWER; entering
        ; without LOOPBACK (driving the pins) comes later.
        jb      ACC.BIT_DRIVER_POWER, mode_bad_parameter
        jnb     ACC.BIT_LOOPBACK, mode_bad_parameter

        ; Re-entering repeats the whole initialization. Coming from the
        ; pin mode, leave it first (protocol spec, corner cases).
        acall   leave_mode
        acall   set_configuration_defaults      ; step 6
        mov     last_sent_byte, #IDLE_DATA_BYTE
        mov     busy_pending, #0
        acall   start_timer

        ; Step 7: expected a = 0, or with RECOVERY_RESYNC this request's a.
        mov     A, R2
        anl     A, #MODE_RECOVERY_RESYNC
        jz      set_expected_a          ; A = 0
        mov     A, R7
        anl     A, #ABORT_BIT
set_expected_a:
        mov     expected_a, A

        mov     mode_flags, #(MODE_USB2LT48 OR MODE_LOOPBACK)
        mov     A, #RC_SUCCESS
        ret

mode_bad_parameter:
        mov     A, #RC_BAD_PARAMETER
        ret

; -----------------------------------------------------------------------------
; leave_mode - return to SIMPLE_MODE (protocol spec, section 4.4.1, "Leaving
; USB2LT48_MODE"). Doing nothing if not in USB2LT48_MODE.
; Only loopback exists so far, which touches no pins, so there is nothing to
; release yet. The pin mode will add its steps here. Timer 0 is stopped, as
; the stock firmware left it.
; Uses: nothing
; -----------------------------------------------------------------------------
leave_mode:
        mov     mode_flags, #0
        clr     TR0
        ret

; -----------------------------------------------------------------------------
; start_timer - start timer 0 free-running at 4 MHz (see TIMER_STEP_US).
; The stock firmware does not use timer 0 or its interrupt; the interrupt
; stays disabled (ET0 = 0).
; Uses: nothing
; -----------------------------------------------------------------------------
start_timer:
        anl     CKCON, #(0FFh XOR CKCON_T0M)   ; CLKOUT / 12
        anl     TMOD, #(0FFh XOR TMOD_T0_MASK)
        orl     TMOD, #TMOD_T0_16BIT
        setb    TR0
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
        mov     check_counter,   #LOW(DEFAULT_CHECK_COUNTER)
        mov     check_counter+1, #HIGH(DEFAULT_CHECK_COUNTER)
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
        mov     check_counter, #0
        mov     check_counter+1, #0
        mov     A, #RC_SUCCESS
        ret

set_check_counter:
        ; AssertionCheckCounter: 0..AssertionCheckPeriod.
        ; period - counter borrows if counter > period.
        clr     C
        mov     A, check_period
        subb    A, R2
        mov     A, check_period+1
        subb    A, R3
        jc      value_bad_parameter
        mov     check_counter, R2
        mov     check_counter+1, R3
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
; stepped over without a reply. Otherwise checked (BAD_PACKING) and then
; executed; only LOOPBACK exists so far (execute_loopback).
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
        acall   read_argument           ; PacketLength: StrobeCount + OutBytes
        jc      data_bad_packing
        jz      data_bad_packing
        dec     A
        mov     R4, A                   ; R4 = number of OutBytes
        acall   read_argument           ; StrobeCount
        jc      data_bad_packing
        mov     strobe_count, A
        ; Every strobe needs an OutByte to send; only an operation without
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
        ajmp    execute_loopback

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
; execute_loopback - run a checked data transfer operation in LOOPBACK
; (protocol spec, section 4.4.1, "Loopback"). No pin is touched: each strobed
; byte becomes the last sent byte, every read returns it, and each strobe
; sets the simulated Busy (LoopbackBusyDuration).
; In:  R7 = opcode, R6 = SequenceNumber, R4 = number of OutBytes (all in the
;      packet), strobe_count, over/mid/last_action, receive_fill set
; Out: reply written; C as for finish_operation
; Uses: A, B, R0..R5, DPTR
;
; Registers while running:
;   R5 = strobes still to produce   R4 = OutBytes not read yet
;   R3 = byte being sent            R2 = InBytes in the reply
;   DPTR = the reply header, backpatched at the end
; -----------------------------------------------------------------------------
execute_loopback:
        ; Reply header. PacketLength and StrobeCount are only known at the
        ; end (an assertion failure cuts the operation short), so keep the
        ; header's address and fill it in last.
        mov     DPL, AUTOPTRL2
        mov     DPH, AUTOPTRH2
        mov     A, #RC_SUCCESS
        acall   write_reply_byte        ; ReturnCode (backpatched)
        mov     A, R6
        acall   write_reply_byte        ; SequenceNumber
        acall   write_reply_byte        ; PacketLength (backpatched)
        acall   write_reply_byte        ; StrobeCount (backpatched)
        mov     R2, #0
        mov     R5, strobe_count
        mov     R3, #IDLE_DATA_BYTE

        ; "over": the byte readable before the first strobe
        mov     A, over_action
        acall   read_opportunity
        jc      data_transfer_done      ; A = ReturnCode
        mov     A, R5
        jz      loopback_strobes_done

loopback_strobe:
        ; Next OutByte; after the last one, send the last one again.
        mov     A, R4
        jz      loopback_send
        acall   read_argument           ; cannot fail: checked before
        mov     R3, A
        dec     R4
loopback_send:
        mov     last_sent_byte, R3      ; the simulated LT48 takes the byte
        mov     busy_pending, #1        ; and is busy with it
        acall   count_array_test_strobe
        djnz    R5, loopback_mid
        ; "last": after the final strobe
        mov     A, last_action
        acall   read_opportunity
        jc      data_transfer_done
        sjmp    loopback_strobes_done
loopback_mid:
        ; "mid": between two strobes of this operation
        mov     A, mid_action
        acall   read_opportunity
        jc      data_transfer_done
        sjmp    loopback_strobe

loopback_strobes_done:
        ; The first OutByte not sent pre-conditions the data bus (no
        ; strobe, so not the last sent byte); any others are ignored.
        mov     A, R4
        jz      loopback_succeeded
        acall   read_argument
        dec     R4
        acall   skip_arguments
loopback_succeeded:
        mov     A, #RC_SUCCESS
        ; fall through

; -----------------------------------------------------------------------------
; data_transfer_done - backpatch the reply header and finish.
; In:  A = ReturnCode, DPTR = reply header, R2 = InBytes written,
;      R5 = strobes not produced, strobe_count
; Out: C as for finish_operation
; Uses: A, R1, DPTR
; -----------------------------------------------------------------------------
data_transfer_done:
        mov     R1, A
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
; read_opportunity - act on one read opportunity (protocol spec, 4.5 "rrr").
; Every action except "skip" first waits for Busy to clear.
; In:  A = ACT_* action, R2 = InBytes so far
; Out: C = 0 to carry on
;      C = 1 and A = ReturnCode to end the operation: RC_BUSY_TIMEOUT (nothing
;      read), or RC_ASSERT_FAILED (the errant byte has been appended)
; Uses: A, B, R0, R1, R2
; LOOPBACK only so far: the byte read is the last sent byte.
; -----------------------------------------------------------------------------
read_opportunity:
        cjne    A, #ACT_SKIP, wait_then_act
        clr     C
        ret
wait_then_act:
        mov     R1, A                   ; keep the action
        acall   wait_for_not_busy
        jnc     busy_low
        mov     A, #RC_BUSY_TIMEOUT
        ret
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
        mov     A, check_counter
        cjne    A, check_period, nothing_read
        mov     A, check_counter+1
        cjne    A, check_period+1, nothing_read
        mov     check_counter, #0
        mov     check_counter+1, #0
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
        mov     A, #RC_ASSERT_FAILED
        setb    C
        ret
nothing_read:
        clr     C
        ret

; -----------------------------------------------------------------------------
; wait_for_not_busy - wait until Busy is low, or until BusyDurationTimeout
; has passed (protocol spec, section 4.1).
; LOOPBACK only so far: Busy is the simulated one (section 4.4.1). A strobe
; sets busy_pending; the wait then sees Busy high for loopback_busy_steps
; TH0 steps (never, with LOOPBACK_BUSY_NEVER). After a timeout busy_pending
; stays set, so the next wait starts again, as with a hung LT48.
; Out: C = 0: Busy is low. C = 1: timed out.
; Uses: A, B
; Time: 5 cycles plus the return when no strobe is pending. While Busy is
; high, TH0 is read every 8 cycles (0.7 us), so a wait ends within about
; 3 us of the step that ends it.
; -----------------------------------------------------------------------------
wait_for_not_busy:
        mov     A, busy_pending
        jz      busy_is_low             ; no strobe since the last wait
        mov     A, loopback_busy_steps
        orl     A, loopback_busy_steps+1
        jz      busy_cleared            ; LoopbackBusyDuration 0

        ; Busy is high: start counting steps.
        mov     wait_busy_left,   loopback_busy_steps
        mov     wait_busy_left+1, loopback_busy_steps+1
        mov     wait_timeout_left,   busy_timeout_steps
        mov     wait_timeout_left+1, busy_timeout_steps+1
        mov     wait_timeout_left+2, busy_timeout_steps+2
        mov     wait_timeout_left+3, busy_timeout_steps+3
        mov     last_timer_step, TH0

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
        ; Time out when the steps of BusyDurationTimeout are used up.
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
        jnc     poll_busy
        ret                             ; C = 1: timed out, Busy still high

busy_cleared:
        mov     busy_pending, #0
busy_is_low:
        clr     C
        ret

; -----------------------------------------------------------------------------
; received_byte - the byte the LT48 returns, with the Receive Nibble options
; applied (nibbles not read are filled with 1 bits).
; Out: A = byte
; Uses: A
; -----------------------------------------------------------------------------
received_byte:
        mov     A, last_sent_byte       ; LOOPBACK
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
; count_array_test_strobe - in an ArrayTest operation, count a strobe in
; AssertionCheckCounter. Other operations leave the counter alone. The
; counter never passes AssertionCheckPeriod, because every read opportunity
; of ArrayTest resets it when it gets there.
; Uses: A
; -----------------------------------------------------------------------------
count_array_test_strobe:
        mov     A, over_action
        cjne    A, #ACT_TEST_IF_DUE, not_array_test
        inc     check_counter
        mov     A, check_counter
        jnz     not_array_test
        inc     check_counter+1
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
        cjne    A, #MAX_IN_ONE_IF_STROBES, max_in_not_one_if
        mov     A, strobe_count
        jz      max_in_check
        sjmp    max_in_is_one
max_in_not_one_if:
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
        DB      ACT_WAIT, ACT_WAIT, ACT_TEST, MAX_IN_ONE_IF_STROBES     ; FinalTest
        DB      ACT_WAIT, ACT_WAIT, ACT_READ, MAX_IN_ONE_IF_STROBES     ; FinalRead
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
;      a is toggled (protocol spec, section 4.3).
; Uses: A
; -----------------------------------------------------------------------------
finish_operation:
        jz      operation_succeeded
        mov     A, mode_flags
        jnb     ACC.BIT_USB2LT48, discard_packet
        xrl     expected_a, #ABORT_BIT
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

        END
