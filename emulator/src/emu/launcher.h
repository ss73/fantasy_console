/* Launcher: the firmware's cart picker. It lists the .cart and .prg files in
 * a folder and draws straight into the frame buffer while the CPU is paused,
 * the way the firmware draws its menus over the screen on the Pico 2. */
#ifndef EMU_LAUNCHER_H
#define EMU_LAUNCHER_H

#include <stddef.h>
#include "ui.h"

typedef struct launcher_entry {
    char file[256];
    char title[33];
    long size;
    bool prg;
    bool network;
    uint8_t *label;             /* 128x96 cover, 8 bpp, or NULL */
} launcher_entry;

typedef struct launcher {
    char dir[1024];
    launcher_entry *items;
    int count, sel, top;
    ui_pad pad;
} launcher;

/* Scans dir. Returns the number of entries, or -1 if it cannot be read. */
int launcher_open(launcher *l, const char *dir);
void launcher_close(launcher *l);

/* Feeds one frame of pad state. Returns the index to launch, or -1. */
int launcher_update(launcher *l, uint16_t pad);

/* Writes the full path of entry i into out. */
void launcher_path(const launcher *l, int i, char *out, size_t n);

void launcher_draw(const launcher *l, ui_fb fb);

#endif
