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
; THIS BUILD (version 0.1) is the minimal first step. It answers every
; opcode the stock firmware passes on, but does not yet implement
; USB2LT48_MODE:
;   21h..2Fh  special functions: one parameter byte, skipped, no reply
;   30h/38h   HighOrderWordForNext: stored, SUCCESS
;   31h/39h   ChangeOperatingMode: "leave mode" (value 0) gives SUCCESS,
;             anything else BAD_PARAMETER (entering the mode comes next)
;   32h..35h, 3Ah..3Dh  defined configuration opcodes: BAD_MODE
;   36h, 37h, 3Eh, 3Fh  undefined configuration opcodes: BAD_OPCODE
;   40h..FFh  data transfer opcodes: BAD_MODE
;
; Assemble with ASEM-51:  asemw usb2lt48.a51 usb2lt48.hex usb2lt48.lst
; Load with:              tools\usb2lt48_load

$INCLUDE (fx2.inc)
$INCLUDE (usb2lpt_stock.inc)

; =============================================================================
; Constants
; =============================================================================

EXT_VERSION     EQU     0001h   ; version 0.1 (high byte major, low byte minor)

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

; Configuration options (the "fff" field)
OPT_HIGH_ORDER_WORD EQU 0       ; HighOrderWordForNext
OPT_CHANGE_MODE     EQU 1       ; ChangeOperatingMode
OPT_FIRST_UNDEFINED EQU 6       ; options 6 and 7 are undefined

; =============================================================================
; Variables (internal RAM 08h..1Fh, register banks 1..3, unused by the stock
; firmware; the stock firmware clears them at power-up)
; =============================================================================

        DSEG AT 08h
high_word_pending:  DS  2       ; set by HighOrderWordForNext (LSB, MSB)
high_word:          DS  2       ; the value that applies to this operation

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
; Uses: A, R0, R2, R3, R6, R7.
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
; -----------------------------------------------------------------------------
configuration:
        acall   read_argument
        jc      truncated_without_sequence
        mov     R6, A                   ; R6 = SequenceNumber
        acall   read_argument
        jc      truncated_configuration
        mov     R2, A                   ; R2 = parameter LSB
        acall   read_argument
        jc      truncated_configuration
        mov     R3, A                   ; R3 = parameter MSB

        mov     A, R7
        anl     A, #CONFIG_OPTION_MASK

        cjne    A, #OPT_HIGH_ORDER_WORD, not_high_order_word
        mov     high_word_pending, R2   ; applies to the next operation only
        mov     high_word_pending+1, R3
        mov     A, #RC_SUCCESS
        sjmp    configuration_done

not_high_order_word:
        cjne    A, #OPT_CHANGE_MODE, not_change_mode
        ; ChangeOperatingMode, 32 flag bits: high_word (bits 31..16) and
        ; R3:R2 (bits 15..0). This build is never in USB2LT48_MODE, so
        ; "leave the mode" (all bits zero) succeeds and does nothing.
        ; Entering the mode is not implemented yet.
        mov     A, R2
        orl     A, R3
        orl     A, high_word
        orl     A, high_word+1
        jnz     change_mode_not_supported
        mov     A, #RC_SUCCESS
        sjmp    configuration_done
change_mode_not_supported:
        mov     A, #RC_BAD_PARAMETER
        sjmp    configuration_done

not_change_mode:
        cjne    A, #OPT_FIRST_UNDEFINED, check_defined
check_defined:
        jc      defined_option
        mov     A, #RC_BAD_OPCODE       ; options 6 and 7
        sjmp    configuration_done
defined_option:
        mov     A, #RC_BAD_MODE         ; needs USB2LT48_MODE
        ; fall through

; A = ReturnCode, R6 = SequenceNumber.
; Send the reply. After an error, discard the rest of the packet.
configuration_done:
        acall   write_reply_byte        ; ReturnCode
        mov     R2, A                   ; keep it for the test below
        mov     A, R6
        acall   write_reply_byte        ; SequenceNumber
        mov     A, R2
        add     A, #0FFh                ; C = 1 if ReturnCode != SUCCESS
        ret

; The packet ended inside a configuration operation, which the protocol
; forbids (operations never cross a USB packet boundary).
truncated_configuration:
        mov     A, #RC_BAD_PACKING
        sjmp    configuration_done

truncated_without_sequence:
        mov     R6, #0                  ; no SequenceNumber to echo
        sjmp    truncated_configuration

; -----------------------------------------------------------------------------
; data_transfer - opcodes 40h..FFh.
; Request: Opcode, SequenceNumber, PacketLength, StrobeCount, OutBytes...
; Reply:   ReturnCode, SequenceNumber, PacketLength, StrobeCount, InBytes...
; Not in USB2LT48_MODE (this build never is): reply BAD_MODE with
; StrobeCount 0, and discard the rest of the packet.
; -----------------------------------------------------------------------------
data_transfer:
        mov     R2, #RC_BAD_MODE
        acall   read_argument
        jnc     data_transfer_reply
        mov     R2, #RC_BAD_PACKING     ; packet ended before the SequenceNumber
        clr     A
data_transfer_reply:
        mov     R6, A                   ; R6 = SequenceNumber
        mov     A, R2
        acall   write_reply_byte        ; ReturnCode
        mov     A, R6
        acall   write_reply_byte        ; SequenceNumber
        mov     A, #1
        acall   write_reply_byte        ; PacketLength: just the StrobeCount
        clr     A
        acall   write_reply_byte        ; StrobeCount: no strobes produced
        setb    C                       ; error: discard the rest of the packet
        ret

; =============================================================================
; Helpers
; =============================================================================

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
