; hello.s - smallest useful cart: prints a greeting and shows pad 1.
; title: Hello Cart
;
; Cart code runs in ROM bank 3 at $C000. Kernal routines live in bank 0,
; so they are called through KCALL (the KERNAL macro). Kernal routines see
; bank 0 at $C000, so anything they read through a pointer (strings for
; K_PRINT) must be in RAM; here CHROUT is called once per character.

        .setcpu "W65C02"
        .include "console.inc"

        .segment "CODE"
start:
        ldx #0
@msg:   lda message,x
        beq @done
        KERNAL K_CHROUT
        inx
        bra @msg
@done:
        lda #IRQ_VSYNC
        sta IRQ_ENABLE
        cli

frame:  wai                     ; the kernal's default handler acknowledges VSYNC
        KERNAL K_PADREAD
        ldx #0                  ; column 0, row 6
        ldy #6
        KERNAL K_PLOT
        ldx #0
@btn:   lda PAD1+1              ; buttons 8-11 in the high byte
        cpx #8
        bcs @hi
        lda PAD1
        and bitmask,x
        bra @test
@hi:    and bitmask-8,x
@test:  beq @up
        lda names,x
        bra @put
@up:    lda #'.'
@put:   KERNAL K_CHROUT
        inx
        cpx #12
        bne @btn
        bra frame

bitmask: .byte $01, $02, $04, $08, $10, $20, $40, $80
names:   .byte "BYsSUDLRAXlr"
message: .byte "HELLO FROM A CART IN ROM BANK 3", 13, 13
         .byte "PAD 1 (B Y SEL START U D L R A X L R):", 13, 0
