; =============================================================================
; lt48_fpga_bus.a51 - test handlers that run on the LT48's own MCU: the
; XC3030A reached over the MCU's bus (F000h) instead of through the
; parallel port, with the default logic-map (shim/test/test_fpga_bus.c)
;
; The question: does a byte the MCU writes to the FPGA at F000h act like an
; FPGA byte from the PC (nCommand high), and does a read of F000h give the
; same reply? If so, device algorithms can run as soft opcodes on the LT48
; (docs/notes/broader-platform-support.md, "The device engine").
; Written from the parallel interface spec only: soft opcodes and their
; calling convention (section 9.1), internal RAM (9.3), the external memory
; map (9.4: F000h XC3030 FPGA data, read and write).
;
;   LABTOOL_OP_73 (4300h)  sequence: for each byte of a list, write it to
;                          F000h + offset, then read the same address; the
;                          replies are kept. The offset (00h..3Fh) reaches
;                          the FPGA's address lines A5..A0.
;   LABTOOL_OP_74 (4400h)  toggle, for a scope: writes three bytes to F000h
;                          in turn, Rounds times, as fast as the MCU can.
;
; Neither takes parameters from the port: the PC puts them in internal RAM
; first (LABTOOL_OP_53) and reads the results afterwards (LABTOOL_OP_52).
; Section 9.3: internal RAM 33h..FFh is free for opcode handlers.
;
;   50h      OP_74: first byte              (A)
;   51h      OP_74: second byte             (B)
;   52h      OP_74: third byte              (C)
;   53h,54h  OP_74: Rounds, low and high    (0: nothing written)
;   55h      the handler that ran last: 73h or 74h (set on exit)
;   56h      OP_73: address offset, A5..A0 (bits 7..6 ignored)
;   57h      OP_73: number of bytes, 1..16  (0: nothing; above 16: 16)
;   58h..67h OP_73: the bytes
;   68h..77h OP_73: the replies, one per byte
; All below 80h (directly addressable too), clear of the stack (30h
; upwards: the interpreter's return address and our 13 saved bytes).
;
; SAFETY: the only external addresses either handler touches are F000h..
; F03Fh (the FPGA: the offset is masked to 6 bits; F800h onwards are relay
; drivers and must never be reached). The PC chooses the bytes; with the default logic-map a byte can
; only pull a socket pin low, put it at the pull-up DAC level or make it an
; input (parallel spec, section 6), and the ZIF socket must be empty.
;
; All registers used are saved and restored (only register bank 0 must
; survive, section 9.1; the rest is a precaution).
;
; Times are 80C32 machine cycles: 12 clocks, 0.5 us at 24 MHz.
; =============================================================================

FPGA_DATA       EQU 0F000h      ; XC3030 FPGA data, read and write (9.4)

TOGGLE_A        EQU 50h
LAST_HANDLER    EQU 55h
SEQ_ADDRESS     EQU 56h
SEQ_COUNT       EQU 57h
SEQ_BYTES       EQU 58h
SEQ_REPLIES     EQU 68h
SEQ_MAX         EQU 16

SAVE_REGISTERS MACRO
        push    PSW
        push    ACC
        push    B
        push    DPL
        push    DPH
        mov     PSW, #0                 ; register bank 0
        push    00h
        push    01h
        push    02h
        push    03h
        push    04h
        push    05h
        push    06h
        push    07h
        ENDM

RESTORE_REGISTERS MACRO
        pop     07h
        pop     06h
        pop     05h
        pop     04h
        pop     03h
        pop     02h
        pop     01h
        pop     00h
        pop     DPH
        pop     DPL
        pop     B
        pop     ACC
        pop     PSW
        ENDM

; =============================================================================
; LABTOOL_OP_73 - sequence
; In:   internal RAM 56h (address offset), 57h (count), 58h.. (bytes)
; Out:  internal RAM 68h.. (one reply per byte), 55h = 73h
; Per byte: write F000h + offset, read it. 10 cycles (5 us) per byte; the
; read 2 cycles (1 us) after the write (5 us measured on the scope).
; =============================================================================
        ORG     4300h
sequence:
        SAVE_REGISTERS
        mov     R0, #SEQ_COUNT
        mov     A, @R0
        jz      sequence_exit           ; nothing to do
        mov     R7, A
        clr     C
        subb    A, #SEQ_MAX + 1         ; carry: count <= 16
        jc      sequence_count_ok
        mov     R7, #SEQ_MAX
sequence_count_ok:
        mov     R0, #SEQ_BYTES
        mov     R1, #SEQ_REPLIES
        mov     DPTR, #FPGA_DATA
        mov     A, SEQ_ADDRESS
        anl     A, #3Fh                 ; A5..A0 only: stays inside F000h..F03Fh
        mov     DPL, A
sequence_loop:
        mov     A, @R0                  ; 1
        movx    @DPTR, A                ; 2  the byte to the FPGA
        movx    A, @DPTR                ; 2  its reply
        mov     @R1, A                  ; 1
        inc     R0                      ; 1
        inc     R1                      ; 1
        djnz    R7, sequence_loop       ; 2
sequence_exit:
        mov     R0, #LAST_HANDLER
        mov     @R0, #73h
        RESTORE_REGISTERS
        ret

; =============================================================================
; LABTOOL_OP_74 - toggle, for a scope
; In:   internal RAM 50h, 51h, 52h (bytes A, B, C), 53h/54h (Rounds)
; Out:  internal RAM 55h = 74h
; Writes A, B, C to F000h, Rounds times: 3 cycles (1.5 us) between the
; writes of a round, 5 cycles (2.5 us) from C to the next A; a round is
; 11 cycles (5.5 us). Keep Rounds * 5.5 us well inside the command
; timeout (20 ms by default: Rounds up to about 3000).
; =============================================================================
        ORG     4400h
toggle:
        SAVE_REGISTERS
        mov     R0, #TOGGLE_A
        mov     A, @R0
        mov     R2, A                   ; A
        inc     R0
        mov     A, @R0
        mov     R3, A                   ; B
        inc     R0
        mov     A, @R0
        mov     R4, A                   ; C
        inc     R0
        mov     A, @R0
        mov     R6, A                   ; Rounds, low
        inc     R0
        mov     A, @R0
        mov     R7, A                   ; Rounds, high
        orl     A, R6
        jz      toggle_exit             ; Rounds 0
        ; djnz R6 inside djnz R7: R7 = high + 1 if low is not 0
        mov     A, R6
        jz      toggle_counts_ready
        inc     R7
toggle_counts_ready:
        mov     DPTR, #FPGA_DATA
toggle_loop:
        mov     A, R2                   ; 1
        movx    @DPTR, A                ; 2
        mov     A, R3                   ; 1
        movx    @DPTR, A                ; 2
        mov     A, R4                   ; 1
        movx    @DPTR, A                ; 2
        djnz    R6, toggle_loop         ; 2
        djnz    R7, toggle_loop
toggle_exit:
        mov     R0, #LAST_HANDLER
        mov     @R0, #74h
        RESTORE_REGISTERS
        ret

        END
