; fx2.inc - Cypress EZ-USB FX2LP (CY7C68013A) registers used by the
; USB2LT48 firmware extension.
;
; Names follow the Cypress "EZ-USB Technical Reference Manual". Only the
; registers the extension uses are defined here. The standard 8051 special
; function registers (ACC, B, PSW, SP, DPL, DPH, ...) are predefined by
; ASEM-51.

; ---- Special function registers (internal data space) ---------------------
MPAGE           DATA    092h    ; high byte of the address for "movx @Ri"

; ---- Registers in external data space (XDATA) -----------------------------
; All of these lie in page 0E6h, so with MPAGE = 0E6h they can be reached
; with "movx @R0" / "movx @R1" and only the low byte in R0 or R1.
FX2_REG_PAGE    EQU     0E6h

XAUTODAT1       XDATA   0E67Bh  ; read/write through autopointer 1, then increment
XAUTODAT2       XDATA   0E67Ch  ; read/write through autopointer 2, then increment
