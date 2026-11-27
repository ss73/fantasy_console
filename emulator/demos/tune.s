; tune.s - the kernal music driver: a song with PCM drums, plus effects.
; title: Kernal Tune
;
; The song and the drum samples come from the cart's MUS and PCM chunks
; (demos/tune.mus and demos/tune.samples, built with tools/mus.py and
; tools/pcm.py). The kernal's default VSYNC handler runs the driver, so the
; program only starts songs and effects.
;
; Keyboard: X (pad A) zap, Z (pad B) coin, S (pad X) snare sample,
; Return (Start) stops or restarts the music.

        .setcpu "W65C02"
        .include "console.inc"
        .include "tune.mus.inc"

        .zeropage
playing: .res 1

        .segment "CODE"
start:
        ldx #0
@text:  lda message,x
        beq @go
        KERNAL K_CHROUT
        inx
        bne @text
@go:    lda #SONG_THEME
        KERNAL K_MUSIC_PLAY
        lda #1
        sta playing
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

frame:  wai
        KERNAL K_PADREAD

        lda PAD1_NEW+1
        and #>BTN_A
        beq :+
        lda #SONG_ZAP
        KERNAL K_SFX_PLAY

:       lda PAD1_NEW
        and #<BTN_B
        beq :+
        lda #SONG_COIN
        KERNAL K_SFX_PLAY

:       lda PAD1_NEW+1
        and #>BTN_X
        beq :+
        lda #SAMPLE_SNARE
        ldx #5                  ; the song's drums use voice 4
        KERNAL K_PCM_PLAY

:       lda PAD1_NEW
        and #<BTN_START
        beq @done
        lda playing
        beq @start
        KERNAL K_MUSIC_STOP
        stz playing
        bra @done
@start: lda #SONG_THEME
        KERNAL K_MUSIC_PLAY
        lda #1
        sta playing
@done:  jmp frame

message:
        .byte "KERNAL MUSIC DRIVER", 13, 13
        .byte "4 SYNTH CHANNELS AND PCM DRUMS FROM", 13
        .byte "THE CART'S MUS AND PCM CHUNKS.", 13, 13
        .byte "A (KEY X)       ZAP EFFECT", 13
        .byte "B (KEY Z)       COIN EFFECT", 13
        .byte "X (KEY S)       SNARE SAMPLE", 13
        .byte "START (RETURN)  STOP / PLAY", 13, 0
