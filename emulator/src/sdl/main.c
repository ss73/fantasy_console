/* fcemu: desktop emulator (SDL2).
 *
 *   fcemu [--scale N] [--kernal FILE] [program.cart|program.prg|rom.bin|folder]
 *
 * Pad 1 on the keyboard: arrows, Z = B, X = A, A = Y, S = X, Q = L, W = R,
 * Return = Start, Right Shift = Select. Game controllers fill pad slots 1
 * and 2. Every key is also sent to the console keyboard.
 *
 * F1 is the system button: a short press opens or closes the system menu
 * (in the launcher it returns to the running program), holding it for
 * 3 seconds quits to the launcher. Start + Select held for a
 * second on a pad also opens the menu. F5 resets, F8 captures the mouse,
 * F9 opens the debugger window, F11 toggles fullscreen, F12 saves a
 * screenshot.
 *
 * Given a folder (or a folder dropped on the window), fcemu opens the
 * launcher on it; after loading a file, the launcher shows that file's
 * folder. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <SDL.h>
#include "../emu/host.h"
#include "../emu/launcher.h"
#include "../emu/sysmenu.h"
#include "../emu/basicfs.h"
#include "../emu/debugger.h"

#define MAX_PADS 2
#define HOLD_LAUNCHER_MS 3000       /* system button held this long: launcher */
#define COMBO_FRAMES 60             /* Start + Select held this long: menu */

typedef enum { MODE_RUN, MODE_LAUNCHER, MODE_MENU } mode;

typedef struct app {
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    SDL_AudioDeviceID audio;
    SDL_GameController *pads[MAX_PADS];
    machine *m;
    emu_host host;
    host_if hi;
    const char *kernal;
    bool mouse_captured;
    uint8_t mouse_buttons;
    uint16_t kb_pad;
    mode mode;
    launcher list;
    sysmenu menu;
    sysmenu_info info;
    char launcher_dir[1024];
    bool swap_pads;
    bool cart_uses_network;
    uint32_t button_down_ms;        /* 0 when the system button is up */
    bool button_used;               /* the hold already acted */
    int combo_frames;
    ui_fb screen;                   /* what the launcher or menu draws */
    uint16_t shown[SCREEN_H][FB_W]; /* ...as a 640-wide frame */
    /* debugger window (F9) */
    SDL_Window *dwin;
    SDL_Renderer *dren;
    SDL_Texture *dtex;
    debugger dbg;
    uint16_t dbuf[DBG_H][DBG_W];
} app;

static uint16_t key_to_pad(SDL_Scancode s)
{
    switch (s) {
    case SDL_SCANCODE_UP: return PAD_UP;
    case SDL_SCANCODE_DOWN: return PAD_DOWN;
    case SDL_SCANCODE_LEFT: return PAD_LEFT;
    case SDL_SCANCODE_RIGHT: return PAD_RIGHT;
    case SDL_SCANCODE_Z: return PAD_B;
    case SDL_SCANCODE_X: return PAD_A;
    case SDL_SCANCODE_A: return PAD_Y;
    case SDL_SCANCODE_S: return PAD_X;
    case SDL_SCANCODE_Q: return PAD_L;
    case SDL_SCANCODE_W: return PAD_R;
    case SDL_SCANCODE_RETURN: return PAD_START;
    case SDL_SCANCODE_RSHIFT: return PAD_SELECT;
    default: return 0;
    }
}

static uint16_t controller_state(SDL_GameController *c)
{
    static const struct { SDL_GameControllerButton b; uint16_t bit; } map[] = {
        /* SNES layout: the bottom face button is B, the right one is A. */
        { SDL_CONTROLLER_BUTTON_A, PAD_B }, { SDL_CONTROLLER_BUTTON_B, PAD_A },
        { SDL_CONTROLLER_BUTTON_X, PAD_Y }, { SDL_CONTROLLER_BUTTON_Y, PAD_X },
        { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, PAD_L }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, PAD_R },
        { SDL_CONTROLLER_BUTTON_BACK, PAD_SELECT }, { SDL_CONTROLLER_BUTTON_START, PAD_START },
        { SDL_CONTROLLER_BUTTON_DPAD_UP, PAD_UP }, { SDL_CONTROLLER_BUTTON_DPAD_DOWN, PAD_DOWN },
        { SDL_CONTROLLER_BUTTON_DPAD_LEFT, PAD_LEFT }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, PAD_RIGHT },
    };
    uint16_t s = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (SDL_GameControllerGetButton(c, map[i].b)) s |= map[i].bit;
    const int dead = 12000;     /* left stick acts as the d-pad */
    int x = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
    int y = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
    if (x < -dead) s |= PAD_LEFT;
    if (x > dead) s |= PAD_RIGHT;
    if (y < -dead) s |= PAD_UP;
    if (y > dead) s |= PAD_DOWN;
    if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) s |= PAD_L;
    if (SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) s |= PAD_R;
    return s;
}

static void open_controller(app *a, int index)
{
    if (!SDL_IsGameController(index)) return;
    for (int i = 0; i < MAX_PADS; i++) {
        if (!a->pads[i]) {
            a->pads[i] = SDL_GameControllerOpen(index);
            if (a->pads[i]) fprintf(stderr, "fcemu: %s in pad slot %d\n", SDL_GameControllerName(a->pads[i]), i + 1);
            return;
        }
    }
}

static void close_controller(app *a, SDL_JoystickID id)
{
    for (int i = 0; i < MAX_PADS; i++) {
        if (a->pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(a->pads[i])) == id) {
            SDL_GameControllerClose(a->pads[i]);
            a->pads[i] = NULL;
        }
    }
}

static void set_title(app *a)
{
    char t[128];
    if (a->mode == MODE_LAUNCHER) snprintf(t, sizeof t, "Pico Retro Console - Launcher");
    else snprintf(t, sizeof t, "Pico Retro Console%s%s", a->host.title[0] ? " - " : "", a->host.title);
    SDL_SetWindowTitle(a->win, t);
}

static int load(app *a, const char *path)
{
    char err[256];
    emu_host_close(&a->host);
    emu_host_init(&a->host, &a->hi);
    a->m->host = a->hi;
    int rc = emu_load_program(a->m, &a->host, path, err, sizeof err);
    if (rc) {
        fprintf(stderr, "fcemu: %s\n", err);
        emu_load_program(a->m, &a->host, NULL, err, sizeof err);   /* back to the banner */
    }
    a->cart_uses_network = a->m->mdm.allowed;
    a->mode = MODE_RUN;
    set_title(a);
    return rc;
}

static bool is_dir(const char *path)
{
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void open_launcher(app *a, const char *dir)
{
    snprintf(a->launcher_dir, sizeof a->launcher_dir, "%s", dir);
    if (launcher_open(&a->list, dir) < 0) {
        fprintf(stderr, "fcemu: cannot open folder %s\n", dir);
        return;
    }
    a->mode = MODE_LAUNCHER;
    set_title(a);
}

/* Loads a file and remembers its folder for the launcher. */
static int load_file(app *a, const char *path)
{
    if (load(a, path) != 0) return -1;
    const char *slash = strrchr(path, '/');
    if (slash) snprintf(a->launcher_dir, sizeof a->launcher_dir, "%.*s", (int)(slash - path), path);
    else snprintf(a->launcher_dir, sizeof a->launcher_dir, ".");
    return 0;
}

static void open_menu(app *a)
{
    if (a->mode != MODE_RUN) return;
    snprintf(a->info.title, sizeof a->info.title, "%s", a->host.title[0] ? a->host.title : "");
    for (int i = 0; i < 2; i++) {
        int src = a->swap_pads ? 1 - i : i;
        const char *name = a->pads[src] ? SDL_GameControllerName(a->pads[src]) : NULL;
        if (src == 0) snprintf(a->info.pad_name[i], sizeof a->info.pad_name[i], "KEYBOARD%s%.20s", name ? " + " : "", name ? name : "");
        else snprintf(a->info.pad_name[i], sizeof a->info.pad_name[i], "%.30s", name ? name : "NONE");
    }
    a->info.cart_uses_network = a->cart_uses_network;
    a->info.network_allowed = a->m->mdm.allowed;
    a->info.fullscreen = (SDL_GetWindowFlags(a->win) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
    sysmenu_open(&a->menu, a->m->fb);
    a->mode = MODE_MENU;
}

static void menu_action(app *a, sysmenu_action act)
{
    switch (act) {
    case SM_RESUME: a->mode = MODE_RUN; break;
    case SM_RESET: emu_reset(a->m); a->mode = MODE_RUN; break;
    case SM_LAUNCHER: open_launcher(a, a->launcher_dir[0] ? a->launcher_dir : "."); break;
    case SM_SWAP_PADS: {
        a->swap_pads = !a->swap_pads;
        int page = a->menu.page, sel = a->menu.sel;         /* reopen to refresh the slot names */
        a->mode = MODE_RUN;
        open_menu(a);
        a->menu.page = page;
        a->menu.sel = sel;
        break;
    }
    case SM_FULLSCREEN: SDL_SetWindowFullscreen(a->win, a->info.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); break;
    case SM_NETWORK: machine_set_network_allowed(a->m, a->info.network_allowed); break;
    case SM_VOLUME: case SM_NONE: break;
    }
}

/* The system button: short press toggles the menu, a 3 s hold quits to the
 * launcher (on the hardware a 10 s hold resets everything; F5 does here). */
static void button_down(app *a)
{
    a->button_down_ms = SDL_GetTicks();
    if (!a->button_down_ms) a->button_down_ms = 1;
    a->button_used = false;
}

static void button_up(app *a)
{
    if (a->button_down_ms && !a->button_used) {
        if (a->mode == MODE_RUN) open_menu(a);
        else if (a->mode == MODE_MENU) a->mode = MODE_RUN;
        else if (a->mode == MODE_LAUNCHER) {        /* back to whatever was running */
            a->mode = MODE_RUN;
            set_title(a);
        }
    }
    a->button_down_ms = 0;
}

static void button_held(app *a)
{
    if (a->button_down_ms && !a->button_used && SDL_GetTicks() - a->button_down_ms >= HOLD_LAUNCHER_MS) {
        a->button_used = true;
        open_launcher(a, a->launcher_dir[0] ? a->launcher_dir : ".");
    }
}

/* ---- debugger window ------------------------------------------------------- */
static void debugger_open(app *a)
{
    if (a->dwin) { SDL_RaiseWindow(a->dwin); return; }
    a->dwin = SDL_CreateWindow("Pico Retro Console - Debugger", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               DBG_W, DBG_H, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!a->dwin) return;
    a->dren = SDL_CreateRenderer(a->dwin, -1, SDL_RENDERER_ACCELERATED);
    if (!a->dren) a->dren = SDL_CreateRenderer(a->dwin, -1, SDL_RENDERER_SOFTWARE);
    SDL_RenderSetLogicalSize(a->dren, DBG_W, DBG_H);
    a->dtex = SDL_CreateTexture(a->dren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, DBG_W, DBG_H);
    debugger_attach(&a->dbg, a->m, true);
}

static void debugger_close(app *a)
{
    if (!a->dwin) return;
    SDL_DestroyTexture(a->dtex);
    SDL_DestroyRenderer(a->dren);
    SDL_DestroyWindow(a->dwin);
    a->dwin = NULL;
    a->dbg.paused = false;
    debugger_attach(&a->dbg, a->m, false);
}

static int debugger_keycode(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: return DBG_KEY_UP;
    case SDLK_DOWN: return DBG_KEY_DOWN;
    case SDLK_PAGEUP: return DBG_KEY_PGUP;
    case SDLK_PAGEDOWN: return DBG_KEY_PGDN;
    case SDLK_TAB: return DBG_KEY_TAB;
    case SDLK_BACKSPACE: return DBG_KEY_BACKSPACE;
    case SDLK_ESCAPE: return DBG_KEY_ESC;
    case SDLK_F1: return DBG_KEY_F1;
    case SDLK_F2: return DBG_KEY_F2;
    case SDLK_F3: return DBG_KEY_F3;
    case SDLK_F4: return DBG_KEY_F4;
    default: return (k >= 32 && k < 127) ? (int)k : 0;
    }
}

static void screenshot(app *a)
{
    char name[64];
    time_t now = time(NULL);
    strftime(name, sizeof name, "fcemu-%Y%m%d-%H%M%S.png", localtime(&now));
    if (emu_write_png(a->m, name) == 0) fprintf(stderr, "fcemu: saved %s\n", name);
}

int main(int argc, char **argv)
{
    int scale = 3;
    const char *program = NULL;
    static app a;                   /* large: frame buffers */

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--kernal") && i + 1 < argc) a.kernal = argv[++i];
        else if (!strcmp(argv[i], "--basic-dir") && i + 1 < argc) emu_set_basic_dir(argv[++i]);
        else if (argv[i][0] == '-') {
            fprintf(stderr, "usage: fcemu [--scale N] [--kernal FILE] [--basic-dir DIR] [program|folder]\n");
            return 2;
        }
        else program = argv[i];
    }
    if (scale < 1) scale = 1;
    a.info.volume = 8;
    debugger_init(&a.dbg);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "fcemu: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    a.win = SDL_CreateWindow("Pico Retro Console", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             SCREEN_W * scale, SCREEN_H * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    a.ren = a.win ? SDL_CreateRenderer(a.win, -1, SDL_RENDERER_ACCELERATED) : NULL;
    if (a.win && !a.ren) a.ren = SDL_CreateRenderer(a.win, -1, SDL_RENDERER_SOFTWARE);
    if (!a.ren) { fprintf(stderr, "fcemu: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(a.ren, SCREEN_W, SCREEN_H);
    SDL_RenderSetIntegerScale(a.ren, SDL_TRUE);
    a.tex = SDL_CreateTexture(a.ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, FB_W, SCREEN_H);   /* shown 4:3 */

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = APU_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    a.audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!a.audio) fprintf(stderr, "fcemu: no audio: %s\n", SDL_GetError());
    else SDL_PauseAudioDevice(a.audio, 0);

    emu_host_init(&a.host, &a.hi);
    a.m = machine_create(&a.hi);
    char err[256];
    if (!a.m || emu_load_kernal(a.m, a.kernal, err, sizeof err)) { fprintf(stderr, "fcemu: %s\n", a.m ? err : "out of memory"); return 1; }
    if (is_dir(program)) {
        load(&a, NULL);
        open_launcher(&a, program);
        if (a.mode != MODE_LAUNCHER) return 1;
    } else if (program) {
        if (load_file(&a, program)) return 1;
    } else {
        load(&a, NULL);
    }

    const uint64_t freq = SDL_GetPerformanceFrequency();
    const double frame_s = (double)CYCLES_PER_FRAME / CYCLES_PER_SECOND;      /* 1/60 s */
    uint64_t next = SDL_GetPerformanceCounter();
    bool running = true;

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: running = false; break;
            case SDL_WINDOWEVENT:
                if (e.window.event == SDL_WINDOWEVENT_CLOSE) {
                    if (a.dwin && e.window.windowID == SDL_GetWindowID(a.dwin)) debugger_close(&a);
                    else running = false;
                }
                break;
            case SDL_DROPFILE:
                if (is_dir(e.drop.file)) open_launcher(&a, e.drop.file);
                else load_file(&a, e.drop.file);
                SDL_free(e.drop.file);
                break;
            case SDL_CONTROLLERDEVICEADDED: open_controller(&a, e.cdevice.which); break;
            case SDL_CONTROLLERDEVICEREMOVED: close_controller(&a, e.cdevice.which); break;
            case SDL_KEYDOWN: case SDL_KEYUP: {
                SDL_Scancode sc = e.key.keysym.scancode;
                bool down = e.type == SDL_KEYDOWN;
                if (down && !e.key.repeat && sc == SDL_SCANCODE_F9) {      /* debugger window */
                    if (a.dwin) debugger_close(&a); else debugger_open(&a);
                    break;
                }
                if (a.dwin && e.key.windowID == SDL_GetWindowID(a.dwin)) {
                    int k = debugger_keycode(e.key.keysym.sym);
                    if (down && k) debugger_key(&a.dbg, a.m, k);
                    break;
                }
                if (sc == SDL_SCANCODE_F1) {
                    if (down && !e.key.repeat) button_down(&a);
                    if (!down) button_up(&a);
                    break;
                }
                if (down && !e.key.repeat) {
                    if (sc == SDL_SCANCODE_F5) { if (a.mode == MODE_RUN) emu_reset(a.m); break; }
                    if (sc == SDL_SCANCODE_F8) {
                        a.mouse_captured = !a.mouse_captured;
                        SDL_SetRelativeMouseMode(a.mouse_captured ? SDL_TRUE : SDL_FALSE);
                        break;
                    }
                    if (sc == SDL_SCANCODE_F11) {
                        bool fs = SDL_GetWindowFlags(a.win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                        SDL_SetWindowFullscreen(a.win, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                        break;
                    }
                    if (sc == SDL_SCANCODE_F12) { screenshot(&a); break; }
                }
                uint16_t bit = key_to_pad(sc);
                if (down) a.kb_pad |= bit; else a.kb_pad &= (uint16_t)~bit;
                if (!e.key.repeat && sc < 256 && a.mode == MODE_RUN) machine_key_event(a.m, (uint8_t)sc, !down);
                break;
            }
            case SDL_MOUSEMOTION:
                if (a.mouse_captured) machine_mouse_event(a.m, e.motion.xrel, e.motion.yrel, 0, a.mouse_buttons);
                break;
            case SDL_MOUSEWHEEL:
                if (a.mouse_captured) machine_mouse_event(a.m, 0, 0, e.wheel.y, a.mouse_buttons);
                break;
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
                if (!a.mouse_captured) break;
                uint8_t bit = e.button.button == SDL_BUTTON_LEFT ? 1 : e.button.button == SDL_BUTTON_RIGHT ? 2 :
                              e.button.button == SDL_BUTTON_MIDDLE ? 4 : 0;
                if (e.type == SDL_MOUSEBUTTONDOWN) a.mouse_buttons |= bit; else a.mouse_buttons &= (uint8_t)~bit;
                machine_mouse_event(a.m, 0, 0, 0, a.mouse_buttons);
                break;
            }
            default: break;
            }
        }
        button_held(&a);

        uint16_t p1 = a.kb_pad;
        if (a.pads[0]) p1 |= controller_state(a.pads[0]);
        uint16_t p2 = a.pads[1] ? controller_state(a.pads[1]) : 0;
        if (a.swap_pads) { uint16_t t = p1; p1 = p2; p2 = t; }

        /* Start + Select held on either pad opens the menu */
        const uint16_t combo = PAD_START | PAD_SELECT;
        if (a.mode == MODE_RUN && ((p1 & combo) == combo || (p2 & combo) == combo)) {
            if (++a.combo_frames == COMBO_FRAMES) open_menu(&a);
        } else {
            a.combo_frames = 0;
        }

        const uint16_t *show = &a.m->fb[0][0];
        if (a.mode == MODE_LAUNCHER) {
            /* The CPU is paused while the firmware's screens are up. */
            int pick = launcher_update(&a.list, p1 | p2);
            if (pick >= 0) {
                char path[1400];
                launcher_path(&a.list, pick, path, sizeof path);
                load_file(&a, path);
            }
            if (a.mode == MODE_LAUNCHER) { launcher_draw(&a.list, a.screen); ui_to_frame(a.screen, a.shown); show = &a.shown[0][0]; }
        } else if (a.mode == MODE_MENU) {
            menu_action(&a, sysmenu_update(&a.menu, &a.info, p1 | p2));
            if (a.mode == MODE_MENU) { sysmenu_draw(&a.menu, &a.info, a.screen); ui_to_frame(a.screen, a.shown); show = &a.shown[0][0]; }
            else if (a.mode == MODE_LAUNCHER) { launcher_draw(&a.list, a.screen); ui_to_frame(a.screen, a.shown); show = &a.shown[0][0]; }
        } else {
            machine_set_pad(a.m, 0, p1);
            machine_set_pad(a.m, 1, p2);
            if (a.dwin) debugger_run_frame(&a.dbg, a.m);       /* pauses at breakpoints */
            else machine_run_frame(a.m);
            if (a.host.launcher_requested) {
                a.host.launcher_requested = false;
                open_launcher(&a, a.launcher_dir[0] ? a.launcher_dir : ".");
            }
            char next_program[1200];            /* BASIC's CART"name" */
            if (emu_take_program_request(next_program, sizeof next_program)) load_file(&a, next_program);
        }

        int16_t buf[2048];
        bool paused = a.dwin && a.dbg.paused;
        uint32_t n = (a.mode == MODE_RUN && !paused) ? machine_take_audio(a.m, buf, 2048) : 0;
        if (a.audio && n) {
            for (uint32_t i = 0; i < n; i++) buf[i] = (int16_t)(buf[i] * a.info.volume / 10);
            /* Keep at most ~4 frames queued so latency stays low. */
            if (SDL_GetQueuedAudioSize(a.audio) < (Uint32)(APU_RATE / 60 * 4 * 2))
                SDL_QueueAudio(a.audio, buf, n * sizeof *buf);
        }

        SDL_UpdateTexture(a.tex, NULL, show, FB_W * sizeof a.m->fb[0][0]);
        SDL_SetRenderDrawColor(a.ren, 0, 0, 0, 255);
        SDL_RenderClear(a.ren);
        SDL_RenderCopy(a.ren, a.tex, NULL, NULL);
        SDL_RenderPresent(a.ren);
        if (a.dwin) {
            debugger_draw(&a.dbg, a.m, a.dbuf);
            SDL_UpdateTexture(a.dtex, NULL, a.dbuf, DBG_W * sizeof a.dbuf[0][0]);
            SDL_RenderClear(a.dren);
            SDL_RenderCopy(a.dren, a.dtex, NULL, NULL);
            SDL_RenderPresent(a.dren);
        }

        next += (uint64_t)(frame_s * (double)freq);
        uint64_t now = SDL_GetPerformanceCounter();
        if (now < next) SDL_Delay((Uint32)((next - now) * 1000 / freq));
        else if (now - next > freq / 4) next = now;                /* fell behind: resync */
    }

    launcher_close(&a.list);
    emu_host_close(&a.host);
    machine_destroy(a.m);
    SDL_Quit();
    return 0;
}
