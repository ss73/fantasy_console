/* Launcher. See launcher.h. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include "launcher.h"

#define LABEL_W     128
#define LABEL_H     96
#define LIST_ROW    3           /* first text row of the list */
#define LIST_ROWS   23          /* rows 3..25 */
#define LIST_COLS   21          /* title width in the list */
#define PANEL_X     184         /* cover and details on the right */
#define PANEL_Y     24

/* ---- scanning ------------------------------------------------------------ */
static int compare(const void *a, const void *b)
{
    const launcher_entry *x = a, *y = b;
    for (int i = 0;; i++) {
        int cx = tolower((unsigned char)x->title[i]), cy = tolower((unsigned char)y->title[i]);
        if (cx != cy || !cx) return cx - cy;
    }
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }

/* Title and flags from HEAD, cover from LABL; otherwise the file name. */
static void read_cart_info(launcher_entry *e, const char *path)
{
    snprintf(e->title, sizeof e->title, "%.32s", e->file);
    char *dot = strrchr(e->title, '.');
    if (dot) *dot = 0;
    if (e->prg) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint8_t h[8];
    bool first = true;
    while (fread(h, 1, 8, f) == 8) {
        uint32_t len = le32(h + 4);
        long next = ftell(f) + (long)len;
        if (first) {
            uint8_t head[76];
            if (memcmp(h, "HEAD", 4) || len < sizeof head || fread(head, 1, sizeof head, f) != sizeof head ||
                memcmp(head, "RCRT", 4)) break;
            e->network = (head[6] & 1) != 0;
            if (head[8]) { memcpy(e->title, head + 8, 32); e->title[32] = 0; }
            first = false;
        } else if (!memcmp(h, "LABL", 4) && len >= LABEL_W * LABEL_H) {
            e->label = malloc(LABEL_W * LABEL_H);
            if (e->label && fread(e->label, 1, LABEL_W * LABEL_H, f) != LABEL_W * LABEL_H) {
                free(e->label);
                e->label = NULL;
            }
            break;
        }
        if (fseek(f, next, SEEK_SET) != 0) break;
    }
    fclose(f);
}

int launcher_open(launcher *l, const char *dir)
{
    launcher_close(l);
    snprintf(l->dir, sizeof l->dir, "%s", dir);
    size_t len = strlen(l->dir);
    while (len > 1 && l->dir[len - 1] == '/') l->dir[--len] = 0;

    DIR *d = opendir(l->dir);
    if (!d) return -1;
    int cap = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        const char *dot = strrchr(de->d_name, '.');
        if (de->d_name[0] == '.' || !dot) continue;
        bool cart = !strcmp(dot, ".cart"), prg = !strcmp(dot, ".prg");
        if (!cart && !prg) continue;
        if (strlen(de->d_name) >= sizeof l->items[0].file) continue;
        if (l->count == cap) {
            cap = cap ? cap * 2 : 32;
            launcher_entry *n = realloc(l->items, (size_t)cap * sizeof *n);
            if (!n) break;
            l->items = n;
        }
        launcher_entry *e = &l->items[l->count++];
        memset(e, 0, sizeof *e);
        strcpy(e->file, de->d_name);
        e->prg = prg;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", l->dir, e->file);
        struct stat st;
        e->size = stat(path, &st) == 0 ? (long)st.st_size : 0;
        read_cart_info(e, path);
    }
    closedir(d);
    if (l->count) qsort(l->items, (size_t)l->count, sizeof *l->items, compare);
    l->sel = l->top = 0;
    ui_pad_reset(&l->pad);      /* ignore buttons already held when it opens */
    return l->count;
}

void launcher_close(launcher *l)
{
    for (int i = 0; i < l->count; i++) free(l->items[i].label);
    free(l->items);
    l->items = NULL;
    l->count = 0;
}

void launcher_path(const launcher *l, int i, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", l->dir, l->items[i].file);
}

/* ---- input ----------------------------------------------------------------- */
int launcher_update(launcher *l, uint16_t pad)
{
    uint16_t pressed = ui_pad_pressed(&l->pad, pad);
    if (!l->count) return -1;

    int move = 0;
    if (pressed & PAD_UP) move = -1;
    if (pressed & PAD_DOWN) move = 1;
    if (pressed & (PAD_LEFT | PAD_L)) move = -LIST_ROWS;
    if (pressed & (PAD_RIGHT | PAD_R)) move = LIST_ROWS;
    if (move) {
        l->sel += move;
        if (l->sel < 0) l->sel = move == -1 ? l->count - 1 : 0;      /* wrap on single steps */
        if (l->sel >= l->count) l->sel = move == 1 ? 0 : l->count - 1;
    }
    if (l->sel < l->top) l->top = l->sel;
    if (l->sel >= l->top + LIST_ROWS) l->top = l->sel - LIST_ROWS + 1;

    if (pressed & (PAD_A | PAD_START)) return l->sel;
    return -1;
}

/* ---- drawing ----------------------------------------------------------------- */
/* Right-hand panel: cover image and details of the selected entry. */
static void draw_panel(const launcher_entry *e, ui_fb fb)
{
    ui_frame(fb, PANEL_X - 1, PANEL_Y - 1, LABEL_W + 2, LABEL_H + 2, UI_DIM);
    if (e->label) {
        for (int y = 0; y < LABEL_H; y++)
            for (int x = 0; x < LABEL_W; x++) fb[PANEL_Y + y][PANEL_X + x] = ui_palette(e->label[y * LABEL_W + x]);
    } else {
        ui_text(fb, PANEL_X / 8 + 4, (PANEL_Y + LABEL_H / 2) / 8 - 1, "NO COVER", UI_DIM);
    }

    /* title, wrapped onto up to three 16-column lines at word breaks */
    int col = PANEL_X / 8, row = (PANEL_Y + LABEL_H) / 8 + 2;
    const char *t = e->title;
    for (int line = 0; line < 3 && *t; line++) {
        while (*t == ' ') t++;
        int len = (int)strlen(t);
        int take = len <= 16 ? len : 16;
        if (len > 16) {
            for (int k = 16; k > 0; k--) if (t[k] == ' ') { take = k; break; }
        }
        char buf[17];
        snprintf(buf, sizeof buf, "%.*s", take, t);
        ui_text(fb, col, row + line, buf, UI_TEXT);
        t += take;
    }
    char info[40];
    if (e->size >= 10 * 1024) snprintf(info, sizeof info, "%s %ldK", e->prg ? "PROGRAM" : "CART", e->size / 1024);
    else snprintf(info, sizeof info, "%s %ldB", e->prg ? "PROGRAM" : "CART", e->size);
    ui_text(fb, col, row + 4, info, UI_DIM);
    if (e->network) ui_text(fb, col, row + 5, "USES THE NETWORK", UI_DIM);
}

void launcher_draw(const launcher *l, ui_fb fb)
{
    ui_fill(fb, 0, 0, SCREEN_W, SCREEN_H, UI_BACK);
    ui_fill(fb, 0, 0, SCREEN_W, 16, UI_BAR);
    ui_text(fb, 1, 0, "PICO RETRO CONSOLE", UI_TEXT);
    char line[64];
    snprintf(line, sizeof line, "%d CART%s", l->count, l->count == 1 ? "" : "S");
    ui_text(fb, 39 - (int)strlen(line), 0, line, UI_DIM);

    /* folder, trimmed from the left to fit */
    const char *dir = l->dir;
    size_t dl = strlen(dir);
    if (dl > 38) dir += dl - 38;
    ui_text(fb, 1, 1, dir, UI_DIM);

    if (!l->count) ui_text(fb, 1, LIST_ROW + 1, "NO .CART OR .PRG FILES HERE.", UI_TEXT);
    for (int r = 0; r < LIST_ROWS && l->top + r < l->count; r++) {
        int i = l->top + r;
        bool sel = i == l->sel;
        if (sel) ui_fill(fb, 0, (LIST_ROW + r) * 8, (LIST_COLS + 1) * 8, 8, UI_SEL);
        snprintf(line, sizeof line, "%-*.*s", LIST_COLS - 1, LIST_COLS - 1, l->items[i].title);
        ui_text(fb, 1, LIST_ROW + r, line, sel ? UI_SELTEXT : UI_TEXT);
    }
    if (l->top > 0) ui_text(fb, LIST_COLS, LIST_ROW, "^", UI_DIM);
    if (l->top + LIST_ROWS < l->count) ui_text(fb, LIST_COLS, LIST_ROW + LIST_ROWS - 1, "V", UI_DIM);
    if (l->count) draw_panel(&l->items[l->sel], fb);

    ui_fill(fb, 0, SCREEN_H - 16, SCREEN_W, 16, UI_BAR);
    ui_text(fb, 1, 28, "UP/DOWN CHOOSE   A OR START RUN", UI_TEXT);
    ui_text(fb, 1, 29, "KEYS: ARROWS, X OR RETURN. F1 RETURNS", UI_DIM);
}
