/* Launcher. See launcher.h. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include "launcher.h"
#include "sidcart.h"

#define LABEL_W     128
#define LABEL_H     96
/* Laid out in pixels: the font fills its cells, so lines need a gap between them. */
#define BAR_H       26          /* title bar and hint bar */
#define LINE_DY     11          /* pitch of plain text lines */
#define LIST_Y      (BAR_H + 10)    /* first list entry */
#define LIST_DY     12          /* list pitch */
#define LIST_ROWS   14
#define LIST_COLS   21          /* title width in the list */
#define PANEL_X     184         /* cover and details on the right */
#define PANEL_Y     (BAR_H + 8)

/* ---- scanning ------------------------------------------------------------ */
static int compare(const void *a, const void *b)      /* "..", folders, then by title */
{
    const launcher_entry *x = a, *y = b;
    bool xu = !strcmp(x->file, ".."), yu = !strcmp(y->file, "..");
    if (xu != yu) return xu ? -1 : 1;
    if (x->folder != y->folder) return x->folder ? -1 : 1;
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
    uint8_t sid[0x76];                      /* a C64 tune: its title */
    char title[33];
    if (fread(sid, 1, sizeof sid, f) == sizeof sid && sidcart_title(sid, sizeof sid, title)) {
        if (title[0]) snprintf(e->title, sizeof e->title, "%s", title);
        fclose(f);
        return;
    }
    rewind(f);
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

static launcher_entry *add(launcher *l, int *cap, const char *file)
{
    if (l->count == *cap) {
        *cap = *cap ? *cap * 2 : 32;
        launcher_entry *n = realloc(l->items, (size_t)*cap * sizeof *n);
        if (!n) return NULL;
        l->items = n;
    }
    launcher_entry *e = &l->items[l->count++];
    memset(e, 0, sizeof *e);
    snprintf(e->file, sizeof e->file, "%s", file);
    return e;
}

int launcher_open(launcher *l, const char *dir)
{
    launcher_close(l);
    char want[sizeof l->dir];
    snprintf(want, sizeof want, "%s", dir);
    size_t len = strlen(want);
    while (len > 1 && want[len - 1] == '/') want[--len] = 0;
    DIR *d = opendir(want);
    if (!d) return -1;
    snprintf(l->dir, sizeof l->dir, "%s", want);
    size_t rl = strlen(l->root);                /* one of the first folder's folders, or a new one */
    bool inner = rl && !strncmp(l->dir, l->root, rl) && l->dir[rl] == '/' && !strchr(l->dir + rl + 1, '/');
    if (!inner) snprintf(l->root, sizeof l->root, "%s", l->dir);
    int cap = 0;
    launcher_entry *e;
    if (inner && (e = add(l, &cap, "..")) != NULL) {
        e->folder = true;
        snprintf(e->title, sizeof e->title, "..");
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof l->items[0].file) continue;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", l->dir, de->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (inner || strlen(de->d_name) > 31) continue;     /* one level, as on the card */
            if ((e = add(l, &cap, de->d_name)) == NULL) break;
            e->folder = true;
            snprintf(e->title, sizeof e->title, "%.31s/", de->d_name);
            continue;
        }
        const char *dot = strrchr(de->d_name, '.');
        if (!dot) continue;
        bool cart = !strcmp(dot, ".cart") || !strcmp(dot, ".sid"), prg = !strcmp(dot, ".prg");
        if (!cart && !prg) continue;
        if ((e = add(l, &cap, de->d_name)) == NULL) break;
        e->prg = prg;
        e->size = (long)st.st_size;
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

/* Back out of a folder, to the entry for it */
static void go_back(launcher *l)
{
    char from[256];
    const char *slash = strrchr(l->dir, '/');
    snprintf(from, sizeof from, "%s", slash ? slash + 1 : l->dir);
    char up[sizeof l->root];
    snprintf(up, sizeof up, "%s", l->root);
    if (launcher_open(l, up) < 0) return;
    for (int i = 0; i < l->count; i++)
        if (l->items[i].folder && !strcmp(l->items[i].file, from)) l->sel = i;
    if (l->sel >= LIST_ROWS) l->top = l->sel - LIST_ROWS + 1;
}

/* ---- input ----------------------------------------------------------------- */
int launcher_update(launcher *l, uint16_t pad)
{
    uint16_t pressed = ui_pad_pressed(&l->pad, pad);
    bool inner = strcmp(l->dir, l->root) != 0;
    if (inner && (pressed & PAD_B)) { go_back(l); return -1; }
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

    if (pressed & (PAD_A | PAD_START)) {
        const launcher_entry *e = &l->items[l->sel];
        if (!e->folder) return l->sel;
        if (!strcmp(e->file, "..")) { go_back(l); return -1; }
        char path[1400];
        launcher_path(l, l->sel, path, sizeof path);
        launcher_open(l, path);
    }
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
        ui_text_at(fb, PANEL_X + (LABEL_W - 8 * 8) / 2, PANEL_Y + LABEL_H / 2 - 4, "NO COVER", UI_DIM);
    }

    /* title, wrapped onto up to three 16-column lines at word breaks */
    int x = PANEL_X, y = PANEL_Y + LABEL_H + 12;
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
        ui_text_at(fb, x, y + line * LINE_DY, buf, UI_TEXT);
        t += take;
    }
    if (e->folder) {
        ui_text_at(fb, x, y + 3 * LINE_DY + 5, strcmp(e->file, "..") ? "FOLDER" : "BACK", UI_DIM);
        return;
    }
    char info[40];
    if (e->size >= 10 * 1024) snprintf(info, sizeof info, "%s %ldK", e->prg ? "PROGRAM" : "CART", e->size / 1024);
    else snprintf(info, sizeof info, "%s %ldB", e->prg ? "PROGRAM" : "CART", e->size);
    ui_text_at(fb, x, y + 3 * LINE_DY + 5, info, UI_DIM);
    if (e->network) ui_text_at(fb, x, y + 4 * LINE_DY + 5, "USES THE NETWORK", UI_DIM);
}

void launcher_draw(const launcher *l, ui_fb fb)
{
    ui_fill(fb, 0, 0, SCREEN_W, SCREEN_H, UI_BACK);
    ui_fill(fb, 0, 0, SCREEN_W, BAR_H, UI_BAR);
    ui_text_at(fb, 8, 4, "PICO RETRO CONSOLE", UI_TEXT);
    char line[64];
    int carts = 0;
    for (int i = 0; i < l->count; i++) carts += !l->items[i].folder;
    snprintf(line, sizeof line, "%d CART%s", carts, carts == 1 ? "" : "S");
    ui_text_at(fb, SCREEN_W - 8 - 8 * (int)strlen(line), 4, line, UI_DIM);

    /* folder, trimmed from the left to fit */
    const char *dir = l->dir;
    size_t dl = strlen(dir);
    if (dl > 38) dir += dl - 38;
    ui_text_at(fb, 8, 4 + LINE_DY, dir, UI_DIM);

    if (!l->count) ui_text_at(fb, 8, LIST_Y + LIST_DY, "NO CARTS HERE.", UI_TEXT);
    for (int r = 0; r < LIST_ROWS && l->top + r < l->count; r++) {
        int i = l->top + r;
        bool sel = i == l->sel;
        int y = LIST_Y + r * LIST_DY;
        if (sel) ui_fill(fb, 0, y - 2, (LIST_COLS + 1) * 8, LIST_DY, UI_SEL);
        snprintf(line, sizeof line, "%-*.*s", LIST_COLS - 1, LIST_COLS - 1, l->items[i].title);
        ui_text_at(fb, 8, y, line, sel ? UI_SELTEXT : UI_TEXT);
    }
    if (l->top > 0) ui_text_at(fb, LIST_COLS * 8, LIST_Y, "^", UI_DIM);
    if (l->top + LIST_ROWS < l->count) ui_text_at(fb, LIST_COLS * 8, LIST_Y + (LIST_ROWS - 1) * LIST_DY, "V", UI_DIM);
    if (l->count) draw_panel(&l->items[l->sel], fb);

    ui_fill(fb, 0, SCREEN_H - BAR_H, SCREEN_W, BAR_H, UI_BAR);
    ui_text_at(fb, 8, SCREEN_H - BAR_H + 4, strcmp(l->dir, l->root) ? "UP/DOWN CHOOSE  A RUN  B BACK" :
               "UP/DOWN CHOOSE   A OR START RUN", UI_TEXT);
    ui_text_at(fb, 8, SCREEN_H - BAR_H + 4 + LINE_DY, "KEYS: ARROWS, X OR RETURN. F1 RETURNS", UI_DIM);
}
