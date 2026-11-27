; term.s - a dumb terminal on the Wi-Fi modem.
; title: Modem Terminal
; network: yes
;
; Keys go to the modem, and whatever the modem sends is printed. In command
; mode that is AT commands and their replies, e.g. ATI, or ATDT host:port to
; open a TCP connection; after CONNECT, text goes to and from the remote
; end until it hangs up (NO CARRIER). "+++" and a one-second pause return
; to command mode; ATH hangs up.

        .setcpu "W65C02"
        .include "console.inc"

        .segment "CODE"
start:
        ldx #0
@text:  lda message,x
        beq @go
        KERNAL K_CHROUT
        inx
        bne @text
@go:    lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

frame:  wai
@key:   KERNAL K_GETKEY         ; keyboard -> modem
        beq @rx
        sta MDM_DATA
        bra @key
@rx:    lda MDM_STATUS          ; modem -> screen
        and #$01
        beq frame
        lda MDM_DATA
        cmp #10                 ; CR does the new line; drop LF
        beq @rx
        KERNAL K_CHROUT
        bra @rx

message:
        .byte "MODEM TERMINAL", 13
        .byte "TRY: ATI  OR  ATDT HOST:PORT", 13, 13, 0
