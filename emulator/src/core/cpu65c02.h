/* WDC 65C02 interpreter.
 *
 * Portable C99, no host dependencies: the same file is meant to run in the
 * Pico 2 firmware and the desktop emulator. Every instruction returns its
 * documented WDC cycle count, including page-crossing and branch penalties
 * and the extra decimal-mode cycle, so timing is deterministic. */
#ifndef CPU65C02_H
#define CPU65C02_H

#include <stdint.h>
#include <stdbool.h>

enum {
    FLAG_C = 0x01, FLAG_Z = 0x02, FLAG_I = 0x04, FLAG_D = 0x08,
    FLAG_B = 0x10, FLAG_U = 0x20, FLAG_V = 0x40, FLAG_N = 0x80
};

typedef uint8_t (*cpu_read_fn)(void *ctx, uint16_t addr);
typedef void (*cpu_write_fn)(void *ctx, uint16_t addr, uint8_t value);

typedef struct cpu65c02 {
    uint16_t pc;
    uint8_t a, x, y, s, p;

    bool irq_line;      /* level-triggered, sampled before each instruction */
    bool nmi_pending;   /* set on a falling edge of NMI */
    bool waiting;       /* WAI executed, waiting for an interrupt */
    bool stopped;       /* STP executed, only reset resumes */

    cpu_read_fn read;
    cpu_write_fn write;
    void *ctx;
} cpu65c02;

void cpu_init(cpu65c02 *c, cpu_read_fn read, cpu_write_fn write, void *ctx);
void cpu_reset(cpu65c02 *c);
void cpu_nmi(cpu65c02 *c);

/* Executes one instruction (or takes a pending interrupt) and returns the
 * number of CPU cycles it used. While waiting or stopped it returns 1. */
int cpu_step(cpu65c02 *c);

#endif
