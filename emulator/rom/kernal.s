; kernal.s - ROM bank 0 of the Pico retro console, v0.
;
; Sets up the chips, installs RAM interrupt stubs, provides a text console,
; pad and keyboard routines, and starts the program the firmware selected:
;   BOOT_MODE 1 = cart (ROM bank 3, entry $C000), 2 = program at BOOT_ADDR.
; With nothing to start it shows a banner and echoes the keyboard.
;
; Interrupts: the CPU always fetches $FFFA-$FFFF from this bank, so the
; vectors point at RAM stubs that jump through IRQ_VEC / NMI_VEC. Code in a
; cart bank calls kernal routines through KCALL (see console.inc).
;
; Zero page is left entirely to programs; K_PRINT borrows $FE/$FF and
; restores them.

        .setcpu "W65C02"
        .include "console.inc"

TEXT_ROWS       = 30
TOP_ROW         = $0213         ; text map row shown at screen row 0
PREV1           = $0214         ; previous pad state, for PAD*_NEW
PREV2           = $0216
SHIFT           = $0218         ; nonzero while a Shift key is down
DEFAULT_TEXT    = 14            ; light blue on blue
DEFAULT_BACK    = 6

        .segment "CODE"

; ---------------------------------------------------------------------------
reset:
        sei
        cld
        ldx #$FF
        txs
        stz RAM_BANK
        stz IRQ_ENABLE
        lda #$FF
        sta IRQ_STATUS
        stz DC_CTRL

        ; RAM stubs and vectors
        ldx #0
@stubs: lda ram_code,x
        sta $0310,x
        inx
        cpx #ram_code_end - ram_code
        bne @stubs
        lda #<default_irq
        sta IRQ_VEC
        sta BRK_VEC
        lda #>default_irq
        sta IRQ_VEC+1
        sta BRK_VEC+1
        lda #<default_nmi
        sta NMI_VEC
        lda #>default_nmi
        sta NMI_VEC+1

        ; palette, font, empty sprite table and display list
        VADDR0 VRAM_PALETTE, 1
        ldx #0
@pal:   lda palette,x
        sta VDP_DATA0
        inx
        bne @pal
@pal2:  lda palette+256,x
        sta VDP_DATA0
        inx
        bne @pal2

        VADDR0 VRAM_FONT, 1
        lda #<font              ; zero page is free during reset
        sta $FE
        lda #>font
        sta $FF
        ldx #4                  ; 4 x 256 bytes
        ldy #0
@font:  lda ($FE),y
        sta VDP_DATA0
        iny
        bne @font
        inc $FF
        dex
        bne @font

        VADDR0 VRAM_SPRITES, 1
        ldy #4
        ldx #0
@spr:   stz VDP_DATA0
        inx
        bne @spr
        dey
        bne @spr

        VADDR0 VRAM_DLIST, 1
        lda #$FF
        sta VDP_DATA0
        sta VDP_DATA0

        ; text layer on layer 1: 1 bpp, 8x8 tiles, 64x32 map, 40 columns
        lda #40
        sta TEXT_WIDTH
        jsr text_layer
        lda #<(VRAM_FONT / 512)
        sta L1_TILE_BASE
        stz L1_SCROLL_Y
        stz L1_SCROLL_Y+1
        lda #DEFAULT_BACK
        sta BORDER
        lda #DEFAULT_TEXT
        sta TEXT_COLOUR
        stz SHIFT
        jsr music_init
        stz JOY_CTRL
        stz PAD1
        stz PAD1+1
        stz PAD2
        stz PAD2+1
        jsr cls
        lda #DC_ON | DC_L1 | DC_SPRITES
        sta DC_CTRL

        ; start whatever the firmware selected
        lda BOOT_MODE
        cmp #1
        bne :+
        jmp cart_start
:       cmp #2
        bne idle
        jmp (BOOT_ADDR)

; ---------------------------------------------------------------------------
; Nothing to run: banner, then echo the keyboard.
idle:
        ; Boot rule: with nothing else to start, run BASIC from ROM bank 2 if
        ; it is there. Bank 2 can only be looked at from RAM, so two small
        ; trampolines go into kernal RAM first.
        ldx #basic_tramp_end - basic_tramp - 1
@tramp: lda basic_tramp,x
        sta BASIC_TRAMP,x
        dex
        bpl @tramp
        jsr BASIC_TRAMP + (basic_check - basic_tramp)
        cpx #'M'                ; "MSB" signature at $C003
        bne @banner
        jmp BASIC_TRAMP         ; maps bank 2 and jumps to $C000
@banner:
        lda #<banner
        ldx #>banner
        jsr print
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli
@loop:  wai
        jsr getkey
        beq @loop
        jsr chrout
        bra @loop

BASIC_TRAMP     = $0220         ; kernal RAM, $0220-$0230

; Copied to BASIC_TRAMP. Runs from RAM because it switches the ROM window.
basic_tramp:
        lda #2                  ; start BASIC
        sta ROM_BANK
        jmp ROM_WINDOW
basic_check:
        lda #2                  ; X = byte at $C003 of bank 2 ($FF when empty)
        sta ROM_BANK
        ldx ROM_WINDOW + 3
        stz ROM_BANK
        rts
basic_tramp_end:

; $FF30: draws character A at the cursor without moving it (BASIC's
; blinking cursor).
cursor_put:
        phx
        phy
        pha
        jsr cell_addr
        pla
        sta VDP_DATA0
        lda TEXT_COLOUR
        asl
        asl
        asl
        asl
        sta VDP_DATA0
        ply
        plx
        rts

banner: .byte "PICO RETRO CONSOLE", 13
        .byte "KERNAL V0", 13, 13
        .byte "NO CART OR PROGRAM LOADED.", 13
        .byte "THE KEYBOARD IS ECHOED BELOW.", 13, 13, 0

; ---------------------------------------------------------------------------
; Text console
;
; Map cell address for column X, screen row Y, with r = (TOP_ROW + Y) & 31:
;   40 columns: $1E000 + r * 128 + X * 2   (64 x 32 map)
;   80 columns: $1D000 + r * 256 + X * 2   (128 x 32 map, layer 1 hi-res)

; $FF33: A = 40 or 80 (anything else is 40). Sets up layer 1 for that many
; columns and clears the screen.
textmode:
        cmp #80
        beq @set
        lda #40
@set:   sta TEXT_WIDTH
        jsr text_layer
        jmp cls

; Layer 1's map, its size and hi-res for TEXT_WIDTH (scroll X back to 0).
text_layer:
        bit TEXT_WIDTH          ; bit 6: 80 ($50) rather than 40 ($28)
        bvs @w80
        lda #$10                ; 1 bpp, 8x8 tiles, 64x32 map
        sta L1_CONFIG
        lda #<(VRAM_TEXTMAP / 512)
        sta L1_MAP_BASE
        stz L1_SCROLL_X+1
        bra @x
@w80:   lda #$20                ; 128x32 map
        sta L1_CONFIG
        lda #<(VRAM_TEXTMAP80 / 512)
        sta L1_MAP_BASE
        lda #$80                ; hi-res: 640 wide, layer 0 not shown
        sta L1_SCROLL_X+1
@x:     stz L1_SCROLL_X
        rts

; Points VRAM port 0 at the cell for CURSOR_X / CURSOR_Y, step 1.
cell_addr:
        lda TOP_ROW
        clc
        adc CURSOR_Y
        and #31
        jsr row_addr
        lda CURSOR_X
        asl
        ora VDP_ADDR0
        sta VDP_ADDR0
        rts

; Points VRAM port 0 at the start of map row A (0-31), step 1.
row_addr:
        bit TEXT_WIDTH
        bvs @w80
        pha
        lsr                     ; row / 2 -> high byte offset
        clc
        adc #>(VRAM_TEXTMAP & $FFFF)
        sta VDP_ADDR0+1
        pla
        and #1                  ; odd rows start at +$80
        ror
        ror                     ; bit 0 -> bit 7
        sta VDP_ADDR0
        bra @step
@w80:   clc                     ; a row is 256 bytes
        adc #>(VRAM_TEXTMAP80 & $FFFF)
        sta VDP_ADDR0+1
        stz VDP_ADDR0
@step:  lda #1 | (1 << 4)       ; A16 set, step +1
        sta VDP_ADDR0+2
        rts

; Clears map row A (0-31).
clear_map_row:
        jsr row_addr
        lda TEXT_COLOUR
        asl
        asl
        asl
        asl
        tay
        ldx #64
        bit TEXT_WIDTH
        bvc @c
        ldx #128
@c:     lda #' '
        sta VDP_DATA0
        sty VDP_DATA0
        dex
        bne @c
        rts

cls:
        phx
        phy
        stz TOP_ROW
        stz L1_SCROLL_Y
        lda #31
@row:   pha
        jsr clear_map_row
        pla
        dec
        bpl @row
        stz CURSOR_X
        stz CURSOR_Y
        ply
        plx
        rts

newline:
        stz CURSOR_X
        inc CURSOR_Y
        lda CURSOR_Y
        cmp #TEXT_ROWS
        bcc @done
        lda #TEXT_ROWS - 1
        sta CURSOR_Y
        lda TOP_ROW             ; scroll the map by one row
        inc
        and #31
        sta TOP_ROW
        asl
        asl
        asl
        sta L1_SCROLL_Y
        lda TOP_ROW
        clc
        adc #TEXT_ROWS - 1
        and #31
        jsr clear_map_row
@done:  rts

; A = character. CR moves to a new line, backspace erases, 12 clears.
; A, X and Y are preserved.
chrout:
        pha
        phx
        phy
        cmp #13
        beq @nl
        cmp #10
        beq @nl
        cmp #12
        beq @cls
        cmp #8
        beq @bs
        cmp #$80
        bcs @out
        pha
        jsr cell_addr
        pla
        sta VDP_DATA0
        lda TEXT_COLOUR
        asl
        asl
        asl
        asl
        sta VDP_DATA0
        inc CURSOR_X
        lda CURSOR_X
        cmp TEXT_WIDTH
        bcc @out
@nl:    jsr newline
        bra @out
@cls:   jsr cls
        bra @out
@bs:    lda CURSOR_X
        beq @out
        dec CURSOR_X
        jsr cell_addr
        lda #' '
        sta VDP_DATA0
@out:   ply
        plx
        pla
        rts

setcolour:
        and #15
        sta TEXT_COLOUR
        rts

plot:
        stx CURSOR_X
        sty CURSOR_Y
        rts

; A/X = string address (low/high), zero-terminated, under 256 bytes.
print:
        phy
        ldy $FE
        phy
        ldy $FF
        phy
        sta $FE
        stx $FF
        ldy #0
@ch:    lda ($FE),y
        beq @end
        jsr chrout
        iny
        bne @ch
@end:   ply
        sty $FF
        ply
        sty $FE
        ply
        rts

; ---------------------------------------------------------------------------
; Pads: reads both slots the manual way (latch, then 16 serial reads).
padread:
        phx
        lda PAD1
        sta PREV1
        lda PAD1+1
        sta PREV1+1
        lda PAD2
        sta PREV2
        lda PAD2+1
        sta PREV2+1
        lda #1
        sta JOY_CTRL
        stz JOY_CTRL
        ldx #16
@bit:   lda JOY1_SERIAL
        lsr
        ror PAD1+1
        ror PAD1
        lda JOY2_SERIAL
        lsr
        ror PAD2+1
        ror PAD2
        dex
        bne @bit
        ldx #3
@new:   lda PREV1,x             ; new = current AND NOT previous
        eor #$FF
        and PAD1,x
        sta PAD1_NEW,x
        dex
        bpl @new
        plx
        rts

; ---------------------------------------------------------------------------
; Keyboard: returns the ASCII code of the next key press in A (0 if none).
; US layout; tracks Shift from the key events it consumes.
getkey:
        phx
        phy
@next:  lda KBD_STATUS
        and #$1F
        beq @none
        ldy KBD_CODE
        lda KBD_FLAGS           ; pops the event; bit 0 = released
        and #1
        cpy #225                ; left shift
        beq @shift
        cpy #229                ; right shift
        beq @shift
        cmp #0
        bne @next               ; ignore other releases
        cpy #4
        bcc @next
        cpy #57
        bcs @next
        tya
        sec
        sbc #4
        tay
        lda SHIFT
        bne @shifted
        lda keymap,y
        bra @got
@shifted:
        lda keymap_shift,y
@got:   beq @next
        ply
        plx
        cmp #0                  ; set Z/N from A
        rts
@shift: eor #1                  ; released -> 0, pressed -> 1
        sta SHIFT
        bra @next
@none:  ply
        plx
        lda #0
        rts

; HID usage 4..56
keymap:
        .byte "abcdefghijklmnopqrstuvwxyz"
        .byte "1234567890"
        .byte 13, 27, 8, 9, ' '
        .byte "-=[]\", 0, ";'`,./"
keymap_shift:
        .byte "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        .byte "!@#$%^&*()"
        .byte 13, 27, 8, 9, ' '
        .byte "_+{}|", 0, ":", $22, "~<>?"

; ---------------------------------------------------------------------------
; Default interrupt work, called from the RAM stub with bank 0 mapped.
; Stack at entry (after phx below): X, return (2), ROM bank, A, then what
; the CPU pushed: P, PC low, PC high.
MON_PC          = $02B8         ; registers for the monitor (see monitor.s)
MON_A           = $02BA
MON_X           = $02BB
MON_Y           = $02BC
MON_P           = $02BD
MON_S           = $02BE
MON_ROMB        = $02BF

kernal_irq:
        phx
        tsx
        lda $0106,x             ; P pushed by the CPU
        and #$10                ; B set: a BRK, not an interrupt
        bne @brk
        plx
        lda IRQ_STATUS
        pha
        lda #$FF
        sta IRQ_STATUS
        pla
        and #IRQ_VSYNC
        beq :+
        jsr music_tick
:       rts

@brk:   lda $0105,x             ; save the registers and enter the monitor
        sta MON_A
        lda $0101,x
        sta MON_X
        sty MON_Y
        lda $0106,x
        sta MON_P
        lda $0104,x
        sta MON_ROMB
        txa
        clc
        adc #8                  ; S before the BRK
        sta MON_S
        sec                     ; BRK pushes its address + 2
        lda $0107,x
        sbc #2
        sta MON_PC
        lda $0108,x
        sbc #0
        sta MON_PC+1
        jsr mon_break_ram       ; returns when the monitor's X continues
        plx
        rts

; K_MONITOR: the machine-code monitor in ROM bank 1.
monitor:
        jmp mon_call_ram        ; the monitor's X returns to our caller

        .include "music.s"

; ---------------------------------------------------------------------------
; Code copied to $0310 at reset.
ram_code:
        .org $0310
irq_entry:                      ; $0310, bank 0 IRQ/BRK vector
        jmp (IRQ_VEC)
nmi_entry:                      ; $0313, bank 0 NMI vector
        jmp (NMI_VEC)
default_irq:                    ; acknowledge everything, run the music driver
        pha
        lda ROM_BANK
        pha
        stz ROM_BANK
        jsr kernal_irq
        pla
        sta ROM_BANK
        pla
default_nmi:
        rti
cart_start:
        lda #ROM_BANK_CART
        sta ROM_BANK
        jmp ROM_WINDOW
        .res KCALL_VEC - *
        .word 0                 ; KCALL_VEC
kcall:                          ; $0340: A/X/Y and carry pass through
        sta ktmp
        lda ROM_BANK
        pha
        stz ROM_BANK
        lda ktmp
        jsr kjump
        sta ktmp
        pla
        sta ROM_BANK
        lda ktmp
        rts
kjump:  jmp (KCALL_VEC)
ktmp:   .byte 0
        .assert * = $035C, error, "mfetch moved: update monitor.s"
mfetch: lda $A000               ; operand patched by the music driver and monitor
        rts
pcopy:  lda $A000,y             ; high byte of the operand patched
        sta APU_PCM_DATA
        iny
pcopy_end:
        cpy #0                  ; patched: stop value
        bne pcopy
        rts
        .res $0370 - *
; Helpers for the monitor in ROM bank 1, at fixed addresses (see monitor.s).
mstore: sta $A000               ; $0370: operand patched
        rts
romfetch:                       ; $0374: mfetch with ROM bank X, then bank 1
        stx ROM_BANK
        jsr mfetch
        ldx #1
        stx ROM_BANK
        rts
mon_exit:                       ; $037E: leave the monitor
        stz ROM_BANK
        rts
go_ram:                         ; $0381: G command
        lda $02C1               ; MON_VIEW
        sta ROM_BANK
        jmp (go_vec)
go_vec: .word 0                 ; $0389
mon_call_ram:
        lda #1
        sta ROM_BANK
        jmp ROM_WINDOW          ; monitor entry for K_MONITOR
mon_break_ram:
        lda #1
        sta ROM_BANK
        jmp ROM_WINDOW + 3      ; monitor entry for BRK
        .assert mstore = $0370 && romfetch = $0374 && mon_exit = $037E && go_ram = $0381 && go_vec = $0389, error, "monitor helpers moved: update monitor.s"
        .reloc
ram_code_end:

ROM_BANK_CART = 3

        .segment "RODATA"
palette:
        .incbin "palette.bin"
font:
        .incbin "font.bin"

; ---------------------------------------------------------------------------
        .segment "JUMPTAB"
        jmp chrout              ; $FF00
        jmp cls                 ; $FF03
        jmp padread             ; $FF06
        jmp setcolour           ; $FF09
        jmp plot                ; $FF0C
        jmp getkey              ; $FF0F
        jmp print               ; $FF12
        jmp music_play          ; $FF15  A = song
        jmp music_stop          ; $FF18
        jmp sfx_play            ; $FF1B  A = song (its channel 0)
        jmp pcm_play            ; $FF1E  A = sample, X = voice 4 or 5
        jmp music_tick          ; $FF21  for programs with their own IRQ handler
        jmp pcm_stop            ; $FF24  X = voice 4 or 5
        jmp monitor             ; $FF27  machine-code monitor (ROM bank 1)

        .segment "KJUMP2"
        jmp cursor_put          ; $FF30  A = character drawn at the cursor
        jmp textmode            ; $FF33  A = 40 or 80 columns

        .segment "VECTORS"
        .word nmi_entry
        .word reset
        .word irq_entry
