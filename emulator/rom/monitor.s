; monitor.s - ROM bank 1: machine-code monitor.
;
; Entered with K_MONITOR, or by a BRK while the kernal's default interrupt
; handler is installed (registers are shown, and X continues after the BRK).
; It never touches zero page: memory is read and written through small RAM
; routines the kernal installs (mfetch, mstore, romfetch), and its variables
; live in kernal RAM at $02B8-$02FF.
;
;   R                 registers at the BRK
;   M [addr [end]]    memory dump, 8 bytes a line; the I/O page shows as ..
;   D [addr]          disassemble 16 instructions
;   : addr bb bb ...  write bytes
;   F start end bb    fill memory
;   G addr            jump to addr, with ROM bank K mapped
;   K n               ROM bank shown (and used by G) at $C000-$FFFF
;   B n               RAM bank at $A000-$BFFF
;   X                 leave: return to the caller, or continue after the BRK
;   ?                 this list
; Numbers are hex. M and D carry on where they stopped when given no address.

        .setcpu "W65C02"
        .include "console.inc"

MON_PC          = $02B8         ; 2: registers saved at a BRK (by the kernal)
MON_A           = $02BA
MON_X           = $02BB
MON_Y           = $02BC
MON_P           = $02BD
MON_S           = $02BE
MON_ROMB        = $02BF         ; ROM bank mapped when the BRK happened
MON_BREAK       = $02C0         ; nonzero: entered by BRK
MON_VIEW        = $02C1         ; ROM bank shown for $C000-$FFFF
MON_PTR         = $02C2         ; 2: current address
MON_END         = $02C4         ; 2
MON_NUM         = $02C6         ; 2: last number parsed
MON_TMP         = $02C8         ; 2
MON_COUNT       = $02CA
MON_OP          = $02CB
MON_MODE        = $02CC
MON_LEN         = $02CD
LINE_POS        = $02CE
LINE_LEN        = $02CF
LINE            = $02D0         ; up to 38 characters
LINE_MAX        = 38

; RAM helpers installed by the kernal at fixed addresses (kernal.s ram_code)
mfetch          = $035C         ; lda $nnnn ; rts  (operand patched)
mstore          = $0370         ; sta $nnnn ; rts  (operand patched)
romfetch        = $0374         ; mfetch with ROM bank X mapped, back to bank 1
mon_exit        = $037E         ; map bank 0 and rts
go_ram          = $0381         ; map ROM bank MON_VIEW and jmp (go_vec)
go_vec          = $0389

; Prints a zero-terminated string from this bank (under 256 bytes).
.macro PUTS str
        .local loop, done
        ldy #0
loop:   lda str,y
        beq done
        jsr chrout
        iny
        bne loop
done:
.endmacro

        .segment "CODE"
        jmp mon_call            ; $C000: from K_MONITOR
        jmp mon_break           ; $C003: from the BRK handler

mon_call:
        stz MON_BREAK
        stz MON_VIEW
        bra start
mon_break:
        lda #1
        sta MON_BREAK
        lda MON_ROMB
        sta MON_VIEW
        lda MON_PC
        sta MON_PTR
        lda MON_PC+1
        sta MON_PTR+1
start:
        PUTS banner
        lda MON_BREAK
        beq prompt
        jsr show_regs

prompt:
        jsr newline
        lda #'.'
        jsr chrout
        jsr read_line
        stz LINE_POS
        jsr next_char
        beq prompt
        ldx #0
@find:  cmp cmd_keys,x
        beq @found
        inx
        cpx #cmd_keys_end - cmd_keys
        bne @find
        jsr error
        bra prompt
@found: txa
        asl
        tax
        jsr @dispatch
        bra prompt
@dispatch:
        jmp (cmd_table,x)

cmd_keys:
        .byte "RMD:FGKBX?"
cmd_keys_end:
cmd_table:
        .word show_regs, cmd_mem, cmd_dis, cmd_write, cmd_fill, cmd_go, cmd_view, cmd_bank, cmd_exit, cmd_help

error:
        lda #'?'
        jmp chrout

; ---- commands -------------------------------------------------------------------
cmd_exit:
        pla                     ; drop the dispatch return address
        pla
        jsr newline
        jmp mon_exit            ; call: back to the caller; BRK: continue after it

cmd_help:
        PUTS help
        rts

cmd_view:
        jsr parse_hex
        bcs error
        lda MON_NUM
        sta MON_VIEW
        rts

cmd_bank:
        jsr parse_hex
        bcs error
        lda MON_NUM
        sta RAM_BANK
        rts

cmd_go:
        jsr parse_hex
        bcs error
        lda MON_NUM
        sta go_vec
        lda MON_NUM+1
        sta go_vec+1
        jmp go_ram

; M [addr [end]]
cmd_mem:
        jsr parse_hex
        bcs @lines
        jsr num_to_ptr
        jsr parse_hex
        bcs @lines
        lda MON_NUM
        sta MON_END
        lda MON_NUM+1
        sta MON_END+1
@range: jsr mem_line
        lda MON_PTR+1           ; until past END
        cmp MON_END+1
        bcc @range
        bne @done
        lda MON_PTR
        cmp MON_END
        bcc @range
        beq @range
@done:  rts
@lines: lda #16
        sta MON_COUNT
:       jsr mem_line
        dec MON_COUNT
        bne :-
        rts

; One line: address, 8 bytes, 8 characters.
mem_line:
        jsr newline
        jsr put_ptr
        lda #':'
        jsr chrout
        ldy #0
@hex:   jsr space
        jsr peek_y
        bcs @io
        jsr put_hex
        bra @next
@io:    lda #'.'
        jsr chrout
        jsr chrout
@next:  iny
        cpy #8
        bne @hex
        jsr space
        ldy #0
@chr:   jsr peek_y
        bcs @dot
        cmp #32
        bcc @dot
        cmp #127
        bcc @show
@dot:   lda #'.'
@show:  jsr chrout
        iny
        cpy #8
        bne @chr
        clc
        lda MON_PTR
        adc #8
        sta MON_PTR
        bcc :+
        inc MON_PTR+1
:       rts

; : addr bb bb ...
cmd_write:
        jsr parse_hex
        bcc :+
        jmp error
:       jsr num_to_ptr
@byte:  jsr parse_hex
        bcs @done
        lda MON_NUM
        jsr poke_ptr
        jsr inc_ptr
        bra @byte
@done:  rts

; F start end bb
cmd_fill:
        jsr parse_hex
        bcs @err
        jsr num_to_ptr
        jsr parse_hex
        bcs @err
        lda MON_NUM
        sta MON_END
        lda MON_NUM+1
        sta MON_END+1
        jsr parse_hex
        bcs @err
@loop:  lda MON_NUM
        jsr poke_ptr
        lda MON_PTR
        cmp MON_END
        bne @more
        lda MON_PTR+1
        cmp MON_END+1
        beq @done
@more:  jsr inc_ptr
        bra @loop
@done:  rts
@err:   jmp error

; D [addr]
cmd_dis:
        jsr parse_hex
        bcs :+
        jsr num_to_ptr
:       lda #16
        sta MON_COUNT
@ins:   jsr dis_line
        dec MON_COUNT
        bne @ins
        rts

show_regs:
        PUTS regs_head
        jsr newline
        lda MON_PC+1
        jsr put_hex
        lda MON_PC
        jsr put_hex
        jsr space
        lda MON_A
        jsr put_hex2
        lda MON_X
        jsr put_hex2
        lda MON_Y
        jsr put_hex2
        lda MON_P
        jsr put_hex2
        lda MON_S
        jsr put_hex2
        lda MON_ROMB
        jsr put_hex2
        lda RAM_BANK
        jmp put_hex

; ---- disassembler ----------------------------------------------------------------
dis_line:
        jsr newline
        jsr put_ptr
        jsr space
        ldy #0
        jsr peek_y
        sta MON_OP
        tax
        lda op_mode,x
        sta MON_MODE
        tax
        lda am_length,x
        sta MON_LEN
        ldy #0                  ; raw bytes, padded to three
@raw:   jsr space
        cpy MON_LEN
        bcs @pad
        jsr peek_y
        jsr put_hex
        bra @rnext
@pad:   jsr space
        jsr space
@rnext: iny
        cpy #3
        bne @raw
        jsr space
        jsr space
        ldx MON_OP              ; mnemonic: 3 characters
        lda op_mnemonic,x
        tax
        ldy #3
@mn:    lda mnemonics,x
        jsr chrout
        inx
        dey
        bne @mn
        lda MON_OP              ; RMB/SMB/BBR/BBS: bit number from the opcode
        and #$07
        cmp #$07
        bne @nobit
        lda MON_OP
        lsr
        lsr
        lsr
        lsr
        and #$07
        ora #'0'
        jsr chrout
        bra @sp
@nobit: jsr space
@sp:    jsr space
        jsr operand
        clc                     ; on to the next instruction
        lda MON_PTR
        adc MON_LEN
        sta MON_PTR
        bcc :+
        inc MON_PTR+1
:       rts

; Prints the operand for MON_MODE; its bytes follow the opcode at MON_PTR.
operand:
        ldx MON_MODE
        cpx #AM_ACC
        bne :+
        lda #'A'
        jmp chrout
:       lda am_pre,x
        beq :+
        jsr chrout
:       lda am_kind,x
        beq @suffix
        cmp #2
        beq @word
        cmp #3
        beq @rel
        cmp #4
        beq @zprel
        lda #'$'                ; one byte
        jsr chrout
        ldy #1
        jsr peek_y
        jsr put_hex
        bra @suffix
@word:  lda #'$'
        jsr chrout
        ldy #2
        jsr peek_y
        jsr put_hex
        ldy #1
        jsr peek_y
        jsr put_hex
        bra @suffix
@rel:   ldy #1                  ; target = address + 2 + offset
        lda #2
        jmp branch_target
@zprel: lda #'$'
        jsr chrout
        ldy #1
        jsr peek_y
        jsr put_hex
        lda #','
        jsr chrout
        ldy #2                  ; target = address + 3 + offset
        lda #3
        jmp branch_target
@suffix:
        ldx MON_MODE
        lda am_suf,x            ; index * 3 into suffixes
        tax
        ldy #3
@sch:   lda suffixes,x
        beq @done
        jsr chrout
        inx
        dey
        bne @sch
@done:  rts

; Y = position of the offset byte, A = instruction length; prints $target.
branch_target:
        sta MON_TMP
        jsr peek_y
        sta MON_TMP+1           ; signed offset
        clc
        lda MON_PTR
        adc MON_TMP
        sta MON_TMP
        lda MON_PTR+1
        adc #0
        tax                     ; X:MON_TMP = address + length
        lda MON_TMP+1
        bpl :+
        dex                     ; negative offset: high byte - 1
:       clc
        adc MON_TMP
        sta MON_TMP
        bcc :+
        inx
:       lda #'$'
        jsr chrout
        txa
        jsr put_hex
        lda MON_TMP
        jmp put_hex

; ---- memory access ------------------------------------------------------------------
; Reads the byte at MON_PTR + Y into A (X and Y kept). Carry set for the
; I/O page, which is not read: reading registers can change them.
peek_y:
        phx
        phy
        tya
        clc
        adc MON_PTR
        sta mfetch+1
        lda MON_PTR+1
        adc #0
        sta mfetch+2
        cmp #$9F
        beq @io
        cmp #$C0
        bcs @rom
        jsr mfetch
        bra @ok
@rom:   ldx MON_VIEW
        jsr romfetch
@ok:    ply
        plx
        clc
        rts
@io:    ply
        plx
        sec
        rts

poke_ptr:
        pha
        lda MON_PTR
        sta mstore+1
        lda MON_PTR+1
        sta mstore+2
        pla
        jmp mstore

inc_ptr:
        inc MON_PTR
        bne :+
        inc MON_PTR+1
:       rts

num_to_ptr:
        lda MON_NUM
        sta MON_PTR
        lda MON_NUM+1
        sta MON_PTR+1
        rts

; ---- input -------------------------------------------------------------------------------
read_line:
        stz LINE_LEN
@key:   KERNAL K_GETKEY
        beq @key
        cmp #13
        beq @done
        cmp #8
        beq @back
        cmp #32
        bcc @key
        ldx LINE_LEN
        cpx #LINE_MAX
        bcs @key
        cmp #'a'                ; upper case for parsing
        bcc :+
        cmp #'z'+1
        bcs :+
        and #$DF
:       sta LINE,x
        inc LINE_LEN
        jsr chrout
        bra @key
@back:  lda LINE_LEN
        beq @key
        dec LINE_LEN
        lda #8
        jsr chrout
        bra @key
@done:  rts

; Next non-space character of the line in A (0 and Z set at the end).
next_char:
        ldx LINE_POS
@skip:  cpx LINE_LEN
        bcs @end
        lda LINE,x
        inx
        cmp #' '
        beq @skip
        stx LINE_POS
        rts
@end:   stx LINE_POS
        lda #0
        rts

; Parses a hex number into MON_NUM. Carry set if there is none.
parse_hex:
        stz MON_NUM
        stz MON_NUM+1
        jsr next_char
        beq @none
        ldy #0                  ; digits read
@digit: jsr hex_value
        bcs @stop
        ldx #4
@shift: asl MON_NUM
        rol MON_NUM+1
        dex
        bne @shift
        ora MON_NUM
        sta MON_NUM
        iny
        ldx LINE_POS
        cpx LINE_LEN
        bcs @end
        lda LINE,x
        inc LINE_POS
        bra @digit
@stop:  dec LINE_POS            ; give the non-digit back
@end:   cpy #0
        beq @none
        clc
        rts
@none:  sec
        rts

; A = ASCII hex digit -> value with carry clear; carry set otherwise.
hex_value:
        cmp #'0'
        bcc @bad
        cmp #'9'+1
        bcc @dec
        cmp #'A'
        bcc @bad
        cmp #'F'+1
        bcs @bad
        sbc #'A'-11             ; carry is clear: subtracts 'A' - 10
        clc
        rts
@dec:   sbc #'0'-1              ; carry is clear: subtracts '0'
        clc
        rts
@bad:   sec
        rts

; ---- output -------------------------------------------------------------------------------
chrout: KERNAL K_CHROUT
        rts

newline:
        lda #13
        jmp chrout

space:  lda #' '
        jmp chrout

put_ptr:
        lda #'$'
        jsr chrout
        lda MON_PTR+1
        jsr put_hex
        lda MON_PTR
        jmp put_hex

put_hex2:                       ; a byte and a space
        jsr put_hex
        jmp space

put_hex:
        pha
        lsr
        lsr
        lsr
        lsr
        jsr @nib
        pla
        and #$0F
@nib:   cmp #10
        bcc :+
        adc #6                  ; carry is set: +7 gives 'A'..'F'
:       adc #'0'
        jmp chrout

; ---- data ----------------------------------------------------------------------------------
banner:     .byte 13, "MONITOR  (? FOR HELP)", 0
regs_head:  .byte 13, " PC   A  X  Y  P  S  RB MB", 0
help:       .byte 13, "R REGS   M [A [E]] DUMP  D [A] DISASM"
            .byte 13, ": A BB.. WRITE   F S E BB FILL"
            .byte 13, "G A GO   K N ROM BANK   B N RAM BANK"
            .byte 13, "X EXIT", 0

; Operand formats per addressing mode (order as in disasm.inc):
; kind 0 none, 1 byte, 2 word, 3 branch, 4 zero page + branch; prefix
; character; suffix as an index into suffixes (3 characters each).
am_kind:    .byte 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 1, 1, 1, 3, 2, 4
am_pre:     .byte 0, 0, '#', 0, 0, 0, 0, 0, 0, '(', '(', '(', '(', 0, '(', 0
am_suf:     .byte 0, 0, 0, 0, 3, 6, 0, 3, 6, 9, 12, 15, 9, 0, 12, 0
suffixes:   .byte 0, 0, 0,  ",X", 0,  ",Y", 0,  ")", 0, 0,  ",X)",  "),Y"

        .include "disasm.inc"
