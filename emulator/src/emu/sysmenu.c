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

/* Laid out in pixels: the font fills its cells, so lines need a gap between them. */
#define BOX_X   32
#define BOX_Y   36
#define BOX_W   256                     /* 28 characters between 16-pixel margins */
#define BOX_H   168
#define TX      (BOX_X + 16)            /* left edge of the text */
#define BAR_H   27                      /* title bar: page title and program */
#define ITEM_Y  (BOX_Y + BAR_H + 12)    /* first item */
#define ITEM_DY 16                      /* item pitch */
#define LINE_DY 11                      /* pitch of plain text lines */
#define FOOT_Y  (BOX_Y + BOX_H - 15)    /* button hints */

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
    int y = ITEM_Y + i * ITEM_DY;
    if (on) ui_fill(fb, BOX_X + 4, y - 3, BOX_W - 8, 13, UI_SEL);
    ui_text_at(fb, TX, y, label, on ? UI_SELTEXT : UI_TEXT);
    if (value) {
        int x = BOX_X + BOX_W - 16 - 8 * (int)strlen(value);
        ui_text_at(fb, x, y, value, on ? UI_SELTEXT : UI_DIM);
    }
}

/* A plain text line at pixel row y. */
static void line(ui_fb fb, int y, const char *s, uint16_t c)
{
    ui_text_at(fb, TX, y, s, c);
}

void sysmenu_draw(const sysmenu *s, const sysmenu_info *info, ui_fb out)
{
    memcpy(out, s->backdrop, sizeof s->backdrop);
    ui_fill(out, BOX_X, BOX_Y, BOX_W, BOX_H, UI_BACK);
    ui_frame(out, BOX_X, BOX_Y, BOX_W, BOX_H, UI_DIM);
    ui_fill(out, BOX_X + 1, BOX_Y + 1, BOX_W - 2, BAR_H, UI_BAR);

    static const char *titles[] = { "SYSTEM MENU", "CONTROLLERS", "DISPLAY AND AUDIO", "NETWORK", "ABOUT" };
    char title[29];
    snprintf(title, sizeof title, "%s", info->title[0] ? info->title : "NO PROGRAM");
    line(out, BOX_Y + 6, titles[s->page], UI_TEXT);
    line(out, BOX_Y + 6 + LINE_DY, title, UI_DIM);

    char buf[48];
    switch (s->page) {
    case PAGE_MAIN:
        for (int i = 0; i < item_count(PAGE_MAIN); i++) item(out, i, s->sel, main_items[i], NULL);
        break;
    case PAGE_PADS:
        snprintf(buf, sizeof buf, "1: %.24s", info->pad_name[0]);
        line(out, ITEM_Y + 3 * ITEM_DY, buf, UI_DIM);
        snprintf(buf, sizeof buf, "2: %.24s", info->pad_name[1]);
        line(out, ITEM_Y + 3 * ITEM_DY + LINE_DY, buf, UI_DIM);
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
        line(out, ITEM_Y + 3 * ITEM_DY, info->cart_uses_network ? "THE CART SAYS IT USES" : "THE CART DOES NOT DECLARE", UI_DIM);
        line(out, ITEM_Y + 3 * ITEM_DY + LINE_DY, "THE NETWORK.", UI_DIM);
        break;
    default:
        line(out, ITEM_Y, "PICO RETRO CONSOLE", UI_TEXT);
        line(out, ITEM_Y + LINE_DY, "DESKTOP EMULATOR V0", UI_DIM);
        line(out, ITEM_Y + 3 * LINE_DY, "65C02 AT 8 MHZ", UI_DIM);
        line(out, ITEM_Y + 4 * LINE_DY, "VDP, BLITTER, APU,", UI_DIM);
        line(out, ITEM_Y + 5 * LINE_DY, "MXU, MODEM", UI_DIM);
        item(out, 5, 5, "BACK", NULL);
        break;
    }
    line(out, FOOT_Y, "A SELECT  B BACK  < > CHANGE", UI_DIM);
}
