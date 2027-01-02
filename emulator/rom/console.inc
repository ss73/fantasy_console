; console.inc - register names for the Pico retro console (ca65)
; Matches the register map in SPEC.md.

; ---- memory map ---------------------------------------------------------
RAM_BANK        = $0000         ; RAM bank at $A000
ROM_BANK        = $0001         ; ROM bank at $C000
BANK_WINDOW     = $A000
ROM_WINDOW      = $C000

; ---- kernal RAM ($0200-$03FF) -------------------------------------------
BOOT_MODE       = $0204         ; set by firmware: 0 none, 1 cart, 2 program
BOOT_ADDR       = $0205         ; 2 bytes, program entry
PAD1            = $0208         ; 2 bytes, kernal PADREAD result
PAD2            = $020A
PAD1_NEW        = $020C         ; buttons that went down since the last PADREAD
PAD2_NEW        = $020E
CURSOR_X        = $0210
CURSOR_Y        = $0211
TEXT_COLOUR     = $0212
TEXT_WIDTH      = $0219         ; 40 or 80 (K_TEXTMODE)
IRQ_VEC         = $0300         ; RAM vectors: IRQ (and BRK), BRK, NMI
BRK_VEC         = $0302
NMI_VEC         = $0304
KCALL_VEC       = $033E         ; target for KCALL
KCALL           = $0340         ; call a kernal routine from a cart bank

; ---- kernal jump table (bank 0) -------------------------------------------
K_CHROUT        = $FF00         ; A = character
K_CLS           = $FF03
K_PADREAD       = $FF06         ; fills PAD1/PAD2 and PAD1_NEW/PAD2_NEW
K_SETCOLOUR     = $FF09         ; A = text colour 0-15
K_PLOT          = $FF0C         ; X = column, Y = row
K_GETKEY        = $FF0F         ; A = ASCII of the next key press, 0 if none
K_PRINT         = $FF12         ; A/X = address of a zero-terminated string
K_MUSIC_PLAY    = $FF15         ; A = song (from the cart's MUS chunk)
K_MUSIC_STOP    = $FF18
K_SFX_PLAY      = $FF1B         ; A = song whose channel 0 is the effect
K_PCM_PLAY      = $FF1E         ; A = sample (PCM chunk), X = voice 4 or 5
K_MUSIC_TICK    = $FF21         ; once per frame, only with your own IRQ handler
K_PCM_STOP      = $FF24         ; X = voice 4 or 5
K_MONITOR       = $FF27         ; machine-code monitor; returns when you type X
K_CURSOR        = $FF30         ; A = character drawn at the cursor, no move
K_TEXTMODE      = $FF33         ; A = 40 or 80 columns: sets up the text layer and clears it

; ---- system $9F00 -----------------------------------------------------------
IRQ_STATUS      = $9F00
IRQ_ENABLE      = $9F01
TIMER0          = $9F02
TIMER1          = $9F04
TIMER_CTRL      = $9F06
FRAME           = $9F07
CYCLES          = $9F08
MACHINE_ID      = $9F0C
RNG             = $9F0D
SYS_CTRL        = $9F0E
DEBUG_OUT       = $9F0F

IRQ_VSYNC       = $01
IRQ_LINE        = $02
IRQ_SPRCOL      = $04
IRQ_BLIT        = $08
IRQ_TIMER       = $10
IRQ_IO          = $20
IRQ_APU         = $40
IRQ_MXU         = $80

; ---- input $9F10 --------------------------------------------------------------
JOY_CTRL        = $9F10
JOY1_SERIAL     = $9F11
JOY2_SERIAL     = $9F12
JOY1_AUTO       = $9F14
JOY2_AUTO       = $9F16

BTN_B           = $0001
BTN_Y           = $0002
BTN_SELECT      = $0004
BTN_START       = $0008
BTN_UP          = $0010
BTN_DOWN        = $0020
BTN_LEFT        = $0040
BTN_RIGHT       = $0080
BTN_A           = $0100
BTN_X           = $0200
BTN_L           = $0400
BTN_R           = $0800

; ---- storage mailbox $9F18 -------------------------------------------------------
ST_CMD          = $9F18
ST_STATUS       = $9F19
ST_ADDR         = $9F1A
ST_LEN          = $9F1C
ST_BANK         = $9F1E
ST_HANDLE       = $9F1F
ST_OPEN         = 1
ST_READ         = 2
ST_WRITE        = 3
ST_CLOSE        = 4
ST_SEEK         = 5
ST_LOAD_VRAM    = 6

; ---- VDP $9F20 ----------------------------------------------------------------------
VDP_ADDR0       = $9F20         ; 3 bytes; byte 2: bit 0 A16, bit 3 decrement, bits 4-7 step
VDP_DATA0       = $9F23
VDP_ADDR1       = $9F24
VDP_DATA1       = $9F27
DC_CTRL         = $9F28
BORDER          = $9F29
LINE_CMP        = $9F2A
SCANLINE        = $9F2C
DLIST_BASE      = $9F2E
L0_SCROLL_X     = $9F30
L0_SCROLL_Y     = $9F32
L0_CONFIG       = $9F34
L0_MAP_BASE     = $9F35
L0_TILE_BASE    = $9F36
L0_PAL_OFS      = $9F37
L1_SCROLL_X     = $9F38
L1_SCROLL_Y     = $9F3A
L1_CONFIG       = $9F3C
L1_MAP_BASE     = $9F3D
L1_TILE_BASE    = $9F3E
L1_PAL_OFS      = $9F3F

STEP_1          = $10           ; for VDP_ADDR0+2: step index 1 = +1
STEP_2          = $20
STEP_320        = $A0

DC_ON           = $01
DC_L0           = $02
DC_L1           = $04
DC_SPRITES      = $08
DC_DLIST        = $10
DC_SPR_IN_USE   = $20         ; x n: only the first 16 x n sprite entries (0 = all 128)

VRAM_FONT       = $1F000
VRAM_DLIST      = $1F800
VRAM_PALETTE    = $1FA00
VRAM_SPRITES    = $1FC00
VRAM_TEXTMAP    = $1E000
VRAM_TEXTMAP80  = $1D000         ; 128 x 32 cells for 80 columns ($1D000-$1EFFF)

; ---- blitter $9F40 ----------------------------------------------------------------------
BLT_SRC         = $9F40
BLT_DST         = $9F43
BLT_WIDTH       = $9F46
BLT_HEIGHT      = $9F48
BLT_SRC_STRIDE  = $9F4A
BLT_DST_STRIDE  = $9F4C
BLT_COLOUR      = $9F4E
BLT_KEY         = $9F4F
BLT_FORMAT      = $9F50
BLT_OP          = $9F51
BLT_CTRL        = $9F52
BLT_STATUS      = $9F53
BLT_X0          = $9F54
BLT_Y0          = $9F56
BLT_X1          = $9F58
BLT_Y1          = $9F5A
BLT_X2          = $9F5C
BLT_Y2          = $9F5E

BLT_COPY        = 0
BLT_FILL        = 1
BLT_KEYOP       = 2
BLT_DMA         = 3
BLT_LINE        = 4
BLT_TRI         = 5
BLT_8BPP        = $01
BLT_FLIPX       = $02
BLT_FLIPY       = $04
BLT_PIXEL       = $08

; ---- APU $9F60 -----------------------------------------------------------------------------
APU_VOICE       = $9F60
APU_FREQ        = $9F61
APU_VOLUME      = $9F63
APU_PAN         = $9F64
APU_WAVE        = $9F65
APU_ATK_DEC     = $9F66
APU_SUS_REL     = $9F67
APU_CTRL        = $9F68
APU_PCM_RATE    = $9F69
APU_PCM_DATA    = $9F6A
APU_PCM_CTRL    = $9F6B
APU_MASTER      = $9F6C

WAVE_PULSE      = 0
WAVE_TRIANGLE   = 1
WAVE_SAW        = 2
WAVE_NOISE      = 3

; ---- MXU $9F80 ---------------------------------------------------------------------------------
MXU_A           = $9F80
MXU_B           = $9F84
MXU_R           = $9F88
MXU_OP          = $9F8C
MXU_FMT         = $9F8D
MXU_STATUS      = $9F8E
MXU_MSEL        = $9F8F
MXU_MDST        = $9F90
MXU_MPORT       = $9F91
MXU_VSRC        = $9F92
MXU_VDST        = $9F95
MXU_VCOUNT      = $9F98
MXU_VMODE       = $9F9A
MXU_VCTRL       = $9F9B
MXU_C           = $9F9C

FMT_INT16       = 0
FMT_INT32       = 1
FMT_FIX16       = 2
FMT_FLOAT       = 3

OP_MUL          = $01
OP_DIV          = $02
OP_MOD          = $03
OP_ADD          = $04
OP_SUB          = $05
OP_NEG          = $06
OP_ABS          = $07
OP_CMP          = $08
OP_SQRT         = $09
OP_RSQRT        = $0A
OP_SIN          = $0B
OP_COS          = $0C
OP_ATAN2        = $0D
OP_LOG          = $0E
OP_EXP          = $0F
OP_FLOOR        = $10
OP_TOINT        = $11
OP_TOFIX        = $12
OP_TOFLT        = $13
OP_MIDENT       = $20
OP_MTRANSLATE   = $21
OP_MSCALE       = $22
OP_MROTX        = $23
OP_MROTY        = $24
OP_MROTZ        = $25
OP_MMUL         = $26
OP_MTRANSPOSE   = $27
OP_MINVERT      = $28
OP_MPERSP       = $29

; ---- keyboard and mouse $9FA0 -------------------------------------------------------------------
KBD_CODE        = $9FA0
KBD_FLAGS       = $9FA1
KBD_STATUS      = $9FA2
KBD_LEDS        = $9FA3
MOUSE_CTRL      = $9FA4
MOUSE_BTN       = $9FA5
MOUSE_DX        = $9FA6
MOUSE_DY        = $9FA8
MOUSE_WHEEL     = $9FAA
MOUSE_X         = $9FAC
MOUSE_Y         = $9FAE

; ---- modem $9FB0 ----------------------------------------------------------------------------------
MDM_DATA        = $9FB0
MDM_STATUS      = $9FB1
MDM_CTRL        = $9FB2
MDM_RXCOUNT     = $9FB3

; ---- helpers ----------------------------------------------------------------------------------------
; Set VRAM port 0 to a 17-bit address with a step index (0-15).
.macro VADDR0 addr, step
        lda #<(addr)
        sta VDP_ADDR0
        lda #>(addr)
        sta VDP_ADDR0+1
        lda #(((addr) >> 16) & 1) | ((step) << 4)
        sta VDP_ADDR0+2
.endmacro

; Call a kernal routine from code running in a cart ROM bank.
.macro KERNAL routine
        pha
        lda #<(routine)
        sta KCALL_VEC
        lda #>(routine)
        sta KCALL_VEC+1
        pla
        jsr KCALL
.endmacro
