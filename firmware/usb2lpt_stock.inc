; usb2lpt_stock.inc - What the USB2LT48 extension relies on in the stock
; USB2LPT firmware.
;
; These addresses belong to one specific build: USB2LPT2 for the FX2, dated
; 2011-09-22. The loader checks that build's fingerprint before loading the
; extension, so the addresses below are only ever used with that build.

; ---- Memory used by the stock firmware ---------------------------------------
; 0000h..0007h  reset LJMP and the firmware date (0006h)
; 002Fh..0036h  the hook stubs below and the RESUME interrupt routine (0033h)
; 1000h..1DDCh  code; 1DDDh..1DE4h its EP0 reply buffer (not in the image)
; Everything else in the 16 KB of program/data RAM (0000h..3FFFh) is unused.
STOCK_END       EQU     1DE4h   ; last byte the stock firmware uses

; ---- Hooks the stock firmware provides --------------------------------------
HOOK_OPCODE     EQU     002Fh   ; called for every microcode opcode >= 21h
                                ; stock stub: SETB C / RET (discard rest of packet)
                                ; 2 bytes only (0031h follows): room for an
                                ; AJMP, which reaches 0000h..07FFh only
HOOK_EP0        EQU     0031h   ; unknown EP0 requests (not used yet)
HOOK_MAIN_LOOP  EQU     0036h   ; every main-loop pass
                                ; stock stub: RET; 0037h..0038h are unused,
                                ; so an LJMP fits

; ---- Bytes the extension adds in the vector area ------------------------------
; Only these; all code is above the stock firmware. Both lie in the unused
; tails of vector slots (between interrupt entry points), in RAM the stock
; image leaves uninitialized.
EXT_VERSION_ADDR EQU    0008h   ; WORD version, little-endian, then check byte
                                ; (tail of the INT0 slot, 0003h..000Ah)
HOOK_OPCODE_LJMP EQU    0026h   ; LJMP on_opcode: the opcode hook's AJMP lands
                                ; here (tail of the UART0 slot, 0023h..002Ah)

; ---- Code area -------------------------------------------------------------------
; Above the stock firmware, with a gap of about 2.5 KB, and starting on a
; 2 KB page boundary: the code uses ACALL/AJMP, which reach only within
; their own 2 KB page, so it must stay within 2800h..2FFFh (the assembler
; reports a jump out of range otherwise).
EXT_CODE_START  EQU     2800h
EXT_CODE_END    EQU     3FFFh   ; the end of the FX2's program/data RAM

; ---- Stock firmware variables the opcode hook works with --------------------
; Bytes left in the current packet, counted as a 16-bit "double djnz" counter:
; decrementing works as
;       djnz ep2ll, still_more
;       djnz ep2lh, still_more
;       ; falls through here when the count reaches zero
; On entry to the opcode hook the count includes the opcode byte itself.
; The stock firmware decrements once more for the opcode after the hook
; returns, so the hook decrements once for every ARGUMENT byte it reads.
ep2ll           DATA    05Ch
ep2lh           DATA    05Dh

; ---- Opcode hook calling convention -------------------------------------------
; On entry:
;   A        = opcode (>= 21h), already read from the packet
;   MPAGE    = FX2_REG_PAGE
;   autopointer 1 points at the next byte of the packet (read via XAUTODAT1)
;   autopointer 2 points at the next free byte of the reply (write via XAUTODAT2)
; The hook may change A, B, PSW, DPTR and R0..R7 of register bank 0, but must
; leave MPAGE = FX2_REG_PAGE. It returns with
;   C = 0 : carry on with the next opcode in the packet
;   C = 1 : discard the rest of the packet
; The stock firmware sends the reply bytes written so far when the packet
; has been processed.

; ---- The stock firmware's LED instructions ----------------------------------------
; The stock firmware switches its two LEDs by writing port A output levels
; (PA4 yellow, PA5 blue; low = on) with single bit instructions, and leaves
; the pins as outputs: an LED that is off is driven high. Seven instructions
; in this build do it; the stock firmware itself rewrites their bit
; operands at start-up on revision-2 boards (other pins). Addresses of the
; opcode bytes; the bit operand follows each one.
STOCK_LED_BIT   EQU     84h     ; IOA.4: the operand on Release 1.7 boards
STOCK_LED2_BIT  EQU     85h     ; IOA.5
STOCK_LED_INSTRUCTIONS EQU 7
LED_AT_1        EQU     1838h   ; setb Led   (StartLed: off while accessed)
LED_AT_2        EQU     1866h   ; cpl  Led   (1 ms tick: blinking)
LED_AT_3        EQU     186Eh   ; clr  Led   (1 ms tick: blinking over, on)
LED2_AT_1       EQU     1874h   ; mov  Led2, C (1 ms tick: blue state)
LED_AT_4        EQU     19ACh   ; clr  Led   (start-up)
LED2_AT_2       EQU     19DFh   ; setb Led2  (every SOF with DarkBlue)
LED_AT_5        EQU     19FBh   ; setb Led   (USB reset)
OPC_SETB_BIT    EQU     0D2h
OPC_CLR_BIT     EQU     0C2h
OPC_CPL_BIT     EQU     0B2h
OPC_MOV_BIT_C   EQU     92h

; ---- Stock variables a USB reconnection resets (as after power-up) -----------
STOCK_CONFIGURATION DATA 21h    ; 0 = not configured: then it does not go to
                                ; sleep on a USB suspend request
STOCK_HIGH_SPEED BIT    18h     ; which descriptors it gives the PC; set on
                                ; HSGRANT, not cleared by a USB reset

; ---- Internal RAM ----------------------------------------------------------------
; The stock firmware's variables: 20h..29h (bit-addressable) and 30h..5Fh;
; its stack starts at 80h (SP = 7Fh). It clears 01h..7Fh at power-up.
; 2Ah..2Fh (bit-addressable) are unused by it.
