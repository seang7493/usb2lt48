; =============================================================================
; usb_speed.a51 - makes the FX2 connect to USB again at full or high speed
;
; For tests only; not part of the extension. tools\usb2lt48_speed loads it
; into the adapter's RAM and calls it once through the stock firmware's
; main-loop hook. Nothing is stored: unplugging the adapter brings high speed
; back.
;
; A high-speed device connects as full speed and then asks for high speed
; during the USB reset ("chirp"). Bit 1 of CT1 switches the chirp off. CT1 is
; not in the Cypress manual; Infineon describes the bit in the knowledge base
; article "Is it possible to force FX2 to enumerate as a full speed device
; when plugged into a high speed host".
;
; It lies where the extension's code goes: the extension is unhooked first
; and has to be loaded again afterwards.
; =============================================================================

$INCLUDE (fx2.inc)
$INCLUDE (usb2lpt_stock.inc)

USBIRQ          XDATA   0E65Dh  ; USB interrupt requests (write 1 to clear)
CT1             XDATA   0E6FBh  ; chip test/control register 1
CT1_NO_CHIRP    EQU     02h     ; full speed only
USBCS_DISCON    EQU     08h     ; 1 = the D+ pull-up is off: disconnected

; The stock firmware's variables (build of 2011-09-22)
stock_configuration DATA 21h    ; 0 = not configured: then it does not go to sleep
stock_high_speed BIT    18h     ; which descriptors it gives the PC; set on
                                ; HSGRANT, not cleared by a USB reset

OPC_RET         EQU     22h     ; the stock main-loop hook

; Delays in units of 256 * 256 * 3 cycles = 16.4 ms
SETTLE_DELAY    EQU     6       ; 0.1 s: the PC's request that wrote the hook ends
UNPLUGGED_DELAY EQU     92      ; 1.5 s: the PC sees the adapter go

        CSEG AT EXT_CODE_START
        ljmp    change_speed
speed_wanted:
        DB      0               ; written by the tool: 1 = full speed only, 0 = high speed

; -----------------------------------------------------------------------------
; change_speed - called from the stock main loop, once
; In:  speed_wanted
; Uses: A, DPTR, R5..R7
; -----------------------------------------------------------------------------
change_speed:
        mov     DPTR, #HOOK_MAIN_LOOP   ; only once: the stock hook back
        mov     A, #OPC_RET
        movx    @DPTR, A
        mov     R5, #SETTLE_DELAY
        acall   delay

        mov     DPTR, #USBCS
        movx    A, @DPTR
        orl     A, #USBCS_DISCON
        movx    @DPTR, A
        mov     R5, #UNPLUGGED_DELAY
        acall   delay

        mov     DPTR, #speed_wanted
        movx    A, @DPTR
        mov     DPTR, #CT1
        jz      allow_high_speed
        movx    A, @DPTR
        orl     A, #CT1_NO_CHIRP
        sjmp    write_ct1
allow_high_speed:
        movx    A, @DPTR
        anl     A, #(0FFh - CT1_NO_CHIRP)
write_ct1:
        movx    @DPTR, A

        ; As after power-up: not configured, full speed until HSGRANT, and no
        ; old interrupt requests (the suspend one would put the FX2 to sleep)
        mov     stock_configuration, #0
        clr     stock_high_speed
        mov     DPTR, #USBIRQ
        mov     A, #0FFh
        movx    @DPTR, A

        mov     DPTR, #USBCS
        movx    A, @DPTR
        anl     A, #(0FFh - USBCS_DISCON)
        movx    @DPTR, A
        ret

; -----------------------------------------------------------------------------
; delay - waits R5 * 16.4 ms
; Uses: R5..R7
; -----------------------------------------------------------------------------
delay:
        mov     R6, #0
        mov     R7, #0
delay_loop:
        djnz    R7, delay_loop
        djnz    R6, delay_loop
        djnz    R5, delay_loop
        ret

        END
