; fx2.inc - Cypress EZ-USB FX2LP (CY7C68013A) registers used by the
; USB2LT48 firmware extension.
;
; Names follow the Cypress "EZ-USB Technical Reference Manual". Only the
; registers the extension uses are defined here. The standard 8051 special
; function registers (ACC, B, PSW, SP, DPL, DPH, ...) are predefined by
; ASEM-51.

; ---- Special function registers (internal data space) ---------------------
; TMOD, TCON, TH0, TL0 and TR0 (timer 0) are standard 8051 and predefined.
CKCON           DATA    08Eh    ; clock control: timer clock dividers, MOVX stretch
IOA             DATA    080h    ; port A: write = output latch, read = pins
IOB             DATA    090h    ; port B
IOD             DATA    0B0h    ; port D
OEA             DATA    0B2h    ; port A output enables (1 = output)
OEB             DATA    0B3h    ; port B output enables
OED             DATA    0B5h    ; port D output enables
MPAGE           DATA    092h    ; high byte of the address for "movx @Ri"
AUTOPTRH2       DATA    09Dh    ; autopointer 2 address, high byte
AUTOPTRL2       DATA    09Eh    ; autopointer 2 address, low byte

; ---- Registers in external data space (XDATA) -----------------------------
; All of these lie in page 0E6h, so with MPAGE = 0E6h they can be reached
; with "movx @R0" / "movx @R1" and only the low byte in R0 or R1.
FX2_REG_PAGE    EQU     0E6h

XAUTODAT1       XDATA   0E67Bh  ; read/write through autopointer 1, then increment
XAUTODAT2       XDATA   0E67Ch  ; read/write through autopointer 2, then increment

; Reached with "movx @DPTR"
USBCS           XDATA   0E680h  ; USB control and status
GPIFIDLECTL     XDATA   0E6C2h  ; GPIF idle state of CTL0..5; with GPIFCTLCFG.7
                                ; (TRICTL) set: bits 2..0 = CTL2..0 levels,
                                ; bits 6..4 = CTL2..0 output enables
BIT_HSM         EQU     7       ; USBCS: 1 = high speed
BIT_DISCON      EQU     3       ; USBCS: 1 = the D+ pull-up is off: disconnected
USBCS_DISCON    EQU     08h
BIT_NOSYNSOF    EQU     2       ; USBCS: 1 = no SOF made up for a missed one
USBCS_NOSYNSOF  EQU     04h     ; (0: the FX2 makes one up, frame number too)
USBIRQ          XDATA   0E65Dh  ; USB interrupt requests (write 1 to clear)
BIT_SUSP        EQU     3       ; USBIRQ: the bus has been idle 3 ms (USB suspend)
USBFRAMEL       XDATA   0E685h  ; USB frame number, low byte: changes on every SOF
EP6FIFOBUF      XDATA   0F800h  ; endpoint 6 buffer: the bulk reply packet
