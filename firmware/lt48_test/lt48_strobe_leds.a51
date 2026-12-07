; =============================================================================
; lt48_strobe_leds.a51 - count strobes on the LT48's LEDs, for ever
;
; Sent with LABTOOL_OP_3D (AA, 55, Nn, the code bytes) and run from 4800h
; (parallel interface spec, section 9.1). Written from the parallel interface
; spec only: the MCU port pins (9.2), internal RAM (9.3) and the external
; memory map (9.4).
;
; Takes the byte of every strobe, whatever it is and whatever nCommand is,
; and shows the number of strobes taken so far, modulo 8, in binary on the
; LEDs: orange (D47) 1, red (D42) 2, green (D32) 4. The LED bits of F838h
; are active low (seen on the LT48, 2026-12-06): an LED is ON for a 0 bit.
; So it starts with all three on, one strobe leaves red and green, two
; orange and green. A person watching sees at once whether any strobe
; reached the LT48, for example while the USB link is handed over or
; re-enumerated.
;
; It never returns: the command interpreter takes no more commands. Only a
; reset of the LT48 (nReset, a soft reset is not taken either, or power)
; ends it; the shim resets the LT48 when it opens the first session.
;
; Writes the LED register F838h with its pull-up bits (3..0 and 7) as last
; written (the copy in internal RAM 1Fh, kept up to date), and reads the
; parallel port data register C800h. Nothing else.
;
; Times are 80C32 machine cycles: 12 clocks, 0.5 us at 24 MHz.
; =============================================================================

PORT_DATA       EQU 0C800h      ; read: the PC's byte; clears Busy (section 9.4)
LEDS            EQU 0F838h      ; pull-up DAC (3..0), LEDs (6..4), pull-up enable (7)
LEDS_COPY       EQU 1Fh         ; internal RAM: last value written to F838h (9.3)
LED_BITS        EQU 70h         ; bits 6..4: green, red, orange
NBUSY           BIT 0B2h        ; P3.2: low while a strobed byte waits (9.2)

        ORG     4800h
; -----------------------------------------------------------------------------
; strobe_leds - count strobes on the LEDs (entered from LABTOOL_OP_3D)
; In:  nothing; Out: never returns
; Uses: A, R2, R3, DPTR, internal RAM 1Fh
; Time: a poll every 2 cycles (1 us); about 13 cycles per strobe taken
; -----------------------------------------------------------------------------
strobe_leds:
        mov     R2, #0                  ; strobes taken
        acall   show_count
strobe_leds_wait:
        jb      NBUSY, strobe_leds_wait ; no byte waiting
        mov     DPTR, #PORT_DATA
        movx    A, @DPTR                ; take it: Busy goes low
        inc     R2
        acall   show_count
        sjmp    strobe_leds_wait

; -----------------------------------------------------------------------------
; show_count - put R2 modulo 8 on the LEDs, the pull-up bits unchanged
; In:  R2 = count; Uses: A, R3, DPTR, internal RAM 1Fh
; -----------------------------------------------------------------------------
show_count:
        mov     A, R2
        anl     A, #07h
        swap    A                       ; bits 2..0 -> 6..4
        mov     R3, A
        mov     A, LEDS_COPY
        anl     A, #NOT LED_BITS AND 0FFh
        orl     A, R3
        mov     LEDS_COPY, A
        mov     DPTR, #LEDS
        movx    @DPTR, A
        ret

        END
