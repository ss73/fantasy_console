/* fcrun: headless runner for tests and automation.
 *
 *   fcrun [options] [program.cart|program.prg|rom.bin|folder]
 *
 *   A folder opens the launcher; with --pick N, entry N is started at frame 10.
 *     --frames N      frames to run (default 120)
 *     --png FILE      save the last frame as PNG
 *     --wav FILE      save the audio as a mono 22,050 Hz WAV
 *     --type TEXT     type TEXT on the keyboard (from frame 10, '\n' = Enter,
 *                     '~' = wait one second)
 *     --pad1 HEX      hold these pad 1 buttons (serial order, bit 0 = B)
 *     --pads LIST     play pad 1 from a list of HEX*FRAMES steps, comma separated
 *                     (e.g. 8*2,0*30,100*1); after the list, --pad1 holds
 *     --kernal FILE   use this kernal ROM instead of the built-in one
 *     --quiet         do not echo DEBUG_OUT
 *     --no-basic      leave ROM bank 2 empty (the kernal shows its banner)
 *     --basic-dir DIR folder for BASIC's files (default: basic/ next to the program)
 *     --pick N        start launcher entry N (0 = first)
 *     --menu N        open the system menu at frame N (--pad1 then drives it)
 *     --break ADDR    stop at this address (hex; can repeat)
 *     --debugger PAGE FILE  save debugger page PAGE (1-4) as a 640x480 PNG
 *     --dump ADDR:LEN print CPU memory (hex) after the run, e.g. --dump 0600:30
 *     --vram-out ADDR:LEN:FILE  write VRAM bytes (hex address and length) to FILE after the run
 *     --realtime      run at 60 frames per second (for network tests)
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include "../emu/host.h"
#include "../emu/launcher.h"
#include "../emu/sysmenu.h"
#include "../emu/debugger.h"
#include "../emu/basicfs.h"

/* ASCII -> USB HID usage, with shift flag in bit 8. */
/* "\n" in a --type argument means Return (shells pass it literally). */
static char *unescape(const char *s)
{
    char *out = malloc(strlen(s) + 1), *o = out;
    if (!out) return NULL;
    for (; *s; s++) {
        if (s[0] == '\\' && s[1] == 'n') { *o++ = '\n'; s++; }
        else *o++ = *s;
    }
    *o = 0;
    return out;
}

static int ascii_to_hid(char c)
{
    if (c >= 'a' && c <= 'z') return 4 + (c - 'a');
    if (c >= 'A' && c <= 'Z') return 0x100 | (4 + (c - 'A'));
    if (c >= '1' && c <= '9') return 30 + (c - '1');
    if (c == '0') return 39;
    switch (c) {
    case '\n': return 40;
    case ' ': return 44;
    case '-': return 45;  case '_': return 0x100 | 45;
    case '=': return 46;  case '+': return 0x100 | 46;
    case ',': return 54;  case '.': return 55;
    case '/': return 56;  case '?': return 0x100 | 56;
    case ';': return 51;  case ':': return 0x100 | 51;
    case '"': return 0x100 | 52; case '\'': return 52;
    case '!': return 0x100 | 30; case '$': return 0x100 | 33;
    case '(': return 0x100 | 38; case ')': return 0x100 | 39;
    case '*': return 0x100 | 37;
    case '<': return 0x100 | 54; case '>': return 0x100 | 55;
    case '^': return 0x100 | 35; case '&': return 0x100 | 36;
    case '%': return 0x100 | 34; case '#': return 0x100 | 32;
    case '@': return 0x100 | 31; case '[': return 47; case ']': return 48;
    case '\b': return 42;
    case '\t': return 43;
    case 27: return 41;                         /* Esc */
    default: return -1;
    }
}

static int write_wav(const char *path, const int16_t *s, uint32_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t data = n * 2, rate = APU_RATE;
    uint8_t h[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 1,0,
                      0,0,0,0, 0,0,0,0, 2,0, 16,0, 'd','a','t','a', 0,0,0,0 };
    uint32_t riff = 36 + data, byterate = rate * 2;
    memcpy(h + 4, &riff, 4); memcpy(h + 24, &rate, 4); memcpy(h + 28, &byterate, 4); memcpy(h + 40, &data, 4);
    fwrite(h, 1, 44, f);
    fwrite(s, 2, n, f);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    int frames = 120;
    const char *png = NULL, *wav = NULL, *type = NULL, *kernal = NULL, *program = NULL;
    uint16_t pad1 = 0;
    const char *pads = NULL;
    bool quiet = false, realtime = false;
    const char *dump = NULL;
    const char *vram_out = NULL;
    int pick = -1, menu_at = -1, dbg_page = 0, nbreaks = 0;
    const char *dbg_png = NULL;
    uint16_t breaks[16];
    bool no_basic = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(a, "--png") && i + 1 < argc) png = argv[++i];
        else if (!strcmp(a, "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(a, "--type") && i + 1 < argc) type = unescape(argv[++i]);
        else if (!strcmp(a, "--pad1") && i + 1 < argc) pad1 = (uint16_t)strtoul(argv[++i], NULL, 16);
        else if (!strcmp(a, "--pads") && i + 1 < argc) pads = argv[++i];
        else if (!strcmp(a, "--kernal") && i + 1 < argc) kernal = argv[++i];
        else if (!strcmp(a, "--quiet")) quiet = true;
        else if (!strcmp(a, "--no-basic")) no_basic = true;
        else if (!strcmp(a, "--basic-dir") && i + 1 < argc) emu_set_basic_dir(argv[++i]);
        else if (!strcmp(a, "--realtime")) realtime = true;
        else if (!strcmp(a, "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(a, "--vram-out") && i + 1 < argc) vram_out = argv[++i];
        else if (!strcmp(a, "--pick") && i + 1 < argc) pick = atoi(argv[++i]);
        else if (!strcmp(a, "--menu") && i + 1 < argc) menu_at = atoi(argv[++i]);
        else if (!strcmp(a, "--break") && i + 1 < argc && nbreaks < 16) breaks[nbreaks++] = (uint16_t)strtoul(argv[++i], NULL, 16);
        else if (!strcmp(a, "--debugger") && i + 2 < argc) { dbg_page = atoi(argv[++i]); dbg_png = argv[++i]; }
        else if (a[0] == '-') { fprintf(stderr, "unknown option %s\n", a); return 2; }
        else program = a;
    }

    emu_host host;
    host_if hi = { 0 };
    emu_host_init(&host, &hi);
    host.quiet = quiet;
    machine *m = machine_create(&hi);
    if (!m) { fprintf(stderr, "out of memory\n"); return 1; }
    char err[256];
    launcher menu = { 0 };
    bool in_launcher = false;
    struct stat st;
    if (program && stat(program, &st) == 0 && S_ISDIR(st.st_mode)) {
        if (launcher_open(&menu, program) < 0) { fprintf(stderr, "fcrun: cannot open folder %s\n", program); return 1; }
        in_launcher = true;
        program = NULL;
    }
    if (emu_load_kernal(m, kernal, err, sizeof err)) { fprintf(stderr, "fcrun: %s\n", err); return 1; }
    if (no_basic) machine_set_rom_bank(m, 2, NULL);
    if (emu_load_program(m, &host, program, err, sizeof err)) {
        fprintf(stderr, "fcrun: %s\n", err);
        return 1;
    }

    static debugger dbg;
    debugger_init(&dbg);
    bool use_dbg = nbreaks > 0 || dbg_png;
    if (use_dbg) debugger_attach(&dbg, m, true);
    for (int i = 0; i < nbreaks; i++) m->dbg_bp[m->dbg_nbp++] = breaks[i];

    static sysmenu smenu;
    static sysmenu_info sinfo;
    static ui_fb menu_fb;
    bool in_menu = false;
    snprintf(sinfo.title, sizeof sinfo.title, "%s", host.title);
    snprintf(sinfo.pad_name[0], sizeof sinfo.pad_name[0], "KEYBOARD");
    snprintf(sinfo.pad_name[1], sizeof sinfo.pad_name[1], "NONE");
    sinfo.volume = 8;

    int16_t *audio = NULL;
    uint32_t audio_n = 0, audio_cap = 0;
    size_t typed = 0;
    int shift_down = 0, pause = 0, phase = 0;
    int pads_left = 0;
    uint16_t pads_now = 0;
    for (int f = 0; f < frames; f++) {
        if (pads && pads_left == 0 && *pads) {  /* next step of --pads */
            char *end;
            pads_now = (uint16_t)strtoul(pads, &end, 16);
            pads_left = *end == '*' ? (int)strtol(end + 1, &end, 10) : 1;
            pads = *end == ',' ? end + 1 : end;
        }
        uint16_t pad_now = pad1;
        if (pads_left > 0) { pad_now = pads_now; pads_left--; }
        machine_set_pad(m, 0, pad_now);
        if (pause) {
            pause--;
        } else if (type && f >= 10 && type[typed] == '~') {
            pause = 60;                         /* '~' waits one second */
            typed++;
        } else if (type && f >= 10 && type[typed]) {
            int code = ascii_to_hid(type[typed]);
            if (phase++ % 2 == 0) {
                if (code >= 0) {
                    if ((code & 0x100) && !shift_down) { machine_key_event(m, 225, false); shift_down = 1; }
                    machine_key_event(m, (uint8_t)code, false);
                }
            } else {
                if (code >= 0) {
                    machine_key_event(m, (uint8_t)code, true);
                    if (shift_down) { machine_key_event(m, 225, true); shift_down = 0; }
                }
                typed++;
            }
        }
        if (in_launcher) {
            if (pick >= 0 && f == 10 && pick < menu.count) {
                char path[1400];
                menu.sel = pick;
                launcher_path(&menu, pick, path, sizeof path);
                if (emu_load_program(m, &host, path, err, sizeof err)) { fprintf(stderr, "fcrun: %s\n", err); return 1; }
                in_launcher = false;
            } else {
                int chosen = launcher_update(&menu, pad_now);
                if (chosen >= 0 && pick < 0) {  /* chosen with --pads */
                    char path[1400];
                    launcher_path(&menu, chosen, path, sizeof path);
                    if (emu_load_program(m, &host, path, err, sizeof err)) { fprintf(stderr, "fcrun: %s\n", err); return 1; }
                    in_launcher = false;
                    continue;
                }
                launcher_draw(&menu, menu_fb);
                ui_to_frame(menu_fb, m->fb);
                continue;
            }
        }
        if (f == menu_at) {                     /* system menu over the frozen frame */
            sysmenu_open(&smenu, m->fb);
            in_menu = true;
        }
        if (in_menu) {
            sysmenu_action act = sysmenu_update(&smenu, &sinfo, pad1);
            if (act == SM_RESUME) in_menu = false;
            else { sysmenu_draw(&smenu, &sinfo, menu_fb); continue; }
        }
        if (use_dbg) debugger_run_frame(&dbg, m);      /* stays paused after a breakpoint */
        else machine_run_frame(m);
        if (realtime) {
            struct timespec ts = { 0, 16666667 };
            nanosleep(&ts, NULL);
        }
        if (host.launcher_requested) { host.launcher_requested = false; emu_reset(m); }
        char next[1200];
        if (emu_take_program_request(next, sizeof next) &&      /* BASIC's CART"name" */
            emu_load_program(m, &host, next, err, sizeof err))
            fprintf(stderr, "fcrun: %s\n", err);
        int16_t buf[1024];
        uint32_t n;
        while ((n = machine_take_audio(m, buf, 1024)) > 0) {
            if (wav) {
                if (audio_n + n > audio_cap) {
                    audio_cap = (audio_n + n) * 2;
                    audio = realloc(audio, audio_cap * sizeof *audio);
                    if (!audio) return 1;
                }
                memcpy(audio + audio_n, buf, n * sizeof *buf);
                audio_n += n;
            }
        }
    }
    fflush(stdout);
    if (dump) {
        char *colon = NULL;
        unsigned long addr = strtoul(dump, &colon, 16), len = colon && *colon == ':' ? strtoul(colon + 1, NULL, 16) : 16;
        for (unsigned long i = 0; i < len; i++)
            printf("%s%02X", i % 16 ? " " : (i ? "\n" : ""), machine_cpu_read(m, (uint32_t)((addr + i) & 0xFFFF)));
        printf("\n");
    }
    if (vram_out) {
        char *p = NULL, *q = NULL;
        unsigned long addr = strtoul(vram_out, &p, 16), len = p && *p == ':' ? strtoul(p + 1, &q, 16) : 0;
        FILE *f = q && *q == ':' ? fopen(q + 1, "wb") : NULL;
        if (!f || addr + len > VRAM_SIZE || fwrite(&m->vdp.vram[addr], 1, len, f) != len) {
            fprintf(stderr, "fcrun: --vram-out %s failed\n", vram_out);
            return 1;
        }
        fclose(f);
    }
    if (in_menu) ui_to_frame(menu_fb, m->fb);                 /* the screenshot shows the menu */
    if (dbg_png) {
        static uint16_t dbuf[DBG_H][DBG_W];
        dbg.page = (dbg_page >= 1 && dbg_page <= DBG_PAGES) ? dbg_page - 1 : 0;
        debugger_draw(&dbg, m, dbuf);
        if (emu_write_png_rgb565(dbg_png, &dbuf[0][0], DBG_W, DBG_H)) fprintf(stderr, "fcrun: cannot write %s\n", dbg_png);
    }
    if (png && emu_write_png(m, png)) fprintf(stderr, "fcrun: cannot write %s\n", png);
    if (wav && write_wav(wav, audio, audio_n)) fprintf(stderr, "fcrun: cannot write %s\n", wav);
    fprintf(stderr, "fcrun: %d frames, %llu cycles, PC=$%04X\n", frames, (unsigned long long)m->now, m->cpu.pc);
    free(audio);
    launcher_close(&menu);
    emu_host_close(&host);
    machine_destroy(m);
    return 0;
}
