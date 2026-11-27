/* BASIC files on the desktop. See basicfs.h.
 *
 * Names are matched without regard to case. Reading tries the name as
 * given, then with .prg, then with .bas; writing adds .prg when the name
 * has no extension. Names cannot contain path separators. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include "basicfs.h"
#include "host.h"

#ifdef WITH_BASIC
extern const unsigned char basic_rom[];
extern const unsigned int basic_rom_len;
#endif

#define MAX_FILES 8

static struct {
    FILE *f;
    char *mem;                  /* directory listing held in memory */
    uint32_t len;
    bool used;
} files[MAX_FILES];

static char basic_dir_override[1024];
static char pending_program[1200];
static bool program_requested;

void emu_load_basic(machine *m)
{
#ifdef WITH_BASIC
    machine_load_rom_bank(m, 2, basic_rom, basic_rom_len);
#else
    (void)m;                                /* built without BASIC: bank 2 stays empty */
#endif
}

void emu_set_basic_dir(const char *dir)
{
    snprintf(basic_dir_override, sizeof basic_dir_override, "%s", dir ? dir : "");
}

int emu_take_program_request(char *path, size_t n)
{
    if (!program_requested) return 0;
    program_requested = false;
    snprintf(path, n, "%s", pending_program);
    return 1;
}

static void basic_dir(const emu_host *h, char *out, size_t n)
{
    if (basic_dir_override[0]) snprintf(out, n, "%s", basic_dir_override);
    else if (h->asset_dir[0]) snprintf(out, n, "%s/basic", h->asset_dir);
    else snprintf(out, n, "basic");
}

static bool safe_name(const char *name)
{
    if (!name[0] || name[0] == '.') return false;
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\' || (unsigned char)*p < 32) return false;
    return true;
}

/* Finds want (case-insensitive) in dir; writes the full path. */
static bool find_in(const char *dir, const char *want, char *path, size_t n)
{
    DIR *d = opendir(dir);
    if (!d) return false;
    struct dirent *e;
    bool found = false;
    while ((e = readdir(d)) != NULL) {
        if (strcasecmp(e->d_name, want) == 0) {
            snprintf(path, n, "%s/%s", dir, e->d_name);
            struct stat st;
            found = stat(path, &st) == 0 && S_ISREG(st.st_mode);
            if (found) break;
        }
    }
    closedir(d);
    return found;
}

static bool find_with_ext(const char *dir, const char *name, const char *const *exts, char *path, size_t n)
{
    char want[300];
    for (int i = 0; exts[i]; i++) {
        snprintf(want, sizeof want, "%s%s", name, exts[i]);
        if (find_in(dir, want, path, n)) return true;
    }
    return false;
}

static int slot(void)
{
    for (int i = 0; i < MAX_FILES; i++) if (!files[i].used) return i;
    return -1;
}

static int cmp_names(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* The folder listing as text, one "NAME    SIZE" line per file. */
static char *listing(const char *dir, uint32_t *len)
{
    char *names[256];
    long sizes[256];
    int count = 0;
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && count < 256) {
            if (e->d_name[0] == '.') continue;
            char path[1400];
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
            struct stat st;
            if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            names[count] = malloc(strlen(e->d_name) + 1 + sizeof(long));
            if (!names[count]) break;
            strcpy(names[count], e->d_name);
            sizes[count] = (long)st.st_size;
            count++;
        }
        closedir(d);
    }
    /* sort names, carrying sizes along */
    for (int i = 0; i < count; i++) memcpy(names[i] + strlen(names[i]) + 1, &sizes[i], sizeof(long));
    qsort(names, (size_t)count, sizeof names[0], cmp_names);

    size_t cap = 64 + (size_t)count * 40, used = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    for (int i = 0; i < count; i++) {
        long size;
        memcpy(&size, names[i] + strlen(names[i]) + 1, sizeof(long));
        used += (size_t)snprintf(out + used, cap - used, "%-24.24s %7ld\r", names[i], size);
        free(names[i]);
    }
    used += (size_t)snprintf(out + used, cap - used, "%d FILE%s\r", count, count == 1 ? "" : "S");
    *len = (uint32_t)used;
    return out;
}

static int cb_file_open(void *ctx, const char *name, int mode, uint32_t *size)
{
    emu_host *h = ctx;
    char dir[1100], path[1400];
    basic_dir(h, dir, sizeof dir);
    int s = slot();
    if (s < 0) return -1;

    if (mode == 2) {
        files[s].mem = listing(dir, &files[s].len);
        if (!files[s].mem) return -1;
        files[s].f = NULL;
        files[s].used = true;
        *size = files[s].len;
        return s;
    }
    if (!safe_name(name)) return -1;
    if (mode == 0) {
        static const char *const exts[] = { "", ".prg", ".bas", NULL };
        if (!find_with_ext(dir, name, exts, path, sizeof path)) return -1;
        FILE *f = fopen(path, "rb");
        if (!f) return -1;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        files[s].f = f;
        files[s].mem = NULL;
        files[s].used = true;
        *size = n < 0 ? 0 : (uint32_t)n;
        return s;
    }
    /* mode 1: create or truncate; reuse an existing file's spelling */
    mkdir(dir, 0755);
    char want[300];
    snprintf(want, sizeof want, "%s%s", name, strchr(name, '.') ? "" : ".prg");
    if (!find_in(dir, want, path, sizeof path)) snprintf(path, sizeof path, "%s/%s", dir, want);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    files[s].f = f;
    files[s].mem = NULL;
    files[s].used = true;
    *size = 0;
    return s;
}

static uint32_t cb_file_read(void *ctx, int handle, uint32_t pos, uint8_t *dst, uint32_t len)
{
    (void)ctx;
    if (handle < 0 || handle >= MAX_FILES || !files[handle].used) return 0;
    if (files[handle].mem) {
        if (pos >= files[handle].len) return 0;
        if (len > files[handle].len - pos) len = files[handle].len - pos;
        memcpy(dst, files[handle].mem + pos, len);
        return len;
    }
    if (fseek(files[handle].f, (long)pos, SEEK_SET) != 0) return 0;
    return (uint32_t)fread(dst, 1, len, files[handle].f);
}

static uint32_t cb_file_write(void *ctx, int handle, const uint8_t *src, uint32_t len)
{
    (void)ctx;
    if (handle < 0 || handle >= MAX_FILES || !files[handle].used || !files[handle].f) return 0;
    return (uint32_t)fwrite(src, 1, len, files[handle].f);
}

static void cb_file_close(void *ctx, int handle)
{
    (void)ctx;
    if (handle < 0 || handle >= MAX_FILES || !files[handle].used) return;
    if (files[handle].f) fclose(files[handle].f);
    free(files[handle].mem);
    files[handle].f = NULL;
    files[handle].mem = NULL;
    files[handle].used = false;
}

/* CART"name": the BASIC folder, then the folder above it. */
static int cb_start_program(void *ctx, const char *name)
{
    emu_host *h = ctx;
    if (!safe_name(name)) return -1;
    char dir[1100], parent[1100];
    basic_dir(h, dir, sizeof dir);
    snprintf(parent, sizeof parent, "%s/..", dir);
    static const char *const exts[] = { "", ".cart", ".prg", NULL };
    if (find_with_ext(dir, name, exts, pending_program, sizeof pending_program) ||
        find_with_ext(parent, name, exts, pending_program, sizeof pending_program)) {
        program_requested = true;
        return 0;
    }
    return -1;
}

void emu_basicfs_init(host_if *hi)
{
    for (int i = 0; i < MAX_FILES; i++) cb_file_close(NULL, i);
    hi->file_open = cb_file_open;
    hi->file_read = cb_file_read;
    hi->file_write = cb_file_write;
    hi->file_close = cb_file_close;
    hi->start_program = cb_start_program;
}
