; stackfall.s - a falling-block puzzle game for the 6502 personality.
; title: Stackfall
;
; Seven pieces of four blocks fall into a well ten blocks wide; complete a row
; and it clears. Every ten rows the level goes up, the pieces fall faster and
; the sky changes colour.
;
; Pad: left/right move, down drops faster, up drops at once, A turns
; clockwise, B turns back, X, Y, L or R keep a piece for later (once per
; piece), Start starts and pauses. Keyboard: arrows, X and Z turn, S or A
; keep, Return starts.
;
; Shows: an 8 bpp bitmap playfield where the blitter copies 10x10 blocks
; from a sheet built at start-up (only cells that changed are redrawn), a
; display-list sky whose palette changes with the level, the kernal's text
; layer for the panels, the music driver for the tune and effects, and
; decimal-mode arithmetic for the score.

        .setcpu "W65C02"
        .include "console.inc"
        .include "stackfall.mus.inc"

SCREEN  = $00000                ; 320x240, 8 bpp, 320 bytes per row
SHEET   = $13000                ; block images: 10 of 10x10, 8 bpp, 100 bytes per row
SKY     = 64                    ; palette 64-123: one sky colour per 4 lines
WELL_X  = 110
WELL_Y  = 20
HOLD_X  = 40                    ; preview boxes, 44x34
HOLD_Y  = 28
NEXT_X  = 236
NEXT_Y  = 28

; block images in the sheet
IMG_EMPTY = 0                   ; 1-7 the pieces
IMG_GHOST = 8
IMG_FLASH = 9

; colours (palette entries set at start-up)
C_FRAME_HI = 53
C_FRAME_LO = 54
C_PANEL    = 55

; game states
ST_TITLE = 0
ST_PLAY  = 1
ST_OVER  = 2
ST_PAUSE = 3

LOCK_FRAMES = 30
LOCK_MOVES  = 15
CLEAR_FRAMES = 20

board   = $0400                 ; 10x20 cells, 0 empty or piece + 1
shown   = $0500                 ; image on screen in each cell
want    = $0600                 ; image each cell should show
full    = $0700                 ; 20 flags: row is complete

        .zeropage
ptr:    .res 2
tx:     .res 1                  ; text column, row and colour
ty:     .res 1
tcol:   .res 1
fx:     .res 2                  ; fill rectangle
fy:     .res 1
fw:     .res 2
fh:     .res 1
fc:     .res 1
state:  .res 1
active: .res 1                  ; a piece is falling
piece:  .res 1                  ; 0-6
rot:    .res 1
px:     .res 1                  ; signed cell position of the 4x4 box
py:     .res 1
tpiece: .res 1                  ; the candidate for fits/get_cells
trot:   .res 1
tpx:    .res 1
tpy:    .res 1
cx:     .res 4                  ; get_cells output
cy:     .res 4
ghost:  .res 1                  ; ghost piece row
next:   .res 3
hold:   .res 1                  ; $FF none
held:   .res 1                  ; hold used for this piece
bag:    .res 7
bagn:   .res 1
grav:   .res 1                  ; frames to the next row
level:  .res 1
levbcd: .res 1
lvl10:  .res 1                  ; rows towards the next level
lines:  .res 2                  ; BCD
score:  .res 3                  ; BCD, low byte first
hiscore: .res 3
pts:    .res 3                  ; BCD points to add
das:    .res 1
lockt:  .res 1
lockn:  .res 1
soft:   .res 1
clear_t: .res 1
nfull:  .res 1
over_t: .res 1
over_r: .res 1
dirty:  .res 1                  ; bit 0 numbers, bit 1 next, bit 2 hold
idx:    .res 1
row:    .res 1
col:    .res 1
tmp:    .res 2
tmp2:   .res 1
blink:  .res 1
bxh:    .res 1                  ; high byte of a block's screen x

; ---------------------------------------------------------------------------
.macro SET16 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
.endmacro

.macro SET24 reg, value
        lda #<(value)
        sta reg
        lda #>(value)
        sta reg+1
        lda #^(value)
        sta reg+2
.endmacro

; fill a rectangle on the bitmap
.macro FILLR xx, yy, ww, hh, cc
        SET16 fx, xx
        lda #yy
        sta fy
        SET16 fw, ww
        lda #hh
        sta fh
        lda #cc
        sta fc
        jsr fill
.endmacro

; text at a column and row in a colour
.macro TEXT cc, rr, colour, label
        lda #cc
        sta tx
        lda #rr
        sta ty
        lda #colour
        sta tcol
        SET16 ptr, label
        jsr text_at
.endmacro

.macro SFX song
        lda #song
        KERNAL K_SFX_PLAY
.endmacro

        .segment "CODE"
start:
        sei
        lda #$07                ; layer 0: bitmap, 8 bpp
        sta L0_CONFIG
        stz L0_TILE_BASE
        stz L0_PAL_OFS
        jsr set_palette
        jsr make_sheet
        jsr build_display_list
        lda #0
        jsr set_sky
        lda #DC_ON | DC_L0 | DC_L1 | DC_DLIST
        sta DC_CTRL
        stz hiscore
        stz hiscore+1
        stz hiscore+2
        jsr title
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

frame:  wai
        KERNAL K_PADREAD
        inc blink
        lda state
        cmp #ST_TITLE
        beq @title
        cmp #ST_PLAY
        beq @play
        cmp #ST_PAUSE
        beq @pause
        jsr game_over_frame
        bra @draw
@title: jsr title_frame
        bra frame
@pause: jsr pause_frame
        bra frame
@play:  jsr play_frame
@draw:  jsr render
        jsr draw_ui
        bra frame

; ===========================================================================
; title screen
title:
        lda #ST_TITLE
        sta state
        KERNAL K_MUSIC_STOP
        KERNAL K_CLS
        jsr clear_bitmap
        lda #0
        jsr set_sky
        jsr draw_logo
        TEXT 12, 13, 15, t_hiscore
        lda #26
        sta tx
        lda #13
        sta ty
        jsr plot
        lda #1
        KERNAL K_SETCOLOUR
        lda hiscore+2
        jsr put_bcd
        lda hiscore+1
        jsr put_bcd
        lda hiscore
        jsr put_bcd
        TEXT 7, 19, 12, t_keys1
        TEXT 7, 21, 12, t_keys2
        TEXT 7, 23, 12, t_keys3
        TEXT 7, 25, 12, t_keys4
        rts

title_frame:
        lda blink               ; "PRESS START" blinks
        and #31
        bne :+
        TEXT 14, 16, 7, t_start
:       lda blink
        and #31
        cmp #20
        bne :+
        TEXT 14, 16, 7, t_blank11
:       lda PAD1_NEW
        and #<BTN_START
        bne new_game
        lda PAD1_NEW+1
        and #>BTN_A
        bne new_game
        rts

; ===========================================================================
new_game:
        lda #ST_PLAY
        sta state
        KERNAL K_CLS
        jsr clear_bitmap
        ldx #199
@clr:   stz board,x
        lda #$FF                ; nothing drawn yet
        sta shown,x
        dex
        cpx #$FF
        bne @clr
        stz level
        stz levbcd
        stz lvl10
        stz lines
        stz lines+1
        stz score
        stz score+1
        stz score+2
        stz bagn
        stz clear_t
        lda #$FF
        sta hold
        lda #0
        jsr set_sky
        jsr draw_frame
        jsr bag_take
        sta next
        jsr bag_take
        sta next+1
        jsr bag_take
        sta next+2
        jsr spawn
        lda #7
        sta dirty
        lda #SONG_THEME
        KERNAL K_MUSIC_PLAY
        rts

; the well's frame, the preview boxes and the panel labels
draw_frame:
        FILLR WELL_X - 4, WELL_Y - 4, 108, 208, C_FRAME_HI
        FILLR WELL_X - 2, WELL_Y - 2, 104, 204, C_FRAME_LO
        TEXT 6, 2, 15, t_hold
        TEXT 30, 2, 15, t_next
        TEXT 3, 10, 12, t_score
        TEXT 3, 14, 12, t_lines
        TEXT 3, 18, 12, t_level
        TEXT 3, 22, 12, t_best
        rts

; ===========================================================================
; one frame of play
play_frame:
        lda PAD1_NEW
        and #<BTN_START
        beq :+
        lda #ST_PAUSE
        sta state
        TEXT 17, 14, 7, t_paused
        KERNAL K_MUSIC_STOP
        rts
:       lda clear_t
        beq @input
        dec clear_t
        bne @done
        jsr collapse
        jsr spawn
@done:  rts

@input: lda active
        beq @done
        ; turning
        lda PAD1_NEW+1
        and #>BTN_A
        beq :+
        lda #1
        jsr turn
:       lda PAD1_NEW
        and #<BTN_B
        beq :+
        lda #3
        jsr turn
:       ; keeping
        lda PAD1_NEW+1
        and #>(BTN_X | BTN_L | BTN_R)
        bne @hold
        lda PAD1_NEW
        and #<BTN_Y
        beq :+
@hold:  jsr do_hold
        lda active
        beq @done
:       ; dropping at once
        lda PAD1_NEW
        and #<BTN_UP
        beq :+
        jmp hard_drop
:       ; moving: a press moves one cell, holding repeats after a pause
        lda PAD1_NEW
        and #<BTN_LEFT
        beq :+
        lda #$FF
        jsr shift
        lda #10
        sta das
        bra @fall
:       lda PAD1_NEW
        and #<BTN_RIGHT
        beq :+
        lda #1
        jsr shift
        lda #10
        sta das
        bra @fall
:       lda PAD1
        and #<(BTN_LEFT | BTN_RIGHT)
        beq @fall
        dec das
        bne @fall
        lda #2
        sta das
        lda PAD1
        and #<BTN_LEFT
        beq :+
        lda #$FF
        jsr shift
        bra @fall
:       lda #1
        jsr shift

@fall:  ; gravity, faster while down is held
        stz soft
        lda PAD1
        and #<BTN_DOWN
        beq :+
        lda #1
        sta soft
        sta grav
:       dec grav
        bne @rest
        jsr reload_grav
        lda #0
        ldx #1
        jsr try_move
        bcc @rest
        stz lockt
        lda soft
        beq @rest
        lda #1                  ; a point for each row dropped by hand
        jsr add_small
@rest:  ; resting on something: lock after a moment
        jsr can_fall
        bcs @air
        inc lockt
        lda lockt
        cmp #LOCK_FRAMES
        bcc @out
        jmp lock_piece
@air:   stz lockt
@out:   rts

reload_grav:
        ldx level
        cpx #29
        bcc :+
        ldx #29
:       lda gravity,x
        sta grav
        rts

pause_frame:
        lda PAD1_NEW
        and #<BTN_START
        beq @out
        lda #ST_PLAY
        sta state
        TEXT 17, 14, 7, t_blank6
        lda #SONG_THEME
        KERNAL K_MUSIC_PLAY
@out:   rts

; ===========================================================================
; pieces
; tpiece, trot, tpx, tpy -> cx, cy (the four cells)
get_cells:
        lda tpiece
        asl a
        asl a
        ora trot
        asl a
        asl a
        tax
        ldy #0
@c:     lda shapes,x
        pha
        and #3
        clc
        adc tpx
        sta cx,y
        pla
        lsr a
        lsr a
        clc
        adc tpy
        sta cy,y
        inx
        iny
        cpy #4
        bne @c
        rts

; carry set if the candidate fits the well
fits:
        jsr get_cells
        ldy #0
@c:     lda cx,y
        bmi @no                 ; left of the well
        cmp #10
        bcs @no
        lda cy,y
        bmi @ok                 ; above the top is free
        cmp #20
        bcs @no
        tax
        lda rowofs,x
        clc
        adc cx,y
        tax
        lda board,x
        bne @no
@ok:    iny
        cpy #4
        bne @c
        sec
        rts
@no:    clc
        rts

; candidate = the current piece
current:
        lda piece
        sta tpiece
        lda rot
        sta trot
        lda px
        sta tpx
        lda py
        sta tpy
        rts

; A = dx, X = dy: moves the piece if it fits; carry set if it moved
try_move:
        pha
        jsr current
        pla
        clc
        adc px
        sta tpx
        txa
        clc
        adc py
        sta tpy
        jsr fits
        bcc @no
        lda tpx
        sta px
        lda tpy
        sta py
        sec
@no:    rts

; carry set if the piece could move down
can_fall:
        jsr current
        inc tpy
        jmp fits

; A = -1 or +1: sideways
shift:
        ldx #0
        jsr try_move
        bcc @no
        jsr nudged
        SFX SONG_MOVE
@no:    rts

; a move or turn while resting buys a little more time, up to a point
nudged:
        lda lockn
        cmp #LOCK_MOVES
        bcs @out
        inc lockn
        stz lockt
@out:   rts

; A = 1 clockwise or 3 back: turns with a few nudges if the wall is in the way
turn:
        clc
        adc rot
        and #3
        sta trot
        lda piece
        sta tpiece
        cmp #1                  ; the square doesn't turn
        beq @no
        ldx #0
@k:     lda px
        clc
        adc kick_x,x
        sta tpx
        lda py
        clc
        adc kick_y,x
        sta tpy
        phx
        jsr fits
        plx
        bcs @ok
        inx
        cpx #KICKS
        bne @k
@no:    rts
@ok:    lda trot
        sta rot
        lda tpx
        sta px
        lda tpy
        sta py
        jsr nudged
        SFX SONG_ROTATE
        rts

; straight down, two points a row, and lock
hard_drop:
@d:     lda #0
        ldx #1
        jsr try_move
        bcc @lock
        lda #2
        jsr add_small
        bra @d
@lock:  SFX SONG_DROP
        jmp lock_piece

; the next piece from the queue
spawn:
        lda next
        sta piece
        lda next+1
        sta next
        lda next+2
        sta next+1
        jsr bag_take
        sta next+2
        stz held
        lda dirty
        ora #6
        sta dirty
place:  stz rot
        lda #3
        sta px
        stz py
        stz lockt
        stz lockn
        jsr reload_grav
        lda #1
        sta active
        jsr current
        jsr fits
        bcs @ok
        jmp game_over
@ok:    rts

; keep the piece for later, or swap with the kept one
do_hold:
        lda held
        bne @out
        lda hold
        bmi @first
        ldx piece
        sta piece
        stx hold
        jsr place
        bra @done
@first: lda piece
        sta hold
        jsr spawn
@done:  lda #1
        sta held
        lda dirty
        ora #4
        sta dirty
        SFX SONG_HOLD
@out:   rts

; the 7-bag: each piece once in every seven, in a shuffled order
bag_take:
        lda bagn
        bne :+
        jsr bag_fill
:       dec bagn
        ldx bagn
        lda bag,x
        rts

bag_fill:
        ldx #6
@set:   txa
        sta bag,x
        dex
        bpl @set
        ldx #6
@mix:   stx tmp2                ; j = random 0..i
        inc tmp2
        lda RNG
@mod:   cmp tmp2
        bcc @got
        sbc tmp2
        bra @mod
@got:   tay
        lda bag,x
        pha
        lda bag,y
        sta bag,x
        pla
        sta bag,y
        dex
        bne @mix
        lda #7
        sta bagn
        rts

; ===========================================================================
; locking, rows and score
lock_piece:
        stz active
        jsr current
        jsr get_cells
        ldy #0
@c:     lda cy,y
        bpl :+
        jmp game_over           ; locked above the well
:       tax
        lda rowofs,x
        clc
        adc cx,y
        tax
        lda piece
        inc a
        sta board,x
        iny
        cpy #4
        bne @c
        SFX SONG_LOCK
        ; complete rows
        stz nfull
        ldx #0
@row:   stz full,x
        lda rowofs,x
        tay
        lda #10
        sta tmp2
@cell:  lda board,y
        beq @notfull
        iny
        dec tmp2
        bne @cell
        lda #1
        sta full,x
        inc nfull
@notfull:
        inx
        cpx #20
        bne @row
        lda nfull
        bne @clear
        jmp spawn
@clear: lda #CLEAR_FRAMES
        sta clear_t
        lda nfull
        cmp #4
        bne :+
        SFX SONG_FOUR
        bra @score
:       SFX SONG_CLEAR
@score: ; points: 100, 300, 500 or 800, times the level + 1
        ldx nfull
        lda row_points-1,x
        sta tmp
        ldx level
        inx
@add:   stz pts
        lda tmp
        sta pts+1
        stz pts+2
        phx
        jsr add_points
        plx
        dex
        bne @add
        ; rows and level
        sed
        clc
        lda lines
        adc nfull
        sta lines
        lda lines+1
        adc #0
        sta lines+1
        cld
        clc
        lda lvl10
        adc nfull
        sta lvl10
        cmp #10
        bcc @nolevel
        sbc #10
        sta lvl10
        inc level
        sed
        clc
        lda levbcd
        adc #1
        sta levbcd
        cld
        lda level
        jsr set_sky
        SFX SONG_LEVEL
@nolevel:
        lda dirty
        ora #1
        sta dirty
        rts

; drops the rows above each complete row
collapse:
        lda #19
        sta row                 ; destination
        ldx #19                 ; source
@src:   lda full,x
        bne @skip
        phx
        lda rowofs,x
        tax                     ; source offset
        ldy row
        lda rowofs,y
        tay                     ; destination offset
        lda #10
        sta tmp2
@copy:  lda board,x
        sta board,y
        inx
        iny
        dec tmp2
        bne @copy
        plx
        dec row
@skip:  dex
        bpl @src
        ; empty rows at the top
@zero:  lda row
        bmi @done
        tax
        lda rowofs,x
        tay
        ldx #10
@z:     lda #0
        sta board,y
        iny
        dex
        bne @z
        dec row
        bra @zero
@done:  rts

; A = small points (BCD), added to the score
add_small:
        sta pts
        stz pts+1
        stz pts+2
add_points:
        sed
        clc
        lda score
        adc pts
        sta score
        lda score+1
        adc pts+1
        sta score+1
        lda score+2
        adc pts+2
        sta score+2
        cld
        bcc :+
        lda #$99                ; stays at 999999
        sta score
        sta score+1
        sta score+2
:       lda dirty
        ora #1
        sta dirty
        rts

; ===========================================================================
game_over:
        stz active
        lda #ST_OVER
        sta state
        lda #40
        sta over_t
        lda #19
        sta over_r
        KERNAL K_MUSIC_STOP
        SFX SONG_OVER
        ; a new best?
        lda score+2
        cmp hiscore+2
        bcc @show
        bne @best
        lda score+1
        cmp hiscore+1
        bcc @show
        bne @best
        lda score
        cmp hiscore
        bcc @show
@best:  lda score
        sta hiscore
        lda score+1
        sta hiscore+1
        lda score+2
        sta hiscore+2
        lda dirty
        ora #1
        sta dirty
@show:  TEXT 15, 13, 7, t_over
        rts

; the stack greys over from the bottom, then Start goes back to the title
game_over_frame:
        lda over_r
        bmi @wait
        lda blink
        and #1
        bne @wait
        ldx over_r
        lda rowofs,x
        tay
        ldx #10
@g:     lda board,y
        beq :+
        lda #IMG_GHOST
        sta board,y
:       iny
        dex
        bne @g
        dec over_r
@wait:  lda over_t
        beq :+
        dec over_t
        rts
:       lda blink
        and #31
        bne :+
        TEXT 14, 15, 15, t_start
:       lda PAD1_NEW
        and #<BTN_START
        beq @out
        jmp title
@out:   rts

; ===========================================================================
; drawing the well: work out the image for each cell, then blit the changes
render:
        ldx #199
@copy:  lda board,x
        sta want,x
        dex
        cpx #$FF
        bne @copy

        lda clear_t             ; complete rows flash while they clear
        beq @piece
        and #4
        beq @piece
        ldx #19
@rows:  lda full,x
        beq @nr
        lda rowofs,x
        tay
        lda #10
        sta tmp2
@f:     lda #IMG_FLASH
        sta want,y
        iny
        dec tmp2
        bne @f
@nr:    dex
        bpl @rows

@piece: lda active
        beq @blit
        ; the ghost: where the piece would land
        jsr current
@down:  inc tpy
        jsr fits
        bcs @down
        dec tpy
        jsr get_cells
        lda #IMG_GHOST
        jsr mark_cells
        ; the piece itself
        jsr current
        jsr get_cells
        lda piece
        inc a
        jsr mark_cells

@blit:  jsr blit_setup
        stz idx
        stz row
@r:     stz col
@c:     ldx idx
        lda want,x
        cmp shown,x
        beq @same
        sta shown,x
        ldx col
        ldy row
        jsr blit_cell_at
@same:  inc idx
        inc col
        lda col
        cmp #10
        bne @c
        inc row
        lda row
        cmp #20
        bne @r
        rts

; A = image: marks cx/cy in want (rows above the well are skipped)
mark_cells:
        sta tmp2
        ldy #0
@c:     lda cy,y
        bmi @next
        tax
        lda rowofs,x
        clc
        adc cx,y
        tax
        lda tmp2
        sta want,x
@next:  iny
        cpy #4
        bne @c
        rts

; blitter registers for copying blocks from the sheet
blit_setup:
        SET24 BLT_SRC, SHEET
        SET16 BLT_SRC_STRIDE, 100
        SET24 BLT_DST, SCREEN
        SET16 BLT_DST_STRIDE, 320
        SET16 BLT_WIDTH, 10
        SET16 BLT_HEIGHT, 10
        SET16 BLT_X2, 320
        SET16 BLT_Y2, 240
        lda #BLT_8BPP | BLT_PIXEL
        sta BLT_FORMAT
        lda #BLT_COPY
        sta BLT_OP
        stz BLT_X0+1
        stz BLT_Y0+1
        stz BLT_X1+1
        stz BLT_Y1
        stz BLT_Y1+1
        rts

; A = image, X = well column, Y = well row
blit_cell_at:
        stz bxh
        pha
        lda colx,x
        tax
        lda rowy,y
        tay
        pla
; A = image, bxh:X = screen x, Y = screen y (after blit_setup)
blit_cell:
        phx
        tax
        lda img_x,x
        sta BLT_X1
        plx
        stx BLT_X0
        lda bxh
        sta BLT_X0+1
        sty BLT_Y0
        lda #1
        sta BLT_CTRL
        rts

; ===========================================================================
; numbers and previews
draw_ui:
        lda dirty
        and #1
        beq @next
        lda #1                  ; numbers in white
        KERNAL K_SETCOLOUR
        lda #3
        sta tx
        lda #11
        sta ty
        jsr plot
        lda score+2
        jsr put_bcd
        lda score+1
        jsr put_bcd
        lda score
        jsr put_bcd
        lda #3
        sta tx
        lda #15
        sta ty
        jsr plot
        lda lines+1
        jsr put_bcd
        lda lines
        jsr put_bcd
        lda #3
        sta tx
        lda #19
        sta ty
        jsr plot
        lda levbcd
        jsr put_bcd
        lda #3
        sta tx
        lda #23
        sta ty
        jsr plot
        lda hiscore+2
        jsr put_bcd
        lda hiscore+1
        jsr put_bcd
        lda hiscore
        jsr put_bcd
@next:  lda dirty
        and #2
        beq @hold
        FILLR NEXT_X, NEXT_Y, 44, 34, C_FRAME_LO
        FILLR NEXT_X, NEXT_Y + 40, 44, 34, C_PANEL
        FILLR NEXT_X, NEXT_Y + 80, 44, 34, C_PANEL
        jsr blit_setup
        lda next
        ldx #NEXT_X
        ldy #NEXT_Y
        jsr draw_preview
        lda next+1
        ldx #NEXT_X
        ldy #NEXT_Y + 40
        jsr draw_preview
        lda next+2
        ldx #NEXT_X
        ldy #NEXT_Y + 80
        jsr draw_preview
@hold:  lda dirty
        and #4
        beq @done
        FILLR HOLD_X, HOLD_Y, 44, 34, C_FRAME_LO
        jsr blit_setup
        lda hold
        bmi @done
        ldx held                ; kept and used: shown as a shadow
        beq :+
        lda #$80 | 7
:       ldx #HOLD_X
        ldy #HOLD_Y
        jsr draw_preview
@done:  stz dirty
        rts

; A = piece (bit 7: draw as a ghost), X/Y = box corner
draw_preview:
        stx fx
        sty fy
        sta tmp
        and #$7F
        cmp #7
        bcc :+
        lda tmp                 ; the shadow of the kept piece
        lda hold
:       sta tpiece
        stz trot
        stz tpx
        stz tpy
        jsr get_cells
        ldy #0
@c:     phy
        lda cx,y
        tax
        stz bxh
        lda prev_x,x
        clc
        adc fx
        bcc :+
        inc bxh
:       tax
        lda cy,y
        tay
        lda prev_y,y
        clc
        adc fy
        tay
        lda tmp
        bmi @ghost
        lda tpiece
        inc a
        bra @blit
@ghost: lda #IMG_GHOST
@blit:  jsr blit_cell
        ply
        iny
        cpy #4
        bne @c
        rts

; ===========================================================================
; text
text_at:
        lda tcol
        KERNAL K_SETCOLOUR
        jsr plot
        ldy #0
@c:     lda (ptr),y
        beq @done
        phy
        KERNAL K_CHROUT
        ply
        iny
        bra @c
@done:  rts

plot:
        ldx tx
        ldy ty
        KERNAL K_PLOT
        rts

; A = two BCD digits
put_bcd:
        pha
        lsr a
        lsr a
        lsr a
        lsr a
        ora #'0'
        KERNAL K_CHROUT
        pla
        and #$0F
        ora #'0'
        KERNAL K_CHROUT
        rts

; ===========================================================================
; the bitmap
clear_bitmap:
        FILLR 0, 0, 320, 240, 0
        rts

; fx, fy, fw, fh, fc: a filled rectangle
fill:
        SET24 BLT_DST, SCREEN
        SET16 BLT_DST_STRIDE, 320
        SET16 BLT_X2, 320
        SET16 BLT_Y2, 240
        lda #BLT_8BPP | BLT_PIXEL
        sta BLT_FORMAT
        lda #BLT_FILL
        sta BLT_OP
        lda fc
        sta BLT_COLOUR
        lda fx
        sta BLT_X0
        lda fx+1
        sta BLT_X0+1
        lda fy
        sta BLT_Y0
        stz BLT_Y0+1
        lda fw
        sta BLT_WIDTH
        lda fw+1
        sta BLT_WIDTH+1
        lda fh
        sta BLT_HEIGHT
        stz BLT_HEIGHT+1
        lda #1
        sta BLT_CTRL
        rts

; the title in letters of blocks: STACKFALL, 3x5 cells of 8 pixels
draw_logo:
        stz idx                 ; letter
@letter:
        ldx idx
        lda logo,x
        asl a
        asl a
        clc
        adc logo,x              ; glyph * 5
        sta tmp+1
        ; colour: the middle shade of piece (letter mod 7) + 1
        txa
@m7:    cmp #7
        bcc :+
        sbc #7
        bra @m7
:       inc a
        asl a
        asl a
        clc
        adc #17
        sta fc
        stz row
@r:     ldx tmp+1
        lda glyphs,x
        sta tmp2
        stz col
@c:     lda tmp2
        and #4
        beq @skip
        ; x = 20 + (letter * 4 + col) * 8, y = 44 + row * 8
        lda idx
        asl a
        asl a
        clc
        adc col
        stz fx+1
        asl a
        asl a
        asl a
        rol fx+1                ; (letter * 4 + col) * 8 can pass 255
        clc
        adc #20
        sta fx
        bcc :+
        inc fx+1
:       lda row
        asl a
        asl a
        asl a
        clc
        adc #44
        sta fy
        SET16 fw, 7
        lda #7
        sta fh
        jsr fill
@skip:  asl tmp2
        inc col
        lda col
        cmp #3
        bne @c
        inc tmp+1
        inc row
        lda row
        cmp #5
        bne @r
        inc idx
        lda idx
        cmp #9
        bne @letter
        rts

; ===========================================================================
; set-up
set_palette:
        ldx #0
@e:     lda pal_tab,x
        cmp #$FF
        beq @done
        asl a                   ; entry * 2 + $1FA00
        sta VDP_ADDR0
        lda #$FA
        adc #0
        sta VDP_ADDR0+1
        lda #$11                ; A16, step 1
        sta VDP_ADDR0+2
        lda pal_tab+1,x
        sta VDP_DATA0
        lda pal_tab+2,x
        sta VDP_DATA0
        inx
        inx
        inx
        bra @e
@done:  rts

; A = level: the sky's colours (five skies, in turn)
set_sky:
@m5:    cmp #5
        bcc :+
        sbc #5
        bra @m5
:       tax
        lda sky_lo,x
        sta ptr
        lda sky_hi,x
        sta ptr+1
        VADDR0 VRAM_PALETTE + SKY * 2, 1
        ldy #0
@w:     lda (ptr),y
        sta VDP_DATA0
        iny
        cpy #120
        bne @w
        rts

; the display list: a new backdrop colour every 4 lines
build_display_list:
        VADDR0 VRAM_DLIST, 1
        ldx #0
@e:     txa
        asl a
        asl a
        sta VDP_DATA0           ; line
        stz VDP_DATA0
        lda #<BORDER
        sta VDP_DATA0
        txa
        clc
        adc #SKY
        sta VDP_DATA0
        inx
        cpx #60
        bne @e
        lda #$FF
        sta VDP_DATA0
        sta VDP_DATA0
        SET16 DLIST_BASE, VRAM_DLIST / 4
        rts

; block images: 10x10 each, side by side; light top and left edges, dark
; bottom and right, a glint in the corner
make_sheet:
        VADDR0 SHEET, 1
        stz ty
@row:   stz idx
@img:   stz tx
@px:    jsr sheet_pixel
        sta VDP_DATA0
        inc tx
        lda tx
        cmp #10
        bne @px
        inc idx
        lda idx
        cmp #10
        bne @img
        inc ty
        lda ty
        cmp #10
        bne @row
        rts

sheet_pixel:
        ldx idx
        lda tx
        cmp #9
        beq @dark
        lda ty
        cmp #9
        beq @dark
        lda tx
        beq @light
        lda ty
        beq @light
        cpx #1                  ; a glint on the piece blocks
        bcc @mid
        cpx #8
        bcs @mid
        lda tx
        clc
        adc ty
        cmp #4
        bcc @light
@mid:   lda img_mid,x
        rts
@light: lda img_light,x
        rts
@dark:  lda img_dark,x
        rts

; ===========================================================================
; data
; the seven pieces, four turns each, four cells each: row * 4 + column in a 4x4 box
shapes:
        .byte 4, 5, 6, 7,     2, 6, 10, 14,   8, 9, 10, 11,   1, 5, 9, 13     ; I
        .byte 1, 2, 5, 6,     1, 2, 5, 6,     1, 2, 5, 6,     1, 2, 5, 6      ; O
        .byte 1, 4, 5, 6,     1, 5, 6, 9,     4, 5, 6, 9,     1, 4, 5, 9      ; T
        .byte 1, 2, 4, 5,     1, 5, 6, 10,    5, 6, 8, 9,     0, 4, 5, 9      ; S
        .byte 0, 1, 5, 6,     2, 5, 6, 9,     4, 5, 9, 10,    1, 4, 5, 8      ; Z
        .byte 0, 4, 5, 6,     1, 2, 5, 9,     4, 5, 6, 10,    1, 5, 8, 9      ; J
        .byte 2, 4, 5, 6,     1, 5, 9, 10,    4, 5, 6, 8,     0, 1, 5, 9      ; L

KICKS = 8
kick_x: .byte 0, $FF, 1, $FE, 2, 0, $FF, 1
kick_y: .byte 0, 0, 0, 0, 0, $FF, $FF, $FF

rowofs: .byte 0, 10, 20, 30, 40, 50, 60, 70, 80, 90
        .byte 100, 110, 120, 130, 140, 150, 160, 170, 180, 190
colx:   .byte WELL_X, WELL_X + 10, WELL_X + 20, WELL_X + 30, WELL_X + 40
        .byte WELL_X + 50, WELL_X + 60, WELL_X + 70, WELL_X + 80, WELL_X + 90
rowy:   .byte WELL_Y, WELL_Y + 10, WELL_Y + 20, WELL_Y + 30, WELL_Y + 40
        .byte WELL_Y + 50, WELL_Y + 60, WELL_Y + 70, WELL_Y + 80, WELL_Y + 90
        .byte WELL_Y + 100, WELL_Y + 110, WELL_Y + 120, WELL_Y + 130, WELL_Y + 140
        .byte WELL_Y + 150, WELL_Y + 160, WELL_Y + 170, WELL_Y + 180, WELL_Y + 190
prev_x: .byte 2, 12, 22, 32     ; cell offsets in a preview box
prev_y: .byte 2, 12, 22, 32
img_x:  .byte 0, 10, 20, 30, 40, 50, 60, 70, 80, 90

; frames per row by level
gravity:
        .byte 48, 43, 38, 33, 28, 23, 18, 13, 9, 7
        .byte 6, 6, 5, 5, 5, 4, 4, 4, 3, 3
        .byte 3, 3, 2, 2, 2, 2, 2, 2, 2, 1

row_points: .byte $01, $03, $05, $08    ; hundreds, BCD

; image colours: empty, the seven pieces, ghost, flash
img_light: .byte 48, 20, 24, 28, 32, 36, 40, 44, 50, 52
img_mid:   .byte 48, 21, 25, 29, 33, 37, 41, 45, 48, 52
img_dark:  .byte 49, 22, 26, 30, 34, 38, 42, 46, 50, 52

; palette entries: index, RGB565
pal_tab:
        .byte 20
        .word $971D
        .byte 21
        .word $3E5B
        .byte 22
        .word $1B6E
        .byte 24
        .word $F6F2
        .byte 25
        .word $F608
        .byte 26
        .word $8344
        .byte 28
        .word $CD1D
        .byte 29
        .word $AADC
        .byte 30
        .word $598F
        .byte 32
        .word $A714
        .byte 33
        .word $5E4B
        .byte 34
        .word $3366
        .byte 36
        .word $ECD3
        .byte 37
        .word $E24A
        .byte 38
        .word $7925
        .byte 40
        .word $9DBE
        .byte 41
        .word $4BDD
        .byte 42
        .word $220F
        .byte 44
        .word $F5F2
        .byte 45
        .word $F447
        .byte 46
        .word $8243
        .byte 48
        .word $10A5
        .byte 49
        .word $2107
        .byte 50
        .word $8C55
        .byte 52
        .word $FFDD
        .byte 53
        .word $9C98
        .byte 54
        .word $39AC
        .byte 55
        .word $18C6
        .byte $FF

; the logo: STACKFALL, glyphs of 3x5 cells (bit 2 is the left column)
logo:   .byte 0, 1, 2, 3, 4, 5, 2, 6, 6
glyphs: .byte %111, %100, %111, %001, %111      ; S
        .byte %111, %010, %010, %010, %010      ; T
        .byte %010, %101, %111, %101, %101      ; A
        .byte %111, %100, %100, %100, %111      ; C
        .byte %101, %101, %110, %101, %101      ; K
        .byte %111, %100, %110, %100, %100      ; F
        .byte %100, %100, %100, %100, %111      ; L

t_hold:   .byte "HOLD", 0
t_next:   .byte "NEXT", 0
t_score:  .byte "SCORE", 0
t_lines:  .byte "ROWS", 0
t_level:  .byte "LEVEL", 0
t_best:   .byte "BEST", 0
t_paused: .byte "PAUSED", 0
t_blank6: .byte "      ", 0
t_over:   .byte "GAME OVER", 0
t_start:  .byte "PRESS START", 0
t_blank11: .byte "           ", 0
t_hiscore: .byte "BEST SCORE", 0
t_keys1:  .byte "LEFT/RIGHT MOVE   DOWN FASTER", 0
t_keys2:  .byte "UP DROP           X/Z TURN", 0
t_keys3:  .byte "S/A KEEP A PIECE  RETURN PAUSE", 0
t_keys4:  .byte "PAD: A/B TURN, X/Y/L/R KEEP", 0

; five skies of 60 colours, one per 4 lines
sky_lo: .byte <sky0, <sky1, <sky2, <sky3, <sky4
sky_hi: .byte >sky0, >sky1, >sky2, >sky3, >sky4
sky0:   .word $0844, $0844, $0844, $0844, $0844, $0844, $0844, $0844, $1045, $1045
        .word $1065, $1065, $1065, $1065, $1065, $1066, $1066, $1066, $1866, $1866
        .word $1886, $1886, $1886, $1887, $1887, $1887, $1887, $1887, $2087, $2087
        .word $20A8, $20A8, $20A8, $20A8, $20A8, $20A8, $20A8, $28A9, $28A9, $28A9
        .word $28C9, $28C9, $28C9, $28C9, $28C9, $28CA, $28CA, $30CA, $30CA, $30CA
        .word $30EA, $30EA, $30EB, $30EB, $30EB, $30EB, $30EB, $38EB, $38EB, $390C
sky1:   .word $08C6, $08C6, $08C6, $08C6, $08E6, $08E6, $08E7, $0907, $0907, $0907
        .word $0927, $0927, $0928, $0928, $0948, $0948, $0948, $0968, $0969, $0969
        .word $0989, $0989, $0989, $09A9, $09AA, $09AA, $09AA, $11CA, $11CA, $11CA
        .word $11EB, $11EB, $11EB, $120B, $120B, $120B, $120C, $122C, $122C, $122C
        .word $124C, $124C, $124D, $126D, $126D, $126D, $128D, $128D, $128E, $128E
        .word $12AE, $12AE, $12AE, $1ACE, $1ACF, $1ACF, $1AEF, $1AEF, $1AEF, $1B10
sky2:   .word $10C2, $10C2, $10E2, $10E2, $10E2, $1102, $1102, $1102, $1122, $1122
        .word $1123, $1143, $1143, $1143, $1163, $1163, $1163, $1183, $1183, $1983
        .word $19A4, $19A4, $19A4, $19C4, $19C4, $19C4, $19E4, $19E4, $19E4, $1A04
        .word $1A05, $1A25, $1A25, $1A25, $1A45, $1A45, $1A45, $2265, $2265, $2265
        .word $2286, $2286, $2286, $22A6, $22A6, $22A6, $22C6, $22C6, $22C6, $22E6
        .word $22E7, $22E7, $2307, $2307, $2307, $2B27, $2B27, $2B27, $2B47, $2B48
sky3:   .word $2042, $2042, $2042, $2042, $2062, $2062, $2862, $2862, $2863, $2863
        .word $2883, $3083, $3083, $3083, $3083, $3084, $38A4, $38A4, $38A4, $38A4
        .word $38A4, $40A4, $40C4, $40C5, $40C5, $40C5, $40C5, $48C5, $48E5, $48E5
        .word $48E6, $48E6, $50E6, $50E6, $50E6, $5106, $5106, $5907, $5907, $5907
        .word $5907, $5927, $6127, $6127, $6127, $6128, $6128, $6148, $6948, $6948
        .word $6948, $6948, $6949, $7169, $7169, $7169, $7169, $7169, $7969, $798A
sky4:   .word $1881, $1881, $1881, $1881, $20A1, $20A1, $20A1, $20C1, $28C1, $28C1
        .word $28E1, $28E1, $30E1, $3101, $3101, $3101, $3921, $3921, $3921, $3921
        .word $3942, $4142, $4142, $4162, $4162, $4962, $4982, $4982, $4982, $51A2
        .word $51A2, $51A2, $51C2, $59C2, $59C2, $59C2, $59E2, $61E2, $61E2, $6202
        .word $6203, $6203, $6A23, $6A23, $6A23, $6A43, $7243, $7243, $7263, $7263
        .word $7A63, $7A63, $7A83, $7A83, $8283, $82A3, $82A3, $82A3, $8AC3, $8AC4
