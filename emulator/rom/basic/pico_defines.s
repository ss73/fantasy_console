; pico_defines.s - msbasic configuration for the Pico retro console.
;
; Microsoft BASIC 2C-level (the same base as msbasic's W65C816SXB build):
; full error messages, GET, and float32 numbers on the MXU (pico_float.s).
; Lives in ROM bank 2 at $C000.

        .include "console.inc"

CONFIG_2C := 1
CONFIG_NO_CR := 1               ; the kernal's text console wraps lines itself
CONFIG_SCRTCH_ORDER := 2
CONFIG_FP32 := 1                ; variables are float32, the maths runs on the MXU

; Zero page: $00/$01 are the bank registers, so the usual layout moves up
; by two. $F0-$F1 hold the keyword-table pointer (see program.s, L248C);
; $FE-$FF are borrowed by the kernal's K_PRINT.
ZP_START1 := $02
ZP_START2 := $0F                ; input buffer at $15-$64: 79 characters and the end
ZP_START3 := $65
ZP_START4 := $70
USR       := $000C
PICO_TOKP := $00F0

; Constants
STACK_TOP       := $FA
SPACE_FOR_GOSUB := $3E
WIDTH           := 40
WIDTH2          := 28             ; the last comma zone's start (zones are 14 wide)

; Memory: program text from $0401 ($0400 holds a 0), strings grow down from
; $9E00. $9E00-$9EFF is the file I/O buffer.
RAMSTART2       := $0400
BASIC_MEMTOP    := $9E00
PICO_IOBUF      := $9E00

; Kernal RAM given to BASIC ($0238-$027F; $0220-$0230 holds the boot trampolines).
PICO_KEYQ       := $0238        ; 8-key type-ahead queue
PICO_KEYHEAD    := $0240
PICO_KEYCOUNT   := $0241
PICO_FLAGS      := $0242        ; bit 7 output to file, 6 input from file,
                                ; 5 run when loaded, 4 load finished
PICO_HANDLE     := $0243        ; file handle for redirected I/O
PICO_BUFPOS     := $0244
PICO_BUFLEN     := $0245
PICO_QUOTE      := $0246        ; line editor: inside quotes
PICO_SEC        := $0247        ; LOAD secondary address
PICO_TMP        := $0248        ; 8 bytes of scratch
PICO_NAME       := $0250        ; 32-byte file name, zero-terminated
PICO_NAME_MAX   = 31
