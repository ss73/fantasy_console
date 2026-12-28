; A small SID music player and an original tune for testing the console's SID player
; (firmware/src/sidplay.c). make_tune.py writes the music into tune_data.inc and builds
; console_test.sid. Init at $1000, play at $1003, once a frame (PAL, 50 Hz).
;
; Per channel: an order list of patterns; a pattern is a byte stream of notes ($00-$5F, C0 up),
; rests ($60), and commands: $61 n instrument, $62 n length in frames, $63 tie, $64 n the top bits
; of $D418 (3OFF), $FE end. An instrument has an envelope, a wavetable (per frame: control byte and
; a note offset, or $80 + an absolute note; $FF n jumps to entry n), a pulse width sweep, vibrato
; after a delay, and optionally a filter: cutoff start and sweep, mode and resonance.

        .setcpu "6502"

SID     = $D400

fl      = $F7                   ; frequency being built
fh      = $F8
delta   = $F9
count   = $FA
ptr     = $FB                   ; and $FC
so      = $FD                   ; this channel's SID register offset
note    = $FE

        .segment "CODE"

        jmp init
        jmp play

init:   lda #0
        ldx #$18
@sid:   sta SID,x
        dex
        bpl @sid
        sta g_route
        sta g_fspd
        sta g_flags
        sta g_cut
        sta g_fres
        lda #$10
        sta g_fmode
        ldx #2
@ch:    lda #0
        sta ch_ord,x
        sta ch_ctrl,x
        sta ch_inst,x
        sta ch_note,x
        sta ch_wpos,x
        sta ch_pwl,x
        sta ch_pwh,x
        lda #1
        sta ch_dur,x
        lda #6
        sta ch_len,x
        lda #$FF
        sta ch_gmask,x
        jsr next_pattern
        dex
        bpl @ch
        rts

play:   ldx #2
@ch:    lda sidoff,x
        sta so
        dec ch_dur,x
        bne @upd
        jsr read_event
@upd:   jsr update
        dex
        bpl @ch

        lda g_fspd                ; the filter's cutoff sweep, clamped at both ends
        beq @fset
        bmi @down
        clc
        adc g_cut
        bcc @store
        lda #$FF
        bne @store
@down:  clc
        adc g_cut
        bcs @store
        lda #0
@store: sta g_cut
@fset:  lda #0
        sta SID+$15
        lda g_cut
        sta SID+$16
        lda g_fres
        ora g_route
        sta SID+$17
        lda g_fmode
        ora g_flags
        ora #$0F                  ; full volume
        sta SID+$18
        rts

; ---- patterns

next_pattern:                     ; x: channel
        lda ord_lo,x
        sta ptr
        lda ord_hi,x
        sta ptr+1
        ldy ch_ord,x
        lda (ptr),y
        cmp #$FF
        bne @ok
        iny
        lda (ptr),y               ; loop to this order position
        tay
        lda (ptr),y
@ok:    iny
        pha
        tya
        sta ch_ord,x
        pla
        tay
        lda pat_lo,y
        sta ch_pl,x
        lda pat_hi,y
        sta ch_ph,x
        rts

read_event:                       ; x: channel
        lda ch_pl,x
        sta ptr
        lda ch_ph,x
        sta ptr+1
        ldy #0
@loop:  lda (ptr),y
        iny
        cmp #$60
        bcc @note
        beq @rest
        cmp #$61
        beq @inst
        cmp #$62
        beq @len
        cmp #$63
        beq advance
        cmp #$64
        beq @flags
        jsr next_pattern          ; $FE: the pattern ended
        jmp read_event
@inst:  lda (ptr),y
        iny
        sta ch_inst,x
        jmp @loop
@len:   lda (ptr),y
        iny
        sta ch_len,x
        jmp @loop
@flags: lda (ptr),y
        iny
        sta g_flags
        jmp @loop
@rest:  lda #$FE                  ; gate off from now on
        sta ch_gmask,x
        jmp advance
@note:  sta ch_note,x
        jsr advance
        jmp trigger

advance:                          ; past y bytes, and wait the length
        tya
        clc
        adc ch_pl,x
        sta ch_pl,x
        bcc @nc
        inc ch_ph,x
@nc:    lda ch_len,x
        sta ch_dur,x
        rts

trigger:                          ; a new note: restart the instrument
        ldy ch_inst,x
        lda #$FF
        sta ch_gmask,x
        lda ins_wave,y
        sta ch_wpos,x
        lda ins_pw,y
        sta ch_pwh,x
        lda #0
        sta ch_pwl,x
        sta ch_pwdir,x
        sta ch_vibt,x
        lda ins_ad,y
        pha
        lda ins_sr,y
        ldy so
        sta SID+6,y
        pla
        sta SID+5,y
        lda ch_ctrl,x             ; gate off now, on again in update: the envelope restarts
        and #$FE
        sta SID+4,y
        ldy ch_inst,x
        lda ins_filt,y
        beq @nof
        sta g_cut
        lda ins_fspd,y
        sta g_fspd
        lda ins_fmode,y
        sta g_fmode
        lda ins_fres,y
        sta g_fres
        lda chbit,x
        ora g_route
        sta g_route
        rts
@nof:   lda chbit,x
        eor #$FF
        and g_route
        sta g_route
        rts

; ---- every frame

update:                           ; x: channel
        ldy ch_wpos,x
@w:     lda wtab,y
        cmp #$FF
        bne @wok
        lda wtab+1,y
        tay
        jmp @w
@wok:   and ch_gmask,x
        sta ch_ctrl,x
        lda wtab+1,y
        bmi @abs
        clc
        adc ch_note,x
        jmp @nset
@abs:   and #$7F
@nset:  sta note
        iny
        iny
        tya
        sta ch_wpos,x

        ldy note
        lda ftab_lo,y
        sta fl
        lda ftab_hi,y
        sta fh

        ldy ch_inst,x             ; vibrato, after its delay
        lda ins_vib,y
        beq @novib
        cmp ch_vibt,x
        bcs @novib
        lda fl                    ; one step is the frequency / 128
        asl
        lda fh
        rol
        sta delta
        lda ch_vibt,x
        and #7
        tay
        lda vibmul,y
        beq @novib
        bmi @vneg
        sta count
@vup:   clc
        lda fl
        adc delta
        sta fl
        lda fh
        adc #0
        sta fh
        dec count
        bne @vup
        beq @novib
@vneg:  eor #$FF
        clc
        adc #1
        sta count
@vdn:   sec
        lda fl
        sbc delta
        sta fl
        lda fh
        sbc #0
        sta fh
        dec count
        bne @vdn
@novib: inc ch_vibt,x
        bne @vt
        lda #$F8                  ; keep counting phases past the delay
        sta ch_vibt,x
@vt:
        ldy ch_inst,x             ; pulse width sweep, between $200 and $E00
        lda ins_pwspd,y
        beq @pwset
        sta count
        lda ch_pwdir,x
        bne @pwdn
        clc
        lda ch_pwl,x
        adc count
        sta ch_pwl,x
        lda ch_pwh,x
        adc #0
        sta ch_pwh,x
        cmp #$0E
        bcc @pwset
        lda #1
        sta ch_pwdir,x
        bne @pwset
@pwdn:  sec
        lda ch_pwl,x
        sbc count
        sta ch_pwl,x
        lda ch_pwh,x
        sbc #0
        sta ch_pwh,x
        cmp #$02
        bcs @pwset
        lda #0
        sta ch_pwdir,x
@pwset: ldy so
        lda fl
        sta SID+0,y
        lda fh
        sta SID+1,y
        lda ch_pwl,x
        sta SID+2,y
        lda ch_pwh,x
        sta SID+3,y
        lda ch_ctrl,x
        sta SID+4,y
        rts

sidoff: .byte 0, 7, 14
chbit:  .byte 1, 2, 4
vibmul: .byte 0, 1, 2, 1, 0, $FF, $FE, $FF

        .include "tune_data.inc"

        .segment "BSS"

ch_ord:   .res 3
ch_pl:    .res 3
ch_ph:    .res 3
ch_dur:   .res 3
ch_len:   .res 3
ch_inst:  .res 3
ch_note:  .res 3
ch_wpos:  .res 3
ch_ctrl:  .res 3
ch_gmask: .res 3
ch_pwl:   .res 3
ch_pwh:   .res 3
ch_pwdir: .res 3
ch_vibt:  .res 3
g_route:  .res 1
g_fspd:   .res 1
g_flags:  .res 1
g_cut:    .res 1
g_fres:   .res 1
g_fmode:  .res 1
