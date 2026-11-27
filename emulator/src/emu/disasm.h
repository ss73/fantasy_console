/* 65C02 disassembler for the debugger. */
#ifndef EMU_DISASM_H
#define EMU_DISASM_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t (*disasm_peek)(void *ctx, uint16_t addr);

/* Writes "LDA $1234,X" style text for the instruction at addr into out.
 * Returns the instruction's length in bytes (1-3). */
int disasm(uint16_t addr, disasm_peek peek, void *ctx, char *out, size_t n);

#endif
