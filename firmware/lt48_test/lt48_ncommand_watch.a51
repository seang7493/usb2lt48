; =============================================================================
; lt48_ncommand_watch.a51 - watch nCommand at the LT48 until the next strobe
;
; Sent with LABTOOL_OP_3D (AA, 55, Nn, the code bytes) and run from 4800h
; (parallel interface spec, section 9.1). Written from the parallel interface
; spec only: the MCU port pins (9.2), internal RAM (9.3) and the external
; memory map (9.4).
;
; While no strobe comes, samples nCommand as the LT48's MCU sees it (P3.5,
; after the Driver Board's nCommand latch) and counts its edges. At the next
; strobe it records port 3 and the byte, and returns to the command
; interpreter. The PC then reads the results with LABTOOL_OP_52 AA 55 70h
; 05h (6 bytes):
;   70h  falling edges of nCommand seen (wraps at 256)
;   71h  rising edges of nCommand seen (wraps at 256)
;   72h  port 3 when it started (bit 5 = nCommand, bit 2 = nBusy)
;   73h  port 3 at the strobe
;   74h  the byte of that strobe
;   75h  A5h: finished (anything else: did not run to the end)
;
; Reads port 3 and the parallel port data register C800h, writes internal RAM
; 70h..75h (section 9.3: 33h..FFh are free for opcode handlers). Uses A, PSW's
; F0 (the calling convention allows it), DPTR; register bank 0 throughout.
; Times are 80C32 machine cycles: 12 clocks, 0.5 us at 24 MHz.
; =============================================================================

PORT_DATA       EQU 0C800h      ; read: the PC's byte; clears Busy (section 9.4)
NBUSY           BIT 0B2h        ; P3.2: low while a strobed byte waits (9.2)
NCOMMAND        BIT 0B5h        ; P3.5: nCommand, DB25 pin 16 (9.2)

FALLING         EQU 70h
RISING          EQU 71h
P3_START        EQU 72h
P3_STROBE       EQU 73h
BYTE_TAKEN      EQU 74h
FINISHED        EQU 75h
FINISHED_MARK   EQU 0A5h

        ORG     4800h
; -----------------------------------------------------------------------------
; ncommand_watch - count nCommand edges until a strobe (from LABTOOL_OP_3D)
; In:  nothing; Out: results in internal RAM 70h..75h
; Uses: A, F0, DPTR
; Time: one sample every 5..7 cycles (2.5..3.5 us)
; -----------------------------------------------------------------------------
ncommand_watch:
        mov     FALLING, #0
        mov     RISING, #0
        mov     FINISHED, #0
        mov     P3_START, P3
        mov     C, NCOMMAND
        mov     F0, C                   ; F0 = the last level seen
watch_loop:
        jnb     NBUSY, watch_strobe     ; a strobed byte waits
        jb      NCOMMAND, watch_high
        jnb     F0, watch_loop          ; low, as before
        clr     F0
        inc     FALLING
        sjmp    watch_loop
watch_high:
        jb      F0, watch_loop          ; high, as before
        setb    F0
        inc     RISING
        sjmp    watch_loop
watch_strobe:
        mov     P3_STROBE, P3
        mov     DPTR, #PORT_DATA
        movx    A, @DPTR                ; take it: Busy goes low
        mov     BYTE_TAKEN, A
        mov     FINISHED, #FINISHED_MARK
        ret

        END
