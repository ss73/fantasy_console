/* System menu: the firmware's overlay, opened with the system button (or
 * Start + Select held for a second). The running program is frozen while it
 * is open and resumes exactly where it stopped. */
#ifndef EMU_SYSMENU_H
#define EMU_SYSMENU_H

#include "ui.h"

typedef enum {
    SM_NONE,            /* nothing to do */
    SM_RESUME,          /* close the menu */
    SM_RESET,           /* restart the program */
    SM_LAUNCHER,        /* quit to the launcher */
    SM_SWAP_PADS,       /* exchange pad slots 1 and 2 */
    SM_FULLSCREEN,      /* info.fullscreen changed */
    SM_VOLUME,          /* info.volume changed */
    SM_NETWORK          /* info.network_allowed changed */
} sysmenu_action;

/* What the menu shows and edits; kept by the frontend. */
typedef struct sysmenu_info {
    char title[33];             /* running program */
    char pad_name[2][32];       /* what feeds each pad slot */
    bool cart_uses_network;     /* declared in the cart header */
    bool network_allowed;
    bool fullscreen;
    int volume;                 /* 0-10 */
} sysmenu_info;

typedef struct sysmenu {
    int page, sel;
    ui_pad pad;
    ui_fb backdrop;             /* the frozen frame, dimmed */
} sysmenu;

void sysmenu_open(sysmenu *s, const uint16_t frame[SCREEN_H][SCREEN_W]);
sysmenu_action sysmenu_update(sysmenu *s, sysmenu_info *info, uint16_t pad);
void sysmenu_draw(const sysmenu *s, const sysmenu_info *info, ui_fb out);

#endif
