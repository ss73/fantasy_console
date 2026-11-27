/* Debugger: pause, step and breakpoints on the 65C02, with pages for the CPU,
 * memory, video and the other chips, drawn into a 640x480 RGB565 buffer
 * (80 x 60 characters) for a window next to the console's.
 *
 * Keys: Space pause/continue, S step one instruction, N run to the end of
 * the frame, K toggle a breakpoint (at the typed address, or the PC), X
 * clear breakpoints, G go to the typed address, P follow the PC, R / M set
 * the ROM / RAM bank shown in the memory page, Tab or F1-F4 change page,
 * arrows and Page Up/Down scroll. Hex digits type an address. */
#ifndef EMU_DEBUGGER_H
#define EMU_DEBUGGER_H

#include "../core/machine.h"

#define DBG_W 640
#define DBG_H 480

enum {                          /* special keys for debugger_key */
    DBG_KEY_UP = 0x100, DBG_KEY_DOWN, DBG_KEY_PGUP, DBG_KEY_PGDN, DBG_KEY_TAB,
    DBG_KEY_BACKSPACE, DBG_KEY_ESC, DBG_KEY_F1, DBG_KEY_F2, DBG_KEY_F3, DBG_KEY_F4
};

enum { DBG_PAGE_CPU, DBG_PAGE_MEM, DBG_PAGE_VIDEO, DBG_PAGE_CHIPS, DBG_PAGES };

typedef struct debugger {
    int page;
    bool paused;
    uint16_t dis_addr;
    bool follow;                /* the disassembly follows the PC */
    uint16_t mem_addr;
    uint8_t mem_ram_bank, mem_rom_bank;
    char input[5];
    int input_len;
    char status[80];
} debugger;

void debugger_init(debugger *d);
/* Turns breakpoint checks on or off (on while the debugger is shown). */
void debugger_attach(debugger *d, machine *m, bool on);
/* Handles a key: an ASCII character or a DBG_KEY_ value. */
void debugger_key(debugger *d, machine *m, int key);
/* Runs one frame unless paused; pauses at breakpoints. Returns true if the
 * machine ran (so the frontend can play the frame's audio). */
bool debugger_run_frame(debugger *d, machine *m);
void debugger_draw(debugger *d, machine *m, uint16_t buf[DBG_H][DBG_W]);

#endif
