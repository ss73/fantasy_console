; pico_float.s - BASIC's numbers as IEEE float32, worked out by the MXU.
;
; Variables and array elements hold float32 values: 4 bytes, little-endian, as
; the MXU takes them. FAC and ARG keep Microsoft's unpacked format (exponent,
; 32-bit mantissa, sign), so everything that reads them (integers, PRINT, the
; comparisons, the console's commands) works as before, but what they hold is
; always a float32 value: every operator and function packs its operands into
; the MXU and unpacks the result, and FIN rounds each number it reads.
; Microsoft's own routines still do the decimal conversions (FIN and FOUT),
; with their longer mantissa; FOUT gives 7 digits.
;
; Microsoft's exponent byte is float32's plus 2: 0.1m x 2^(e-128) is
; 1.m x 2^(E-127). Values under 2^-126 become 0; an MXU result of 2^127 or
; more (or an infinite one) is ?OVERFLOW ERROR, as Microsoft's largest number
; was 2^127 too.
;
; Nothing else uses the MXU: the kernal and its interrupt handler leave it
; alone. A program that uses it itself (POKE) can only change FMT, which every
; operation here sets again.

FP_ARG = ARG - FAC                      ; X for ARG instead of FAC
.assert ARG - FAC = ARGSIGN - FACSIGN, error, "FAC and ARG must be laid out alike"

; ----------------------------------------------------------------------------
; The operators: FAC = ARG op FAC
; ----------------------------------------------------------------------------
FP_ADD:
        lda     #OP_ADD
        .byte   $2C                     ; (skips the next lda)
FP_SUB:
        lda     #OP_SUB
        .byte   $2C
FP_MUL:
        lda     #OP_MUL
        .byte   $2C
FP_DIV:
        lda     #OP_DIV
FP_OP2:
        pha
        lda     #<MXU_A
        ldy     #>MXU_A
        ldx     #FP_ARG
        jsr     FP_TO_YA                ; A = ARG
        lda     #<MXU_B
        ldy     #>MXU_B
        jsr     FP_FAC_TO_YA            ; B = FAC
        pla

; ----------------------------------------------------------------------------
; Runs MXU operation A on the operands loaded; the result goes to FAC, the
; MXU's errors become BASIC's
; ----------------------------------------------------------------------------
FP_GO:
        ldx     #FMT_FLOAT
        stx     MXU_FMT
        sta     MXU_OP
        lda     MXU_R                   ; (waits for the result)
        lda     MXU_STATUS
        lsr     a
        bcs     FP_DIV0
        lsr     a
        bcs     FP_OVF
        lsr     a
        bcs     FP_IQ
        lda     #<MXU_R
        ldy     #>MXU_R

; ----------------------------------------------------------------------------
; FAC = the float32 at (Y,A): variables (FP_LOAD_VAR) and MXU results
; ----------------------------------------------------------------------------
FP_LOAD_VAR:
FP_LOAD_YA:
        sta     INDEX
        sty     INDEX+1
        ldx     #0
        jmp     FP_UNPACK

FP_DIV0:
        ldx     #ERR_ZERODIV
        jmp     ERROR
FP_OVF:
        jmp     OVERFLOW
FP_IQ:
        jmp     IQERR

; ----------------------------------------------------------------------------
; "NEXT": the variable at (Y,A), which FORPNT points to as well, += FAC (the
; step); FAC = the new value (so NEXT needs no SETFOR)
; ----------------------------------------------------------------------------
FP_ADD_VAR:
        sta     INDEX
        sty     INDEX+1
        ldy     #3
:       lda     (INDEX),y
        sta     MXU_A,y
        dey
        bpl     :-
        lda     #<MXU_B
        ldy     #>MXU_B
        jsr     FP_FAC_TO_YA
        lda     #OP_ADD
        jsr     FP_GO
        ldy     #3
:       lda     MXU_R,y
        sta     (FORPNT),y
        dey
        bpl     :-
        rts

; ----------------------------------------------------------------------------
; The functions: FAC = f(FAC)
; ----------------------------------------------------------------------------
SQR:
        lda     #OP_SQRT                ; (a negative number: ?ILLEGAL QUANTITY)
        bne     FP_OP1
LOG:
        lda     #OP_LOG                 ; (0 or less: ?ILLEGAL QUANTITY)
        bne     FP_OP1
EXP:
        lda     #OP_EXP
        bne     FP_OP1
SIN:
        lda     #OP_SIN
        bne     FP_OP1
COS:
        lda     #OP_COS
FP_OP1:
        pha
        jsr     FP_FAC_TO_A
        pla
        jmp     FP_GO

TAN:                                    ; SIN(X) / COS(X)
        jsr     FP_FAC_TO_A
        lda     #FMT_FLOAT
        sta     MXU_FMT
        lda     #OP_COS
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_SIN
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     MXU_A,x
        dex
        bpl     :-
        lda     #OP_DIV
        jmp     FP_GO

ATN:                                    ; ATAN2(X, 1)
        jsr     FP_FAC_TO_A
        ldx     #3
:       lda     FP_ONE,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_ATAN2
        jmp     FP_GO

FP_ONE:
        .byte   $00,$00,$80,$3F         ; 1.0

; ----------------------------------------------------------------------------
; FAC = ARG ^ FAC. A whole power from -32768 to 32767 is worked out by
; multiplying (so 2^3 is exactly 8, and a negative number can be raised to
; it); any other is EXP(LOG(ARG) * FAC), which needs ARG > 0.
; ----------------------------------------------------------------------------
FP_POWER:
        lda     FAC
        bne     :+
        lda     #<CON_ONE               ; X^0 = 1
        ldy     #>CON_ONE
        jmp     LOAD_FAC_FROM_YA
:       lda     ARG
        bne     :+
        jmp     ZERO_FAC                ; 0^Y = 0
:       lda     #<MXU_B
        ldy     #>MXU_B
        ldx     #FP_ARG
        jsr     FP_TO_YA                ; B = the number
        jsr     FP_FAC_TO_A             ; A = the power
        lda     #FMT_FLOAT
        sta     MXU_FMT
        lda     #OP_FLOOR
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x                 ; a whole number?
        cmp     MXU_A,x
        bne     @real
        dex
        bpl     :-
        lda     #OP_TOINT
        sta     MXU_OP
        lda     MXU_R+2                 ; from -32768 to 32767?
        cmp     MXU_R+3
        bne     @real
        eor     MXU_R+1
        bmi     @real
        lda     MXU_R+2
        beq     @int
        cmp     #$FF
        beq     @int
@real:  lda     MXU_B+3
        bpl     :+
        jmp     IQERR                   ; a negative number needs a whole power
:       ldx     #3
:       lda     MXU_A,x                 ; (the power, kept)
        sta     FAC,x
        lda     MXU_B,x
        sta     MXU_A,x
        dex
        bpl     :-
        lda     #OP_LOG
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     MXU_A,x
        lda     FAC,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_MUL
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     MXU_A,x
        dex
        bpl     :-
        lda     #OP_EXP
        jmp     FP_GO

; The number, b, goes to FAC..FAC+3 and the result so far, r, to ARG..ARG+3,
; both as float32; the power's size to ARG+4 and ARGSIGN, its sign to FAC+4.
@int:   lda     MXU_R
        sta     ARG+4
        lda     MXU_R+1
        sta     ARGSIGN
        sta     FAC+4
        bpl     :+
        sec
        lda     #0
        sbc     ARG+4
        sta     ARG+4
        lda     #0
        sbc     ARGSIGN
        sta     ARGSIGN
:       ldx     #3
:       lda     MXU_B,x
        sta     FAC,x
        lda     FP_ONE,x
        sta     ARG,x
        dex
        bpl     :-
@bit:   lsr     ARGSIGN                 ; each bit of the power, lowest first
        ror     ARG+4
        bcc     @square
        ldx     #3                      ; r = r * b
:       lda     ARG,x
        sta     MXU_A,x
        lda     FAC,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_MUL
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     ARG,x
        dex
        bpl     :-
@square:
        lda     ARG+4
        ora     ARGSIGN
        beq     @done
        ldx     #3                      ; b = b * b
:       lda     FAC,x
        sta     MXU_A,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_MUL
        sta     MXU_OP
        ldx     #3
:       lda     MXU_R,x
        sta     FAC,x
        dex
        bpl     :-
        jmp     @bit
@done:  bit     FAC+4
        bmi     @recip
        lda     #<ARG                   ; (too large: infinite, so ?OVERFLOW ERROR)
        ldy     #>ARG
        jmp     FP_LOAD_YA
@recip: ldx     #3                      ; a negative power: 1 / r
:       lda     FP_ONE,x
        sta     MXU_A,x
        lda     ARG,x
        sta     MXU_B,x
        dex
        bpl     :-
        lda     #OP_DIV
        jmp     FP_GO
; ----------------------------------------------------------------------------
; "RND": X > 0 gives the next number, X = 0 the last one again, X < 0 starts
; the sequence again from X. A 32-bit xorshift on RNDSEED (Marsaglia's 13,
; 17, 5); its top 24 bits are the number, 0 <= RND < 1.
; ----------------------------------------------------------------------------
RND:
        jsr     SIGN
        beq     @last
        bpl     @next
        lda     #<RNDSEED               ; the seed is X's float32 bits
        ldy     #>RNDSEED
        jsr     FP_FAC_TO_YA
        lda     RNDSEED
        ora     RNDSEED+1
        ora     RNDSEED+2
        ora     RNDSEED+3
        bne     @next
        inc     RNDSEED                 ; (never all zeros)
@next:  jsr     @shl5                   ; x ^= x << 13
        lda     RNDSEED+1
        eor     FAC+1
        sta     RNDSEED+1
        lda     RNDSEED+2
        eor     FAC+2
        sta     RNDSEED+2
        lda     RNDSEED+3
        eor     FAC+3
        sta     RNDSEED+3
        lsr     a                       ; x ^= x >> 17
        sta     FAC+2
        lda     RNDSEED+2
        ror     a
        eor     RNDSEED
        sta     RNDSEED
        lda     FAC+2
        eor     RNDSEED+1
        sta     RNDSEED+1
        jsr     @shl5                   ; x ^= x << 5
        ldx     #3
:       lda     RNDSEED,x
        eor     FAC+1,x
        sta     RNDSEED,x
        dex
        bpl     :-
@last:  lda     RNDSEED+3
        sta     FAC+1
        lda     RNDSEED+2
        sta     FAC+2
        lda     RNDSEED+1
        sta     FAC+3
        lda     #0
        sta     FAC+4
        sta     FACSIGN
        sta     FACEXTENSION
        lda     #$80
        sta     FAC
        jmp     NORMALIZE_FAC2
@shl5:  ldx     #3                      ; FAC+1..FAC+4 = RNDSEED << 5
:       lda     RNDSEED,x
        sta     FAC+1,x
        dex
        bpl     :-
        ldx     #5
:       asl     FAC+1
        rol     FAC+2
        rol     FAC+3
        rol     FAC+4
        dex
        bne     :-
        rts

; ----------------------------------------------------------------------------
; Packing and unpacking
; ----------------------------------------------------------------------------

; Stores FAC as a float32 at (Y,X), rounded; returns Y = 0
FP_STORE:
        stx     INDEX
        sty     INDEX+1
        ldx     #0
        beq     FP_PACK

; FAC as a float32 into MXU A
FP_FAC_TO_A:
        lda     #<MXU_A
        ldy     #>MXU_A

; FAC (X = 0) or ARG (X = FP_ARG) as a float32 at (Y,A), rounded
FP_FAC_TO_YA:
        ldx     #0
FP_TO_YA:
        sta     INDEX
        sty     INDEX+1

; FAC or ARG (X) as a float32 at (INDEX), rounded; returns Y = 0
FP_PACK:
        lda     FAC,x
        cmp     #3
        bcc     @round                  ; 0, or too small for a float32
        ldy     FAC+4,x
        bne     @round                  ; more than 24 bits
        cpx     #0
        bne     @pack
        sty     FACEXTENSION            ; (can't round anything up)
@pack:  sbc     #2                      ; float32's exponent (C = 1)
        lsr     a                       ; C = its lowest bit
        sta     TEMP2                   ; (only the series code used it)
        lda     FAC+1,x
        and     #$7F
        bcc     :+
        ora     #$80
:       ldy     #2
        sta     (INDEX),y
        lda     FACSIGN,x
        and     #$80
        ora     TEMP2
        iny
        sta     (INDEX),y
        ldy     #1
        lda     FAC+2,x
        sta     (INDEX),y
        dey
        lda     FAC+3,x
        sta     (INDEX),y
        rts
@round: jsr     FP_ROUNDX
        lda     FAC,x
        sec
        bne     @pack
        ldy     #3
:       sta     (INDEX),y
        dey
        bpl     :-
        iny
        rts

; Rounds FAC to float32: what FIN reads becomes the value a variable would hold
FP_ROUND:
        ldx     #0

; Rounds FAC or ARG (X) to a 24-bit mantissa, to the nearest (ties to even);
; under 2^-126 it becomes 0
FP_ROUNDX:
        lda     FAC,x                   ; (the usual case first: a float32
        cmp     #3                      ; value already, whatever FACEXTENSION
        bcc     @slow                   ; holds)
        lda     FAC+4,x
        bne     @slow
        cpx     #0
        bne     @done
        sta     FACEXTENSION
        rts
@slow:  lda     FAC,x
        beq     @done
        lda     FAC+4,x
        bpl     @clear                  ; under a half
        asl     a
        bne     @up                     ; over a half
        cpx     #0
        bne     @tie
        lda     FACEXTENSION
        bne     @up
@tie:   lda     FAC+3,x
        lsr     a
        bcc     @clear
@up:    inc     FAC+3,x
        bne     @clear
        inc     FAC+2,x
        bne     @clear
        inc     FAC+1,x
        bne     @clear
        lda     #$80
        sta     FAC+1,x
        inc     FAC,x
        bne     @clear
        jmp     OVERFLOW
@clear: lda     FAC,x
        cmp     #3
        lda     #0
        bcs     :+
        sta     FAC,x
        sta     FACSIGN,x
:       sta     FAC+4,x
        cpx     #0
        bne     @done
        sta     FACEXTENSION
@done:  rts

; FAC or ARG (X) = the float32 at (INDEX); returns with A = the exponent byte
FP_UNPACK:
        ldy     #2
        lda     (INDEX),y
        cmp     #$80                    ; C = the exponent's lowest bit
        ora     #$80
        sta     FAC+1,x
        iny
        lda     (INDEX),y
        sta     FACSIGN,x               ; (bit 7 is the sign; Microsoft keeps
        rol     a                       ; other bits there too) float32's exponent
        beq     @zero                   ; (0, or too small to matter)
        cmp     #$FF
        beq     @ovf                    ; infinite, or not a number
        adc     #2                      ; (C = 0)
        bcs     @ovf
        sta     FAC,x
        ldy     #1
        lda     (INDEX),y
        sta     FAC+2,x
        dey
        lda     (INDEX),y
        sta     FAC+3,x
        tya
        sta     FAC+4,x
        cpx     #0
        bne     :+
        sta     FACEXTENSION
:       lda     FAC,x
        rts
@zero:  sta     FAC,x
        sta     FACSIGN,x
        rts
@ovf:   jmp     OVERFLOW
