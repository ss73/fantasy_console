; pico_inline.s - line input for the Pico retro console (replaces INLIN).
;
; Reads a line into INPUTBUFFER with echo, a blinking cursor and backspace.
; Letters outside quotes become capitals, so keywords are recognised however
; they are typed. While a .bas file is being loaded, lines come from the
; file instead and nothing is echoed.

        .setcpu "W65C02"

INLIN:
        lda     PICO_FLAGS
        and     #$10                    ; a .bas load just finished
        beq     @start
        lda     PICO_FLAGS
        and     #$EF
        sta     PICO_FLAGS
        and     #$20                    ; RUN"name": run it now
        beq     @ready
        lda     PICO_FLAGS
        and     #$DF
        sta     PICO_FLAGS
        ldx     #0
@run:   lda     run_text,x
        beq     @done
        sta     INPUTBUFFER,x
        jsr     MONCOUT
        inx
        bne     @run
@ready: lda     #<QT_OK
        ldy     #>QT_OK
        jsr     STROUT
@start:
        ldx     #0
        stz     PICO_QUOTE
@next:  jsr     PICO_LINECHAR
        cmp     #13
        beq     @done
        cmp     #10
        beq     @done
        cmp     #8
        beq     @bs
        cmp     #$20
        bcc     @next
        cmp     #$7F
        bcs     @next
        cmp     #'"'
        bne     @case
        pha
        lda     PICO_QUOTE
        eor     #1
        sta     PICO_QUOTE
        pla
@case:  ldy     PICO_QUOTE
        bne     @store
        cmp     #'a'
        bcc     @store
        cmp     #'z'+1
        bcs     @store
        and     #$DF
@store: cpx     #79                     ; buffer full (a whole 80-column line less
        bcs     @next                   ; the cursor's column): ignore the key
        sta     INPUTBUFFER,x
        inx
        jsr     MONCOUT
        bra     @next
@bs:    cpx     #0
        beq     @next
        dex
        lda     INPUTBUFFER,x
        cmp     #'"'
        bne     @bs2
        lda     PICO_QUOTE
        eor     #1
        sta     PICO_QUOTE
@bs2:   lda     #8
        jsr     MONCOUT
        bra     @next
@done:  jmp     L29B9                   ; terminate the line, print a new line

; The zero page blocks end with CHRGET, which must stay clear of the
; keyword-table pointer at $F0 (pico_defines.s)
        .assert CHRGET + GENERIC_CHRGET_END - GENERIC_CHRGET <= PICO_TOKP, error, "BASIC's zero page reaches PICO_TOKP"

run_text:
        .byte   "RUN", 0

; Next character of the line: from the file being loaded, or from the
; keyboard with a blinking cursor. Preserves X.
PICO_LINECHAR:
        bit     PICO_FLAGS
        bvc     @key
        lda     PICO_BUFPOS
        cmp     PICO_BUFLEN
        bne     @have
        jsr     pico_fill
        bne     @have
        jsr     pico_close              ; end of file: back to the keyboard
        lda     PICO_FLAGS
        and     #$3F
        ora     #$10
        sta     PICO_FLAGS
        lda     #13
        rts
@have:  ldy     PICO_BUFPOS
        lda     PICO_IOBUF,y
        inc     PICO_BUFPOS
        rts
@key:   jsr     PICO_GETKEY_NB
        bne     @got
@wait:  lda     FRAME                   ; cursor on for 16 frames, off for 16
        and     #16
        beq     @on
        lda     #' '
        bra     @draw
@on:    lda     #'_'
@draw:  KERNAL  K_CURSOR
        jsr     pico_idle
        jsr     PICO_GETKEY_NB
        beq     @wait
@got:   pha
        lda     #' '
        KERNAL  K_CURSOR
        pla
        rts

        .setcpu "6502"
