; usb2lpt_stock.inc - What the USB2LT48 extension relies on in the stock
; USB2LPT firmware.
;
; These addresses belong to one specific build: USB2LPT2 for the FX2, dated
; 2011-09-22. The loader checks that build's fingerprint before loading the
; extension, so the addresses below are only ever used with that build.

; ---- Hooks the stock firmware provides --------------------------------------
; Each hook is a 2-byte stub in RAM that can be replaced by an AJMP.
HOOK_OPCODE     EQU     002Fh   ; called for every microcode opcode >= 21h
                                ; stock stub: SETB C / RET (discard rest of packet)
HOOK_EP0        EQU     0031h   ; unknown EP0 requests (not used yet)
HOOK_MAIN_LOOP  EQU     0036h   ; every main-loop pass
                                ; stock stub: RET; 0037h is unused

; ---- Extension version block (see the protocol spec, section 2) ------------
EXT_VERSION_ADDR EQU    0008h   ; WORD version, little-endian, then check byte

; ---- Free code area ----------------------------------------------------------
EXT_CODE_START  EQU     0039h   ; the stock image leaves 0039h..0FFFh unused
EXT_CODE_END    EQU     0FFFh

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
