; brk.s - breaking into the machine-code monitor.
; title: Monitor Break
;
; A (key X) executes BRK with A=$12, X=$34, Y=$56: the kernal's default
; interrupt handler saves the registers and opens the monitor in ROM bank 1.
; Typing X there continues after the BRK. B (key Z) calls K_MONITOR.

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
        KERNAL K_PADREAD
        lda PAD1_NEW+1
        and #>BTN_A
        beq @b
        lda #$12
        ldx #$34
        ldy #$56
        brk
        .byte $EA               ; BRK's signature byte, skipped on return
        ldx #0
@back:  lda continued,x
        beq @b
        KERNAL K_CHROUT
        inx
        bne @back
@b:     lda PAD1_NEW
        and #<BTN_B
        beq frame
        KERNAL K_MONITOR
        bra frame

message:
        .byte "MONITOR DEMO", 13, 13
        .byte "A (KEY X)  BRK INTO THE MONITOR", 13
        .byte "B (KEY Z)  CALL K_MONITOR", 13
        .byte "IN THE MONITOR, ? LISTS COMMANDS", 13
        .byte "AND X GOES BACK.", 13, 0
continued:
        .byte 13, "CONTINUED AFTER THE BRK.", 13, 0
