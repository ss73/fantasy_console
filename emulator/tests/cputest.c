/* Runs Klaus Dormann's 6502/65C02 functional tests against the CPU core.
 * Each test is a 64 KB image started at $0400; it ends in a "JMP *" trap,
 * which is a pass only at the documented success address. */
#include <stdio.h>
#include <stdlib.h>
#include "../src/core/cpu65c02.h"

static uint8_t mem[65536];

static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return mem[a]; }
static void wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; mem[a] = v; }

static int run(const char *path, uint16_t success)
{
    FILE *f = fopen(path, "rb");
    if (!f) { printf("%s: cannot open\n", path); return 1; }
    size_t n = fread(mem, 1, sizeof mem, f);
    fclose(f);
    if (n != sizeof mem) { printf("%s: short file\n", path); return 1; }

    cpu65c02 c;
    cpu_init(&c, rd, wr, NULL);
    c.pc = 0x0400;
    unsigned long long cycles = 0, instructions = 0;
    for (;;) {
        uint16_t pc = c.pc;
        cycles += (unsigned)cpu_step(&c);
        instructions++;
        if (c.pc == pc) break;                  /* trap: JMP * or branch to self */
        if (instructions > 200000000ULL) { printf("%s: no trap after 200M instructions\n", path); return 1; }
    }
    int ok = c.pc == success;
    printf("%-45s %s at $%04X  (%llu instructions, %llu cycles)\n", path, ok ? "PASS" : "FAIL", c.pc, instructions, cycles);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "tests/data";
    char a[512], b[512];
    snprintf(a, sizeof a, "%s/6502_functional_test.bin", dir);
    snprintf(b, sizeof b, "%s/65C02_extended_opcodes_test.bin", dir);
    int fails = run(a, 0x3469);
    fails += run(b, 0x24F1);
    return fails ? EXIT_FAILURE : EXIT_SUCCESS;
}
