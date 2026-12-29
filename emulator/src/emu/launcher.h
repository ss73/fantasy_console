/* Launcher: the firmware's cart picker. It lists the .cart, .sid and .prg files
 * in a folder, and the folders in it (one level down, as the firmware does in
 * /carts), and draws straight into the frame buffer while the CPU is paused,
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
    bool folder;                /* a folder to open, or ".." back out of one */
    bool network;
    uint8_t *label;             /* 128x96 cover, 8 bpp, or NULL */
} launcher_entry;

typedef struct launcher {
    char dir[1024];             /* the folder shown */
    char root[1024];            /* the folder first opened: dir is it or one of its folders */
    launcher_entry *items;
    int count, sel, top;
    ui_pad pad;
} launcher;

/* Scans dir. Returns the number of entries, or -1 if it cannot be read. A folder
 * of the one opened before is shown as that one's (with ".." back out). */
int launcher_open(launcher *l, const char *dir);
void launcher_close(launcher *l);

/* Feeds one frame of pad state. Returns the index to launch, or -1. A or Start
 * on a folder opens it; B, or A on "..", goes back out. */
int launcher_update(launcher *l, uint16_t pad);

/* Writes the full path of entry i into out. */
void launcher_path(const launcher *l, int i, char *out, size_t n);

void launcher_draw(const launcher *l, ui_fb fb);

#endif
