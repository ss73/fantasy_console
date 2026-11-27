; pico_iscntc.s - BREAK check for the Pico retro console.
;
; Called before every statement. Keys typed while a program runs go into
; BASIC's type-ahead queue (for GET and INPUT); Esc is the BREAK key.
; Preserves X and Y (LIST relies on it) and falls into STOP on a break.

ISCNTC:
        lda     KBD_STATUS
        and     #$1F
        bne     @poll
        rts
@poll:  jsr     PICO_POLLKEYS
        bcs     @break
        rts
@break: lda     #3
        cmp     #3                      ; Z = 1, C = 1: STOP treats it as BREAK
;!!! runs into "STOP"
