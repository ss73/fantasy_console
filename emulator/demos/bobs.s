; bobs.s - blitter bobs at any pixel position.
; title: Blitter Bobs
;
; Keyboard: arrows move the sprite, X (pad A) plays the sound.
;
; Shows: pixel-mode KEY blits (4 bpp bobs at odd X), background restore with
; pixel-mode COPY, FILL and LINE for the backdrop, a display list that
; rewrites palette entry 1 on every sky scanline, MXU SIN/COS/MUL for the
; motion, a hardware sprite on the d-pad, and a sound on the A button.

        .setcpu "W65C02"
        .include "console.inc"

NBOBS   = 8
SCREEN  = $00000                ; 320x240 4 bpp bitmap, 160 bytes per row
BACK    = $0A000                ; clean copy of the backdrop
BALL    = $14000                ; 16x16 4 bpp, 8 bytes per row
DLIST   = $16000
SKY     = 100                   ; sky rows

        .zeropage
t:      .res 2                  ; motion angle, 65,536 per turn
bx_lo:  .res NBOBS
bx_hi:  .res NBOBS
by:     .res NBOBS
ox_lo:  .res NBOBS
ox_hi:  .res NBOBS
oy:     .res NBOBS
drawn:  .res 1
ship_x: .res 2
ship_y: .res 1
sfx:    .res 1
sfx_f:  .res 2
idx:    .res 1
tmp:    .res 2
ptr:    .res 2

; Store a 16-bit constant into a register pair.
.macro SET16 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
.endmacro

; Store a 24-bit VRAM address into a blitter address register.
.macro SET24 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
        lda #^(value)
        sta reg+2
.endmacro

        .segment "CODE"
start:
        ; ---- layer 0: 4 bpp bitmap at SCREEN ----
        lda #$05                ; bitmap, 4 bpp
        sta L0_CONFIG
        stz L0_TILE_BASE
        stz L0_PAL_OFS

        ; ---- ball graphics into VRAM ----
        VADDR0 BALL, 1
        ldx #0
@ball:  lda ball,x
        sta VDP_DATA0
        inx
        cpx #128
        bne @ball

        jsr draw_backdrop
        jsr build_display_list

        ; ---- sprite 0: the ball, front of everything ----
        VADDR0 VRAM_SPRITES, 1
        lda #<(BALL / 32)
        sta VDP_DATA0
        lda #>(BALL / 32)
        sta VDP_DATA0
        SET16 ship_x, 152
        lda #200
        sta ship_y
        jsr update_ship_sprite_body
        lda #$1C                ; depth 3 (front), collision mask 1
        sta VDP_DATA0
        lda #$05                ; 16x16, palette offset 0
        sta VDP_DATA0

        lda #DC_ON | DC_L0 | DC_L1 | DC_SPRITES | DC_DLIST
        sta DC_CTRL

        ; ---- title text in yellow on the text layer ----
        lda #7
        KERNAL K_SETCOLOUR
        ldx #0
@title: lda title,x
        beq @titled
        KERNAL K_CHROUT
        inx
        bra @title
@titled:

        ; ---- sound: voice 0 sawtooth ----
        stz APU_VOICE
        lda #WAVE_SAW
        sta APU_WAVE
        lda #50
        sta APU_VOLUME
        lda #$08                ; fast attack, decay 300 ms
        sta APU_ATK_DEC
        lda #$04                ; sustain 0, release
        sta APU_SUS_REL

        lda #FMT_FIX16
        sta MXU_FMT
        stz drawn
        stz sfx
        stz t
        stz t+1
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

; ---------------------------------------------------------------------------
frame:
        wai
        lda drawn
        beq @skip
        jsr restore_bobs
@skip:  jsr move_bobs
        jsr draw_bobs
        lda #1
        sta drawn
        jsr ship
        jsr sound
        clc
        lda t
        adc #<300
        sta t
        lda t+1
        adc #>300
        sta t+1
        bra frame

; ---------------------------------------------------------------------------
; Backdrop: sky and ground fills, a perspective grid of lines, then a copy
; of the whole screen to BACK for restoring under the bobs.
draw_backdrop:
        SET24 BLT_DST, SCREEN
        SET16 BLT_DST_STRIDE, 160
        SET16 BLT_WIDTH, 320
        SET16 BLT_HEIGHT, SKY
        stz BLT_FORMAT
        lda #BLT_FILL
        sta BLT_OP
        lda #1                  ; colour 1: recoloured per line by the display list
        sta BLT_COLOUR
        lda #1
        sta BLT_CTRL

        SET24 BLT_DST, SCREEN + SKY * 160
        SET16 BLT_HEIGHT, 240 - SKY
        lda #5                  ; green
        sta BLT_COLOUR
        lda #1
        sta BLT_CTRL

        ; grid: lines from the vanishing point to the bottom edge
        SET24 BLT_DST, SCREEN
        SET16 BLT_HEIGHT, 240   ; clip rectangle for LINE
        lda #BLT_LINE
        sta BLT_OP
        lda #13
        sta BLT_COLOUR
        SET16 tmp, -160
@ray:   SET16 BLT_X0, 160
        SET16 BLT_Y0, SKY
        lda tmp
        sta BLT_X1
        lda tmp+1
        sta BLT_X1+1
        SET16 BLT_Y1, 239
        lda #1
        sta BLT_CTRL
        clc
        lda tmp
        adc #40
        sta tmp
        lda tmp+1
        adc #0
        sta tmp+1
        cmp #>520
        bne @ray
        lda tmp
        cmp #<520
        bne @ray

        ; horizontal grid lines
        ldx #0
@row:   SET16 BLT_X0, 0
        SET16 BLT_X1, 319
        lda rows,x
        sta BLT_Y0
        sta BLT_Y1
        stz BLT_Y0+1
        stz BLT_Y1+1
        lda #1
        sta BLT_CTRL
        inx
        cpx #rows_end - rows
        bne @row

        ; horizon in yellow
        lda #7
        sta BLT_COLOUR
        SET16 BLT_Y0, SKY
        SET16 BLT_Y1, SKY
        lda #1
        sta BLT_CTRL

        ; keep a clean copy
        SET24 BLT_SRC, SCREEN
        SET24 BLT_DST, BACK
        SET16 BLT_SRC_STRIDE, 160
        SET16 BLT_WIDTH, 320
        SET16 BLT_HEIGHT, 240
        lda #BLT_COPY
        sta BLT_OP
        lda #1
        sta BLT_CTRL
        rts

rows:   .byte 104, 110, 119, 132, 151, 178, 216
rows_end:

; ---------------------------------------------------------------------------
; Display list: for each sky line, point VRAM port 1 at palette entry 1 and
; write the gradient colour. Entries are (line, I/O register, value).
build_display_list:
        VADDR0 DLIST, 1
        SET16 ptr, sky
        ldx #0                  ; line
@line:  lda #$24                ; ADDR1 low
        ldy #$02
        jsr dl_entry
        lda #$25                ; ADDR1 middle
        ldy #$FA
        jsr dl_entry
        lda #$26                ; ADDR1 high: A16, step +1
        ldy #$11
        jsr dl_entry
        ldy #0
        lda (ptr),y
        tay
        lda #$27                ; DATA1: colour low byte
        jsr dl_entry
        ldy #1
        lda (ptr),y
        tay
        lda #$27                ; DATA1: colour high byte
        jsr dl_entry
        clc
        lda ptr
        adc #2
        sta ptr
        bcc :+
        inc ptr+1
:       inx
        cpx #SKY
        bne @line
        lda #$FF                ; end of list
        sta VDP_DATA0
        sta VDP_DATA0
        SET16 DLIST_BASE, DLIST / 4
        rts

; X = line, A = register, Y = value
dl_entry:
        stx VDP_DATA0
        stz VDP_DATA0
        sta VDP_DATA0
        sty VDP_DATA0
        rts

; ---------------------------------------------------------------------------
; Bob positions from the MXU (16.16 fixed point):
;   x = 152 + 140 * sin(t + i/8 turn), y = 140 + 70 * cos(2t + i/8 turn)
move_bobs:
        ldx #0
@bob:   stx idx
        ; angle for x
        txa
        asl
        asl
        asl
        asl
        asl                     ; i * $20 -> high byte of i/8 turn
        clc
        adc t+1
        sta MXU_A+1
        lda t
        sta MXU_A
        stz MXU_A+2
        stz MXU_A+3
        lda #OP_SIN
        sta MXU_OP
        jsr r_to_a
        SET16 MXU_B, 0
        SET16 MXU_B+2, 140
        lda #OP_MUL
        sta MXU_OP
        ldx idx
        clc
        lda MXU_R+2
        adc #<152
        sta bx_lo,x
        lda MXU_R+3
        adc #>152
        sta bx_hi,x

        ; angle for y: 2t + i/8 turn
        lda t
        asl
        sta MXU_A
        lda t+1
        rol
        sta tmp
        txa
        asl
        asl
        asl
        asl
        asl
        clc
        adc tmp
        sta MXU_A+1
        lda #OP_COS
        sta MXU_OP
        jsr r_to_a
        SET16 MXU_B+2, 70
        lda #OP_MUL
        sta MXU_OP
        ldx idx
        clc
        lda MXU_R+2
        adc #140
        sta by,x
        inx
        cpx #NBOBS
        beq :+
        jmp @bob
:       rts

; Copies the MXU result into operand A (reading R waits for the result).
r_to_a:
        lda MXU_R
        sta MXU_A
        lda MXU_R+1
        sta MXU_A+1
        lda MXU_R+2
        sta MXU_A+2
        lda MXU_R+3
        sta MXU_A+3
        rts

; ---------------------------------------------------------------------------
; Restore: pixel-mode COPY from BACK at each bob's previous position.
restore_bobs:
        SET24 BLT_SRC, BACK
        SET24 BLT_DST, SCREEN
        SET16 BLT_SRC_STRIDE, 160
        SET16 BLT_DST_STRIDE, 160
        SET16 BLT_WIDTH, 16
        SET16 BLT_HEIGHT, 16
        SET16 BLT_X2, 320
        SET16 BLT_Y2, 240
        lda #BLT_PIXEL
        sta BLT_FORMAT
        lda #BLT_COPY
        sta BLT_OP
        ldx #0
@r:     lda ox_lo,x
        sta BLT_X0
        sta BLT_X1
        lda ox_hi,x
        sta BLT_X0+1
        sta BLT_X1+1
        lda oy,x
        sta BLT_Y0
        sta BLT_Y1
        stz BLT_Y0+1
        stz BLT_Y1+1
        lda #1
        sta BLT_CTRL
        inx
        cpx #NBOBS
        bne @r
        rts

; Draw: pixel-mode KEY from the ball graphic, colour 0 transparent. Sets every
; register it uses: on the first frame no restore came before it, and the
; registers still hold the backdrop's last blit (a 320x240 byte-mode COPY into
; BACK).
draw_bobs:
        SET24 BLT_SRC, BALL
        SET24 BLT_DST, SCREEN
        SET16 BLT_SRC_STRIDE, 8
        SET16 BLT_DST_STRIDE, 160
        SET16 BLT_WIDTH, 16
        SET16 BLT_HEIGHT, 16
        SET16 BLT_X1, 0
        SET16 BLT_Y1, 0
        SET16 BLT_X2, 320
        SET16 BLT_Y2, 240
        lda #BLT_PIXEL
        sta BLT_FORMAT
        stz BLT_KEY
        lda #BLT_KEYOP
        sta BLT_OP
        ldx #0
@d:     lda bx_lo,x
        sta BLT_X0
        sta ox_lo,x
        lda bx_hi,x
        sta BLT_X0+1
        sta ox_hi,x
        lda by,x
        sta BLT_Y0
        sta oy,x
        stz BLT_Y0+1
        lda #1
        sta BLT_CTRL
        inx
        cpx #NBOBS
        bne @d
        rts

; ---------------------------------------------------------------------------
ship:
        KERNAL K_PADREAD
        lda PAD1
        bit #BTN_RIGHT
        beq :+
        lda ship_x
        cmp #<304
        lda ship_x+1
        sbc #>304
        bcs :+
        clc
        lda ship_x
        adc #2
        sta ship_x
        bcc :+
        inc ship_x+1
:       lda PAD1
        bit #BTN_LEFT
        beq :+
        lda ship_x
        ora ship_x+1
        beq :+
        sec
        lda ship_x
        sbc #2
        sta ship_x
        bcs :+
        dec ship_x+1
:       lda PAD1
        bit #BTN_UP
        beq :+
        lda ship_y
        cmp #2
        bcc :+
        dec ship_y
        dec ship_y
:       lda PAD1
        bit #BTN_DOWN
        beq :+
        lda ship_y
        cmp #222
        bcs :+
        inc ship_y
        inc ship_y
:       VADDR0 VRAM_SPRITES + 2, 1
update_ship_sprite_body:        ; port 0 must point at the sprite's X
        lda ship_x
        sta VDP_DATA0
        lda ship_x+1
        sta VDP_DATA0
        lda ship_y
        sta VDP_DATA0
        stz VDP_DATA0
        rts

; A button: a falling zap on voice 0.
sound:
        stz APU_VOICE
        lda PAD1_NEW+1
        and #>BTN_A
        beq @run
        lda #24
        sta sfx
        SET16 sfx_f, $1800
        lda #1                  ; gate on
        sta APU_CTRL
@run:   lda sfx
        beq @done
        dec sfx
        sec
        lda sfx_f
        sbc #<$00C0
        sta sfx_f
        lda sfx_f+1
        sbc #>$00C0
        sta sfx_f+1
        lda sfx_f
        sta APU_FREQ
        lda sfx_f+1
        sta APU_FREQ+1
        lda sfx
        cmp #12
        bne @done
        stz APU_CTRL            ; gate off: release
@done:  rts

; ---------------------------------------------------------------------------
title:  .byte "BLITTER BOBS: PIXEL MODE, ANY X", 13
        .byte "D-PAD/ARROWS MOVE, A BUTTON (X) = SOUND", 0

ball:
        .byte $00, $00, $00, $09, $90, $00, $00, $00
        .byte $00, $00, $99, $88, $82, $99, $00, $00
        .byte $00, $09, $77, $78, $88, $22, $90, $00
        .byte $00, $97, $77, $77, $88, $82, $29, $00
        .byte $09, $77, $11, $17, $78, $82, $29, $90
        .byte $09, $77, $11, $17, $78, $82, $29, $90
        .byte $08, $77, $11, $17, $78, $82, $29, $90
        .byte $98, $87, $77, $77, $88, $82, $29, $99
        .byte $98, $88, $77, $78, $88, $22, $29, $99
        .byte $02, $88, $88, $88, $82, $22, $99, $90
        .byte $09, $28, $88, $88, $22, $22, $99, $90
        .byte $09, $22, $22, $22, $22, $29, $99, $90
        .byte $00, $92, $22, $22, $29, $99, $99, $00
        .byte $00, $09, $99, $99, $99, $99, $90, $00
        .byte $00, $00, $99, $99, $99, $99, $00, $00
        .byte $00, $00, $00, $09, $90, $00, $00, $00
sky:
        .word $0847, $0847, $0847, $0847, $0847, $0868, $1068, $1068, $1068, $1068
        .word $1089, $1089, $1889, $1889, $18AA, $18AA, $18AA, $18AA, $20AA, $20CB
        .word $20CB, $20CB, $20CB, $20EC, $28EC, $28EC, $28EC, $28EC, $290D, $310D
        .word $310D, $310D, $312E, $312E, $312E, $392E, $392E, $394F, $394F, $394F
        .word $394F, $414F, $4170, $4170, $4170, $4170, $4191, $4991, $4991, $4991
        .word $4991, $49B2, $49B2, $51B2, $51B2, $51D3, $51D3, $51D3, $59D3, $59D3
        .word $59F3, $61F3, $6213, $6A32, $6A32, $7252, $7252, $7A71, $7A71, $8291
        .word $82B0, $8AB0, $8AD0, $92D0, $92EF, $9AEF, $9B0F, $A32F, $A32E, $AB4E
        .word $AB4E, $B36D, $B36D, $BB8D, $BB8D, $C3AC, $C3CC, $CBCC, $CBEB, $D3EB
        .word $D40B, $DC0B, $DC2A, $E44A, $E44A, $EC69, $EC69, $F489, $F489, $FCA8
