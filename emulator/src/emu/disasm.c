/* 65C02 disassembler. See disasm.h; tables from rom/gen_disasm.py, which
 * checks them against ca65. */
#include <stdio.h>
#include <string.h>
#include "disasm.h"
#include "disasm_tables.h"

int disasm(uint16_t addr, disasm_peek peek, void *ctx, char *out, size_t n)
{
    uint8_t op = peek(ctx, addr);
    int mode = op_mode[op];
    int len = am_length[mode];
    uint8_t b1 = peek(ctx, (uint16_t)(addr + 1)), b2 = peek(ctx, (uint16_t)(addr + 2));

    char operand[24] = "";
    const char *f = am_format[mode];
    size_t o = 0;
    while (*f && o < sizeof operand - 6) {
        if (!strncmp(f, "nnnn", 4)) { o += (size_t)snprintf(operand + o, sizeof operand - o, "%04X", b1 | (b2 << 8)); f += 4; }
        else if (!strncmp(f, "nn", 2)) { o += (size_t)snprintf(operand + o, sizeof operand - o, "%02X", b1); f += 2; }
        else if (!strncmp(f, "rr", 2)) {
            /* branch target: zero-page-and-branch has its offset in the third byte */
            int8_t off = (int8_t)(mode == AM_ZPREL ? b2 : b1);
            o += (size_t)snprintf(operand + o, sizeof operand - o, "%04X", (uint16_t)(addr + len + off));
            f += 2;
        } else operand[o++] = *f++;
    }
    operand[o] = 0;
    snprintf(out, n, "%-4s %s", op_name[op], operand);
    return len;
}
