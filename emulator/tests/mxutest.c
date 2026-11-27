/* MXU checks: scalar results against known values, through the I/O page. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../src/core/machine.h"

static machine *m;
static int fails;

static void wr(uint16_t a, uint8_t v) { m->cpu.write(m, a, v); }
static uint8_t rd(uint16_t a) { return m->cpu.read(m, a); }
static void set32(uint16_t a, uint32_t v) { for (int i = 0; i < 4; i++) wr((uint16_t)(a + i), (uint8_t)(v >> (8 * i))); }
static uint32_t get32(uint16_t a) { uint32_t v = 0; for (int i = 0; i < 4; i++) v |= (uint32_t)rd((uint16_t)(a + i)) << (8 * i); return v; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static uint32_t op(int fmt, uint8_t code, uint32_t a, uint32_t b)
{
    wr(0x9F8D, (uint8_t)fmt);
    set32(0x9F80, a);
    set32(0x9F84, b);
    wr(0x9F8C, code);
    return get32(0x9F88);
}

static void expect_f(const char *what, float got, double want, double tol)
{
    if (fabs(got - want) > tol) { printf("FAIL %-28s got %.9g want %.9g\n", what, got, want); fails++; }
}

static void expect_i(const char *what, int32_t got, int32_t want)
{
    if (got != want) { printf("FAIL %-28s got %d want %d\n", what, got, want); fails++; }
}

int main(void)
{
    m = machine_create(NULL);
    const double pi = 3.14159265358979323846;

    expect_i("int16 MUL 300*-200", (int32_t)op(0, 0x01, 300, (uint32_t)-200), -60000);
    expect_i("int32 DIV 1000/7", (int32_t)op(1, 0x02, 1000, 7), 142);
    expect_i("int32 MOD -7%3", (int32_t)op(1, 0x03, (uint32_t)-7, 3), -1);
    expect_i("fix MUL 1.5*2.5", (int32_t)op(2, 0x01, 0x18000, 0x28000), 0x3C000);
    expect_i("fix DIV 1/4", (int32_t)op(2, 0x02, 0x10000, 0x40000), 0x4000);
    expect_i("fix SQRT 2", (int32_t)op(2, 0x09, 0x20000, 0), 92682);
    expect_i("fix SIN quarter turn", (int32_t)op(2, 0x0B, 0x4000, 0), 65536);
    expect_i("fix COS half turn", (int32_t)op(2, 0x0C, 0x8000, 0), -65536);
    expect_i("fix SIN 5461/65536 turn", (int32_t)op(2, 0x0B, 0x1555, 0), 32766);   /* 0.49997 */
    expect_i("fix ATAN2(1,1) = 1/8 turn", (int32_t)op(2, 0x0D, 0x10000, 0x10000), 0x2000);
    expect_i("fix ATAN2(1,-1) = 3/8 turn", (int32_t)op(2, 0x0D, 0x10000, (uint32_t)-0x10000), 0x6000);
    expect_i("fix FLOOR -1.5", (int32_t)op(2, 0x10, (uint32_t)-0x18000, 0), -0x20000);
    expect_i("CMP 3 vs 5", (int32_t)op(1, 0x08, 3, 5), -1);

    expect_f("float ADD", bitsf(op(3, 0x04, fbits(1.25f), fbits(2.5f))), 3.75, 0);
    expect_f("float DIV 1/3", bitsf(op(3, 0x02, fbits(1.0f), fbits(3.0f))), 1.0f / 3.0f, 0);
    expect_f("float SIN pi/6", bitsf(op(3, 0x0B, fbits((float)(pi / 6)), 0)), 0.5, 2e-7);
    expect_f("float COS 2", bitsf(op(3, 0x0C, fbits(2.0f), 0)), cos(2.0), 2e-7);
    expect_f("float SIN -100", bitsf(op(3, 0x0B, fbits(-100.0f), 0)), sin(-100.0), 4e-6);
    expect_f("float ATAN2(1,0)", bitsf(op(3, 0x0D, fbits(1.0f), fbits(0.0f))), pi / 2, 2e-7);
    expect_f("float LOG 10", bitsf(op(3, 0x0E, fbits(10.0f), 0)), log(10.0), 3e-7);
    expect_f("float EXP 1", bitsf(op(3, 0x0F, fbits(1.0f), 0)), exp(1.0), 3e-7);
    expect_f("float EXP -5.5", bitsf(op(3, 0x0F, fbits(-5.5f), 0)), exp(-5.5), 1e-9);
    expect_f("float RSQRT 4", bitsf(op(3, 0x0A, fbits(4.0f), 0)), 0.5, 0);
    expect_f("fix LOG 2", (int32_t)op(2, 0x0E, 0x20000, 0) / 65536.0, log(2.0), 1.0 / 65536);

    op(1, 0x02, 5, 0);
    expect_i("DIV by zero sets STATUS bit 0", rd(0x9F8E) & 1, 1);
    op(3, 0x0E, fbits(-1.0f), 0);
    expect_i("LOG -1 sets domain error", (rd(0x9F8E) >> 2) & 1, 1);

    printf("mxutest: %s (%d failure%s)\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    machine_destroy(m);
    return fails ? 1 : 0;
}
