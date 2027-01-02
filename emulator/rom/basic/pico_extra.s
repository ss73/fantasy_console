; pico_extra.s - console I/O, file commands and console statements for
; Microsoft BASIC on the Pico retro console.
;
; Text goes through the kernal (KCALL), files through the storage mailbox
; (BASIC folder commands 7-10), graphics through the blitter on a 4 bpp
; bitmap on layer 0 at VRAM $00000.

        .setcpu "W65C02"
        .segment "EXTRA"

ST_FOPEN        = 7
ST_FCREATE      = 8
ST_DIROPEN      = 9
ST_START        = 10

F_OUTFILE       = $80                   ; PICO_FLAGS bits
F_INFILE        = $40
F_RUNLOADED     = $20
F_LOADDONE      = $10

; ---------------------------------------------------------------------------
; Entry from the kernal's boot rule (ROM bank 2, $C000).
PICO_START:
        sei
        cld
        ldx     #$FF
        txs
        lda     #$05                    ; layer 0: 4 bpp bitmap for LINE/BOX/BLIT
        sta     L0_CONFIG
        stz     L0_TILE_BASE
        stz     L0_PAL_OFS
        jsr     blit_bitmap
        lda     #BLT_FILL               ; cleared to colour 0 (transparent)
        sta     BLT_OP
        stz     BLT_COLOUR
        lda     #1
        sta     BLT_CTRL
        lda     DC_CTRL
        ora     #DC_L0
        sta     DC_CTRL
        stz     PICO_FLAGS
        stz     PICO_KEYHEAD
        stz     PICO_KEYCOUNT
        lda     #IRQ_VSYNC              ; lets the cursor wait with WAI
        sta     IRQ_ENABLE
        cli
        ldx     #0
@banner:
        lda     banner,x
        beq     @cold
        jsr     MONCOUT
        inx
        bne     @banner
@cold:  jmp     COLD_START

banner: .byte   "**** PICO RETRO CONSOLE BASIC ****", 13, 0

; ---------------------------------------------------------------------------
; Character output. Preserves A, X and Y. LF is dropped because the kernal
; already starts a new line on CR; output is muted while a .bas file loads
; and goes to the file while SAVE"name.bas" lists the program.
MONCOUT:
        bit     PICO_FLAGS
        bmi     @file
        bvs     @mute
        cmp     #10
        beq     @mute
        pha
        KERNAL  K_CHROUT
        pla
@mute:  rts
@file:  pha
        cmp     #10
        beq     @skip
        cmp     #13
        bne     @put
        lda     #10                     ; files get Unix line ends
@put:   jsr     pico_putc
@skip:  pla
        rts

; Blocking key read (no cursor). Preserves X and Y.
MONRDKEY:
        jsr     PICO_GETKEY_NB
        bne     @got
        jsr     pico_idle
        bra     MONRDKEY
@got:   rts

; Next key from the type-ahead queue or the keyboard, 0 if none (Z set).
; Preserves X and Y.
PICO_GETKEY_NB:
        lda     PICO_KEYCOUNT
        bne     @deq
        lda     KBD_STATUS
        and     #$1F
        beq     @none
        jsr     PICO_POLLKEYS
        lda     PICO_KEYCOUNT
        beq     @none
@deq:   phx
        ldx     PICO_KEYHEAD
        lda     PICO_KEYQ,x
        pha
        inx
        txa
        and     #7
        sta     PICO_KEYHEAD
        dec     PICO_KEYCOUNT
        pla
        plx
        cmp     #0
        rts
@none:  lda     #0
        rts

; Moves key presses from the kernal into the queue (8 keys; more are
; dropped). Returns C = 1 if Esc was pressed. Preserves X and Y.
PICO_POLLKEYS:
        phx
        phy
        lda     #0
        pha                             ; Esc seen
@loop:  KERNAL  K_GETKEY
        beq     @done
        cmp     #27
        bne     @queue
        pla
        lda     #1
        pha
        bra     @loop
@queue: ldx     PICO_KEYCOUNT
        cpx     #8
        bcs     @loop
        pha
        lda     PICO_KEYHEAD
        clc
        adc     PICO_KEYCOUNT
        and     #7
        tax
        pla
        sta     PICO_KEYQ,x
        inc     PICO_KEYCOUNT
        bra     @loop
@done:  pla
        lsr                             ; C = Esc seen
        ply
        plx
        rts

; Waits for the next frame if the VSYNC interrupt is on.
pico_idle:
        lda     IRQ_ENABLE
        and     #IRQ_VSYNC
        beq     @r
        wai
@r:     rts

; ---------------------------------------------------------------------------
; Storage mailbox helpers. pico_cmd returns C = 1 on error.
pico_namecmd:                           ; A = command on PICO_NAME
        pha
        lda     #<PICO_NAME
        sta     ST_ADDR
        lda     #>PICO_NAME
        sta     ST_ADDR+1
        stz     ST_BANK
        pla
pico_cmd:
        sta     ST_CMD
        lda     ST_STATUS
        asl
        asl                             ; bit 6 (error) -> C
        rts

pico_handle:                            ; ST_HANDLE = PICO_HANDLE
        lda     PICO_HANDLE
        sta     ST_HANDLE
        rts

pico_close:
        jsr     pico_handle
        lda     #ST_CLOSE
        jmp     pico_cmd

; Refills the I/O buffer from PICO_HANDLE. Returns the byte count (Z = 1 at
; the end of the file).
pico_fill:
        phx
        jsr     pico_handle
        lda     #<PICO_IOBUF
        sta     ST_ADDR
        lda     #>PICO_IOBUF
        sta     ST_ADDR+1
        stz     ST_BANK
        lda     #255
        sta     ST_LEN
        stz     ST_LEN+1
        lda     #ST_READ
        jsr     pico_cmd
        stz     PICO_BUFPOS
        lda     ST_LEN
        sta     PICO_BUFLEN
        plx
        cmp     #0
        rts

; Buffered output to PICO_HANDLE. Preserve X and Y.
pico_putc:
        phy
        ldy     PICO_BUFPOS
        sta     PICO_IOBUF,y
        iny
        sty     PICO_BUFPOS
        cpy     #255
        bne     @r
        jsr     pico_flush
@r:     ply
        rts

pico_flush:
        lda     PICO_BUFPOS
        beq     @r
        sta     ST_LEN
        stz     ST_LEN+1
        jsr     pico_handle
        lda     #<PICO_IOBUF
        sta     ST_ADDR
        lda     #>PICO_IOBUF
        sta     ST_ADDR+1
        stz     ST_BANK
        lda     #ST_WRITE
        jsr     pico_cmd
        stz     PICO_BUFPOS
@r:     rts

; Writes PICO_TMP+0/1 (2 bytes) to PICO_HANDLE: the .prg load address.
pico_write_header:
        lda     #<PICO_TMP
        sta     ST_ADDR
        lda     #>PICO_TMP
        sta     ST_ADDR+1
        stz     ST_BANK
        lda     #2
        sta     ST_LEN
        stz     ST_LEN+1
        jsr     pico_handle
        lda     #ST_WRITE
        jmp     pico_cmd

; Back at READY.: finish a SAVE"name.bas" listing.
PICO_RESTART_HOOK:
        bit     PICO_FLAGS
        bpl     @r
        lda     #10                     ; end the last line
        jsr     pico_putc
        jsr     pico_flush
        jsr     pico_close
        lda     PICO_FLAGS
        and     #<~F_OUTFILE
        sta     PICO_FLAGS
@r:     rts

; Any error: close redirected files so the message reaches the screen.
; Preserves X (the error number).
PICO_ERROR_HOOK:
        lda     PICO_FLAGS
        and     #F_OUTFILE | F_INFILE
        beq     @r
        phx
        bit     PICO_FLAGS
        bpl     @close
        jsr     pico_flush
@close: jsr     pico_close
        plx
@r:     stz     PICO_FLAGS
        rts

; ---------------------------------------------------------------------------
; Argument helpers

; "string" into PICO_NAME (at most PICO_NAME_MAX characters).
pico_getname:
        jsr     FRMEVL
        jsr     FRESTR                  ; A = length, INDEX = text
        cmp     #PICO_NAME_MAX + 1
        bcc     :+
        lda     #PICO_NAME_MAX
:       sta     PICO_TMP
        ldy     #0
@copy:  cpy     PICO_TMP
        beq     @end
        lda     (INDEX),y
        sta     PICO_NAME,y
        iny
        bra     @copy
@end:   lda     #0
        sta     PICO_NAME,y
        rts

; "name"[,device[,secondary]]: the device is accepted and ignored.
pico_name_args:
        jsr     pico_getname
        stz     PICO_SEC
        jsr     CHRGOT
        beq     @r
        jsr     COMBYTE                 ; device
        beq     @r
        jsr     COMBYTE
        stx     PICO_SEC
@r:     rts

; C = 1 if PICO_NAME ends in ".BAS" (any case).
pico_name_is_bas:
        ldy     #0
@len:   lda     PICO_NAME,y
        beq     @got
        iny
        bra     @len
@got:   cpy     #4
        bcc     @no
        lda     PICO_NAME-4,y
        cmp     #'.'
        bne     @no
        lda     PICO_NAME-3,y
        and     #$DF
        cmp     #'B'
        bne     @no
        lda     PICO_NAME-2,y
        and     #$DF
        cmp     #'A'
        bne     @no
        lda     PICO_NAME-1,y
        and     #$DF
        cmp     #'S'
        bne     @no
        sec
        rts
@no:    clc
        rts

; Expression -> unsigned 16-bit in A (low) / Y (high), also in LINNUM.
pico_u16:
        jsr     FRMNUM
        jsr     GETADR
        lda     LINNUM
        ldy     LINNUM+1
        rts

; Expression -> signed 16-bit in A (low) / Y (high).
pico_s16:
        jsr     FRMNUM
        jsr     AYINT
        lda     FAC_LAST
        ldy     FAC_LAST-1
        rts

; FAC -> 17-bit VRAM address: A = low, Y = middle, X = bit 16.
pico_17:
        lda     FACSIGN
        bmi     @iq
        lda     FAC
        cmp     #$92                    ; below 131,072
        bcs     @iq
        jsr     QINT
        lda     FAC_LAST-2
        and     #1
        tax
        lda     FAC_LAST
        ldy     FAC_LAST-1
        rts
@iq:    jmp     IQERR

; Blitter target: the 320x240 4 bpp bitmap at VRAM $00000.
blit_bitmap:
        stz     BLT_DST
        stz     BLT_DST+1
        stz     BLT_DST+2
        lda     #160
        sta     BLT_DST_STRIDE
        stz     BLT_DST_STRIDE+1
        lda     #<320
        sta     BLT_WIDTH
        lda     #>320
        sta     BLT_WIDTH+1
        lda     #240
        sta     BLT_HEIGHT
        stz     BLT_HEIGHT+1
        stz     BLT_FORMAT
        rts

; ---------------------------------------------------------------------------
; LOAD "name"[,8[,1]]: a BASIC program (.prg at BASIC start, or .bas text),
; or with secondary address 1 machine code at the file's load address.
LOAD:
        lda     PICO_FLAGS
        and     #<~F_RUNLOADED
        sta     PICO_FLAGS
        jsr     pico_name_args
pico_load:
        lda     #ST_FOPEN
        jsr     pico_namecmd
        bcc     :+
        ldx     #ERR_NOTFOUND
        jmp     ERROR
:       lda     ST_HANDLE
        sta     PICO_HANDLE
        lda     ST_BANK                 ; over 64 KB cannot be a program
        bne     @toobig
        lda     ST_LEN
        sta     PICO_TMP+4
        lda     ST_LEN+1
        sta     PICO_TMP+5
        lda     #' '                    ; first two bytes: load address or text
        sta     PICO_TMP
        sta     PICO_TMP+1
        lda     #<PICO_TMP
        sta     ST_ADDR
        lda     #>PICO_TMP
        sta     ST_ADDR+1
        stz     ST_BANK
        lda     #2
        sta     ST_LEN
        stz     ST_LEN+1
        jsr     pico_handle
        lda     #ST_READ
        jsr     pico_cmd
        jsr     pico_is_text
        bcc     @prg
        jmp     @text

@toobig:
        jsr     pico_close
        ldx     #ERR_MEMFULL
        jmp     ERROR

@prg:   sec                             ; n = size - 2
        lda     PICO_TMP+4
        sbc     #2
        sta     PICO_TMP+6
        lda     PICO_TMP+5
        sbc     #0
        sta     PICO_TMP+7
        lda     PICO_SEC
        bne     @mcode
        clc                             ; end = TXTTAB + n, must stay below MEMSIZ
        lda     TXTTAB
        adc     PICO_TMP+6
        sta     PICO_TMP+2
        lda     TXTTAB+1
        adc     PICO_TMP+7
        sta     PICO_TMP+3
        bcs     @toobig
        lda     PICO_TMP+2
        cmp     MEMSIZ
        lda     PICO_TMP+3
        sbc     MEMSIZ+1
        bcs     @toobig
        lda     TXTTAB
        sta     ST_ADDR
        lda     TXTTAB+1
        sta     ST_ADDR+1
        jsr     @read
        lda     PICO_TMP+2
        sta     VARTAB
        lda     PICO_TMP+3
        sta     VARTAB+1
        jsr     LE33D                   ; relink the lines
        lda     PICO_FLAGS
        and     #F_RUNLOADED
        beq     @ready
        lda     PICO_FLAGS
        and     #<~F_RUNLOADED
        sta     PICO_FLAGS
        jmp     SETPTRS                 ; RUN: clear variables, start at the top
@ready: jsr     CLEARC
        jmp     RESTART

@mcode: lda     PICO_TMP                ; machine code at its own address
        sta     ST_ADDR
        lda     PICO_TMP+1
        sta     ST_ADDR+1
        jsr     @read_bank
        rts

@read:  stz     ST_BANK
        bra     @rd
@read_bank:
        lda     RAM_BANK
        sta     ST_BANK
@rd:    lda     PICO_TMP+6
        sta     ST_LEN
        lda     PICO_TMP+7
        sta     ST_LEN+1
        jsr     pico_handle
        lda     #ST_READ
        jsr     pico_cmd
        jmp     pico_close

@text:  stz     ST_LEN                  ; rewind and read it as typed lines
        stz     ST_LEN+1
        stz     ST_BANK
        jsr     pico_handle
        lda     #ST_SEEK
        jsr     pico_cmd
        stz     PICO_BUFPOS
        stz     PICO_BUFLEN
        lda     PICO_FLAGS
        ora     #F_INFILE
        sta     PICO_FLAGS
        jmp     SCRTCH                  ; NEW; BASIC's input loop reads the file

; C = 1 if the file is text: named .bas, or starting with a digit, a space
; or a line end (a .prg starts with its load address).
pico_is_text:
        jsr     pico_name_is_bas
        bcs     @r
        lda     PICO_TMP
        cmp     #' '
        beq     @yes
        cmp     #13
        beq     @yes
        cmp     #10
        beq     @yes
        cmp     #'0'
        bcc     @no
        cmp     #'9'+1
        bcs     @no
@yes:   sec
@r:     rts
@no:    clc
        rts

; RUN "name": load it, then run it.
PICO_RUN_FILE:
        jsr     pico_getname
        stz     PICO_SEC
        lda     PICO_FLAGS
        ora     #F_RUNLOADED
        sta     PICO_FLAGS
        jmp     pico_load

; ---------------------------------------------------------------------------
; SAVE "name": the program as .prg (load address $0401), or as plain text
; when the name ends in .bas.
SAVE:
        jsr     pico_name_args
        jsr     pico_create
        jsr     pico_name_is_bas
        bcs     @text
        lda     TXTTAB
        sta     PICO_TMP
        lda     TXTTAB+1
        sta     PICO_TMP+1
        jsr     pico_write_header
        lda     TXTTAB
        sta     ST_ADDR
        lda     TXTTAB+1
        sta     ST_ADDR+1
        sec
        lda     VARTAB
        sbc     TXTTAB
        sta     ST_LEN
        lda     VARTAB+1
        sbc     TXTTAB+1
        sta     ST_LEN+1
        stz     ST_BANK
        jsr     pico_handle
        lda     #ST_WRITE
        jsr     pico_cmd
        jmp     pico_close
@text:  stz     PICO_BUFPOS
        lda     PICO_FLAGS
        ora     #F_OUTFILE
        sta     PICO_FLAGS
        jsr     CHRGOT
        jmp     LIST                    ; ends at READY., where the file is closed

pico_create:
        lda     #ST_FCREATE
        jsr     pico_namecmd
        bcc     :+
        ldx     #ERR_FILE
        jmp     ERROR
:       lda     ST_HANDLE
        sta     PICO_HANDLE
        rts

; BSAVE "name", start, end: memory from start to end - 1 as a .prg.
PICO_BSAVE:
        jsr     pico_getname
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_TMP
        sty     PICO_TMP+1
        jsr     CHKCOM
        jsr     pico_u16
        sec
        sbc     PICO_TMP
        sta     PICO_TMP+2
        tya
        sbc     PICO_TMP+1
        sta     PICO_TMP+3
        bcs     :+
        jmp     IQERR
:       jsr     pico_create
        jsr     pico_write_header
        lda     PICO_TMP
        sta     ST_ADDR
        lda     PICO_TMP+1
        sta     ST_ADDR+1
        lda     PICO_TMP+2
        sta     ST_LEN
        lda     PICO_TMP+3
        sta     ST_LEN+1
        lda     RAM_BANK
        sta     ST_BANK
        jsr     pico_handle
        lda     #ST_WRITE
        jsr     pico_cmd
        jmp     pico_close

; VLOAD "name", address: a raw file into VRAM.
PICO_VLOAD:
        jsr     pico_getname
        jsr     CHKCOM
        jsr     FRMNUM
        jsr     pico_17
        sta     PICO_TMP
        sty     PICO_TMP+1
        stx     PICO_TMP+2
        lda     #ST_FOPEN
        jsr     pico_namecmd
        bcc     :+
        ldx     #ERR_NOTFOUND
        jmp     ERROR
:       lda     ST_HANDLE
        sta     PICO_HANDLE
        lda     PICO_TMP
        sta     VDP_ADDR0
        lda     PICO_TMP+1
        sta     VDP_ADDR0+1
        lda     PICO_TMP+2
        ora     #$10                    ; step +1
        sta     VDP_ADDR0+2
@chunk: stz     ST_LEN
        lda     #$80                    ; 32 KB at a time
        sta     ST_LEN+1
        jsr     pico_handle
        lda     #ST_LOAD_VRAM
        jsr     pico_cmd
        lda     ST_LEN+1
        cmp     #$80
        beq     @chunk
        jmp     pico_close

; DIR: lists the BASIC folder.
PICO_DIR:
        lda     #ST_DIROPEN
        jsr     pico_namecmd
        bcc     :+
        ldx     #ERR_FILE
        jmp     ERROR
:       lda     ST_HANDLE
        sta     PICO_HANDLE
        jsr     CRDO
@fill:  jsr     pico_fill
        beq     @end
        ldy     #0
@ch:    lda     PICO_IOBUF,y
        jsr     MONCOUT
        iny
        cpy     PICO_BUFLEN
        bne     @ch
        bra     @fill
@end:   jmp     pico_close

; SYS address
PICO_SYS:
        jsr     FRMNUM
        jsr     GETADR
        lda     LINNUM
        sta     JMPADRS+1
        lda     LINNUM+1
        sta     JMPADRS+2
        jmp     JMPADRS                 ; its RTS returns to the next statement

; CARTS: back to the launcher.
PICO_CARTS:
        lda     #1
        sta     SYS_CTRL
pico_wait_switch:
        jsr     pico_idle               ; the firmware takes over at the frame end
        bra     pico_wait_switch

; CART "name": start a cart or program from the BASIC folder or the one above.
PICO_CART:
        jsr     pico_getname
        lda     #ST_START
        jsr     pico_namecmd
        bcc     pico_wait_switch
        ldx     #ERR_NOTFOUND
        jmp     ERROR

; MON: the machine-code monitor in ROM bank 1; returns here when the user
; types X.
PICO_MON:
        KERNAL  K_MONITOR
        rts

; WIDTH 40 or 80: the text screen's columns; clears it. At 80, layer 1 is
; hi-res, so the bitmap LINE, BOX and BLIT draw on (layer 0) isn't shown.
PICO_WIDTH:
        jsr     GETBYT                  ; X = the value
        cpx     #40
        beq     @ok
        cpx     #80
        beq     @ok
        jmp     IQERR
@ok:    stx     Z17                     ; the line width
        lda     #28                     ; where the last comma zone starts
        cpx     #80                     ; (zones are 14 wide)
        bne     :+
        lda     #70
:       sta     Z18
        txa
        KERNAL  K_TEXTMODE
        stz     POSX
        rts

; ---------------------------------------------------------------------------
; VPOKE address, value  (17-bit VRAM address)
PICO_VPOKE:
        jsr     FRMNUM
        jsr     pico_17
        sta     PICO_TMP
        sty     PICO_TMP+1
        stx     PICO_TMP+2
        jsr     COMBYTE                 ; evaluate before touching the port
        lda     PICO_TMP
        sta     VDP_ADDR0
        lda     PICO_TMP+1
        sta     VDP_ADDR0+1
        lda     PICO_TMP+2
        sta     VDP_ADDR0+2             ; step 0
        stx     VDP_DATA0
        rts

; VPEEK(address)
PICO_VPEEK:
        jsr     pico_17
        sta     VDP_ADDR0
        sty     VDP_ADDR0+1
        stx     VDP_ADDR0+2
        ldy     VDP_DATA0
        jmp     SNGFLT

; BANK n: the RAM bank at $A000.
PICO_BANK:
        jsr     GETBYT
        stx     RAM_BANK
        rts

; JOY(n): pad slot 1 or 2 in the auto-read layout (bit 0 = B).
PICO_JOY:
        jsr     CONINT
        KERNAL  K_PADREAD
        cpx     #1
        beq     @p1
        cpx     #2
        beq     @p2
        jmp     IQERR
@p1:    lda     PAD1+1
        ldy     PAD1
        jmp     GIVAYF
@p2:    lda     PAD2+1
        ldy     PAD2
        jmp     GIVAYF

; SPRITE n, x, y, graphics [, flags]
;   graphics: VRAM address / 32 (add 32768 for 8 bpp)
;   flags: attribute byte 6 + 256 * byte 7 (default 12 + 256 * 5: in front,
;   16x16, palette offset 0)
PICO_SPRITE:
        jsr     GETBYT
        cpx     #128
        bcc     :+
        jmp     IQERR
:       stx     PICO_TMP+7
        jsr     CHKCOM
        jsr     pico_s16
        sta     PICO_TMP
        sty     PICO_TMP+1
        jsr     CHKCOM
        jsr     pico_s16
        sta     PICO_TMP+2
        sty     PICO_TMP+3
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_TMP+4
        sty     PICO_TMP+5
        lda     #$0C
        sta     PICO_NAME
        lda     #$05
        sta     PICO_NAME+1
        jsr     CHRGOT
        beq     @set
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_NAME
        sty     PICO_NAME+1
@set:   lda     PICO_TMP+7              ; $1FC00 + n * 8
        asl
        asl
        asl
        sta     VDP_ADDR0
        lda     PICO_TMP+7
        lsr
        lsr
        lsr
        lsr
        lsr
        clc
        adc     #$FC
        sta     VDP_ADDR0+1
        lda     #$11                    ; A16, step +1
        sta     VDP_ADDR0+2
        lda     PICO_TMP+4
        sta     VDP_DATA0
        lda     PICO_TMP+5
        sta     VDP_DATA0
        lda     PICO_TMP
        sta     VDP_DATA0
        lda     PICO_TMP+1
        and     #3
        sta     VDP_DATA0
        lda     PICO_TMP+2
        sta     VDP_DATA0
        lda     PICO_TMP+3
        and     #3
        sta     VDP_DATA0
        lda     PICO_NAME
        sta     VDP_DATA0
        lda     PICO_NAME+1
        sta     VDP_DATA0
        rts

; SOUND voice, frequency, volume, wave [, adsr]
;   adsr: ATK_DEC * 256 + SUS_REL. Volume 0 releases the voice; otherwise
;   the envelope restarts.
PICO_SOUND:
        jsr     GETBYT
        cpx     #6
        bcc     :+
        jmp     IQERR
:       stx     PICO_TMP
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_TMP+1
        sty     PICO_TMP+2
        jsr     COMBYTE
        stx     PICO_TMP+3
        jsr     COMBYTE
        stx     PICO_TMP+4
        stz     PICO_TMP+7
        jsr     CHRGOT
        beq     @go
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_TMP+5
        sty     PICO_TMP+6
        inc     PICO_TMP+7
@go:    lda     PICO_TMP
        sta     APU_VOICE
        stz     APU_CTRL
        lda     PICO_TMP+1
        sta     APU_FREQ
        lda     PICO_TMP+2
        sta     APU_FREQ+1
        lda     PICO_TMP+3
        sta     APU_VOLUME
        lda     PICO_TMP+4
        sta     APU_WAVE
        lda     PICO_TMP+7
        beq     @gate
        lda     PICO_TMP+6
        sta     APU_ATK_DEC
        lda     PICO_TMP+5
        sta     APU_SUS_REL
@gate:  lda     PICO_TMP+3
        beq     @r
        lda     #1
        sta     APU_CTRL
@r:     rts

; Four signed coordinates into PICO_TMP+0..7, then ", colour" into X.
pico_coords4:
        jsr     pico_s16
        sta     PICO_TMP
        sty     PICO_TMP+1
        jsr     CHKCOM
        jsr     pico_s16
        sta     PICO_TMP+2
        sty     PICO_TMP+3
        jsr     CHKCOM
        jsr     pico_s16
        sta     PICO_TMP+4
        sty     PICO_TMP+5
        jsr     CHKCOM
        jsr     pico_s16
        sta     PICO_TMP+6
        sty     PICO_TMP+7
        jmp     COMBYTE

; LINE x1, y1, x2, y2, colour  (on the layer 0 bitmap, colours 0-15)
PICO_LINE:
        jsr     pico_coords4
        jsr     blit_bitmap
        stx     BLT_COLOUR
        ldx     #7
:       lda     PICO_TMP,x
        sta     BLT_X0,x
        dex
        bpl     :-
pico_line_go:
        lda     #BLT_LINE
        sta     BLT_OP
        lda     #1
        sta     BLT_CTRL
        rts

; BOX x1, y1, x2, y2, colour [, fill]
PICO_BOX:
        jsr     pico_coords4
        stx     PICO_NAME               ; colour
        stz     PICO_NAME+1
        jsr     CHRGOT
        beq     :+
        jsr     COMBYTE
        stx     PICO_NAME+1             ; fill
:       jsr     blit_bitmap
        lda     PICO_NAME
        sta     BLT_COLOUR
        lda     PICO_NAME+1
        bne     @fill
        ldx     #0                      ; top: (x1,y1)-(x2,y1)
        ldy     #2
        jsr     @from
        ldx     #4
        ldy     #2
        jsr     @to
        jsr     pico_line_go
        ldx     #4                      ; right: (x2,y1)-(x2,y2)
        ldy     #2
        jsr     @from
        ldx     #4
        ldy     #6
        jsr     @to
        jsr     pico_line_go
        ldx     #4                      ; bottom: (x2,y2)-(x1,y2)
        ldy     #6
        jsr     @from
        ldx     #0
        ldy     #6
        jsr     @to
        jsr     pico_line_go
        ldx     #0                      ; left: (x1,y2)-(x1,y1)
        ldy     #6
        jsr     @from
        ldx     #0
        ldy     #2
        jsr     @to
        jmp     pico_line_go

; X, Y = offsets of the x and y words in PICO_TMP
@from:  lda     PICO_TMP,x
        sta     BLT_X0
        lda     PICO_TMP+1,x
        sta     BLT_X0+1
        lda     PICO_TMP,y
        sta     BLT_Y0
        lda     PICO_TMP+1,y
        sta     BLT_Y0+1
        rts
@to:    lda     PICO_TMP,x
        sta     BLT_X1
        lda     PICO_TMP+1,x
        sta     BLT_X1+1
        lda     PICO_TMP,y
        sta     BLT_Y1
        lda     PICO_TMP+1,y
        sta     BLT_Y1+1
        rts

@fill:  ldx     #0                      ; order the corners
        jsr     @order
        ldx     #2
        jsr     @order
        lda     PICO_TMP                ; pixel-mode FILL, clipped to the screen
        sta     BLT_X0
        lda     PICO_TMP+1
        sta     BLT_X0+1
        lda     PICO_TMP+2
        sta     BLT_Y0
        lda     PICO_TMP+3
        sta     BLT_Y0+1
        sec
        lda     PICO_TMP+4
        sbc     PICO_TMP
        sta     BLT_WIDTH
        lda     PICO_TMP+5
        sbc     PICO_TMP+1
        sta     BLT_WIDTH+1
        inc     BLT_WIDTH
        bne     :+
        inc     BLT_WIDTH+1
:       sec
        lda     PICO_TMP+6
        sbc     PICO_TMP+2
        sta     BLT_HEIGHT
        lda     PICO_TMP+7
        sbc     PICO_TMP+3
        sta     BLT_HEIGHT+1
        inc     BLT_HEIGHT
        bne     :+
        inc     BLT_HEIGHT+1
:       lda     #<320
        sta     BLT_X2
        lda     #>320
        sta     BLT_X2+1
        lda     #240
        sta     BLT_Y2
        stz     BLT_Y2+1
        lda     #BLT_PIXEL
        sta     BLT_FORMAT
        lda     #BLT_FILL
        sta     BLT_OP
        lda     #1
        sta     BLT_CTRL
        rts

; Swaps the words at PICO_TMP+X and PICO_TMP+X+4 if the second is smaller.
@order: sec
        lda     PICO_TMP+4,x
        sbc     PICO_TMP,x
        lda     PICO_TMP+5,x
        sbc     PICO_TMP+1,x
        bvc     :+
        eor     #$80
:       bpl     @ok
        lda     PICO_TMP,x
        ldy     PICO_TMP+4,x
        sta     PICO_TMP+4,x
        tya
        sta     PICO_TMP,x
        lda     PICO_TMP+1,x
        ldy     PICO_TMP+5,x
        sta     PICO_TMP+5,x
        tya
        sta     PICO_TMP+1,x
@ok:    rts

; BLIT source, destination, width, height: copies a rectangle within VRAM
; in the bitmap's layout (4 bpp, 160 bytes per row).
PICO_BLIT:
        jsr     FRMNUM
        jsr     pico_17
        sta     PICO_TMP
        sty     PICO_TMP+1
        stx     PICO_TMP+2
        jsr     CHKCOM
        jsr     FRMNUM
        jsr     pico_17
        sta     PICO_TMP+3
        sty     PICO_TMP+4
        stx     PICO_TMP+5
        jsr     CHKCOM
        jsr     pico_u16
        sta     PICO_NAME
        sty     PICO_NAME+1
        jsr     CHKCOM
        jsr     pico_u16
        sta     BLT_HEIGHT
        sty     BLT_HEIGHT+1
        lda     PICO_NAME
        sta     BLT_WIDTH
        lda     PICO_NAME+1
        sta     BLT_WIDTH+1
        ldx     #2
:       lda     PICO_TMP,x
        sta     BLT_SRC,x
        lda     PICO_TMP+3,x
        sta     BLT_DST,x
        dex
        bpl     :-
        lda     #160
        sta     BLT_SRC_STRIDE
        sta     BLT_DST_STRIDE
        stz     BLT_SRC_STRIDE+1
        stz     BLT_DST_STRIDE+1
        stz     BLT_FORMAT
        lda     #BLT_COPY
        sta     BLT_OP
        lda     #1
        sta     BLT_CTRL
        rts

        .setcpu "6502"
