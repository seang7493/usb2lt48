; =============================================================================
; lt48_timing.a51 - test handlers that run on the LT48's own MCU, for the
; timing sweep (tools/timing_sweep.py, shim/test/test_timing.c)
;
; They check every strobe the FX2 produces, so the FX2's pin delays can be
; shortened until strobes or bytes start to go missing. Written from the
; parallel interface spec only: soft opcodes (section 9.1), the MCU port
; pins (9.2), internal RAM (9.3) and the external memory map (9.4).
;
;   LABTOOL_OP_71 (4100h)  receive check: takes the byte of each strobe and
;                          compares it with a pattern. Missed strobes show
;                          as a short count, damaged bytes as mismatches.
;   LABTOOL_OP_72 (4200h)  send check: answers each strobe with the next
;                          pattern byte; the PC compares what the FX2 read.
;
; Both take five parameter bytes after the opcode:
;   CountL, CountH   strobes to handle after the parameters (0: none)
;   First            the first pattern byte
;   Xor, Add         the next pattern byte = (byte XOR Xor) + Add
; and finish after Count strobes, or when no strobe comes for about 260 ms
; (a strobe was missed). Either way the command interpreter carries on in
; step: a missed strobe can never leave the LT48 waiting for ever. The PC
; then reads the results with LABTOOL_OP_52 AA 55 70h 0Eh (15 bytes).
;
; Results, internal RAM 70h..7Eh (section 9.3: 33h..FFh are free for opcode
; handlers; the stack starts at 30h and stays far below):
;   70h,71h  strobes handled after the parameters
;   72h,73h  mismatches (receive check only)
;   74h,75h  index of the first mismatch (FFFFh: none)
;   76h      the byte received there
;   77h      the byte expected there
;   78h      status: 1 = Count reached, 2 = timeout in the parameters,
;            3 = timeout in the strobes, 0 = still running (never seen)
;   79h      which handler ran: 71h or 72h
;   7Ah..7Eh the five parameters as received
;
; All registers used are saved and restored. The interpreter needs only
; register bank 0 on return (parallel interface spec, section 9.1,
; calling convention); the full save is a harmless precaution. The code
; only reads and writes
; the parallel port data register (C800h) and internal RAM 70h..7Eh.
;
; Times are 80C32 machine cycles: 12 clocks, 0.5 us at 24 MHz.
; =============================================================================

PORT_DATA       EQU 0C800h      ; read: the PC's byte; write: the reply.
                                ; Either clears Busy (section 9.4)
NBUSY           BIT 0B2h        ; P3.2: low while a strobed byte waits
                                ; (section 9.2, the CPLD's nBusy)

RESULTS         EQU 70h
RES_HANDLED     EQU 70h         ; word
RES_MISMATCHES  EQU 72h         ; word
RES_FIRST_INDEX EQU 74h         ; word
RES_FIRST_GOT   EQU 76h
RES_FIRST_WANTED EQU 77h
RES_STATUS      EQU 78h
RES_HANDLER     EQU 79h
RES_COUNT       EQU 7Ah         ; word
RES_FIRST       EQU 7Ch
RES_XOR         EQU 7Dh
RES_ADD         EQU 7Eh
RESULT_BYTES    EQU 15

ST_RUNNING      EQU 0
ST_DONE         EQU 1
ST_PARAM_TIMEOUT EQU 2
ST_STROBE_TIMEOUT EQU 3

TIMEOUT_ROUNDS  EQU 2           ; x 65536 polls of 4 cycles: 131 ms each

; -----------------------------------------------------------------------------
; SAVE_REGISTERS / RESTORE_REGISTERS - keep the interpreter's state: PSW,
; A, B, DPTR and R0..R7 of bank 0 (the handlers switch to bank 0).
; Only PSW's bank bits (RS1, RS0) must survive; the rest is a precaution.
; -----------------------------------------------------------------------------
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
; LABTOOL_OP_71 - receive check
; =============================================================================
        ORG     4100h
receive_check:
        SAVE_REGISTERS
        mov     A, #71h
        acall   start_check
        jc      receive_exit            ; timeout in the parameters
receive_loop:
        mov     A, R2
        orl     A, R3
        jz      receive_done            ; Count strobes handled
        acall   wait_strobe
        jc      receive_timeout
        movx    A, @DPTR                ; take the byte: Busy goes low
        mov     R1, A
        xrl     A, R4
        jz      receive_match
        acall   record_mismatch
receive_match:
        acall   next_strobe
        sjmp    receive_loop
receive_done:
        mov     RES_STATUS, #ST_DONE
        sjmp    receive_exit
receive_timeout:
        mov     RES_STATUS, #ST_STROBE_TIMEOUT
receive_exit:
        RESTORE_REGISTERS
        ret

; -----------------------------------------------------------------------------
; start_check - clear the results and read the five parameters.
; In:  A = handler number (71h, 72h)
; Out: C = 0: R3:R2 = Count, R4 = First, DPTR = PORT_DATA
;      C = 1: no parameter strobe came (status ST_PARAM_TIMEOUT)
; Uses: A, R0, R1, R2, R3, R4, R5..R7, DPTR
; -----------------------------------------------------------------------------
start_check:
        mov     R1, A
        mov     R0, #RESULTS
        mov     R7, #RESULT_BYTES
start_clear:
        mov     @R0, #0
        inc     R0
        djnz    R7, start_clear
        mov     RES_HANDLER, R1
        mov     RES_FIRST_INDEX, #0FFh
        mov     RES_FIRST_INDEX+1, #0FFh
        mov     RES_STATUS, #ST_PARAM_TIMEOUT
        mov     DPTR, #PORT_DATA
        acall   read_parameter
        jc      start_ret
        mov     RES_COUNT, A
        mov     R2, A
        acall   read_parameter
        jc      start_ret
        mov     RES_COUNT+1, A
        mov     R3, A
        acall   read_parameter
        jc      start_ret
        mov     RES_FIRST, A
        mov     R4, A
        acall   read_parameter
        jc      start_ret
        mov     RES_XOR, A
        acall   read_parameter
        jc      start_ret
        mov     RES_ADD, A
        mov     RES_STATUS, #ST_RUNNING
        clr     C
start_ret:
        ret

; -----------------------------------------------------------------------------
; read_parameter - take the byte of the next strobe.
; In:  DPTR = PORT_DATA
; Out: C = 0 and A = byte, or C = 1 after the timeout
; Uses: A, R5..R7
; -----------------------------------------------------------------------------
read_parameter:
        acall   wait_strobe
        jc      read_parameter_ret
        movx    A, @DPTR                ; Busy goes low
read_parameter_ret:
        ret

; -----------------------------------------------------------------------------
; wait_strobe - wait for a strobed byte (nBusy low).
; Out: C = 0: a byte waits; C = 1: none for TIMEOUT_ROUNDS x 131 ms
; Uses: R5, R6, R7
; Time: a poll every 4 cycles (2 us)
; -----------------------------------------------------------------------------
wait_strobe:
        mov     R5, #TIMEOUT_ROUNDS
        mov     R6, #0
        mov     R7, #0
wait_strobe_poll:
        jnb     NBUSY, wait_strobe_got
        djnz    R7, wait_strobe_poll
        djnz    R6, wait_strobe_poll
        djnz    R5, wait_strobe_poll
        setb    C
        ret
wait_strobe_got:
        clr     C
        ret

; -----------------------------------------------------------------------------
; next_strobe - count a handled strobe, step the pattern, count down.
; In:  R4 = the pattern byte just used, R3:R2 = strobes left (> 0)
; Out: R4 = the next pattern byte, R3:R2 one less
; Uses: A
; -----------------------------------------------------------------------------
next_strobe:
        inc     RES_HANDLED
        mov     A, RES_HANDLED
        jnz     next_strobe_pattern
        inc     RES_HANDLED+1
next_strobe_pattern:
        mov     A, R4
        xrl     A, RES_XOR
        add     A, RES_ADD
        mov     R4, A
        mov     A, R2
        jnz     next_strobe_low
        dec     R3
next_strobe_low:
        dec     R2
        ret

; -----------------------------------------------------------------------------
; record_mismatch - count a mismatch; keep the first one.
; In:  R1 = the byte received, R4 = the byte expected
; Uses: A
; -----------------------------------------------------------------------------
record_mismatch:
        inc     RES_MISMATCHES
        mov     A, RES_MISMATCHES
        jnz     record_mismatch_first
        inc     RES_MISMATCHES+1
record_mismatch_first:
        cjne    A, #1, record_mismatch_ret
        mov     A, RES_MISMATCHES+1
        jnz     record_mismatch_ret
        mov     RES_FIRST_INDEX, RES_HANDLED
        mov     RES_FIRST_INDEX+1, RES_HANDLED+1
        mov     RES_FIRST_GOT, R1
        mov     RES_FIRST_WANTED, R4
record_mismatch_ret:
        ret

; =============================================================================
; LABTOOL_OP_72 - send check
; =============================================================================
        ORG     4200h
send_check:
        SAVE_REGISTERS
        mov     A, #72h
        acall   start_check
        jc      send_exit               ; timeout in the parameters
send_loop:
        mov     A, R2
        orl     A, R3
        jz      send_done               ; Count strobes answered
        acall   wait_strobe
        jc      send_timeout
        mov     A, R4
        movx    @DPTR, A                ; the reply: Busy goes low
        acall   next_strobe
        sjmp    send_loop
send_done:
        mov     RES_STATUS, #ST_DONE
        sjmp    send_exit
send_timeout:
        mov     RES_STATUS, #ST_STROBE_TIMEOUT
send_exit:
        RESTORE_REGISTERS
        ret

        END
