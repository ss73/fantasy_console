/* WDC 65C02 interpreter. See cpu65c02.h.
 *
 * run() is the whole interpreter: the registers live in locals for as many
 * instructions as it runs, and go back to the struct when it returns. */
#include "cpu65c02.h"

#include <string.h>

/* Where the interpreter goes: the firmware places it in fast memory */
#ifndef CPU_HOT
#define CPU_HOT
#endif

static inline uint8_t rd(cpu65c02 *c, uint16_t a)
{
    const uint8_t *p = c->rpage[a >> 8];
    return p ? p[a & 0xFF] : c->read(c->ctx, a);
}

static inline void wr(cpu65c02 *c, uint16_t a, uint8_t v)
{
    uint8_t *p = c->wpage[a >> 8];
    if (p && a > 1) p[a & 0xFF] = v;
    else c->write(c->ctx, a, v);
}

#define RD(addr)        rd(c, (uint16_t)(addr))
#define WR(addr, v)     wr(c, (uint16_t)(addr), (uint8_t)(v))
#define FETCH()         RD(pc++)
#define FETCH16()       (pc += 2, (uint16_t)(RD(pc - 2) | (RD(pc - 1) << 8)))
/* Pointers in zero page wrap within zero page. */
static inline uint16_t zpword(cpu65c02 *c, uint8_t zp)
{
    uint8_t lo = rd(c, zp);
    return (uint16_t)(lo | (rd(c, (uint8_t)(zp + 1)) << 8));
}
#define ZPWORD(zp)      zpword(c, (uint8_t)(zp))
#define READ16(a)       ((uint16_t)(RD(a) | (RD((uint16_t)((a) + 1)) << 8)))
#define PUSH(v)         do { WR(0x100 | s, (v)); s--; } while (0)
#define PULL()          (s++, RD(0x100 | s))

#define SETNZ(v)        (p = (uint8_t)((p & ~(FLAG_N | FLAG_Z)) | ((v) & FLAG_N) | ((v) ? 0 : FLAG_Z)))
#define SETFLAG(f, on)  (p = (on) ? (uint8_t)(p | (f)) : (uint8_t)(p & ~(f)))

/* ---- addressing modes ---------------------------------------------------
 * Indexed modes report a page crossing in pc_cross so read instructions can
 * add the extra cycle. */
#define AM_ZP()         ((uint16_t)FETCH())
#define AM_ZPX()        ((uint16_t)(uint8_t)(FETCH() + x))
#define AM_ZPY()        ((uint16_t)(uint8_t)(FETCH() + y))
#define AM_ABS()        FETCH16()
#define AM_IZX()        ZPWORD((uint8_t)(FETCH() + x))
#define AM_IZP()        ZPWORD(FETCH())
#define AM_ABSI(idx)    (base = FETCH16(), ea = (uint16_t)(base + (idx)), pc_cross = ((base ^ ea) & 0xFF00) != 0, ea)
#define AM_IZY()        (base = ZPWORD(FETCH()), ea = (uint16_t)(base + y), pc_cross = ((base ^ ea) & 0xFF00) != 0, ea)

/* ---- ALU ---------------------------------------------------------------- */
/* Returns the extra cycle of decimal mode. */
static inline int op_adc(uint8_t *ap, uint8_t *pp, uint8_t v)
{
    uint8_t p = *pp;
    unsigned a = *ap, carry = p & FLAG_C;
    if (p & FLAG_D) {
        /* 65C02 decimal add (Bruce Clark, "Decimal Mode", appendix A):
         * N and Z reflect the BCD result, V follows the 6502 rule. */
        int lo = (int)(a & 0x0F) + (int)(v & 0x0F) + (int)carry;
        if (lo >= 0x0A) lo = ((lo + 0x06) & 0x0F) + 0x10;
        int r = (int)(a & 0xF0) + (int)(v & 0xF0) + lo;
        int s = (int)(int8_t)(a & 0xF0) + (int)(int8_t)(v & 0xF0) + lo;
        SETFLAG(FLAG_V, s < -128 || s > 127);
        if (r >= 0xA0) r += 0x60;
        SETFLAG(FLAG_C, r >= 0x100);
        *ap = (uint8_t)r;
        SETNZ(*ap);
        *pp = p;
        return 1;
    }
    unsigned r = a + v + carry;
    SETFLAG(FLAG_V, (~(a ^ v) & (a ^ r) & 0x80) != 0);
    SETFLAG(FLAG_C, r > 0xFF);
    *ap = (uint8_t)r;
    SETNZ(*ap);
    *pp = p;
    return 0;
}

static inline int op_sbc(uint8_t *ap, uint8_t *pp, uint8_t v)
{
    uint8_t p = *pp;
    unsigned a = *ap, carry = p & FLAG_C;
    unsigned r = a - v - (1 - carry);           /* binary result: C and V */
    SETFLAG(FLAG_V, ((a ^ v) & (a ^ r) & 0x80) != 0);
    SETFLAG(FLAG_C, r < 0x100);
    if (p & FLAG_D) {
        int lo = (int)(a & 0x0F) - (int)(v & 0x0F) + (int)carry - 1;
        int d = (int)a - (int)v + (int)carry - 1;
        if (d < 0) d -= 0x60;
        if (lo < 0) d -= 0x06;
        *ap = (uint8_t)d;
        SETNZ(*ap);
        *pp = p;
        return 1;
    }
    *ap = (uint8_t)r;
    SETNZ(*ap);
    *pp = p;
    return 0;
}

#define CMP(reg, v)     do { uint8_t r_ = (reg), v_ = (v); SETFLAG(FLAG_C, r_ >= v_); SETNZ((uint8_t)(r_ - v_)); } while (0)
#define BIT(v)          do { uint8_t v_ = (v); SETFLAG(FLAG_Z, (a & v_) == 0); p = (uint8_t)((p & 0x3F) | (v_ & 0xC0)); } while (0)

#define ASL(v)  (SETFLAG(FLAG_C, (v) & 0x80), t = (uint8_t)((v) << 1), SETNZ(t), t)
#define LSR(v)  (SETFLAG(FLAG_C, (v) & 1), t = (uint8_t)((v) >> 1), SETNZ(t), t)
#define ROL(v)  (t = (uint8_t)(((v) << 1) | (p & FLAG_C)), SETFLAG(FLAG_C, (v) & 0x80), SETNZ(t), t)
#define ROR(v)  (t = (uint8_t)(((v) >> 1) | ((p & FLAG_C) << 7)), SETFLAG(FLAG_C, (v) & 1), SETNZ(t), t)
#define INC(v)  (t = (uint8_t)((v) + 1), SETNZ(t), t)
#define DEC(v)  (t = (uint8_t)((v) - 1), SETNZ(t), t)

/* Read-modify-write on a memory operand. */
#define RMW(addr, fn)   do { uint16_t ea_ = (addr); uint8_t v_ = RD(ea_); WR(ea_, fn(v_)); } while (0)

/* Branches: 2 cycles, 3 taken, 4 taken across a page. */
#define BRANCH(cond)    do { int8_t off_ = (int8_t)FETCH(); cyc = 2;                         \
                             if (cond) { uint16_t old_ = pc; pc = (uint16_t)(pc + off_);      \
                                         cyc = ((old_ ^ pc) & 0xFF00) ? 4 : 3; } } while (0)

#define INTERRUPT(vector, brk) do { PUSH((uint8_t)(pc >> 8)); PUSH((uint8_t)pc);              \
                                    PUSH((uint8_t)(p | FLAG_U | ((brk) ? FLAG_B : 0)));       \
                                    p = (uint8_t)((p | FLAG_I) & ~FLAG_D);                    \
                                    pc = READ16(vector); } while (0)

int CPU_HOT cpu_run(cpu65c02 *c, int budget)
{
    c->yield = false;
    uint16_t pc = c->pc;
    uint8_t a = c->a, x = c->x, y = c->y, s = c->s, p = c->p;
    int used = 0;

    do {
        int cyc, pc_cross = 0;
        uint16_t ea, base;
        uint8_t t;

        uint32_t attention;             /* irq_line, nmi_pending, waiting, stopped: one load */
        memcpy(&attention, &c->irq_line, sizeof attention);
        if (attention) {
        if (c->stopped) { used += 1; break; }
        if (c->nmi_pending) {
            c->nmi_pending = false;
            c->waiting = false;
            INTERRUPT(0xFFFA, 0);
            used += 7;
            continue;
        }
        if (c->irq_line) {
            if (c->waiting) c->waiting = false;   /* WAI resumes even with I set */
            if (!(p & FLAG_I)) {
                INTERRUPT(0xFFFE, 0);
                used += 7;
                continue;
            }
        }
        if (c->waiting) { used += 1; break; }
        }

        c->run_cycles = used;
        uint8_t op = FETCH();
        switch (op) {
        /* ---- loads and stores ---- */
        case 0xA9: a = FETCH(); SETNZ(a); cyc = 2; break;
        case 0xA5: a = RD(AM_ZP()); SETNZ(a); cyc = 3; break;
        case 0xB5: a = RD(AM_ZPX()); SETNZ(a); cyc = 4; break;
        case 0xAD: a = RD(AM_ABS()); SETNZ(a); cyc = 4; break;
        case 0xBD: a = RD(AM_ABSI(x)); SETNZ(a); cyc = 4 + pc_cross; break;
        case 0xB9: a = RD(AM_ABSI(y)); SETNZ(a); cyc = 4 + pc_cross; break;
        case 0xA1: a = RD(AM_IZX()); SETNZ(a); cyc = 6; break;
        case 0xB1: a = RD(AM_IZY()); SETNZ(a); cyc = 5 + pc_cross; break;
        case 0xB2: a = RD(AM_IZP()); SETNZ(a); cyc = 5; break;

        case 0xA2: x = FETCH(); SETNZ(x); cyc = 2; break;
        case 0xA6: x = RD(AM_ZP()); SETNZ(x); cyc = 3; break;
        case 0xB6: x = RD(AM_ZPY()); SETNZ(x); cyc = 4; break;
        case 0xAE: x = RD(AM_ABS()); SETNZ(x); cyc = 4; break;
        case 0xBE: x = RD(AM_ABSI(y)); SETNZ(x); cyc = 4 + pc_cross; break;

        case 0xA0: y = FETCH(); SETNZ(y); cyc = 2; break;
        case 0xA4: y = RD(AM_ZP()); SETNZ(y); cyc = 3; break;
        case 0xB4: y = RD(AM_ZPX()); SETNZ(y); cyc = 4; break;
        case 0xAC: y = RD(AM_ABS()); SETNZ(y); cyc = 4; break;
        case 0xBC: y = RD(AM_ABSI(x)); SETNZ(y); cyc = 4 + pc_cross; break;

        case 0x85: WR(AM_ZP(), a); cyc = 3; break;
        case 0x95: WR(AM_ZPX(), a); cyc = 4; break;
        case 0x8D: WR(AM_ABS(), a); cyc = 4; break;
        case 0x9D: WR(AM_ABSI(x), a); cyc = 5; break;
        case 0x99: WR(AM_ABSI(y), a); cyc = 5; break;
        case 0x81: WR(AM_IZX(), a); cyc = 6; break;
        case 0x91: WR(AM_IZY(), a); cyc = 6; break;
        case 0x92: WR(AM_IZP(), a); cyc = 5; break;

        case 0x86: WR(AM_ZP(), x); cyc = 3; break;
        case 0x96: WR(AM_ZPY(), x); cyc = 4; break;
        case 0x8E: WR(AM_ABS(), x); cyc = 4; break;
        case 0x84: WR(AM_ZP(), y); cyc = 3; break;
        case 0x94: WR(AM_ZPX(), y); cyc = 4; break;
        case 0x8C: WR(AM_ABS(), y); cyc = 4; break;

        case 0x64: WR(AM_ZP(), 0); cyc = 3; break;
        case 0x74: WR(AM_ZPX(), 0); cyc = 4; break;
        case 0x9C: WR(AM_ABS(), 0); cyc = 4; break;
        case 0x9E: WR(AM_ABSI(x), 0); cyc = 5; break;

        /* ---- transfers and stack ---- */
        case 0xAA: x = a; SETNZ(x); cyc = 2; break;
        case 0xA8: y = a; SETNZ(y); cyc = 2; break;
        case 0x8A: a = x; SETNZ(a); cyc = 2; break;
        case 0x98: a = y; SETNZ(a); cyc = 2; break;
        case 0xBA: x = s; SETNZ(x); cyc = 2; break;
        case 0x9A: s = x; cyc = 2; break;
        case 0x48: PUSH(a); cyc = 3; break;
        case 0xDA: PUSH(x); cyc = 3; break;
        case 0x5A: PUSH(y); cyc = 3; break;
        case 0x08: PUSH((uint8_t)(p | FLAG_B | FLAG_U)); cyc = 3; break;
        case 0x68: a = PULL(); SETNZ(a); cyc = 4; break;
        case 0xFA: x = PULL(); SETNZ(x); cyc = 4; break;
        case 0x7A: y = PULL(); SETNZ(y); cyc = 4; break;
        case 0x28: p = (uint8_t)((PULL() | FLAG_U) & ~FLAG_B); cyc = 4; break;

        /* ---- logic and arithmetic ---- */
#define ALU_GROUP(opbase, body)                                                                 \
        case opbase + 0x09: { uint8_t v = FETCH(); body; cyc = 2 + extra; break; }              \
        case opbase + 0x05: { uint8_t v = RD(AM_ZP()); body; cyc = 3 + extra; break; }          \
        case opbase + 0x15: { uint8_t v = RD(AM_ZPX()); body; cyc = 4 + extra; break; }         \
        case opbase + 0x0D: { uint8_t v = RD(AM_ABS()); body; cyc = 4 + extra; break; }         \
        case opbase + 0x1D: { uint8_t v = RD(AM_ABSI(x)); body; cyc = 4 + pc_cross + extra; break; } \
        case opbase + 0x19: { uint8_t v = RD(AM_ABSI(y)); body; cyc = 4 + pc_cross + extra; break; } \
        case opbase + 0x01: { uint8_t v = RD(AM_IZX()); body; cyc = 6 + extra; break; }         \
        case opbase + 0x11: { uint8_t v = RD(AM_IZY()); body; cyc = 5 + pc_cross + extra; break; } \
        case opbase + 0x12: { uint8_t v = RD(AM_IZP()); body; cyc = 5 + extra; break; }

#define extra 0
        ALU_GROUP(0x00, a |= v; SETNZ(a))
        ALU_GROUP(0x20, a &= v; SETNZ(a))
        ALU_GROUP(0x40, a ^= v; SETNZ(a))
        ALU_GROUP(0xC0, CMP(a, v))
#undef extra
#define extra dec_extra
        ALU_GROUP(0x60, int dec_extra = op_adc(&a, &p, v))
        ALU_GROUP(0xE0, int dec_extra = op_sbc(&a, &p, v))
#undef extra
#undef ALU_GROUP

        case 0xE0: CMP(x, FETCH()); cyc = 2; break;
        case 0xE4: CMP(x, RD(AM_ZP())); cyc = 3; break;
        case 0xEC: CMP(x, RD(AM_ABS())); cyc = 4; break;
        case 0xC0: CMP(y, FETCH()); cyc = 2; break;
        case 0xC4: CMP(y, RD(AM_ZP())); cyc = 3; break;
        case 0xCC: CMP(y, RD(AM_ABS())); cyc = 4; break;

        case 0x89: SETFLAG(FLAG_Z, (a & FETCH()) == 0); cyc = 2; break;    /* BIT #: Z only */
        case 0x24: BIT(RD(AM_ZP())); cyc = 3; break;
        case 0x34: BIT(RD(AM_ZPX())); cyc = 4; break;
        case 0x2C: BIT(RD(AM_ABS())); cyc = 4; break;
        case 0x3C: BIT(RD(AM_ABSI(x))); cyc = 4 + pc_cross; break;

        case 0x04: case 0x0C: case 0x14: case 0x1C: {   /* TSB / TRB */
            ea = (op & 0x08) ? AM_ABS() : AM_ZP();
            uint8_t v = RD(ea);
            SETFLAG(FLAG_Z, (v & a) == 0);
            WR(ea, (op & 0x10) ? (v & ~a) : (v | a));
            cyc = (op & 0x08) ? 6 : 5;
            break;
        }

        /* ---- shifts, rotates, increments ---- */
        case 0x0A: a = ASL(a); cyc = 2; break;
        case 0x4A: a = LSR(a); cyc = 2; break;
        case 0x2A: a = ROL(a); cyc = 2; break;
        case 0x6A: a = ROR(a); cyc = 2; break;
        case 0x1A: a = INC(a); cyc = 2; break;
        case 0x3A: a = DEC(a); cyc = 2; break;

#define RMW_GROUP(opbase, fn)                                                     \
        case opbase + 0x06: RMW(AM_ZP(), fn); cyc = 5; break;                     \
        case opbase + 0x16: RMW(AM_ZPX(), fn); cyc = 6; break;                    \
        case opbase + 0x0E: RMW(AM_ABS(), fn); cyc = 6; break;                    \
        case opbase + 0x1E: RMW(AM_ABSI(x), fn); cyc = 6 + pc_cross; break;
        RMW_GROUP(0x00, ASL)
        RMW_GROUP(0x20, ROL)
        RMW_GROUP(0x40, LSR)
        RMW_GROUP(0x60, ROR)
#undef RMW_GROUP
        case 0xE6: RMW(AM_ZP(), INC); cyc = 5; break;
        case 0xF6: RMW(AM_ZPX(), INC); cyc = 6; break;
        case 0xEE: RMW(AM_ABS(), INC); cyc = 6; break;
        case 0xFE: RMW(AM_ABSI(x), INC); cyc = 7; break;
        case 0xC6: RMW(AM_ZP(), DEC); cyc = 5; break;
        case 0xD6: RMW(AM_ZPX(), DEC); cyc = 6; break;
        case 0xCE: RMW(AM_ABS(), DEC); cyc = 6; break;
        case 0xDE: RMW(AM_ABSI(x), DEC); cyc = 7; break;

        case 0xE8: x++; SETNZ(x); cyc = 2; break;
        case 0xCA: x--; SETNZ(x); cyc = 2; break;
        case 0xC8: y++; SETNZ(y); cyc = 2; break;
        case 0x88: y--; SETNZ(y); cyc = 2; break;

        /* ---- flags ---- */
        case 0x18: p &= (uint8_t)~FLAG_C; cyc = 2; break;
        case 0x38: p |= FLAG_C; cyc = 2; break;
        case 0x58: p &= (uint8_t)~FLAG_I; cyc = 2; break;
        case 0x78: p |= FLAG_I; cyc = 2; break;
        case 0xB8: p &= (uint8_t)~FLAG_V; cyc = 2; break;
        case 0xD8: p &= (uint8_t)~FLAG_D; cyc = 2; break;
        case 0xF8: p |= FLAG_D; cyc = 2; break;

        /* ---- branches and jumps ---- */
        case 0x10: BRANCH(!(p & FLAG_N)); break;
        case 0x30: BRANCH(p & FLAG_N); break;
        case 0x50: BRANCH(!(p & FLAG_V)); break;
        case 0x70: BRANCH(p & FLAG_V); break;
        case 0x90: BRANCH(!(p & FLAG_C)); break;
        case 0xB0: BRANCH(p & FLAG_C); break;
        case 0xD0: BRANCH(!(p & FLAG_Z)); break;
        case 0xF0: BRANCH(p & FLAG_Z); break;
        case 0x80: BRANCH(1); break;              /* BRA: 3, or 4 across a page */

        case 0x4C: pc = FETCH16(); cyc = 3; break;
        case 0x6C: ea = FETCH16(); pc = READ16(ea); cyc = 6; break;
        case 0x7C: ea = (uint16_t)(FETCH16() + x); pc = READ16(ea); cyc = 6; break;
        case 0x20: {
            uint16_t target = FETCH16();
            uint16_t ret = (uint16_t)(pc - 1);
            PUSH((uint8_t)(ret >> 8));
            PUSH((uint8_t)ret);
            pc = target;
            cyc = 6;
            break;
        }
        case 0x60: {
            uint16_t lo = PULL();
            pc = (uint16_t)((lo | (PULL() << 8)) + 1);
            cyc = 6;
            break;
        }
        case 0x40: {
            p = (uint8_t)((PULL() | FLAG_U) & ~FLAG_B);
            uint16_t lo = PULL();
            pc = (uint16_t)(lo | (PULL() << 8));
            cyc = 6;
            break;
        }
        case 0x00:
            pc++;                       /* BRK skips its signature byte */
            INTERRUPT(0xFFFE, 1);
            cyc = 7;
            break;

        /* ---- WDC extensions ---- */
        case 0xCB: c->waiting = true; used += 3; goto out;   /* WAI */
        case 0xDB: c->stopped = true; used += 3; goto out;   /* STP */

        /* ---- Rockwell bit instructions: RMBn/SMBn (x7), BBRn/BBSn (xF) ---- */
        case 0x07: case 0x17: case 0x27: case 0x37: case 0x47: case 0x57: case 0x67: case 0x77:
        case 0x87: case 0x97: case 0xA7: case 0xB7: case 0xC7: case 0xD7: case 0xE7: case 0xF7: {
            uint16_t zp = AM_ZP();
            uint8_t bit = (uint8_t)(1 << ((op >> 4) & 7));
            uint8_t v = RD(zp);
            WR(zp, (op & 0x80) ? (v | bit) : (v & ~bit));
            cyc = 5;
            break;
        }
        case 0x0F: case 0x1F: case 0x2F: case 0x3F: case 0x4F: case 0x5F: case 0x6F: case 0x7F:
        case 0x8F: case 0x9F: case 0xAF: case 0xBF: case 0xCF: case 0xDF: case 0xEF: case 0xFF: {
            uint8_t v = RD(AM_ZP());
            uint8_t bit = (uint8_t)(1 << ((op >> 4) & 7));
            int set = (v & bit) != 0;
            BRANCH((op & 0x80) ? set : !set);
            cyc += 3;                   /* 5, +1 taken, +1 page crossed */
            break;
        }

        /* ---- the remaining opcodes are NOPs on the WDC 65C02, with fixed sizes and timings ---- */
        case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2:
            pc++; cyc = 2; break;
        case 0x44: pc++; cyc = 3; break;
        case 0x54: case 0xD4: case 0xF4: pc++; cyc = 4; break;
        case 0x5C: pc += 2; cyc = 8; break;
        case 0xDC: case 0xFC: pc += 2; cyc = 4; break;
        case 0xEA: cyc = 2; break;
        default: cyc = 1; break;        /* columns 3 and B */
        }
        used += cyc;
    } while (used < budget && !c->yield);
out:
    c->pc = pc;
    c->a = a; c->x = x; c->y = y; c->s = s; c->p = p;
    return used;
}

void cpu_init(cpu65c02 *c, cpu_read_fn read, cpu_write_fn write, void *ctx)
{
    c->read = read;
    c->write = write;
    c->ctx = ctx;
    for (int i = 0; i < 256; i++) { c->rpage[i] = 0; c->wpage[i] = 0; }
    c->a = c->x = c->y = 0;
    c->s = 0xFD;
    c->p = FLAG_U | FLAG_I;
    c->irq_line = false;
    c->nmi_pending = false;
    c->waiting = c->stopped = false;
    c->yield = false;
    c->run_cycles = 0;
    c->pc = 0;
}

void cpu_reset(cpu65c02 *c)
{
    c->s = 0xFD;
    c->p = (uint8_t)((c->p | FLAG_U | FLAG_I) & ~(FLAG_D | FLAG_B));
    c->waiting = c->stopped = false;
    c->nmi_pending = false;
    c->pc = (uint16_t)(rd(c, 0xFFFC) | (rd(c, 0xFFFD) << 8));
}

void cpu_nmi(cpu65c02 *c) { c->nmi_pending = true; }

int cpu_step(cpu65c02 *c)
{
    return cpu_run(c, 1);
}
