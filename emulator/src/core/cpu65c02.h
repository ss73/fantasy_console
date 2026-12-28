/* WDC 65C02 interpreter.
 *
 * Portable C99, no host dependencies: the same file is meant to run in the
 * Pico 2 firmware and the desktop emulator. Every instruction returns its
 * documented WDC cycle count, including page-crossing and branch penalties
 * and the extra decimal-mode cycle, so timing is deterministic.
 *
 * Memory goes through two page tables: a page whose entry is set is read or
 * written directly, any other through the read and write callbacks (the I/O
 * page, ROM writes, the vectors). Addresses 0 and 1, the bank registers on
 * this machine, are always written through the callback. With no pages set
 * every access goes through the callbacks. */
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
    /* these four first and together: the interpreter reads them as one word */
    bool irq_line;      /* level-triggered, sampled before each instruction */
    bool nmi_pending;   /* set on a falling edge of NMI */
    bool waiting;       /* WAI executed, waiting for an interrupt */
    bool stopped;       /* STP executed, only reset resumes */
    bool yield;         /* set by a callback: cpu_run returns after this instruction */
    int32_t run_cycles; /* in cpu_run: cycles before the current instruction, for callbacks */

    uint16_t pc;
    uint8_t a, x, y, s, p;

    cpu_read_fn read;
    cpu_write_fn write;
    void *ctx;
    const uint8_t *rpage[256];  /* page n read directly from rpage[n][0..255] when set */
    uint8_t *wpage[256];        /* and written to wpage[n] */
} cpu65c02;

/* Sets up the callbacks and clears the page tables. */
void cpu_init(cpu65c02 *c, cpu_read_fn read, cpu_write_fn write, void *ctx);
void cpu_reset(cpu65c02 *c);
void cpu_nmi(cpu65c02 *c);

/* Executes one instruction (or takes a pending interrupt) and returns the
 * number of CPU cycles it used. While waiting or stopped it returns 1. */
int cpu_step(cpu65c02 *c);

/* Executes instructions until at least `cycles` cycles have passed, a callback
 * sets yield, or the CPU waits or stops; returns the cycles used. The same
 * instructions as cpu_step one at a time, faster: the registers stay local. */
int cpu_run(cpu65c02 *c, int cycles);

#endif
