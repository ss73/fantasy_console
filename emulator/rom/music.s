; music.s - kernal music and sample driver (included by kernal.s).
;
; A cart's MUS chunk is loaded into RAM banks 14-15 and its PCM chunk into
; banks 6-13 (both start at $A000 of the first bank). The driver runs from
; the default VSYNC interrupt; programs with their own IRQ handler call
; K_MUSIC_TICK once per frame instead.
;
; MUS data (offsets are from the start of the data, little-endian):
;   0       number of songs, 1 number of instruments
;   2       songs, 9 bytes each: speed (frames per tick), 4 channel offsets
;           (0 = unused channel)
;   then    instruments, 6 bytes each: WAVE, ATK_DEC, SUS_REL, VOLUME,
;           CTRL bits (sync/ring), reserved
;   then    channel streams:
;     $00-$5F note (0 = C0) + ticks     $60 rest + ticks
;     $61 instrument n                  $62 volume v
;     $63 loop point                    $64 jump to loop point
;     $65 end of channel                $66 play PCM sample n on voice 4
;
; PCM data: count, then 5 bytes per sample: offset (2), length (2), rate
; (APU PCM_RATE value); sample bytes are signed 8-bit.
;
; Music channels 0-3 drive APU voices 0-3. A sound effect (any song's
; channel 0, at that song's speed) borrows voice 3 until it ends.

MUS_BANK        = 14
PCM_BANK        = 6
NCH             = 5             ; 4 music channels + the sound-effect channel

MUS_SPEED       = $0280
MUS_COUNT       = $0281
MUS_PLAYING     = $0282
CH_POS_LO       = $0283         ; 5 bytes each
CH_POS_HI       = $0288
CH_LOOP_LO      = $028D
CH_LOOP_HI      = $0292
CH_WAIT         = $0297
CH_ON           = $029C
CH_CTRL         = $02A1         ; instrument CTRL bits per channel
SFX_SPEED       = $02A6
SFX_COUNT       = $02A7
PCM_POS_LO      = $02A8         ; 2 bytes each: voices 4 and 5
PCM_POS_HI      = $02AA
PCM_LEFT_LO     = $02AC
PCM_LEFT_HI     = $02AE
M_TMP           = $02B0         ; 4 bytes
M_VOICE         = $02B4         ; APU voice for the channel being run
M_MUTE          = $02B5         ; nonzero: advance the stream, no APU writes
M_CH            = $02B6
M_GUARD         = $02B7

music_init:
        stz MUS_PLAYING
        ldx #NCH - 1
:       stz CH_ON,x
        dex
        bpl :-
        stz PCM_LEFT_LO
        stz PCM_LEFT_LO+1
        stz PCM_LEFT_HI
        stz PCM_LEFT_HI+1
        rts

; ---- reading banked data ----------------------------------------------------
; Reads the byte at offset M_TMP/M_TMP+1 of the MUS data into A.
mus_read_at:
        lda M_TMP+1
        lsr
        lsr
        lsr
        lsr
        lsr
        clc
        adc #MUS_BANK
        sta RAM_BANK
        lda M_TMP+1
        and #$1F
        ora #$A0
        sta mfetch+2
        lda M_TMP
        sta mfetch+1
        jmp mfetch

; Reads the next stream byte of channel X and advances it.
ch_read:
        lda CH_POS_LO,x
        sta M_TMP
        lda CH_POS_HI,x
        sta M_TMP+1
        inc CH_POS_LO,x
        bne :+
        inc CH_POS_HI,x
:       jmp mus_read_at

; M_TMP = 2 + A * 9 (a song entry)
song_entry:
        sta M_TMP
        stz M_TMP+1
        ldy #3                  ; A*8
:       asl M_TMP
        rol M_TMP+1
        dey
        bne :-
        clc                     ; + A + 2
        adc M_TMP
        sta M_TMP
        lda M_TMP+1
        adc #0
        sta M_TMP+1
        clc
        lda M_TMP
        adc #2
        sta M_TMP
        bcc :+
        inc M_TMP+1
:       rts

inc_tmp:
        inc M_TMP
        bne :+
        inc M_TMP+1
:       rts

; ---- K_MUSIC_PLAY: A = song ----------------------------------------------------
music_play:
        php
        sei
        phx
        phy
        ldx RAM_BANK
        phx
        jsr song_entry
        jsr mus_read_at         ; speed
        sta MUS_SPEED
        lda #1
        sta MUS_COUNT
        ldx #0
@ch:    jsr inc_tmp
        jsr mus_read_at
        sta CH_POS_LO,x
        sta CH_LOOP_LO,x
        pha
        jsr inc_tmp
        jsr mus_read_at
        sta CH_POS_HI,x
        sta CH_LOOP_HI,x
        tay
        pla
        stz CH_ON,x
        bne @on                 ; offset 0 = unused channel
        cpy #0
        beq @next
@on:    lda #1
        sta CH_ON,x
        sta CH_WAIT,x
        stz CH_CTRL,x
@next:  inx
        cpx #4
        bne @ch
        lda #1
        sta MUS_PLAYING
        pla
        sta RAM_BANK
        ply
        plx
        plp
        rts

; ---- K_MUSIC_STOP ----------------------------------------------------------------
music_stop:
        php
        sei
        pha
        phx
        stz MUS_PLAYING
        lda APU_VOICE
        pha
        ldx #3
:       stz CH_ON,x
        stx APU_VOICE
        stz APU_CTRL
        dex
        bpl :-
        pla
        sta APU_VOICE
        plx
        pla
        plp
        rts

; ---- K_SFX_PLAY: A = song whose channel 0 is the effect ------------------------
sfx_play:
        php
        sei
        phx
        phy
        ldx RAM_BANK
        phx
        jsr song_entry
        jsr mus_read_at
        sta SFX_SPEED
        lda #1
        sta SFX_COUNT
        jsr inc_tmp
        jsr mus_read_at
        sta CH_POS_LO+4
        sta CH_LOOP_LO+4
        jsr inc_tmp
        jsr mus_read_at
        sta CH_POS_HI+4
        sta CH_LOOP_HI+4
        lda #1
        sta CH_ON+4
        sta CH_WAIT+4
        stz CH_CTRL+4
        pla
        sta RAM_BANK
        ply
        plx
        plp
        rts

; ---- K_MUSIC_TICK: once per frame ----------------------------------------------
music_tick:
        pha
        phx
        phy
        lda RAM_BANK
        pha
        lda APU_VOICE           ; the program may be mid-way through APU writes
        pha

        lda MUS_PLAYING
        beq @sfx
        dec MUS_COUNT
        bne @sfx
        lda MUS_SPEED
        sta MUS_COUNT
        ldx #0
@ch:    lda CH_ON,x
        beq @next
        dec CH_WAIT,x
        bne @next
        stx M_VOICE
        stz M_MUTE
        cpx #3                  ; voice 3 belongs to a playing sound effect
        bne :+
        lda CH_ON+4
        sta M_MUTE
:       jsr run_channel
@next:  inx
        cpx #4
        bne @ch

@sfx:   lda CH_ON+4
        beq @pcm
        dec SFX_COUNT
        bne @pcm
        lda SFX_SPEED
        sta SFX_COUNT
        dec CH_WAIT+4
        bne @pcm
        lda #3
        sta M_VOICE
        stz M_MUTE
        ldx #4
        jsr run_channel

@pcm:   jsr pcm_service
        pla
        sta APU_VOICE
        pla
        sta RAM_BANK
        ply
        plx
        pla
        rts

; Runs channel X until it reaches a note, a rest or its end.
run_channel:
        stx M_CH
        lda #64                 ; guard against loops that take no time
        sta M_GUARD
@cmd:   dec M_GUARD
        bne :+
        jmp @end
:       ldx M_CH
        jsr ch_read
        cmp #$60
        bcc @note
        beq @rest
        cmp #$61
        bne :+
        jmp @inst
:       cmp #$62
        bne :+
        jmp @vol
:       cmp #$63
        bne :+
        jmp @mark
:       cmp #$64
        bne :+
        jmp @jump
:       cmp #$66
        bne :+
        jmp @sample
:       jmp @end                ; $65 or anything unknown

@note:  asl                     ; note table index
        tay
        jsr ch_read             ; duration
        sta CH_WAIT,x
        lda M_MUTE
        bne @done
        lda M_VOICE
        sta APU_VOICE
        lda notes,y
        sta APU_FREQ
        lda notes+1,y
        sta APU_FREQ+1
        lda CH_CTRL,x           ; gate off then on restarts the envelope
        sta APU_CTRL
        ora #1
        sta APU_CTRL
@done:  rts

@rest:  jsr ch_read
        sta CH_WAIT,x
        lda M_MUTE
        bne @done
        lda M_VOICE
        sta APU_VOICE
        lda CH_CTRL,x
        sta APU_CTRL
        rts

@inst:  jsr ch_read             ; instrument n: offset 2 + songs*9 + n*6
        sta M_TMP+2
        stz M_TMP
        stz M_TMP+1
        jsr mus_read_at         ; number of songs
        jsr song_entry
        lda M_TMP+2             ; + n*6
        asl
        clc
        adc M_TMP+2
        asl
        clc
        adc M_TMP
        sta M_TMP
        bcc :+
        inc M_TMP+1
:       ldx M_CH
        lda M_MUTE
        bne @inst_skip
        lda M_VOICE
        sta APU_VOICE
        jsr mus_read_at
        sta APU_WAVE
        jsr inc_tmp
        jsr mus_read_at
        sta APU_ATK_DEC
        jsr inc_tmp
        jsr mus_read_at
        sta APU_SUS_REL
        jsr inc_tmp
        jsr mus_read_at
        sta APU_VOLUME
        jsr inc_tmp
        jsr mus_read_at
        and #$06
        ldx M_CH
        sta CH_CTRL,x
@inst_skip:
        jmp @cmd

@vol:   jsr ch_read
        ldy M_MUTE
        bne :+
        ldy M_VOICE
        sty APU_VOICE
        sta APU_VOLUME
:       jmp @cmd

@mark:  lda CH_POS_LO,x
        sta CH_LOOP_LO,x
        lda CH_POS_HI,x
        sta CH_LOOP_HI,x
        jmp @cmd

@jump:  lda CH_LOOP_LO,x
        sta CH_POS_LO,x
        lda CH_LOOP_HI,x
        sta CH_POS_HI,x
        jmp @cmd

@sample:                        ; samples use voice 4, so they play even when muted
        jsr ch_read
        ldx #4
        jsr pcm_play_internal
        jmp @cmd

@end:   ldx M_CH
        stz CH_ON,x
        lda M_MUTE
        bne :+
        lda M_VOICE
        sta APU_VOICE
        stz APU_CTRL
:       rts

; ---- PCM samples ---------------------------------------------------------------
; K_PCM_PLAY: A = sample, X = voice (4 or 5)
pcm_play:
        php
        sei
        pha
        phx
        phy
        ldy RAM_BANK
        phy
        ldy APU_VOICE
        phy
        jsr pcm_play_internal
        pla
        sta APU_VOICE
        pla
        sta RAM_BANK
        ply
        plx
        pla
        plp
        rts

; A = sample, X = voice. Clobbers A, X, Y, RAM_BANK, APU_VOICE.
pcm_play_internal:
        cpx #4
        bcc @out
        cpx #6
        bcs @out
        stx APU_VOICE
        ldy #PCM_BANK
        sty RAM_BANK
        cmp $A000               ; sample count
        bcs @out
        sta M_TMP               ; entry = 1 + n*5
        asl
        asl
        adc M_TMP               ; carry is clear: n < 51
        tay
        txa
        and #1
        tax                     ; X = slot 0 or 1
        lda $A001,y
        sta PCM_POS_LO,x
        lda $A002,y
        sta PCM_POS_HI,x
        lda $A003,y
        sta PCM_LEFT_LO,x
        lda $A004,y
        sta PCM_LEFT_HI,x
        lda $A005,y
        sta APU_PCM_RATE
        lda #1
        sta APU_PCM_CTRL        ; reset the FIFO, no loop
        lda #63
        sta APU_VOLUME
        ldy #8                  ; fill the whole 2 KB FIFO
        jmp pcm_fill
@out:   rts

; K_PCM_STOP: X = voice (4 or 5)
pcm_stop:
        php
        sei
        pha
        phx
        cpx #4
        bcc @out
        cpx #6
        bcs @out
        lda APU_VOICE
        pha
        stx APU_VOICE
        lda #1
        sta APU_PCM_CTRL        ; empty the FIFO
        pla
        sta APU_VOICE
        txa
        and #1
        tax
        stz PCM_LEFT_LO,x
        stz PCM_LEFT_HI,x
@out:   plx
        pla
        plp
        rts

; Feeds the FIFOs that have dropped below half full.
pcm_service:
        ldx #0
@slot:  lda PCM_LEFT_LO,x
        ora PCM_LEFT_HI,x
        beq @next
        txa
        ora #4
        sta APU_VOICE
        bit APU_PCM_CTRL        ; bit 6: half empty
        bvc @next
        phx
        ldy #4                  ; 1 KB
        jsr pcm_fill
        plx
@next:  inx
        cpx #2
        bne @slot
        rts

; Pushes up to Y x 256 bytes of slot X into the selected voice's FIFO.
pcm_fill:
        sty M_TMP+3
@page:  lda PCM_LEFT_LO,x
        ora PCM_LEFT_HI,x
        beq @done
        lda PCM_POS_HI,x        ; bank and page of the position
        lsr
        lsr
        lsr
        lsr
        lsr
        clc
        adc #PCM_BANK
        sta RAM_BANK
        lda PCM_POS_HI,x
        and #$1F
        ora #$A0
        sta pcopy+2
        lda PCM_POS_LO,x        ; bytes to the end of this page
        eor #$FF
        clc
        adc #1                  ; 256 - lo (0 means a full page)
        sta M_TMP
        lda PCM_LEFT_HI,x       ; but no more than what is left
        bne :+
        lda PCM_LEFT_LO,x
        ldy M_TMP
        beq @useleft            ; full page available, fewer bytes left
        cmp M_TMP
        bcs :+
@useleft:
        sta M_TMP
:       ldy PCM_POS_LO,x        ; copy M_TMP bytes (0 = 256)
        lda M_TMP
        clc
        adc PCM_POS_LO,x
        sta pcopy_end+1         ; stop when Y wraps to here
        phx
        jsr pcopy
        plx
        ; advance position, reduce what is left
        lda M_TMP
        clc
        adc PCM_POS_LO,x
        sta PCM_POS_LO,x
        bcc :+
        inc PCM_POS_HI,x
:       lda M_TMP
        bne :+
        inc PCM_POS_HI,x        ; a full page
        dec PCM_LEFT_HI,x
        bra @count
:       sec
        lda PCM_LEFT_LO,x
        sbc M_TMP
        sta PCM_LEFT_LO,x
        bcs @count
        dec PCM_LEFT_HI,x
@count: dec M_TMP+3
        beq @done
        jmp @page
@done:  rts

; Note table: APU FREQ values for C0..B7 (generated by gen_assets.py).
notes:
        .incbin "notes.bin"
