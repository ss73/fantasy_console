/* Desktop host services shared by the SDL and headless frontends: program
 * loading (.cart, .sid, .prg, raw .bin), the storage backend (cart assets, an
 * asset folder, save files) and the boot handoff to the kernal. */
#ifndef EMU_HOST_H
#define EMU_HOST_H

#include <stdio.h>
#include "../core/machine.h"

#define EMU_MAX_ASSETS 1024
#define EMU_MAX_OPEN   8

typedef struct emu_asset {
    char name[16];
    uint32_t offset, length;        /* offset within the cart file */
} emu_asset;

typedef struct emu_host {
    FILE *cart;                     /* kept open for asset reads */
    emu_asset assets[EMU_MAX_ASSETS];
    int nassets;
    char asset_dir[1024];           /* fallback: loose files in a folder */
    char save_path[1024];
    struct { FILE *f; uint32_t base; bool used; } open[EMU_MAX_OPEN];
    char title[33];
    bool quiet;                     /* suppress DEBUG_OUT echo */
    bool launcher_requested;
    /* Lua personality: the cart's CODE chunk and the running program */
    char *lua_code;
    size_t lua_len;
    uint32_t mus_len, pcm_len;      /* its MUS and PCM chunks, in RAM banks 14-15 and 6-13 */
    struct luacart *lua;
    /* SID personality: the .sid file and its player */
    uint8_t *sid_data;
    uint32_t sid_len;
    struct sidcart *sid;
    void *sid_mem;
    machine *m;
} emu_host;

/* Fills *hi with callbacks bound to h. */
void emu_host_init(emu_host *h, host_if *hi);
void emu_host_close(emu_host *h);

/* Loads the built-in or given kernal into ROM bank 0. Returns 0 on success. */
int emu_load_kernal(machine *m, const char *path, char *err, size_t errlen);

/* Loads a program and arranges for the kernal to start it after reset.
 * path may be NULL (boot to the kernal banner). Returns 0 on success. */
int emu_load_program(machine *m, emu_host *h, const char *path, char *err, size_t errlen);

/* Resets the machine and re-applies the boot handoff of the loaded program. */
void emu_reset(machine *m);

/* Writes the frame buffer as a PNG (RGB, 320x240). Returns 0 on success. */
int emu_write_png(const machine *m, const char *path);
/* Writes any RGB565 image (w x h, row-major) as a PNG. */
int emu_write_png_rgb565(const char *path, const uint16_t *pixels, int w, int h);

/* Converts one RGB565 pixel to 8-bit RGB. */
static inline void rgb565_to_rgb(uint16_t c, uint8_t *r, uint8_t *g, uint8_t *b)
{
    *r = (uint8_t)(((c >> 11) & 31) * 255 / 31);
    *g = (uint8_t)(((c >> 5) & 63) * 255 / 63);
    *b = (uint8_t)((c & 31) * 255 / 31);
}

#endif
