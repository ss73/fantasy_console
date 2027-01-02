; pico_tokens.s - keyword table for the Pico retro console.
;
; Statements keep Commodore's token numbers where both have the keyword
; (DATA = $83, PRINT = $99, SYS = $9E, NEW = $A2), so the usual machine-code
; stub "10 SYS 1037" tokenizes as on a C64. Slots Commodore used for its
; file I/O carry console statements instead. A keyword must come before any
; longer keyword it is a prefix of (CARTS before CART).

		init_token_tables

		keyword_rts "END", END                  ; $80
		keyword_rts "FOR", FOR
		keyword_rts "NEXT", NEXT
		keyword_rts "DATA", DATA                ; $83, also hard-coded in the tokenizer
		keyword_rts "VPOKE", PICO_VPOKE
		keyword_rts "INPUT", INPUT
		keyword_rts "DIM", DIM
		keyword_rts "READ", READ
		keyword_rts "LET", LET
		keyword_rts "GOTO", GOTO, TOKEN_GOTO
		keyword_rts "RUN", RUN
		keyword_rts "IF", IF
		keyword_rts "RESTORE", RESTORE
		keyword_rts "GOSUB", GOSUB, TOKEN_GOSUB
		keyword_rts "RETURN", POP
		keyword_rts "REM", REM, TOKEN_REM
		keyword_rts "STOP", STOP                ; $90
		keyword_rts "ON", ON
		keyword_rts "WAIT", WAIT
		keyword_rts "LOAD", LOAD
		keyword_rts "SAVE", SAVE
		keyword_rts "BANK", PICO_BANK
		keyword_rts "DEF", DEF
		keyword_rts "POKE", POKE
		keyword_rts "SPRITE", PICO_SPRITE
		keyword_rts "PRINT", PRINT, TOKEN_PRINT ; $99
		keyword_rts "CONT", CONT
		keyword_rts "LIST", LIST
		keyword_rts "CLR", CLEAR
		keyword_rts "SOUND", PICO_SOUND
		keyword_rts "SYS", PICO_SYS, TOKEN_SYS  ; $9E
		keyword_rts "DIR", PICO_DIR
		keyword_rts "BSAVE", PICO_BSAVE         ; $A0
		keyword_rts "GET", GET
		keyword_rts "NEW", NEW                  ; $A2
		keyword_rts "LINE", PICO_LINE
		keyword_rts "BOX", PICO_BOX
		keyword_rts "BLIT", PICO_BLIT
		keyword_rts "VLOAD", PICO_VLOAD
		keyword_rts "CARTS", PICO_CARTS
		keyword_rts "CART", PICO_CART
		keyword_rts "MON", PICO_MON
		keyword_rts "WIDTH", PICO_WIDTH

		count_tokens

		keyword	"TAB(", TOKEN_TAB
		keyword	"TO", TOKEN_TO
		keyword	"FN", TOKEN_FN
		keyword	"SPC(", TOKEN_SPC
		keyword	"THEN", TOKEN_THEN
		keyword	"NOT", TOKEN_NOT
		keyword	"STEP", TOKEN_STEP
		keyword	"+", TOKEN_PLUS
		keyword	"-", TOKEN_MINUS
		keyword	"*"
		keyword	"/"
		keyword	"^"
		keyword	"AND"
		keyword	"OR"
		keyword	">", TOKEN_GREATER
		keyword	"=", TOKEN_EQUAL
		keyword	"<"

        .segment "VECTORS"
UNFNC:
		keyword_addr "SGN", SGN, TOKEN_SGN
		keyword_addr "INT", INT
		keyword_addr "ABS", ABS
		keyword_addr "USR", USR, TOKEN_USR
		keyword_addr "FRE", FRE
		keyword_addr "POS", POS
		keyword_addr "SQR", SQR
		keyword_addr "RND", RND
		keyword_addr "LOG", LOG
		keyword_addr "EXP", EXP
UNFNC_COS:
		keyword_addr "COS", COS
UNFNC_SIN:
		keyword_addr "SIN", SIN
UNFNC_TAN:
		keyword_addr "TAN", TAN
UNFNC_ATN:
		keyword_addr "ATN", ATN
		keyword_addr "PEEK", PEEK
		keyword_addr "LEN", LEN
		keyword_addr "STR$", STR
		keyword_addr "VAL", VAL
		keyword_addr "ASC", ASC
		keyword_addr "CHR$", CHRSTR
		; one-argument functions must come before LEFT$ (see UNARY in eval.s)
		keyword_addr "VPEEK", PICO_VPEEK
		keyword_addr "JOY", PICO_JOY
		keyword_addr "LEFT$", LEFTSTR, TOKEN_LEFTSTR
		keyword_addr "RIGHT$", RIGHTSTR
		keyword_addr "MID$", MIDSTR
		keyword	"GO", TOKEN_GO
