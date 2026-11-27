/* WDC 65C02 interpreter. See cpu65c02.h. */
#include "cpu65c02.h"

#define RD(a)     c->read(c->ctx, (uint16_t)(a))
#define WR(a, v)  c->write(c->ctx, (uint16_t)(a), (uint8_t)(v))

static inline uint8_t fetch(cpu65c02 *c) { return RD(c->pc++); }

static inline uint16_t fetch16(cpu65c02 *c)
{
    uint16_t lo = fetch(c);
    return (uint16_t)(lo | (fetch(c) << 8));
}

/* Pointers in zero page wrap within zero page. */
static inline uint16_t zpword(cpu65c02 *c, uint8_t zp)
{
    return (uint16_t)(RD(zp) | (RD((uint8_t)(zp + 1)) << 8));
}

static inline uint16_t read16(cpu65c02 *c, uint16_t a)
{
    return (uint16_t)(RD(a) | (RD((uint16_t)(a + 1)) << 8));
}

static inline void push(cpu65c02 *c, uint8_t v) { WR(0x100 | c->s, v); c->s--; }
static inline uint8_t pull(cpu65c02 *c) { c->s++; return RD(0x100 | c->s); }

static inline void setnz(cpu65c02 *c, uint8_t v)
{
    c->p = (uint8_t)((c->p & ~(FLAG_N | FLAG_Z)) | (v & FLAG_N) | (v ? 0 : FLAG_Z));
}

static inline void setflag(cpu65c02 *c, uint8_t f, int on)
{
    if (on) c->p |= f; else c->p &= (uint8_t)~f;
}

/* ---- addressing modes ---------------------------------------------------
 * Indexed modes report a page crossing through *pc so read instructions can
 * add the extra cycle. */
static inline uint16_t am_zp(cpu65c02 *c)  { return fetch(c); }
static inline uint16_t am_zpx(cpu65c02 *c) { return (uint8_t)(fetch(c) + c->x); }
static inline uint16_t am_zpy(cpu65c02 *c) { return (uint8_t)(fetch(c) + c->y); }
static inline uint16_t am_abs(cpu65c02 *c) { return fetch16(c); }
static inline uint16_t am_izx(cpu65c02 *c) { return zpword(c, (uint8_t)(fetch(c) + c->x)); }
static inline uint16_t am_izp(cpu65c02 *c) { return zpword(c, fetch(c)); }

static inline uint16_t am_absi(cpu65c02 *c, uint8_t idx, int *pc)
{
    uint16_t base = fetch16(c);
    uint16_t ea = (uint16_t)(base + idx);
    *pc = ((base ^ ea) & 0xFF00) != 0;
    return ea;
}

static inline uint16_t am_izy(cpu65c02 *c, int *pc)
{
    uint16_t base = zpword(c, fetch(c));
    uint16_t ea = (uint16_t)(base + c->y);
    *pc = ((base ^ ea) & 0xFF00) != 0;
    return ea;
}

/* ---- ALU ---------------------------------------------------------------- */
static int op_adc(cpu65c02 *c, uint8_t v)
{
    unsigned a = c->a, carry = c->p & FLAG_C;
    if (c->p & FLAG_D) {
        /* 65C02 decimal add (Bruce Clark, "Decimal Mode", appendix A):
         * N and Z reflect the BCD result, V follows the 6502 rule. */
        int lo = (int)(a & 0x0F) + (int)(v & 0x0F) + (int)carry;
        if (lo >= 0x0A) lo = ((lo + 0x06) & 0x0F) + 0x10;
        int r = (int)(a & 0xF0) + (int)(v & 0xF0) + lo;
        int s = (int)(int8_t)(a & 0xF0) + (int)(int8_t)(v & 0xF0) + lo;
        setflag(c, FLAG_V, s < -128 || s > 127);
        if (r >= 0xA0) r += 0x60;
        setflag(c, FLAG_C, r >= 0x100);
        c->a = (uint8_t)r;
        setnz(c, c->a);
        return 1;   /* extra cycle in decimal mode */
    }
    unsigned r = a + v + carry;
    setflag(c, FLAG_V, (~(a ^ v) & (a ^ r) & 0x80) != 0);
    setflag(c, FLAG_C, r > 0xFF);
    c->a = (uint8_t)r;
    setnz(c, c->a);
    return 0;
}

static int op_sbc(cpu65c02 *c, uint8_t v)
{
    unsigned a = c->a, carry = c->p & FLAG_C;
    unsigned r = a - v - (1 - carry);           /* binary result: C and V */
    setflag(c, FLAG_V, ((a ^ v) & (a ^ r) & 0x80) != 0);
    setflag(c, FLAG_C, r < 0x100);
    if (c->p & FLAG_D) {
        int lo = (int)(a & 0x0F) - (int)(v & 0x0F) + (int)carry - 1;
        int d = (int)a - (int)v + (int)carry - 1;
        if (d < 0) d -= 0x60;
        if (lo < 0) d -= 0x06;
        c->a = (uint8_t)d;
        setnz(c, c->a);
        return 1;
    }
    c->a = (uint8_t)r;
    setnz(c, c->a);
    return 0;
}

static inline void op_cmp(cpu65c02 *c, uint8_t reg, uint8_t v)
{
    unsigned r = (unsigned)reg - v;
    setflag(c, FLAG_C, reg >= v);
    setnz(c, (uint8_t)r);
}

static inline void op_bit(cpu65c02 *c, uint8_t v)
{
    setflag(c, FLAG_Z, (c->a & v) == 0);
    c->p = (uint8_t)((c->p & 0x3F) | (v & 0xC0));
}

static inline uint8_t op_asl(cpu65c02 *c, uint8_t v)
{ setflag(c, FLAG_C, v & 0x80); v = (uint8_t)(v << 1); setnz(c, v); return v; }
static inline uint8_t op_lsr(cpu65c02 *c, uint8_t v)
{ setflag(c, FLAG_C, v & 1); v >>= 1; setnz(c, v); return v; }
static inline uint8_t op_rol(cpu65c02 *c, uint8_t v)
{ uint8_t r = (uint8_t)((v << 1) | (c->p & FLAG_C)); setflag(c, FLAG_C, v & 0x80); setnz(c, r); return r; }
static inline uint8_t op_ror(cpu65c02 *c, uint8_t v)
{ uint8_t r = (uint8_t)((v >> 1) | ((c->p & FLAG_C) << 7)); setflag(c, FLAG_C, v & 1); setnz(c, r); return r; }
static inline uint8_t op_inc(cpu65c02 *c, uint8_t v) { v++; setnz(c, v); return v; }
static inline uint8_t op_dec(cpu65c02 *c, uint8_t v) { v--; setnz(c, v); return v; }

static int branch(cpu65c02 *c, int cond)
{
    int8_t off = (int8_t)fetch(c);
    if (!cond) return 2;
    uint16_t old = c->pc;
    c->pc = (uint16_t)(c->pc + off);
    return ((old ^ c->pc) & 0xFF00) ? 4 : 3;
}

static void interrupt(cpu65c02 *c, uint16_t vector, int brk)
{
    push(c, (uint8_t)(c->pc >> 8));
    push(c, (uint8_t)c->pc);
    push(c, (uint8_t)(c->p | FLAG_U | (brk ? FLAG_B : 0)));
    c->p = (uint8_t)((c->p | FLAG_I) & ~FLAG_D);
    c->pc = read16(c, vector);
}

void cpu_init(cpu65c02 *c, cpu_read_fn read, cpu_write_fn write, void *ctx)
{
    c->read = read;
    c->write = write;
    c->ctx = ctx;
    c->a = c->x = c->y = 0;
    c->s = 0xFD;
    c->p = FLAG_U | FLAG_I;
    c->irq_line = false;
    c->nmi_pending = false;
    c->waiting = c->stopped = false;
    c->pc = 0;
}

void cpu_reset(cpu65c02 *c)
{
    c->s = 0xFD;
    c->p = (uint8_t)((c->p | FLAG_U | FLAG_I) & ~(FLAG_D | FLAG_B));
    c->waiting = c->stopped = false;
    c->nmi_pending = false;
    c->pc = read16(c, 0xFFFC);
}

void cpu_nmi(cpu65c02 *c) { c->nmi_pending = true; }

/* Read-modify-write helpers on a memory operand. */
#define RMW(addr, fn) do { uint16_t ea_ = (addr); WR(ea_, fn(c, RD(ea_))); } while (0)

int cpu_step(cpu65c02 *c)
{
    int pc_cross = 0;
    uint16_t ea;

    if (c->stopped) return 1;

    if (c->nmi_pending) {
        c->nmi_pending = false;
        c->waiting = false;
        interrupt(c, 0xFFFA, 0);
        return 7;
    }
    if (c->irq_line) {
        if (c->waiting) c->waiting = false;   /* WAI resumes even with I set */
        if (!(c->p & FLAG_I)) {
            interrupt(c, 0xFFFE, 0);
            return 7;
        }
    }
    if (c->waiting) return 1;

    uint8_t op = fetch(c);
    switch (op) {
    /* ---- loads and stores ---- */
    case 0xA9: c->a = fetch(c); setnz(c, c->a); return 2;
    case 0xA5: c->a = RD(am_zp(c)); setnz(c, c->a); return 3;
    case 0xB5: c->a = RD(am_zpx(c)); setnz(c, c->a); return 4;
    case 0xAD: c->a = RD(am_abs(c)); setnz(c, c->a); return 4;
    case 0xBD: ea = am_absi(c, c->x, &pc_cross); c->a = RD(ea); setnz(c, c->a); return 4 + pc_cross;
    case 0xB9: ea = am_absi(c, c->y, &pc_cross); c->a = RD(ea); setnz(c, c->a); return 4 + pc_cross;
    case 0xA1: c->a = RD(am_izx(c)); setnz(c, c->a); return 6;
    case 0xB1: ea = am_izy(c, &pc_cross); c->a = RD(ea); setnz(c, c->a); return 5 + pc_cross;
    case 0xB2: c->a = RD(am_izp(c)); setnz(c, c->a); return 5;

    case 0xA2: c->x = fetch(c); setnz(c, c->x); return 2;
    case 0xA6: c->x = RD(am_zp(c)); setnz(c, c->x); return 3;
    case 0xB6: c->x = RD(am_zpy(c)); setnz(c, c->x); return 4;
    case 0xAE: c->x = RD(am_abs(c)); setnz(c, c->x); return 4;
    case 0xBE: ea = am_absi(c, c->y, &pc_cross); c->x = RD(ea); setnz(c, c->x); return 4 + pc_cross;

    case 0xA0: c->y = fetch(c); setnz(c, c->y); return 2;
    case 0xA4: c->y = RD(am_zp(c)); setnz(c, c->y); return 3;
    case 0xB4: c->y = RD(am_zpx(c)); setnz(c, c->y); return 4;
    case 0xAC: c->y = RD(am_abs(c)); setnz(c, c->y); return 4;
    case 0xBC: ea = am_absi(c, c->x, &pc_cross); c->y = RD(ea); setnz(c, c->y); return 4 + pc_cross;

    case 0x85: WR(am_zp(c), c->a); return 3;
    case 0x95: WR(am_zpx(c), c->a); return 4;
    case 0x8D: WR(am_abs(c), c->a); return 4;
    case 0x9D: WR(am_absi(c, c->x, &pc_cross), c->a); return 5;
    case 0x99: WR(am_absi(c, c->y, &pc_cross), c->a); return 5;
    case 0x81: WR(am_izx(c), c->a); return 6;
    case 0x91: WR(am_izy(c, &pc_cross), c->a); return 6;
    case 0x92: WR(am_izp(c), c->a); return 5;

    case 0x86: WR(am_zp(c), c->x); return 3;
    case 0x96: WR(am_zpy(c), c->x); return 4;
    case 0x8E: WR(am_abs(c), c->x); return 4;
    case 0x84: WR(am_zp(c), c->y); return 3;
    case 0x94: WR(am_zpx(c), c->y); return 4;
    case 0x8C: WR(am_abs(c), c->y); return 4;

    case 0x64: WR(am_zp(c), 0); return 3;
    case 0x74: WR(am_zpx(c), 0); return 4;
    case 0x9C: WR(am_abs(c), 0); return 4;
    case 0x9E: WR(am_absi(c, c->x, &pc_cross), 0); return 5;

    /* ---- transfers and stack ---- */
    case 0xAA: c->x = c->a; setnz(c, c->x); return 2;
    case 0xA8: c->y = c->a; setnz(c, c->y); return 2;
    case 0x8A: c->a = c->x; setnz(c, c->a); return 2;
    case 0x98: c->a = c->y; setnz(c, c->a); return 2;
    case 0xBA: c->x = c->s; setnz(c, c->x); return 2;
    case 0x9A: c->s = c->x; return 2;
    case 0x48: push(c, c->a); return 3;
    case 0xDA: push(c, c->x); return 3;
    case 0x5A: push(c, c->y); return 3;
    case 0x08: push(c, (uint8_t)(c->p | FLAG_B | FLAG_U)); return 3;
    case 0x68: c->a = pull(c); setnz(c, c->a); return 4;
    case 0xFA: c->x = pull(c); setnz(c, c->x); return 4;
    case 0x7A: c->y = pull(c); setnz(c, c->y); return 4;
    case 0x28: c->p = (uint8_t)((pull(c) | FLAG_U) & ~FLAG_B); return 4;

    /* ---- logic and arithmetic ---- */
#define ALU_GROUP(base, body)                                                         \
    case base + 0x09: { uint8_t v = fetch(c); body; return 2 + extra; }               \
    case base + 0x05: { uint8_t v = RD(am_zp(c)); body; return 3 + extra; }           \
    case base + 0x15: { uint8_t v = RD(am_zpx(c)); body; return 4 + extra; }          \
    case base + 0x0D: { uint8_t v = RD(am_abs(c)); body; return 4 + extra; }          \
    case base + 0x1D: { ea = am_absi(c, c->x, &pc_cross); uint8_t v = RD(ea); body; return 4 + pc_cross + extra; } \
    case base + 0x19: { ea = am_absi(c, c->y, &pc_cross); uint8_t v = RD(ea); body; return 4 + pc_cross + extra; } \
    case base + 0x01: { uint8_t v = RD(am_izx(c)); body; return 6 + extra; }         \
    case base + 0x11: { ea = am_izy(c, &pc_cross); uint8_t v = RD(ea); body; return 5 + pc_cross + extra; } \
    case base + 0x12: { uint8_t v = RD(am_izp(c)); body; return 5 + extra; }

#define extra 0
    ALU_GROUP(0x00, c->a |= v; setnz(c, c->a))
    ALU_GROUP(0x20, c->a &= v; setnz(c, c->a))
    ALU_GROUP(0x40, c->a ^= v; setnz(c, c->a))
    ALU_GROUP(0xC0, op_cmp(c, c->a, v))
#undef extra
#define extra dec_extra
    ALU_GROUP(0x60, int dec_extra = op_adc(c, v))
    ALU_GROUP(0xE0, int dec_extra = op_sbc(c, v))
#undef extra
#undef ALU_GROUP

    case 0xE0: op_cmp(c, c->x, fetch(c)); return 2;
    case 0xE4: op_cmp(c, c->x, RD(am_zp(c))); return 3;
    case 0xEC: op_cmp(c, c->x, RD(am_abs(c))); return 4;
    case 0xC0: op_cmp(c, c->y, fetch(c)); return 2;
    case 0xC4: op_cmp(c, c->y, RD(am_zp(c))); return 3;
    case 0xCC: op_cmp(c, c->y, RD(am_abs(c))); return 4;

    case 0x89: setflag(c, FLAG_Z, (c->a & fetch(c)) == 0); return 2;  /* BIT #: Z only */
    case 0x24: op_bit(c, RD(am_zp(c))); return 3;
    case 0x34: op_bit(c, RD(am_zpx(c))); return 4;
    case 0x2C: op_bit(c, RD(am_abs(c))); return 4;
    case 0x3C: ea = am_absi(c, c->x, &pc_cross); op_bit(c, RD(ea)); return 4 + pc_cross;

    case 0x04: case 0x0C: case 0x14: case 0x1C: {   /* TSB / TRB */
        ea = (op & 0x08) ? am_abs(c) : am_zp(c);
        uint8_t v = RD(ea);
        setflag(c, FLAG_Z, (v & c->a) == 0);
        WR(ea, (op & 0x10) ? (v & ~c->a) : (v | c->a));
        return (op & 0x08) ? 6 : 5;
    }

    /* ---- shifts, rotates, increments ---- */
    case 0x0A: c->a = op_asl(c, c->a); return 2;
    case 0x4A: c->a = op_lsr(c, c->a); return 2;
    case 0x2A: c->a = op_rol(c, c->a); return 2;
    case 0x6A: c->a = op_ror(c, c->a); return 2;
    case 0x1A: c->a = op_inc(c, c->a); return 2;
    case 0x3A: c->a = op_dec(c, c->a); return 2;

#define RMW_GROUP(base, fn)                                                     \
    case base + 0x06: RMW(am_zp(c), fn); return 5;                              \
    case base + 0x16: RMW(am_zpx(c), fn); return 6;                             \
    case base + 0x0E: RMW(am_abs(c), fn); return 6;                             \
    case base + 0x1E: RMW(am_absi(c, c->x, &pc_cross), fn); return 6 + pc_cross;
    RMW_GROUP(0x00, op_asl)
    RMW_GROUP(0x20, op_rol)
    RMW_GROUP(0x40, op_lsr)
    RMW_GROUP(0x60, op_ror)
#undef RMW_GROUP
    case 0xE6: RMW(am_zp(c), op_inc); return 5;
    case 0xF6: RMW(am_zpx(c), op_inc); return 6;
    case 0xEE: RMW(am_abs(c), op_inc); return 6;
    case 0xFE: RMW(am_absi(c, c->x, &pc_cross), op_inc); return 7;
    case 0xC6: RMW(am_zp(c), op_dec); return 5;
    case 0xD6: RMW(am_zpx(c), op_dec); return 6;
    case 0xCE: RMW(am_abs(c), op_dec); return 6;
    case 0xDE: RMW(am_absi(c, c->x, &pc_cross), op_dec); return 7;

    case 0xE8: c->x++; setnz(c, c->x); return 2;
    case 0xCA: c->x--; setnz(c, c->x); return 2;
    case 0xC8: c->y++; setnz(c, c->y); return 2;
    case 0x88: c->y--; setnz(c, c->y); return 2;

    /* ---- flags ---- */
    case 0x18: c->p &= (uint8_t)~FLAG_C; return 2;
    case 0x38: c->p |= FLAG_C; return 2;
    case 0x58: c->p &= (uint8_t)~FLAG_I; return 2;
    case 0x78: c->p |= FLAG_I; return 2;
    case 0xB8: c->p &= (uint8_t)~FLAG_V; return 2;
    case 0xD8: c->p &= (uint8_t)~FLAG_D; return 2;
    case 0xF8: c->p |= FLAG_D; return 2;

    /* ---- branches and jumps ---- */
    case 0x10: return branch(c, !(c->p & FLAG_N));
    case 0x30: return branch(c, c->p & FLAG_N);
    case 0x50: return branch(c, !(c->p & FLAG_V));
    case 0x70: return branch(c, c->p & FLAG_V);
    case 0x90: return branch(c, !(c->p & FLAG_C));
    case 0xB0: return branch(c, c->p & FLAG_C);
    case 0xD0: return branch(c, !(c->p & FLAG_Z));
    case 0xF0: return branch(c, c->p & FLAG_Z);
    case 0x80: return branch(c, 1);           /* BRA: 3, or 4 across a page */

    case 0x4C: c->pc = fetch16(c); return 3;
    case 0x6C: c->pc = read16(c, fetch16(c)); return 6;
    case 0x7C: c->pc = read16(c, (uint16_t)(fetch16(c) + c->x)); return 6;
    case 0x20: {
        uint16_t target = fetch16(c);
        uint16_t ret = (uint16_t)(c->pc - 1);
        push(c, (uint8_t)(ret >> 8));
        push(c, (uint8_t)ret);
        c->pc = target;
        return 6;
    }
    case 0x60: {
        uint16_t lo = pull(c);
        c->pc = (uint16_t)((lo | (pull(c) << 8)) + 1);
        return 6;
    }
    case 0x40: {
        c->p = (uint8_t)((pull(c) | FLAG_U) & ~FLAG_B);
        uint16_t lo = pull(c);
        c->pc = (uint16_t)(lo | (pull(c) << 8));
        return 6;
    }
    case 0x00:
        c->pc++;                    /* BRK skips its signature byte */
        interrupt(c, 0xFFFE, 1);
        return 7;

    /* ---- WDC extensions ---- */
    case 0xCB: c->waiting = true; return 3;     /* WAI */
    case 0xDB: c->stopped = true; return 3;     /* STP */

    default:
        break;
    }

    /* Rockwell bit instructions: RMBn/SMBn (x7), BBRn/BBSn (xF). */
    if ((op & 0x0F) == 0x07) {
        uint16_t zp = am_zp(c);
        uint8_t bit = (uint8_t)(1 << ((op >> 4) & 7));
        uint8_t v = RD(zp);
        WR(zp, (op & 0x80) ? (v | bit) : (v & ~bit));
        return 5;
    }
    if ((op & 0x0F) == 0x0F) {
        uint8_t v = RD(am_zp(c));
        uint8_t bit = (uint8_t)(1 << ((op >> 4) & 7));
        int set = (v & bit) != 0;
        int cond = (op & 0x80) ? set : !set;
        return branch(c, cond) + 3;   /* 5, +1 taken, +1 page crossed */
    }

    /* Remaining opcodes are NOPs on the WDC 65C02, with fixed sizes and timings. */
    switch (op) {
    case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2:
        c->pc++; return 2;
    case 0x44: c->pc++; return 3;
    case 0x54: case 0xD4: case 0xF4: c->pc++; return 4;
    case 0x5C: c->pc += 2; return 8;
    case 0xDC: case 0xFC: c->pc += 2; return 4;
    case 0xEA: return 2;
    default:  return 1;     /* columns 3 and B */
    }
}
