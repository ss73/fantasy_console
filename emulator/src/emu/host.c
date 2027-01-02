/* Desktop host services. See host.h.
 *
 * Cart file layout (little-endian): a sequence of chunks, each
 *   char tag[4]; uint32 length; uint8 data[length];
 * The first chunk is HEAD. Chunks the loader does not know are skipped.
 *
 *   HEAD  128 B: "RCRT", version, personality (0 = 6502, 1 = Lua),
 *         uint16 flags (bit 0 network, bit 1 autoboot), title[32] at 8,
 *         author[32] at 40, uint32 cart id at 72.
 *   ROM   16 KB banks, loaded from ROM bank 3 upwards; entry at $C000 of bank 3.
 *   RAM   records: uint16 address, uint8 bank, uint16 length, data.
 *   VRAM  records: uint32 address, uint32 length, data.
 *   ADIR  32-byte entries: name[16], type, 3 reserved, uint32 offset (from the
 *         start of the ADAT data), uint32 length, 4 reserved.
 *   ADAT  asset data.
 *   MUS   music data for the kernal driver, loaded into RAM banks 14-15.
 *   PCM   sample data, loaded into RAM banks 6-13.
 *   LABL  128x96 8 bpp cover image (default palette), read by the launcher.
 *   CODE (Lua) is accepted and not used yet. */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "host.h"
#include "basicfs.h"
#include "net.h"
#include "luacart.h"
#include "sidcart.h"

static emu_host *g_host;            /* the host of the loaded program (one machine per process) */

extern const unsigned char kernal_rom[];
extern const unsigned int kernal_rom_len;
extern const unsigned char monitor_rom[];
extern const unsigned int monitor_rom_len;

static uint8_t g_boot_mode;
static uint16_t g_boot_addr;

/* ---- host_if callbacks -------------------------------------------------- */
static void cb_debug_out(void *ctx, uint8_t b)
{
    emu_host *h = ctx;
    if (!h->quiet) { fputc(b, stdout); if (b == '\n') fflush(stdout); }
}

static int open_slot(emu_host *h)
{
    for (int i = 0; i < EMU_MAX_OPEN; i++) if (!h->open[i].used) return i;
    return -1;
}

static int cb_asset_open(void *ctx, const char *name, uint32_t *size)
{
    emu_host *h = ctx;
    int slot = open_slot(h);
    if (slot < 0) return -1;
    for (int i = 0; i < h->nassets; i++) {
        if (strncmp(h->assets[i].name, name, 15) == 0 && h->cart) {
            h->open[slot].f = h->cart;
            h->open[slot].base = h->assets[i].offset;
            h->open[slot].used = true;
            *size = h->assets[i].length;
            return slot;
        }
    }
    if (h->asset_dir[0]) {
        for (const char *p = name; *p; p++)          /* no paths out of the folder */
            if (*p == '/' || *p == '\\' || (*p == '.' && p[1] == '.')) return -1;
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", h->asset_dir, name);
        FILE *f = fopen(path, "rb");
        if (!f) return -1;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        h->open[slot].f = f;
        h->open[slot].base = 0;
        h->open[slot].used = true;
        *size = n < 0 ? 0 : (uint32_t)n;
        return slot;
    }
    return -1;
}

static uint32_t cb_asset_read(void *ctx, int handle, uint32_t pos, uint8_t *dst, uint32_t len)
{
    emu_host *h = ctx;
    if (handle < 0 || handle >= EMU_MAX_OPEN || !h->open[handle].used) return 0;
    FILE *f = h->open[handle].f;
    if (fseek(f, (long)(h->open[handle].base + pos), SEEK_SET) != 0) return 0;
    return (uint32_t)fread(dst, 1, len, f);
}

static void cb_asset_close(void *ctx, int handle)
{
    emu_host *h = ctx;
    if (handle < 0 || handle >= EMU_MAX_OPEN || !h->open[handle].used) return;
    if (h->open[handle].f != h->cart) fclose(h->open[handle].f);
    h->open[handle].used = false;
}

static uint32_t cb_save_load(void *ctx, uint8_t *dst, uint32_t max)
{
    emu_host *h = ctx;
    if (!h->save_path[0]) return 0;
    FILE *f = fopen(h->save_path, "rb");
    if (!f) return 0;
    uint32_t n = (uint32_t)fread(dst, 1, max, f);
    fclose(f);
    return n;
}

static int cb_save_store(void *ctx, const uint8_t *src, uint32_t len)
{
    emu_host *h = ctx;
    if (!h->save_path[0]) return -1;
    FILE *f = fopen(h->save_path, "wb");
    if (!f) return -1;
    size_t n = fwrite(src, 1, len, f);
    fclose(f);
    return n == len ? 0 : -1;
}

static void cb_return_to_launcher(void *ctx)
{
    emu_host *h = ctx;
    h->launcher_requested = true;
}

void emu_host_init(emu_host *h, host_if *hi)
{
    memset(h, 0, sizeof *h);
    hi->ctx = h;
    hi->debug_out = cb_debug_out;
    hi->asset_open = cb_asset_open;
    hi->asset_read = cb_asset_read;
    hi->asset_close = cb_asset_close;
    hi->save_load = cb_save_load;
    hi->save_store = cb_save_store;
    hi->return_to_launcher = cb_return_to_launcher;
    emu_basicfs_init(hi);                   /* BASIC's file commands */
    emu_net_install(hi);                    /* the modem's TCP connection */
}

static void stop_sid(emu_host *h)
{
    sidcart_stop(h->sid);
    h->sid = NULL;
}

void emu_host_close(emu_host *h)
{
    luacart_stop(h->lua);
    h->lua = NULL;
    free(h->lua_code);
    h->lua_code = NULL;
    stop_sid(h);
    free(h->sid_data);
    h->sid_data = NULL;
    free(h->sid_mem);
    h->sid_mem = NULL;
    for (int i = 0; i < EMU_MAX_OPEN; i++)
        if (h->open[i].used && h->open[i].f != h->cart) fclose(h->open[i].f);
    if (h->cart) fclose(h->cart);
    h->cart = NULL;
    if (g_host == h) g_host = NULL;
}

/* (Re)starts the Lua program of a Lua cart. */
static void start_lua(emu_host *h)
{
    char err[200];
    luacart_stop(h->lua);
    luacart_sound snd = { h->mus_len ? h->m->ram_bank[14] : NULL, h->pcm_len ? h->m->ram_bank[6] : NULL,
                          h->mus_len, h->pcm_len };
    h->lua = luacart_start(h->m, h->lua_code, h->lua_len, h->title[0] ? h->title : "cart", &snd, err, sizeof err);
    if (!h->lua) fprintf(stderr, "lua: %s\n", err);
}

/* (Re)starts the tune of a .sid file. */
static void start_sid(emu_host *h)
{
    stop_sid(h);
    if (!h->sid_mem) h->sid_mem = malloc(sidcart_size());
    if (h->sid_mem) h->sid = sidcart_start(h->m, h->sid_mem, h->sid_data, h->sid_len);
}

/* ---- loading ------------------------------------------------------------- */
static uint8_t *read_file(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc(n > 0 ? (size_t)n : 1);
    if (buf && n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    *len = n;
    return buf;
}

int emu_load_kernal(machine *m, const char *path, char *err, size_t errlen)
{
    emu_load_basic(m);                      /* ROM bank 2, started by the kernal's boot rule */
    machine_load_rom_bank(m, 1, monitor_rom, monitor_rom_len);     /* ROM bank 1 */
    if (!path) {
        machine_load_rom_bank(m, 0, kernal_rom, kernal_rom_len);
        return 0;
    }
    long n;
    uint8_t *buf = read_file(path, &n);
    if (!buf) { snprintf(err, errlen, "cannot read kernal %s", path); return -1; }
    machine_load_rom_bank(m, 0, buf, (uint32_t)n);
    free(buf);
    return 0;
}

static const char *ext_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    return (dot && (!slash || dot > slash)) ? dot + 1 : "";
}

static void dir_of(const char *path, char *out, size_t n)
{
    const char *slash = strrchr(path, '/');
    if (!slash) { snprintf(out, n, "."); return; }
    size_t len = (size_t)(slash - path);
    if (len >= n) len = n - 1;
    memcpy(out, path, len);
    out[len] = 0;
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static int load_rom_banks(machine *m, const uint8_t *data, uint32_t len, char *err, size_t errlen)
{
    uint32_t banks = (len + 0x3FFF) / 0x4000;
    if (banks > ROM_BANKS - ROM_BANK_CART_FIRST) { snprintf(err, errlen, "ROM larger than 2 MB"); return -1; }
    for (uint32_t i = 0; i < banks; i++) {
        uint32_t chunk = len - i * 0x4000 > 0x4000 ? 0x4000 : len - i * 0x4000;
        machine_load_rom_bank(m, ROM_BANK_CART_FIRST + (int)i, data + i * 0x4000, chunk);
    }
    return 0;
}

static int load_cart(machine *m, emu_host *h, const char *path, const uint8_t *buf, long n,
                     char *err, size_t errlen)
{
    long pos = 0;
    long adat = -1;
    uint32_t adat_len = 0;
    bool head = false, rom = false;
    uint8_t personality = 0;
    h->mus_len = h->pcm_len = 0;
    while (pos + 8 <= n) {
        const uint8_t *tag = buf + pos;
        uint32_t len = le32(buf + pos + 4);
        const uint8_t *d = buf + pos + 8;
        if ((long)len > n - pos - 8) { snprintf(err, errlen, "truncated chunk %.4s", (const char *)tag); return -1; }
        if (!head) {
            if (memcmp(tag, "HEAD", 4) != 0 || len < 76 || memcmp(d, "RCRT", 4) != 0) {
                snprintf(err, errlen, "not a cart file (missing HEAD/RCRT)");
                return -1;
            }
            head = true;
            personality = d[5];
            machine_set_network_allowed(m, (d[6] & 1) != 0);   /* HEAD flag: uses the network */
            memcpy(h->title, d + 8, 32);
            h->title[32] = 0;
        } else if (!memcmp(tag, "ROM ", 4)) {
            if (load_rom_banks(m, d, len, err, errlen)) return -1;
            rom = true;
        } else if (!memcmp(tag, "RAM ", 4)) {
            uint32_t p = 0;
            while (p + 5 <= len) {
                uint16_t addr = le16(d + p), rl = le16(d + p + 3);
                uint8_t bank = d[p + 2];
                if (p + 5 + rl > len) break;
                machine_poke(m, addr, bank, d + p + 5, rl);
                p += 5u + rl;
            }
        } else if (!memcmp(tag, "VRAM", 4)) {
            uint32_t p = 0;
            while (p + 8 <= len) {
                uint32_t addr = le32(d + p), vl = le32(d + p + 4);
                if (p + 8 + vl > len) break;
                for (uint32_t i = 0; i < vl; i++) m->vdp.vram[(addr + i) & (VRAM_SIZE - 1)] = d[p + 8 + i];
                p += 8 + vl;
            }
        } else if (!memcmp(tag, "MUS ", 4) || !memcmp(tag, "PCM ", 4)) {
            bool mus = tag[0] == 'M';
            if (len > (mus ? 16384u : 65536u)) { snprintf(err, errlen, "%.4s chunk too large", (const char *)tag); return -1; }
            machine_poke(m, 0xA000, mus ? 14 : 6, d, len);
            *(mus ? &h->mus_len : &h->pcm_len) = len;
        } else if (!memcmp(tag, "ADIR", 4)) {
            h->nassets = 0;
            for (uint32_t p = 0; p + 32 <= len && h->nassets < EMU_MAX_ASSETS; p += 32) {
                emu_asset *a = &h->assets[h->nassets++];
                memcpy(a->name, d + p, 15);
                a->name[15] = 0;
                a->offset = le32(d + p + 20);
                a->length = le32(d + p + 24);
            }
        } else if (!memcmp(tag, "ADAT", 4)) {
            adat = pos + 8;
            adat_len = len;
        } else if (!memcmp(tag, "CODE", 4)) {
            free(h->lua_code);
            h->lua_code = malloc(len ? len : 1);
            if (!h->lua_code) { snprintf(err, errlen, "out of memory"); return -1; }
            memcpy(h->lua_code, d, len);
            h->lua_len = len;
        }
        pos += 8 + (long)len;
    }
    if (!head) { snprintf(err, errlen, "empty cart file"); return -1; }
    if (personality > 1) { snprintf(err, errlen, "unknown personality %d", personality); return -1; }
    if (personality == 1 && !h->lua_code) { snprintf(err, errlen, "Lua cart has no CODE chunk"); return -1; }
    if (personality == 0 && !rom) { snprintf(err, errlen, "cart has no ROM chunk"); return -1; }
    if (personality == 0) { free(h->lua_code); h->lua_code = NULL; }
    /* an entry outside ADAT (a damaged cart) is left out, as on the console */
    int kept = 0;
    for (int i = 0; i < h->nassets; i++) {
        emu_asset *a = &h->assets[i];
        if (adat < 0 || a->offset > adat_len || a->length > adat_len - a->offset) continue;
        a->offset += (uint32_t)adat;
        h->assets[kept++] = *a;
    }
    h->nassets = kept;
    h->cart = fopen(path, "rb");
    g_boot_mode = personality == 0 ? 1 : 0;
    return 0;
}

/* A .prg whose first BASIC line is "SYS nnnn" starts at nnnn. */
static uint16_t prg_entry(uint16_t load, const uint8_t *d, long len)
{
    if (load != 0x0401 || len < 6) return load;
    for (long i = 4; i < len && i < 40 && d[i]; i++) {
        if (d[i] == 0x9E) {                 /* SYS token */
            long j = i + 1;
            while (j < len && d[j] == ' ') j++;
            unsigned v = 0;
            int digits = 0;
            while (j < len && isdigit(d[j]) && digits < 5) { v = v * 10 + (unsigned)(d[j] - '0'); j++; digits++; }
            if (digits) return (uint16_t)v;
        }
    }
    return load;
}

int emu_load_program(machine *m, emu_host *h, const char *path, char *err, size_t errlen)
{
    g_boot_mode = 0;
    g_boot_addr = 0;
    g_host = h;
    h->m = m;
    luacart_stop(h->lua);
    h->lua = NULL;
    free(h->lua_code);
    h->lua_code = NULL;
    stop_sid(h);
    free(h->sid_data);
    h->sid_data = NULL;
    if (!path) {                            /* BASIC: may use the modem, as on the console */
        emu_reset(m);
        machine_set_network_allowed(m, true);
        return 0;
    }

    long n;
    uint8_t *buf = read_file(path, &n);
    if (!buf) { snprintf(err, errlen, "cannot read %s", path); return -1; }
    dir_of(path, h->asset_dir, sizeof h->asset_dir);
    snprintf(h->save_path, sizeof h->save_path, "%s.sav", path);

    const char *ext = ext_of(path);
    int rc = 0;
    machine_reset(m);                       /* clean chips before loading VRAM/RAM chunks */
    machine_set_network_allowed(m, true);   /* programs without a cart header may use it */
    if (!strcmp(ext, "cart")) {
        rc = load_cart(m, h, path, buf, n, err, errlen);
    } else if (!strcmp(ext, "sid")) {          /* a C64 tune: the SID personality plays it */
        char title[33];
        if (!sidcart_title(buf, (uint32_t)n, title)) { snprintf(err, errlen, "%s: not a SID file", path); rc = -1; }
        else {
            snprintf(h->title, sizeof h->title, "%s", title);
            h->sid_data = buf;
            h->sid_len = (uint32_t)n;
            buf = NULL;                     /* kept: the player restarts songs from it */
        }
    } else if (!strcmp(ext, "prg")) {
        if (n < 3) { snprintf(err, errlen, "%s: too short for a .prg", path); rc = -1; }
        else {
            uint16_t load = le16(buf);
            machine_poke(m, load, 0, buf + 2, (uint32_t)(n - 2));
            g_boot_mode = 2;
            g_boot_addr = prg_entry(load, buf + 2, n - 2);
        }
    } else {                                /* raw ROM image for banks 3.. */
        rc = load_rom_banks(m, buf, (uint32_t)n, err, errlen);
        g_boot_mode = 1;
    }
    free(buf);
    if (rc) return rc;
    /* Hand over to the kernal without clearing what was just loaded. */
    m->ram[0x0204] = g_boot_mode;
    m->ram[0x0205] = (uint8_t)g_boot_addr;
    m->ram[0x0206] = (uint8_t)(g_boot_addr >> 8);
    cpu_reset(&m->cpu);
    if (h->lua_code) start_lua(h);          /* Lua personality: the 6502 stays halted */
    if (h->sid_data) start_sid(h);          /* SID personality: so does it here */
    return 0;
}

void emu_reset(machine *m)
{
    machine_reset(m);
    m->ram[0x0204] = g_boot_mode;
    m->ram[0x0205] = (uint8_t)g_boot_addr;
    m->ram[0x0206] = (uint8_t)(g_boot_addr >> 8);
    if (g_host && g_host->m == m && g_host->lua_code) start_lua(g_host);
    if (g_host && g_host->m == m && g_host->sid_data) start_sid(g_host);
}

/* ---- PNG writer (stored deflate blocks, no compression library) ---------- */
static uint32_t crc_table[256];

static void crc_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

static uint32_t crc(uint32_t c, const uint8_t *p, size_t n)
{
    c ^= 0xFFFFFFFFu;
    while (n--) c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8];
    put32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uint32_t c = crc(0, (const uint8_t *)type, 4);
    c = crc(c, data, len);
    uint8_t t[4];
    put32(t, c);
    fwrite(t, 1, 4, f);
}

/* The frame as the console sends it: 640x480, each line twice */
int emu_write_png(const machine *m, const char *path)
{
    static uint16_t px[SCREEN_H * 2][FB_W];
    for (int y = 0; y < SCREEN_H * 2; y++) memcpy(px[y], m->fb[y / 2], sizeof px[y]);
    return emu_write_png_rgb565(path, &px[0][0], FB_W, SCREEN_H * 2);
}

int emu_write_png_rgb565(const char *path, const uint16_t *pixels, int w, int h)
{
    crc_init();
    const uint32_t row = 1 + (uint32_t)w * 3;
    const uint32_t raw_len = row * (uint32_t)h;
    uint8_t *raw = malloc(raw_len);
    if (!raw) return -1;
    for (int y = 0; y < h; y++) {
        uint8_t *r = raw + (uint32_t)y * row;
        r[0] = 0;
        for (int x = 0; x < w; x++) rgb565_to_rgb(pixels[y * w + x], &r[1 + x * 3], &r[2 + x * 3], &r[3 + x * 3]);
    }
    uint32_t blocks = (raw_len + 65534) / 65535;
    uint32_t z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t *z = malloc(z_len);
    if (!z) { free(raw); return -1; }
    uint32_t zp = 0, a = 1, b = 0;
    z[zp++] = 0x78; z[zp++] = 0x01;
    for (uint32_t off = 0; off < raw_len; off += 65535) {
        uint32_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
        z[zp++] = off + n >= raw_len ? 1 : 0;
        z[zp++] = (uint8_t)n; z[zp++] = (uint8_t)(n >> 8);
        z[zp++] = (uint8_t)~n; z[zp++] = (uint8_t)(~n >> 8);
        memcpy(z + zp, raw + off, n);
        zp += n;
    }
    for (uint32_t i = 0; i < raw_len; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    put32(z + zp, (b << 16) | a);
    zp += 4;

    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(z); return -1; }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, zp);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    return 0;
}
