/* MXU: math and matrix coprocessor.
 *
 * Determinism matters more than speed here: results must be bit-identical on
 * the Pico 2 and every desktop. So nothing calls the host's libm for
 * transcendental functions. Fixed-point trig uses an embedded table, ATAN2
 * uses CORDIC, and float LOG/EXP/SIN/COS use series built only from IEEE
 * +, -, *, / and sqrt, which are correctly rounded everywhere. Build with
 * -ffp-contract=off so the compiler never fuses multiply-adds. */
#include <string.h>
#include "machine.h"
#include "mxu_tables.h"

enum { FMT_I16, FMT_I32, FMT_FIX, FMT_FLT };
enum { ST_DIV0 = 1, ST_OVF = 2, ST_DOMAIN = 4, ST_BUSY = 0x80 };

static const double PI = 3.14159265358979323846;
static const double LN2 = 0.69314718055994530942;

/* ---- raw <-> value -------------------------------------------------------- */
static float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t u_of(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static double to_d(uint32_t raw, int fmt)
{
    switch (fmt) {
    case FMT_I16: return (double)(int16_t)raw;
    case FMT_I32: return (double)(int32_t)raw;
    case FMT_FIX: return (double)(int32_t)raw / 65536.0;
    default:      return (double)f_of(raw);
    }
}

static double floor_d(double x)
{
    if (x >= 9007199254740992.0 || x <= -9007199254740992.0 || x != x) return x;
    double t = (double)(int64_t)x;          /* truncates toward zero */
    return t > x ? t - 1.0 : t;
}

/* Converts a double to the format, saturating and flagging overflow. */
static uint32_t from_d(mxu *x, double v, int fmt)
{
    double lo, hi, scaled = v;
    switch (fmt) {
    case FMT_I16: lo = -32768.0; hi = 32767.0; break;
    case FMT_I32: lo = -2147483648.0; hi = 2147483647.0; break;
    case FMT_FIX: scaled = v * 65536.0; lo = -2147483648.0; hi = 2147483647.0; break;
    default: return u_of((float)v);
    }
    if (v != v) { x->status |= ST_DOMAIN; return 0; }
    if (fmt == FMT_FIX) scaled = floor_d(scaled + 0.5);          /* fixed point rounds */
    else scaled = v < 0 ? -floor_d(-v) : floor_d(v);              /* integers truncate */
    if (scaled < lo) { x->status |= ST_OVF; scaled = lo; }
    if (scaled > hi) { x->status |= ST_OVF; scaled = hi; }
    int32_t r = (int32_t)scaled;
    return (uint32_t)r;
}

/* ---- deterministic transcendental functions ----------------------------- */
static double sqrt_d(double v)
{
    /* Newton on a float sqrt seed: the float sqrt is correctly rounded. */
    if (v <= 0) return 0;
    double r = (double)__builtin_sqrtf((float)v);
    if (r == 0) r = 1e-20;
    for (int i = 0; i < 3; i++) r = 0.5 * (r + v / r);
    return r;
}

/* sin/cos of an angle in turns via polynomials on a quarter wave. */
static double sin_turns(double t)
{
    t -= floor_d(t);
    double q = t * 4.0;
    int quad = (int)q;
    double th = (q - quad) * (PI / 2);
    double t2 = th * th;
    double s = th * (1 - t2 / 6 * (1 - t2 / 20 * (1 - t2 / 42 * (1 - t2 / 72 * (1 - t2 / 110 * (1 - t2 / 156))))));
    double c = 1 - t2 / 2 * (1 - t2 / 12 * (1 - t2 / 30 * (1 - t2 / 56 * (1 - t2 / 90 * (1 - t2 / 132 * (1 - t2 / 182))))));
    switch (quad & 3) {
    case 0: return s;
    case 1: return c;
    case 2: return -s;
    default: return -c;
    }
}

/* Fixed-point sine of a 16-bit angle (65,536 per turn), result in 16.16. */
static int32_t sin_fix(uint32_t angle)
{
    angle &= 0xFFFF;
    int quad = (int)(angle >> 14);
    uint32_t within = angle & 0x3FFF;
    if (quad & 1) within = 0x4000 - within;
    uint32_t i = within >> 4, frac = within & 15;
    int32_t a = mxu_sin_q[i], b = mxu_sin_q[i < 1024 ? i + 1 : 1024];
    int32_t v = a + (int32_t)(((int64_t)(b - a) * frac) >> 4);
    return quad >= 2 ? -v : v;
}

/* CORDIC atan2, result in units of 2^32 per turn. */
static uint32_t atan2_turns32(double y, double x)
{
    if (x == 0 && y == 0) return 0;
    double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    double mx = ax > ay ? ax : ay;
    double scale = 1.0;
    while (mx * scale < 0.5e9) scale *= 2;  /* normalise into ~2^29..2^30 */
    while (mx * scale >= 1.0e9) scale /= 2;
    int64_t X = (int64_t)(x * scale), Y = (int64_t)(y * scale);
    uint32_t ang = 0;
    if (X < 0) {                            /* rotate by 180 degrees first */
        X = -X; Y = -Y;
        ang = 0x80000000u;
    }
    for (int i = 0; i < 32; i++) {
        int64_t nx, ny;
        if (Y > 0) { nx = X + (Y >> i); ny = Y - (X >> i); ang += mxu_atan_tab[i]; }
        else       { nx = X - (Y >> i); ny = Y + (X >> i); ang -= mxu_atan_tab[i]; }
        X = nx; Y = ny;
    }
    return ang;
}

static double log_d(double v)
{
    int e = 0;
    while (v >= 2.0) { v *= 0.5; e++; }
    while (v < 1.0) { v *= 2.0; e--; }
    if (v > 1.41421356237309505) { v *= 0.5; e++; }
    double s = (v - 1) / (v + 1), s2 = s * s, term = s, sum = 0;
    for (int k = 1; k <= 21; k += 2) { sum += term / k; term *= s2; }
    return e * LN2 + 2 * sum;
}

static double exp_d(double v)
{
    double kd = floor_d(v / LN2 + 0.5);
    double r = v - kd * LN2;
    double sum = 1, term = 1;
    for (int n = 1; n <= 16; n++) { term *= r / n; sum += term; }
    int k = (int)kd;
    while (k > 0) { sum *= 2; k--; }
    while (k < 0) { sum *= 0.5; k++; }
    return sum;
}

/* ---- scalar operations ---------------------------------------------------- */
static int32_t wrap_fmt(mxu *x, int64_t v, int fmt)
{
    if (fmt == FMT_I16) {
        if (v < -32768 || v > 32767) x->status |= ST_OVF;
        return (int16_t)v;
    }
    if (v < INT32_MIN || v > INT32_MAX) x->status |= ST_OVF;
    return (int32_t)v;
}

static int scalar_op(machine *m, uint8_t op)
{
    mxu *x = &m->mxu;
    int fmt = x->fmt & 3;
    bool flt = fmt == FMT_FLT, fix = fmt == FMT_FIX, isint = !flt && !fix;
    int64_t A = fmt == FMT_I16 ? (int16_t)x->a : (int32_t)x->a;
    int64_t B = fmt == FMT_I16 ? (int16_t)x->b : (int32_t)x->b;
    float fa = f_of(x->a), fb = f_of(x->b);
    x->status &= (uint8_t)~(ST_DIV0 | ST_OVF | ST_DOMAIN);

    switch (op) {
    case 0x01:  /* MUL */
        if (flt) x->r = u_of(fa * fb);
        else if (fix) x->r = (uint32_t)wrap_fmt(x, (A * B) >> 16, FMT_I32);
        else x->r = (uint32_t)(fmt == FMT_I16 ? (int32_t)(A * B) : wrap_fmt(x, A * B, FMT_I32));
        return flt ? 8 : fix ? 6 : 4;
    case 0x02:  /* DIV */
    case 0x03:  /* MOD */
        if (flt) {
            if (fb == 0) x->status |= ST_DIV0;
            if (op == 0x02) x->r = u_of(fa / fb);
            else if (fb == 0) x->r = 0;
            else {                          /* remainder with the sign of A, like % */
                double q = (double)fa / fb;
                q = q < 0 ? -floor_d(-q) : floor_d(q);
                x->r = u_of((float)((double)fa - q * fb));
            }
            return 24;
        }
        if (B == 0) { x->status |= ST_DIV0; x->r = 0; return 20; }
        if (op == 0x02) x->r = (uint32_t)wrap_fmt(x, fix ? (A * 65536) / B : A / B, fix ? FMT_I32 : fmt);
        else x->r = (uint32_t)wrap_fmt(x, A % B, fmt);
        return 20;
    case 0x04: case 0x05:   /* ADD, SUB */
        if (flt) { x->r = u_of(op == 4 ? fa + fb : fa - fb); return 8; }
        x->r = (uint32_t)wrap_fmt(x, op == 4 ? A + B : A - B, fmt == FMT_I16 ? FMT_I16 : FMT_I32);
        return 2;
    case 0x06:  /* NEG */
        if (flt) x->r = u_of(-fa);
        else x->r = (uint32_t)wrap_fmt(x, -A, fmt == FMT_I16 ? FMT_I16 : FMT_I32);
        return 2;
    case 0x07:  /* ABS */
        if (flt) x->r = u_of(fa < 0 ? -fa : fa);
        else x->r = (uint32_t)wrap_fmt(x, A < 0 ? -A : A, fmt == FMT_I16 ? FMT_I16 : FMT_I32);
        return 2;
    case 0x08: { /* CMP: R = -1, 0 or 1 as a plain int32 */
        int c = flt ? (fa < fb ? -1 : fa > fb ? 1 : 0) : (A < B ? -1 : A > B ? 1 : 0);
        x->r = (uint32_t)(int32_t)c;
        return 2;
    }
    case 0x09: case 0x0A: { /* SQRT, RSQRT */
        double v = to_d(x->a, fmt);
        if (v < 0 || (op == 0x0A && v == 0)) { x->status |= ST_DOMAIN; x->r = 0; return 20; }
        if (flt) { float s = __builtin_sqrtf(fa); x->r = u_of(op == 0x09 ? s : 1.0f / s); return 20; }
        double s = sqrt_d(v);
        if (op == 0x09) x->r = from_d(x, isint ? floor_d(s) : s, fmt);
        else x->r = from_d(x, 1.0 / s, FMT_FIX);   /* RSQRT of an integer gives 16.16 */
        return 20;
    }
    case 0x0B: case 0x0C: { /* SIN, COS */
        if (flt) {
            double t = (double)fa / (2 * PI) + (op == 0x0C ? 0.25 : 0);
            x->r = u_of((float)sin_turns(t));
            return 8;
        }
        int32_t s = sin_fix((uint32_t)x->a + (op == 0x0C ? 0x4000u : 0));
        x->r = (uint32_t)(fix ? s : s >> 2);         /* integer formats: 2.14 */
        return 8;
    }
    case 0x0D: { /* ATAN2(A = y, B = x) */
        uint32_t t = atan2_turns32(to_d(x->a, fmt), to_d(x->b, fmt));
        if (flt) { double rad = (double)(int32_t)t / 4294967296.0 * 2 * PI; x->r = u_of((float)rad); }
        else x->r = (uint32_t)(int32_t)((int32_t)(t + 0x8000u) >> 16);   /* 65,536 per turn, rounded */
        return 24;
    }
    case 0x0E: case 0x0F: { /* LOG, EXP: float32 and 16.16 only */
        if (isint) { x->status |= ST_DOMAIN; x->r = 0; return 32; }
        double v = to_d(x->a, fmt);
        if (op == 0x0E) {
            if (v <= 0) { x->status |= ST_DOMAIN; x->r = 0; return 32; }
            x->r = from_d(x, log_d(v), fmt);
        } else {
            if (v > 88.7) { x->status |= ST_OVF; x->r = flt ? 0x7F800000u : 0x7FFFFFFFu; return 32; }
            x->r = from_d(x, v < -103 ? 0.0 : exp_d(v), fmt);
        }
        return 32;
    }
    case 0x10:  /* FLOOR */
        if (flt) x->r = u_of((float)floor_d((double)fa));
        else if (fix) x->r = x->a & 0xFFFF0000u;
        else x->r = (uint32_t)(int32_t)A;
        return 2;
    case 0x11: x->r = from_d(x, to_d(x->a, fmt), FMT_I32); return 4;   /* TOINT */
    case 0x12: x->r = from_d(x, to_d(x->a, fmt), FMT_FIX); return 4;   /* TOFIX */
    case 0x13: x->r = u_of((float)to_d(x->a, fmt)); return 4;          /* TOFLT */
    default: return 1;
    }
}

/* ---- matrices -------------------------------------------------------------
 * Slots hold raw words; their meaning follows FMT (16.16 unless FMT is
 * float32). Vectors are columns: v' = M v, translation in elements 3, 7, 11. */
static int mfmt(const mxu *x) { return (x->fmt & 3) == FMT_FLT ? FMT_FLT : FMT_FIX; }

static void mget(const mxu *x, int slot, double *d)
{
    for (int i = 0; i < 16; i++) d[i] = to_d(x->m[slot & 7][i], mfmt(x));
}

static void mput(mxu *x, int slot, const double *d)
{
    for (int i = 0; i < 16; i++) x->m[slot & 7][i] = from_d(x, d[i], mfmt(x));
}

static double angle_turns(const mxu *x, uint32_t raw)
{
    if ((x->fmt & 3) == FMT_FLT) return (double)f_of(raw) / (2 * PI);
    return (double)(raw & 0xFFFF) / 65536.0;
}

static int matrix_op(machine *m, uint8_t op)
{
    mxu *x = &m->mxu;
    double r[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    double a[16], b[16];
    int fmt = mfmt(x);
    x->status &= (uint8_t)~(ST_DIV0 | ST_OVF | ST_DOMAIN);
    switch (op) {
    case 0x20: break;                                               /* MIDENT */
    case 0x21: r[3] = to_d(x->a, fmt); r[7] = to_d(x->b, fmt); r[11] = to_d(x->c, fmt); break;
    case 0x22: r[0] = to_d(x->a, fmt); r[5] = to_d(x->b, fmt); r[10] = to_d(x->c, fmt); break;
    case 0x23: case 0x24: case 0x25: {                              /* MROTX/Y/Z */
        double t = angle_turns(x, x->a), s = sin_turns(t), c = sin_turns(t + 0.25);
        if ((x->fmt & 3) != FMT_FLT) {     /* match the scalar SIN/COS table exactly */
            s = sin_fix(x->a) / 65536.0;
            c = sin_fix(x->a + 0x4000u) / 65536.0;
        }
        if (op == 0x23) { r[5] = c; r[6] = -s; r[9] = s; r[10] = c; }
        else if (op == 0x24) { r[0] = c; r[2] = s; r[8] = -s; r[10] = c; }
        else { r[0] = c; r[1] = -s; r[4] = s; r[5] = c; }
        break;
    }
    case 0x26:                                                      /* MMUL */
        mget(x, x->msel & 15, a); mget(x, x->msel >> 4, b);
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                double s = 0;
                for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
                r[i * 4 + j] = s;
            }
        mput(x, x->mdst, r);
        return 96;
    case 0x27:                                                      /* MTRANSPOSE */
        mget(x, x->msel & 15, a);
        for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) r[i * 4 + j] = a[j * 4 + i];
        mput(x, x->mdst, r);
        return 16;
    case 0x28: {                                                    /* MINVERT (affine) */
        mget(x, x->msel & 15, a);
        double det = a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8])
                   + a[2] * (a[4] * a[9] - a[5] * a[8]);
        if (det == 0) { x->status |= ST_DIV0; return 96; }
        double id = 1.0 / det;
        r[0] = (a[5] * a[10] - a[6] * a[9]) * id;  r[1] = (a[2] * a[9] - a[1] * a[10]) * id;  r[2] = (a[1] * a[6] - a[2] * a[5]) * id;
        r[4] = (a[6] * a[8] - a[4] * a[10]) * id;  r[5] = (a[0] * a[10] - a[2] * a[8]) * id;  r[6] = (a[2] * a[4] - a[0] * a[6]) * id;
        r[8] = (a[4] * a[9] - a[5] * a[8]) * id;   r[9] = (a[1] * a[8] - a[0] * a[9]) * id;   r[10] = (a[0] * a[5] - a[1] * a[4]) * id;
        for (int i = 0; i < 3; i++)
            r[i * 4 + 3] = -(r[i * 4] * a[3] + r[i * 4 + 1] * a[7] + r[i * 4 + 2] * a[11]);
        mput(x, x->mdst, r);
        return 96;
    }
    case 0x29: {                                                    /* MPERSP fov, near, far */
        double t = angle_turns(x, x->a) / 2;
        double s = sin_turns(t), c = sin_turns(t + 0.25);
        double n = to_d(x->b, fmt), f = to_d(x->c, fmt);
        if (s == 0 || n == f) { x->status |= ST_DIV0; return 16; }
        double cot = c / s;
        memset(r, 0, sizeof r);
        r[0] = cot * 3.0 / 4.0;            /* aspect 4:3 */
        r[5] = cot;
        r[10] = (f + n) / (n - f);
        r[11] = 2 * f * n / (n - f);
        r[14] = -1;
        break;
    }
    default: return 1;
    }
    mput(x, x->mdst, r);
    return 16;
}

/* ---- vertex batches --------------------------------------------------------- */
static uint32_t v_addr(uint32_t base, uint32_t off)
{
    uint16_t a = (uint16_t)base;
    uint32_t bank = (base >> 16) & 0xFF;
    if (a >= 0xA000 && a < 0xC000) {
        uint32_t lin = (uint32_t)(a - 0xA000) + off + bank * 0x2000;
        return (0xA000 + (lin & 0x1FFF)) | ((lin >> 13) << 16);
    }
    return (uint16_t)(a + off);
}

static uint32_t rd32(machine *m, uint32_t base, uint32_t off)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)machine_cpu_read(m, v_addr(base, off + (uint32_t)i)) << (8 * i);
    return v;
}

static void run_batch(machine *m)
{
    mxu *x = &m->mxu;
    double mat[16];
    mget(x, (x->vmode >> 4) & 7, mat);
    bool packed = x->vmode & 1;
    for (uint32_t i = 0; i < x->vcount; i++) {
        double v[4];
        if (packed) {
            for (int k = 0; k < 3; k++) {
                uint32_t off = i * 6 + (uint32_t)k * 2;
                int16_t raw = (int16_t)(machine_cpu_read(m, v_addr(x->vsrc, off)) |
                                        (machine_cpu_read(m, v_addr(x->vsrc, off + 1)) << 8));
                v[k] = raw / 256.0;
            }
        } else {
            for (int k = 0; k < 3; k++) v[k] = (int32_t)rd32(m, x->vsrc, i * 12 + (uint32_t)k * 4) / 65536.0;
        }
        v[3] = 1;
        double p[4];
        for (int r = 0; r < 4; r++)
            p[r] = mat[r * 4] * v[0] + mat[r * 4 + 1] * v[1] + mat[r * 4 + 2] * v[2] + mat[r * 4 + 3] * v[3];
        if ((x->vmode & 2) && p[3] != 0) { p[0] /= p[3]; p[1] /= p[3]; p[2] /= p[3]; }
        if (x->vmode & 4) {
            p[0] = (p[0] + 1) * 160;
            p[1] = (1 - p[1]) * 120;
            p[2] = p[2] * 32767;
        }
        for (int k = 0; k < 3; k++) {
            double d = floor_d(p[k] + 0.5);
            int32_t s = d < -32768 ? -32768 : d > 32767 ? 32767 : (int32_t)d;
            uint32_t off = i * 6 + (uint32_t)k * 2;
            machine_cpu_write(m, v_addr(x->vdst, off), (uint8_t)s);
            machine_cpu_write(m, v_addr(x->vdst, off + 1), (uint8_t)((uint16_t)s >> 8));
        }
    }
}

/* ---- registers ------------------------------------------------------------- */
void mxu_reset(machine *m)
{
    memset(&m->mxu, 0, sizeof m->mxu);
    m->mxu.fmt = FMT_FIX;
}

static void wait_batch(machine *m)
{
    mxu *x = &m->mxu;
    if (!x->batch_busy) return;
    if (x->batch_end > m->now + m->stall) m->stall = (uint32_t)(x->batch_end - m->now);
    run_batch(m);
    x->batch_busy = false;
    if (x->batch_irq) machine_raise_irq(m, IRQ_MXU);
}

static void wait_ready(machine *m)
{
    if (m->mxu.ready > m->now + m->stall) m->stall = (uint32_t)(m->mxu.ready - m->now);
}

void mxu_update(machine *m)
{
    mxu *x = &m->mxu;
    if (x->batch_busy && x->batch_end <= m->now) {
        run_batch(m);
        x->batch_busy = false;
        if (x->batch_irq) machine_raise_irq(m, IRQ_MXU);
    }
}

uint64_t mxu_next_event(machine *m)
{
    return m->mxu.batch_busy ? m->mxu.batch_end : UINT64_MAX;
}

static uint8_t byte_of(uint32_t v, int i) { return (uint8_t)(v >> (8 * i)); }
static void set_byte(uint32_t *v, int i, uint8_t b) { *v = (*v & ~(0xFFu << (8 * i))) | ((uint32_t)b << (8 * i)); }

uint8_t mxu_read(machine *m, uint8_t r)
{
    mxu *x = &m->mxu;
    if (r < 0x04) return byte_of(x->a, r);
    if (r < 0x08) return byte_of(x->b, r - 4);
    if (r < 0x0C) { wait_ready(m); return byte_of(x->r, r - 8); }
    if (r >= 0x1C) return byte_of(x->c, r - 0x1C);
    switch (r) {
    case 0x0D: return x->fmt;
    case 0x0E: {
        bool busy = x->batch_busy || x->ready > m->now + m->stall;
        return (uint8_t)(x->status | (busy ? ST_BUSY : 0));
    }
    case 0x0F: return x->msel;
    case 0x10: return x->mdst;
    case 0x11: {
        wait_ready(m);
        uint8_t v = byte_of(x->m[x->mdst & 7][x->mport_pos >> 2], x->mport_pos & 3);
        x->mport_pos = (x->mport_pos + 1) & 63;
        return v;
    }
    case 0x12: case 0x13: case 0x14: return byte_of(x->vsrc, r - 0x12);
    case 0x15: case 0x16: case 0x17: return byte_of(x->vdst, r - 0x15);
    case 0x18: return (uint8_t)x->vcount;
    case 0x19: return (uint8_t)(x->vcount >> 8);
    case 0x1A: return x->vmode;
    default: return 0;
    }
}

void mxu_write(machine *m, uint8_t r, uint8_t v)
{
    mxu *x = &m->mxu;
    if (r < 0x04) { set_byte(&x->a, r, v); return; }
    if (r < 0x08) { set_byte(&x->b, r - 4, v); return; }
    if (r < 0x0C) return;
    if (r >= 0x1C) { set_byte(&x->c, r - 0x1C, v); return; }
    switch (r) {
    case 0x0C: {                            /* OP */
        wait_batch(m);
        wait_ready(m);
        int cost = v >= 0x20 ? matrix_op(m, v) : scalar_op(m, v);
        x->ready = m->now + m->stall + (uint64_t)cost;
        m->prof[PROF_MXU] += (uint64_t)cost;
        break;
    }
    case 0x0D: x->fmt = v & 3; break;
    case 0x0F: x->msel = v; break;
    case 0x10: x->mdst = v & 7; x->mport_pos = 0; break;
    case 0x11: {
        wait_ready(m);
        uint32_t *w = &x->m[x->mdst & 7][x->mport_pos >> 2];
        set_byte(w, x->mport_pos & 3, v);
        x->mport_pos = (x->mport_pos + 1) & 63;
        break;
    }
    case 0x12: case 0x13: case 0x14: set_byte(&x->vsrc, r - 0x12, v); break;
    case 0x15: case 0x16: case 0x17: set_byte(&x->vdst, r - 0x15, v); break;
    case 0x18: x->vcount = (uint16_t)((x->vcount & 0xFF00) | v); break;
    case 0x19: x->vcount = (uint16_t)((x->vcount & 0x00FF) | (v << 8)); break;
    case 0x1A: x->vmode = v; break;
    case 0x1B:                              /* VCTRL */
        if (v & 1) {
            wait_batch(m);
            wait_ready(m);
            x->batch_busy = true;
            x->batch_irq = (v & 2) != 0;
            x->batch_end = m->now + m->stall + 48ull * x->vcount;
            m->prof[PROF_MXU] += 48ull * x->vcount;
        }
        break;
    default: break;
    }
}
