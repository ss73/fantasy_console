; cube.s - flat-shaded rotating cube on the MXU and blitter.
; title: MXU Cube
;
; Per frame: build rotate-Y x rotate-X, translate and perspective matrices
; on the MXU, transform the 8 corners in one vertex batch (perspective
; divide and viewport mapping included), cull back faces with MXU int32
; multiplies, then fill each visible face with two blitter TRIs and outline
; it with LINEs. Two 4 bpp bitmaps are double-buffered on layer 0.

        .setcpu "W65C02"
        .include "console.inc"

BUF0    = $00000                ; 320x240 4 bpp = 38,400 bytes each
BUF1    = $09600
OUT     = $0600                 ; transformed vertices: x, y, z (int16)

        .zeropage
t:      .res 2
buf:    .res 1                  ; buffer being drawn: 0 or 1
face:   .res 1
va:     .res 1                  ; vertex offsets (index * 6) of the face corners
vb:     .res 1
vc:     .res 1
vd:     .res 1
tmp:    .res 2
save:   .res 4

.macro SET16 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
.endmacro

.macro SET32 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
        lda #^(value)
        sta reg+2
        lda #<((value) >> 24)
        sta reg+3
.endmacro

        .segment "CODE"
start:
        lda #$05                ; layer 0: bitmap, 4 bpp
        sta L0_CONFIG
        stz L0_PAL_OFS
        lda #11                 ; dark grey backdrop shows through colour 0
        sta BORDER
        lda #DC_ON | DC_L0 | DC_L1
        sta DC_CTRL
        lda #1
        KERNAL K_SETCOLOUR
        ldx #0
@title: lda title,x
        beq @go
        KERNAL K_CHROUT
        inx
        bra @title
@go:    stz buf
        stz t
        stz t+1
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

frame:
        wai
@idle:  bit BLT_STATUS          ; last frame's blits must land before showing it
        bmi @idle
        lda buf                 ; show the buffer just drawn
        beq :+
        lda #<(BUF1 / 512)
:       sta L0_TILE_BASE
        lda buf
        eor #1
        sta buf

        jsr clear
        jsr matrices
        jsr transform
        stz face
@face:  jsr draw_face
        inc face
        lda face
        cmp #6
        bne @face

        clc
        lda t
        adc #<350
        sta t
        lda t+1
        adc #>350
        sta t+1
        bra frame

; Destination registers for the buffer being drawn.
set_dst:
        lda buf
        bne :+
        SET16 BLT_DST, <BUF0
        lda #^BUF0
        sta BLT_DST+2
        rts
:       SET16 BLT_DST, (BUF1 & $FFFF)
        lda #^BUF1
        sta BLT_DST+2
        rts

clear:
        jsr set_dst
        SET16 BLT_DST_STRIDE, 160
        SET16 BLT_WIDTH, 320
        SET16 BLT_HEIGHT, 240
        stz BLT_FORMAT
        lda #BLT_FILL
        sta BLT_OP
        stz BLT_COLOUR
        lda #1
        sta BLT_CTRL
        rts

; M6 = perspective x translate(0, 0, -6) x rotY(t) x rotX(2t)
matrices:
        lda #FMT_FIX16
        sta MXU_FMT
        stz MXU_MDST            ; slot 0: rotate Y by t
        lda t
        sta MXU_A
        lda t+1
        sta MXU_A+1
        lda #OP_MROTY
        sta MXU_OP
        lda #1                  ; slot 1: rotate X by 2t
        sta MXU_MDST
        lda t
        asl
        sta MXU_A
        lda t+1
        rol
        sta MXU_A+1
        lda #OP_MROTX
        sta MXU_OP
        lda #2                  ; slot 2 = 0 x 1
        sta MXU_MDST
        lda #$10
        sta MXU_MSEL
        lda #OP_MMUL
        sta MXU_OP
        lda #3                  ; slot 3: translate (0, 0, -6)
        sta MXU_MDST
        SET32 MXU_A, 0
        SET32 MXU_B, 0
        SET32 MXU_C, $FFFA0000
        lda #OP_MTRANSLATE
        sta MXU_OP
        lda #4                  ; slot 4 = 3 x 2
        sta MXU_MDST
        lda #$23
        sta MXU_MSEL
        lda #OP_MMUL
        sta MXU_OP
        lda #5                  ; slot 5: perspective, 60 degrees, near 1, far 10
        sta MXU_MDST
        SET32 MXU_A, 10923
        SET32 MXU_B, $00010000
        SET32 MXU_C, $000A0000
        lda #OP_MPERSP
        sta MXU_OP
        lda #6                  ; slot 6 = 5 x 4
        sta MXU_MDST
        lda #$45
        sta MXU_MSEL
        lda #OP_MMUL
        sta MXU_OP
        rts

transform:
        SET16 MXU_VSRC, corners
        stz MXU_VSRC+2
        SET16 MXU_VDST, OUT
        stz MXU_VDST+2
        SET16 MXU_VCOUNT, 8
        lda #$60 | $04 | $02    ; slot 6, viewport map, perspective divide
        sta MXU_VMODE
        lda #1
        sta MXU_VCTRL
@wait:  bit MXU_STATUS
        bmi @wait
        rts

; ---------------------------------------------------------------------------
draw_face:
        lda face
        asl
        asl
        tax
        lda faces,x
        jsr times6
        sta va
        lda faces+1,x
        jsr times6
        sta vb
        lda faces+2,x
        jsr times6
        sta vc
        lda faces+3,x
        jsr times6
        sta vd

        ; back-face cull: visible when (b-a)x(c-a) < 0 on screen (y down)
        lda #FMT_INT32
        sta MXU_FMT
        ldx vb                  ; A = xb - xa
        ldy va
        jsr dx_to_a
        ldx vc                  ; B = yc - ya
        ldy va
        jsr dy_to_b
        lda #OP_MUL
        sta MXU_OP
        ldx #3
:       lda MXU_R,x
        sta save,x
        dex
        bpl :-
        ldx vb                  ; A = yb - ya
        ldy va
        jsr dy_to_a
        ldx vc                  ; B = xc - xa
        ldy va
        jsr dx_to_b
        lda #OP_MUL
        sta MXU_OP
        ldx #3
:       lda MXU_R,x
        sta MXU_B,x
        lda save,x
        sta MXU_A,x
        dex
        bpl :-
        lda #OP_CMP
        sta MXU_OP
        lda MXU_R
        cmp #$FF
        beq @visible
        rts

@visible:
        jsr set_dst
        SET16 BLT_DST_STRIDE, 160
        SET16 BLT_WIDTH, 320
        SET16 BLT_HEIGHT, 240
        stz BLT_FORMAT
        lda #BLT_TRI
        sta BLT_OP
        ldx face
        lda colours,x
        sta BLT_COLOUR
        ldx va                  ; triangle a, b, c
        ldy #0
        jsr point
        ldx vb
        ldy #4
        jsr point
        ldx vc
        ldy #8
        jsr point
        lda #1
        sta BLT_CTRL
        ldx vd                  ; triangle a, c, d: replace b with d
        ldy #4
        jsr point
        lda #1
        sta BLT_CTRL

        lda #BLT_LINE           ; outline in white
        sta BLT_OP
        lda #1
        sta BLT_COLOUR
        ldx va
        lda vb
        jsr edge
        ldx vb
        lda vc
        jsr edge
        ldx vc
        lda vd
        jsr edge
        ldx vd
        lda va
        jsr edge
        rts

; Line from vertex X to vertex A.
edge:
        pha
        ldy #0
        jsr point
        plx
        ldy #4
        jsr point
        lda #1
        sta BLT_CTRL
        rts

; Copies vertex X (offset) to blitter coordinate pair Y (0, 4 or 8).
point:
        lda OUT,x
        sta BLT_X0,y
        lda OUT+1,x
        sta BLT_X0+1,y
        lda OUT+2,x
        sta BLT_Y0,y
        lda OUT+3,x
        sta BLT_Y0+1,y
        rts

; A = A * 6
times6:
        sta tmp
        asl
        clc
        adc tmp
        asl
        rts

; Differences of vertex X minus vertex Y, sign-extended into MXU A or B.
dx_to_a:
        jsr diff_x
        bra to_a
dy_to_a:
        jsr diff_y
to_a:   lda tmp
        sta MXU_A
        lda tmp+1
        sta MXU_A+1
        jsr sign
        sta MXU_A+2
        sta MXU_A+3
        rts
dx_to_b:
        jsr diff_x
        bra to_b
dy_to_b:
        jsr diff_y
to_b:   lda tmp
        sta MXU_B
        lda tmp+1
        sta MXU_B+1
        jsr sign
        sta MXU_B+2
        sta MXU_B+3
        rts
sign:   lda tmp+1
        bmi :+
        lda #0
        rts
:       lda #$FF
        rts
diff_x:
        sec
        lda OUT,x
        sbc OUT,y
        sta tmp
        lda OUT+1,x
        sbc OUT+1,y
        sta tmp+1
        rts
diff_y:
        sec
        lda OUT+2,x
        sbc OUT+2,y
        sta tmp
        lda OUT+3,x
        sbc OUT+3,y
        sta tmp+1
        rts

; ---------------------------------------------------------------------------
; Corners in 16.16 fixed point.
.define P1 $00010000
.define M1 $FFFF0000
corners:
        .dword M1, M1, M1
        .dword P1, M1, M1
        .dword P1, P1, M1
        .dword M1, P1, M1
        .dword M1, M1, P1
        .dword P1, M1, P1
        .dword P1, P1, P1
        .dword M1, P1, P1

; Faces as corner indices, counter-clockwise seen from outside.
faces:
        .byte 4, 5, 6, 7        ; front  (z = +1)
        .byte 1, 0, 3, 2        ; back   (z = -1)
        .byte 0, 4, 7, 3        ; left   (x = -1)
        .byte 5, 1, 2, 6        ; right  (x = +1)
        .byte 7, 6, 2, 3        ; top    (y = +1)
        .byte 0, 1, 5, 4        ; bottom (y = -1)
colours:
        .byte 2, 6, 5, 8, 4, 3

title:  .byte "MXU CUBE: MATRICES, VERTEX BATCH, TRI", 0
