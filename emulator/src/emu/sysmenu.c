/* System menu. See sysmenu.h.
 *
 * Pages follow the spec's list where it applies to the emulator: controller
 * slots, display and audio, network access for the running cart, and system
 * information. Wi-Fi setup, Bluetooth pairing and firmware updates belong to
 * the hardware and are not here. */
#include <stdio.h>
#include <string.h>
#include "sysmenu.h"

enum { PAGE_MAIN, PAGE_PADS, PAGE_AV, PAGE_NET, PAGE_ABOUT };

#define BOX_X   40
#define BOX_Y   40
#define BOX_W   240
#define BOX_H   160
#define COL     (BOX_X / 8 + 2)         /* text column inside the box */
#define ROW     (BOX_Y / 8 + 4)         /* first item row */

static const char *main_items[] = {
    "RESUME", "RESET", "QUIT TO LAUNCHER", "CONTROLLERS", "DISPLAY AND AUDIO", "NETWORK", "ABOUT"
};

static int item_count(int page)
{
    switch (page) {
    case PAGE_MAIN: return (int)(sizeof main_items / sizeof main_items[0]);
    case PAGE_PADS: return 2;           /* swap, back */
    case PAGE_AV: return 3;             /* fullscreen, volume, back */
    case PAGE_NET: return 2;            /* allow, back */
    default: return 1;                  /* back */
    }
}

void sysmenu_open(sysmenu *s, const uint16_t frame[SCREEN_H][SCREEN_W])
{
    memcpy(s->backdrop, frame, sizeof s->backdrop);
    ui_dim(s->backdrop);
    s->page = PAGE_MAIN;
    s->sel = 0;
    ui_pad_reset(&s->pad);      /* the buttons that opened it don't count */
}

static void go(sysmenu *s, int page)
{
    s->page = page;
    s->sel = 0;
}

sysmenu_action sysmenu_update(sysmenu *s, sysmenu_info *info, uint16_t pad)
{
    uint16_t pressed = ui_pad_pressed(&s->pad, pad);
    int n = item_count(s->page);
    if (pressed & PAD_UP) s->sel = (s->sel + n - 1) % n;
    if (pressed & PAD_DOWN) s->sel = (s->sel + 1) % n;
    bool back = (pressed & PAD_B) != 0;
    bool ok = (pressed & (PAD_A | PAD_START)) != 0;
    int dx = (pressed & PAD_RIGHT) ? 1 : (pressed & PAD_LEFT) ? -1 : 0;

    if (back) {
        if (s->page == PAGE_MAIN) return SM_RESUME;
        int from = s->page;
        go(s, PAGE_MAIN);
        s->sel = from == PAGE_PADS ? 3 : from == PAGE_AV ? 4 : from == PAGE_NET ? 5 : 6;
        return SM_NONE;
    }
    switch (s->page) {
    case PAGE_MAIN:
        if (!ok) return SM_NONE;
        switch (s->sel) {
        case 0: return SM_RESUME;
        case 1: return SM_RESET;
        case 2: return SM_LAUNCHER;
        case 3: go(s, PAGE_PADS); return SM_NONE;
        case 4: go(s, PAGE_AV); return SM_NONE;
        case 5: go(s, PAGE_NET); return SM_NONE;
        default: go(s, PAGE_ABOUT); return SM_NONE;
        }
    case PAGE_PADS:
        if (ok && s->sel == 0) return SM_SWAP_PADS;
        break;
    case PAGE_AV:
        if (s->sel == 0 && (ok || dx)) { info->fullscreen = !info->fullscreen; return SM_FULLSCREEN; }
        if (s->sel == 1 && dx) {
            int v = info->volume + dx;
            if (v < 0 || v > 10) return SM_NONE;
            info->volume = v;
            return SM_VOLUME;
        }
        break;
    case PAGE_NET:
        if (s->sel == 0 && (ok || dx)) { info->network_allowed = !info->network_allowed; return SM_NETWORK; }
        break;
    default:
        break;
    }
    if (ok && s->sel == n - 1) {                    /* the Back item */
        int from = s->page;
        go(s, PAGE_MAIN);
        s->sel = from == PAGE_PADS ? 3 : from == PAGE_AV ? 4 : from == PAGE_NET ? 5 : 6;
    }
    return SM_NONE;
}

static void item(ui_fb fb, int i, int sel, const char *label, const char *value)
{
    bool on = i == sel;
    int row = ROW + i * 2;
    if (on) ui_fill(fb, BOX_X + 4, row * 8 - 1, BOX_W - 8, 10, UI_SEL);
    ui_text(fb, COL, row, label, on ? UI_SELTEXT : UI_TEXT);
    if (value) {
        int col = (BOX_X + BOX_W) / 8 - 2 - (int)strlen(value);
        ui_text(fb, col, row, value, on ? UI_SELTEXT : UI_DIM);
    }
}

void sysmenu_draw(const sysmenu *s, const sysmenu_info *info, ui_fb out)
{
    memcpy(out, s->backdrop, sizeof s->backdrop);
    ui_fill(out, BOX_X, BOX_Y, BOX_W, BOX_H, UI_BACK);
    ui_frame(out, BOX_X, BOX_Y, BOX_W, BOX_H, UI_DIM);
    ui_fill(out, BOX_X + 1, BOX_Y + 1, BOX_W - 2, 22, UI_BAR);    /* page title and program */

    static const char *titles[] = { "SYSTEM MENU", "CONTROLLERS", "DISPLAY AND AUDIO", "NETWORK", "ABOUT" };
    ui_text(out, COL, BOX_Y / 8 + 1, titles[s->page], UI_TEXT);
    ui_text(out, COL, BOX_Y / 8 + 2, info->title[0] ? info->title : "NO PROGRAM", UI_DIM);

    char buf[48];
    switch (s->page) {
    case PAGE_MAIN:
        for (int i = 0; i < item_count(PAGE_MAIN); i++) item(out, i, s->sel, main_items[i], NULL);
        break;
    case PAGE_PADS:
        snprintf(buf, sizeof buf, "1: %.24s", info->pad_name[0]);
        ui_text(out, COL, ROW + 6, buf, UI_DIM);
        snprintf(buf, sizeof buf, "2: %.24s", info->pad_name[1]);
        ui_text(out, COL, ROW + 7, buf, UI_DIM);
        item(out, 0, s->sel, "SWAP SLOTS 1 AND 2", NULL);
        item(out, 1, s->sel, "BACK", NULL);
        break;
    case PAGE_AV:
        item(out, 0, s->sel, "FULLSCREEN", info->fullscreen ? "ON" : "OFF");
        snprintf(buf, sizeof buf, "< %d >", info->volume);
        item(out, 1, s->sel, "VOLUME", buf);
        item(out, 2, s->sel, "BACK", NULL);
        break;
    case PAGE_NET:
        item(out, 0, s->sel, "ALLOW THIS CART", info->network_allowed ? "YES" : "NO");
        item(out, 1, s->sel, "BACK", NULL);
        ui_text(out, COL, ROW + 6, info->cart_uses_network ? "THE CART SAYS IT USES" : "THE CART DOES NOT DECLARE", UI_DIM);
        ui_text(out, COL, ROW + 7, "THE NETWORK.", UI_DIM);
        break;
    default:
        ui_text(out, COL, ROW, "PICO RETRO CONSOLE", UI_TEXT);
        ui_text(out, COL, ROW + 1, "DESKTOP EMULATOR V0", UI_DIM);
        ui_text(out, COL, ROW + 3, "65C02 AT 8 MHZ, VDP, BLITTER,", UI_DIM);
        ui_text(out, COL, ROW + 4, "APU, MXU, MODEM", UI_DIM);
        ui_fill(out, BOX_X + 4, (ROW + 8) * 8 - 1, BOX_W - 8, 10, UI_SEL);
        ui_text(out, COL, ROW + 8, "BACK", UI_SELTEXT);
        break;
    }
    ui_text(out, COL, (BOX_Y + BOX_H) / 8 - 2, "A SELECT  B BACK  < > CHANGE", UI_DIM);
}
