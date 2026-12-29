; savecount.s - counts its own starts in its save file (the storage mailbox's SAVE).
; title: Save Count (65C02)
;
; Each start opens SAVE, reads the count (none the first time), adds one,
; writes it back and closes the file, which stores the save; then it prints
; the count. Start it twice: the second start shows 2. On the console the save
; is /saves/savecount.sav on the card.

        .setcpu "W65C02"
        .include "console.inc"

        .segment "ZEROPAGE"
count:  .res 1

        .segment "CODE"
start:
        stz count
        lda #<name              ; OPEN "SAVE"
        sta ST_ADDR
        lda #>name
        sta ST_ADDR+1
        lda #1
        jsr command
        beq @opened
        jmp fail
@opened:
        lda #<count             ; READ 1 byte into count (none on the first start)
        sta ST_ADDR
        lda #>count
        sta ST_ADDR+1
        lda #1
        sta ST_LEN
        stz ST_LEN+1
        lda #2
        jsr command
        inc count
        stz ST_LEN              ; SEEK to the start
        stz ST_LEN+1
        stz ST_BANK
        lda #5
        jsr command
        lda #1                  ; WRITE 1 byte
        sta ST_LEN
        stz ST_LEN+1
        lda #3
        jsr command
        lda #4                  ; CLOSE: the save is stored
        jsr command
        beq @stored
        jmp fail
@stored:

        ldx #0
@msg:   lda message,x
        beq @num
        KERNAL K_CHROUT
        inx
        bra @msg
@num:   ldy #0
        lda count               ; the count in decimal, up to 255
        ldx #0
@h:     cmp #100
        bcc @hd
        sbc #100
        inx
        bra @h
@hd:    jsr digit_if
        ldx #0
@t:     cmp #10
        bcc @td
        sbc #10
        inx
        bra @t
@td:    jsr digit_if
        ora #'0'
        KERNAL K_CHROUT
        bra stop

fail:   ldx #0
@f:     lda failed,x
        beq stop
        KERNAL K_CHROUT
        inx
        bra @f
stop:   bra stop

; A = command; waits while busy; returns with Z set when it worked
command:
        sta ST_CMD
@w:     bit ST_STATUS
        bmi @w
        lda ST_STATUS
        and #$40
        rts

; prints digit X unless it is a leading zero (Y = 1 once a digit has been printed)
digit_if:
        pha
        cpx #0
        bne @p
        cpy #1
        bne @n
@p:     txa
        ora #'0'
        KERNAL K_CHROUT
        ldy #1
@n:     pla
        rts

name:    .byte "SAVE", 0
message: .byte "STARTS: ", 0
failed:  .byte "NO SAVE FILE", 0
