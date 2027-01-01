// The USB-A port (usbhost.h): TinyUSB's host stack on PIO-USB, run by core 1 so that its 1 ms
// frame timer and bit-banged transfers never wait on core 0's work.
//
// Keyboards and mice are read in boot protocol (TinyUSB asks for it), which every keyboard and
// mouse offers: an 8-byte keyboard report, and buttons, X, Y and wheel for a mouse. A keyboard
// report becomes key-down and key-up events (modifiers as HID usages 224-231); a mouse report
// becomes one movement event. A pad is any other HID interface whose report descriptor has a
// Joystick or Gamepad collection: the descriptor is parsed for its buttons, X and Y axes and hat
// switch, which map onto the SNES layout (sticks and hat as the D-pad).

#include "usbhost.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pico/util/queue.h"
#include "pio_usb.h"
#include "tusb.h"

#include "bt.h"
#include "link.h"

#define USB_DP 16                                      // and D- on 17
#define USB_PIO 1                                      // PIO 0 reads the SNES ports

// SNES bits (common/link.h, LINK_PADS)
enum { S_B = 1 << 0, S_Y = 1 << 1, S_SELECT = 1 << 2, S_START = 1 << 3, S_UP = 1 << 4,
       S_DOWN = 1 << 5, S_LEFT = 1 << 6, S_RIGHT = 1 << 7, S_A = 1 << 8, S_X = 1 << 9,
       S_L = 1 << 10, S_R = 1 << 11 };

static queue_t events;                                 // core 1 -> core 0
static volatile bool host_ready;
static uint8_t ds3_dev, ds3_idx;                       // a DualShock 3 waiting for the address
static bool ds3_waiting;
static queue_t notes;                                  // core 1 -> core 0: lines for the serial console
static char last_note[USB_NOTE];                       // the latest, repeated in the status line
static volatile bool queues_ready;                     // (TinyUSB may log before usbhost_start)

// Core 1 never prints itself (writing to the USB serial port from inside the host's callbacks can
// lock both stacks up): its lines go to core 0, which prints them
static void note(const char *fmt, ...) {
    char line[USB_NOTE];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    line[strcspn(line, "\n")] = 0;
    memcpy(last_note, line, sizeof line);
    if (queues_ready)
        queue_try_add(&notes, line);
}

// TinyUSB's log (tusb_config.h): pieces of lines, gathered into whole ones for note()
int usbhost_log(const char *fmt, ...) {
    static char line[USB_NOTE];
    static int n;
    char piece[USB_NOTE];
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(piece, sizeof piece, fmt, ap);
    va_end(ap);
    for (const char *p = piece; *p; p++) {
        if (*p == '\n' || n == USB_NOTE - 1) {
            line[n] = 0;
            if (n)
                note("%s", line);
            n = 0;
        } else if (*p != '\r') {
            line[n++] = *p;
        }
    }
    return len;
}

// ---- pads: what a report descriptor says about where each control is

typedef struct {
    uint16_t pos;                                      // bit position in the report (after its ID)
    uint8_t size;                                      // bits; 0: the pad hasn't got it
    int32_t min, max;                                  // logical range
} field;

typedef struct {
    volatile bool used;
    volatile uint16_t buttons;                         // read by core 0
    uint8_t dev, idx;
    uint8_t report_id;                                 // 0: reports have no ID byte
    field button[16], x, y, hat;
    const uint16_t *map;                               // HID button n+1 -> SNES bits
    char name[21];                                     // for the console's Controllers page
} pad;

static pad pads[USB_PADS];

// Which SNES button each HID button (1, 2, ...) is. Most pads number their face buttons from the
// bottom one clockwise, as an Xbox pad's A, B, X, Y: bottom is SNES B, right is A, left Y, top X.
static const uint16_t map_generic[16] = { S_B, S_A, S_Y, S_X, S_L, S_R, S_L, S_R, S_SELECT, S_START };
// The common USB SNES lookalikes (DragonRise 0079:0011): X, A, B, Y, L, R, -, -, Select, Start
static const uint16_t map_snes_clone[16] = { S_X, S_A, S_B, S_Y, S_L, S_R, 0, 0, S_SELECT, S_START };
// Sony DualShock 4 and DualSense: Square, Cross, Circle, Triangle, L1, R1, L2, R2, Share, Options
static const uint16_t map_sony[16] = { S_Y, S_B, S_A, S_X, S_L, S_R, S_L, S_R, S_SELECT, S_START };

// PlayStation-style USB pads (ShanWan 2563:0523): Triangle, Circle, Cross, Square, L1, R1, L2, R2,
// Select, Start
static const uint16_t map_ps_clone[16] = { S_X, S_A, S_B, S_Y, S_L, S_R, S_L, S_R, S_SELECT, S_START };

// Sony DualShock 3 (and the clones that take its ID), over USB: Select, L3, R3, Start, the D-pad as
// four buttons (up, right, down, left), L2, R2, L1, R1, Triangle, Circle, Cross, Square
static const uint16_t map_ds3[16] = { S_SELECT, 0, 0, S_START, S_UP, S_RIGHT, S_DOWN, S_LEFT,
                                      S_L, S_R, S_L, S_R, S_X, S_A, S_B, S_Y };

static const struct { uint16_t vid, pid; const uint16_t *map; const char *name; } known[] = {
    { 0x054C, 0x0268, map_ds3, "DUALSHOCK 3" },
    { 0x0079, 0x0011, map_snes_clone, "SNES-STYLE PAD" }, { 0x2563, 0x0523, map_ps_clone, "PS-STYLE PAD" },
    { 0x054C, 0x05C4, map_sony, "DUALSHOCK 4" }, { 0x054C, 0x09CC, map_sony, "DUALSHOCK 4" },
    { 0x054C, 0x0CE6, map_sony, "DUALSENSE" },
};

static int32_t item_value(const uint8_t *p, int n, bool is_signed) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++)
        v |= (uint32_t)p[i] << (8 * i);
    if (is_signed && n && n < 4 && (v >> (8 * n - 1)) & 1)
        v |= ~0u << (8 * n);                           // sign-extended
    return (int32_t)v;
}

// Finds a pad's controls in its report descriptor; false if it has no Joystick or Gamepad
// collection with buttons or axes
static bool parse_pad(pad *pd, const uint8_t *d, uint16_t len) {
    static uint16_t pos_of[256];                       // each report ID's bit position so far
    memset(pos_of, 0, sizeof pos_of);
    memset(pd->button, 0, sizeof pd->button);
    memset(&pd->x, 0, sizeof pd->x);
    memset(&pd->y, 0, sizeof pd->y);
    memset(&pd->hat, 0, sizeof pd->hat);
    uint16_t page = 0, usages[16];
    int nusages = 0, depth = 0, pad_depth = -1;
    uint32_t umin = 0, umax = 0;
    int32_t lmin = 0, lmax = 0;
    uint8_t rsize = 0, rcount = 0, id = 0, pad_id = 0;
    bool found = false;
    for (uint16_t i = 0; i < len;) {
        uint8_t b = d[i];
        if (b == 0xFE) {                               // a long item: skipped
            if (i + 1 >= len) break;
            i += (uint16_t)(3 + d[i + 1]);
            continue;
        }
        int n = (b & 3) == 3 ? 4 : b & 3, type = (b >> 2) & 3, tag = b >> 4;
        if (i + 1 + n > len)
            break;
        const uint8_t *v = d + i + 1;
        i += (uint16_t)(1 + n);
        if (type == 1) {                               // global
            switch (tag) {
            case 0x0: page = (uint16_t)item_value(v, n, false); break;
            case 0x1: lmin = item_value(v, n, true); break;
            case 0x2: lmax = item_value(v, n, true); break;
            case 0x7: rsize = (uint8_t)item_value(v, n, false); break;
            case 0x8: id = (uint8_t)item_value(v, n, false); break;
            case 0x9: rcount = (uint8_t)item_value(v, n, false); break;
            }
        } else if (type == 2) {                        // local
            uint32_t u = (uint32_t)item_value(v, n, false);
            if (n == 4) u &= 0xFFFF;                   // (the page in the top half: assumed the same)
            if (tag == 0x0 && nusages < 16) usages[nusages++] = (uint16_t)u;
            else if (tag == 0x1) umin = u;
            else if (tag == 0x2) umax = u;
        } else if (type == 0) {                        // main
            if (tag == 0xA) {                          // Collection
                if (pad_depth < 0 && page == 0x01 && nusages && (usages[0] == 0x04 || usages[0] == 0x05))
                    pad_depth = depth;
                depth++;
            } else if (tag == 0xC) {                   // End Collection
                depth--;
                if (depth == pad_depth) pad_depth = -1;
            } else if (tag == 0x8) {                   // Input
                uint8_t flags = n ? v[0] : 0;
                bool use = pad_depth >= 0 && !(flags & 1) && (flags & 2) && (!found || id == pad_id);
                for (int k = 0; k < rcount; k++) {
                    uint32_t u = k < nusages ? usages[k] : umax >= umin && (umin || umax) ? umin + (uint32_t)k :
                                 nusages ? usages[nusages - 1] : 0;
                    if (umax >= umin && (umin || umax) && u > umax) u = umax;
                    field f = { pos_of[id], rsize, lmin, lmax };
                    if (f.max < f.min && rsize < 32)    // a range written unsigned
                        f.max = (int32_t)((1u << rsize) - 1);
                    field *to = NULL;
                    if (use && page == 0x09 && u >= 1 && u <= 16) to = &pd->button[u - 1];
                    else if (use && page == 0x01 && u == 0x30) to = &pd->x;
                    else if (use && page == 0x01 && u == 0x31) to = &pd->y;
                    else if (use && page == 0x01 && u == 0x39) to = &pd->hat;
                    // the first of each button and the hat, but the last of each axis: the USB SNES
                    // lookalikes (0079:0011) call five bytes X, X, X, X, Y, and the fourth is the
                    // X that moves (the first is always 1)
                    if (to && (!to->size || to == &pd->x || to == &pd->y)) {
                        *to = f;
                        found = true;
                        pad_id = id;
                    }
                    pos_of[id] = (uint16_t)(pos_of[id] + rsize);
                }
            } else if (tag == 0x9 || tag == 0xB) {     // Output, Feature: no input bits
            }
            nusages = 0;
            umin = umax = 0;
        }
    }
    pd->report_id = pad_id;
    return found;
}

static int32_t get_bits(const uint8_t *r, uint16_t len, const field *f) {
    uint32_t v = 0;
    for (int b = 0; b < f->size && b < 32; b++) {
        uint32_t bit = f->pos + (uint32_t)b;
        if (bit / 8 < len && (r[bit / 8] >> (bit % 8)) & 1)
            v |= 1u << b;
    }
    if (f->min < 0 && f->size < 32 && (v >> (f->size - 1)) & 1)
        v |= ~0u << f->size;
    return (int32_t)v;
}

static uint16_t axis(const uint8_t *r, uint16_t len, const field *f, uint16_t lo, uint16_t hi) {
    if (!f->size || f->max <= f->min)
        return 0;
    int32_t v = get_bits(r, len, f), span = f->max - f->min;
    if (v < f->min + span / 4) return lo;              // a quarter of the way from either end
    if (v > f->max - span / 4) return hi;
    return 0;
}

// USB_DEBUG_PADS: a pad's report descriptor when it connects and its reports when they change,
// in hex on the serial console, for working out a pad that maps wrongly
#ifndef USB_DEBUG_PADS
#define USB_DEBUG_PADS 0
#endif

static void note(const char *fmt, ...);

static void hex_notes(const char *what, const uint8_t *d, uint16_t len) {
    for (uint16_t i = 0; i < len; i += 24) {
        char line[USB_NOTE];
        int n = snprintf(line, sizeof line, "%s %3u:", what, i);
        for (uint16_t k = i; k < len && k < i + 24 && n < USB_NOTE - 3; k++)
            n += snprintf(line + n, sizeof line - (size_t)n, " %02x", d[k]);
        note("%s", line);
    }
}

static void pad_report(pad *pd, const uint8_t *r, uint16_t len) {
    if (USB_DEBUG_PADS) {
        static uint8_t last[64];
        static uint16_t last_len;
        if (len <= sizeof last && (len != last_len || memcmp(r, last, len))) {
            hex_notes("report", r, len);
            memcpy(last, r, len);
            last_len = len;
        }
    }
    if (pd->report_id) {
        if (!len || r[0] != pd->report_id)
            return;                                    // another report of this interface
        r++, len--;
    }
    uint16_t s = 0;
    for (int i = 0; i < 16; i++)
        if (pd->button[i].size && get_bits(r, len, &pd->button[i]))
            s |= pd->map[i];
    s |= axis(r, len, &pd->x, S_LEFT, S_RIGHT) | axis(r, len, &pd->y, S_UP, S_DOWN);
    if (pd->hat.size) {
        static const uint16_t dirs[8] = { S_UP, S_UP | S_RIGHT, S_RIGHT, S_DOWN | S_RIGHT, S_DOWN,
                                          S_DOWN | S_LEFT, S_LEFT, S_UP | S_LEFT };
        int32_t h = get_bits(r, len, &pd->hat) - pd->hat.min;
        if (h >= 0 && h < 8 && pd->hat.max - pd->hat.min >= 7)
            s |= dirs[h];
    }
    pd->buttons = s;
}

// ---- keyboards and mice

typedef struct {
    uint8_t dev, idx;
    uint8_t last[8];                                   // the keyboard's report before
} keyboard;

static keyboard keyboards[4];

static void event(uint8_t type, const uint8_t *data, uint8_t len) {
    usb_event e = { type, len, { 0 } };
    memcpy(e.data, data, len);
    queue_try_add(&events, &e);                        // (full: dropped, as the console's own FIFO does)
}

static void key(uint8_t usage, bool released) {
    uint8_t d[2] = { usage, released ? 1 : 0 };
    event(LINK_KEY, d, 2);
}

static bool has(const uint8_t *keys, uint8_t k) {
    for (int i = 2; i < 8; i++)
        if (keys[i] == k)
            return true;
    return false;
}

static void keyboard_report(keyboard *kb, const uint8_t *r, uint16_t len) {
    if (len < 8)
        return;
    for (int i = 2; i < 8; i++)
        if (r[i] == 1)                                 // too many keys down: this report says nothing
            return;
    uint8_t changed = r[0] ^ kb->last[0];
    for (int b = 0; b < 8; b++)
        if (changed & (1 << b))
            key((uint8_t)(224 + b), !(r[0] & (1 << b)));
    for (int i = 2; i < 8; i++)
        if (kb->last[i] > 3 && !has(r, kb->last[i]))
            key(kb->last[i], true);
    for (int i = 2; i < 8; i++)
        if (r[i] > 3 && !has(kb->last, r[i]))
            key(r[i], false);
    memcpy(kb->last, r, 8);
}

static void mouse_report(const uint8_t *r, uint16_t len) {
    if (len < 3)
        return;
    int16_t dx = (int8_t)r[1], dy = (int8_t)r[2];
    uint8_t d[6] = { (uint8_t)dx, (uint8_t)(dx >> 8), (uint8_t)dy, (uint8_t)(dy >> 8), r[0] & 7,
                     len >= 4 ? r[3] : 0 };
    event(LINK_MOUSE, d, 6);
}

// ---- TinyUSB's callbacks (core 1)

static volatile int devices;
static uint32_t mounted;                               // the device addresses fully set up

static volatile int mice;

int usbhost_devices(void) {
    return devices;
}

int usbhost_keyboards(void) {
    int k = 0;
    for (int i = 0; i < 4; i++)
        k += keyboards[i].dev != 0;
    return k;
}

int usbhost_mice(void) {
    return mice;
}

void usbhost_describe(char *buf, int size) {
    int k = 0, p = 0;
    for (int i = 0; i < 4; i++)
        k += keyboards[i].dev != 0;
    for (int i = 0; i < USB_PADS; i++)
        p += pads[i].used;
    snprintf(buf, (size_t)size, "%d devices: %d keyboards, %d mice, %d pads (last: %s)", devices, k, mice, p,
             last_note[0] ? last_note : "nothing yet");
}

void tuh_mount_cb(uint8_t dev) {
    devices++;
    mounted |= 1u << dev;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev, &vid, &pid);
    note("device %u connected, %04x:%04x\n", dev, vid, pid);
}

void tuh_umount_cb(uint8_t dev) {
    if (mounted & (1u << dev))                     // (not one that never finished setting up)
        devices--;
    mounted &= ~(1u << dev);
    note("device %u disconnected\n", dev);
}

// Every HID interface being read: each report asks for the next (tuh_hid_report_received_cb), and
// if one of those asks fails the interface goes quiet while it stays connected (a wireless
// keyboard's receiver did); core 1 asks again for any found idle (listen_again)
#define LISTENED 8
static struct { uint8_t dev, idx; } listened[LISTENED];
static uint32_t relistened;

static void listen_add(uint8_t dev, uint8_t idx) {
    for (int i = 0; i < LISTENED; i++)
        if (!listened[i].dev) {
            listened[i].dev = dev, listened[i].idx = idx;
            return;
        }
}

static void listen_again(void) {
    static uint32_t next;
    uint32_t now = time_us_32();
    if ((int32_t)(now - next) < 0)
        return;
    next = now + 20000;
    for (int i = 0; i < LISTENED; i++)
        if (listened[i].dev && tuh_hid_receive_ready(listened[i].dev, listened[i].idx)
            && tuh_hid_receive_report(listened[i].dev, listened[i].idx)) {
            relistened++;
            note("HID interface %u of device %u had stopped being read: reading it again (%lu times)\n",
                 listened[i].idx, listened[i].dev, (unsigned long)relistened);
        }
}

void tuh_hid_mount_cb(uint8_t dev, uint8_t idx, const uint8_t *desc, uint16_t len) {
    uint8_t proto = tuh_hid_interface_protocol(dev, idx);
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev, &vid, &pid);
    if (proto == HID_ITF_PROTOCOL_KEYBOARD) {
        for (int i = 0; i < 4; i++) {
            if (!keyboards[i].dev) {
                memset(&keyboards[i], 0, sizeof keyboards[i]);
                keyboards[i].dev = dev, keyboards[i].idx = idx;
                note("keyboard (device %u)\n", dev);
                break;
            }
        }
    } else if (proto == HID_ITF_PROTOCOL_MOUSE) {
        note("mouse (device %u)\n", dev);
        mice++;
    } else {
        pad *pd = NULL;
        for (int i = 0; i < USB_PADS && !pd; i++)
            if (!pads[i].used)
                pd = &pads[i];
        if (USB_DEBUG_PADS) {
            note("HID interface %u of device %u (%04x:%04x): report descriptor, %u bytes", idx, dev, vid, pid, len);
            hex_notes("desc", desc, len);
        }
        if (!pd || !parse_pad(pd, desc, len)) {
            note("HID interface %u of device %u: not a keyboard, mouse or pad\n", idx, dev);
            return;
        }
        pd->dev = dev, pd->idx = idx, pd->buttons = 0, pd->map = map_generic;
        snprintf(pd->name, sizeof pd->name, "PAD %04X:%04X", vid, pid);
        for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
            if (known[i].vid == vid && known[i].pid == pid) {
                pd->map = known[i].map;
                snprintf(pd->name, sizeof pd->name, "%s", known[i].name);
            }
        if (vid == 0x054C && pid == 0x0268) {          // a DualShock 3: pair it with our Bluetooth
            ds3_dev = dev, ds3_idx = idx;
            ds3_waiting = true;
        }
        int nb = 0;
        for (int i = 0; i < 16; i++)
            nb += pd->button[i].size != 0;
        note("pad (device %u): %d buttons%s%s%s\n", dev, nb, pd->x.size ? ", X" : "",
               pd->y.size ? ", Y" : "", pd->hat.size ? ", hat" : "");
        if (USB_DEBUG_PADS)
            note("pad layout: report ID %u; X at bit %u, %u bits, %ld..%ld; Y at bit %u, %u bits, %ld..%ld; "
                 "hat at bit %u, %u bits; button 1 at bit %u", pd->report_id, pd->x.pos, pd->x.size,
                 (long)pd->x.min, (long)pd->x.max, pd->y.pos, pd->y.size, (long)pd->y.min, (long)pd->y.max,
                 pd->hat.pos, pd->hat.size, pd->button[0].pos);
        pd->used = true;
    }
    listen_add(dev, idx);
    tuh_hid_receive_report(dev, idx);
}

void tuh_hid_umount_cb(uint8_t dev, uint8_t idx) {
    for (int i = 0; i < LISTENED; i++)
        if (listened[i].dev == dev && listened[i].idx == idx)
            listened[i].dev = 0;
    if (tuh_hid_interface_protocol(dev, idx) == HID_ITF_PROTOCOL_MOUSE)
        mice--;
    for (int i = 0; i < 4; i++) {
        keyboard *kb = &keyboards[i];
        if (kb->dev == dev && kb->idx == idx) {        // whatever it held is let go
            uint8_t none[8] = { 0 };
            keyboard_report(kb, none, 8);
            kb->dev = 0;
        }
    }
    for (int i = 0; i < USB_PADS; i++)
        if (pads[i].used && pads[i].dev == dev && pads[i].idx == idx)
            pads[i].used = false, pads[i].buttons = 0;
}

void tuh_hid_report_received_cb(uint8_t dev, uint8_t idx, const uint8_t *r, uint16_t len) {
    uint8_t proto = tuh_hid_interface_protocol(dev, idx);
    if (proto == HID_ITF_PROTOCOL_KEYBOARD) {
        for (int i = 0; i < 4; i++)
            if (keyboards[i].dev == dev && keyboards[i].idx == idx)
                keyboard_report(&keyboards[i], r, len);
    } else if (proto == HID_ITF_PROTOCOL_MOUSE) {
        mouse_report(r, len);
    } else {
        for (int i = 0; i < USB_PADS; i++)
            if (pads[i].used && pads[i].dev == dev && pads[i].idx == idx)
                pad_report(&pads[i], r, len);
    }
    tuh_hid_receive_report(dev, idx);
}

// ---- pairing a DualShock 3: over USB it is told the address of the Bluetooth host it should
// connect to (feature report 0xF5: 1, 0, then the address), as the PS3 does; then, unplugged, it
// connects to the console when its PS button is pressed


static void ds3_pair(void) {
    static uint8_t report[8];
    if (!ds3_waiting || !bt_addr_ready)
        return;
    ds3_waiting = false;
    report[0] = 0x01;
    report[1] = 0x00;
    for (int i = 0; i < 6; i++)
        report[2 + i] = bt_addr[i];
    bool ok = tuh_hid_set_report(ds3_dev, ds3_idx, 0xF5, HID_REPORT_TYPE_FEATURE, report, sizeof report);
    note("DualShock 3: telling it to connect to %02X:%02X:%02X:%02X:%02X:%02X%s", report[2], report[3],
         report[4], report[5], report[6], report[7], ok ? "" : " (the request couldn't be sent)");
}

static uint8_t ds3_readback[8];

void tuh_hid_set_report_complete_cb(uint8_t dev, uint8_t idx, uint8_t report_id, uint8_t type, uint16_t len) {
    if (report_id != 0xF5)
        return;
    note("DualShock 3: the address %s", len ? "was taken" : "was refused");
    memset(ds3_readback, 0, sizeof ds3_readback);      // what it holds now, to be sure
    tuh_hid_get_report(dev, idx, 0xF5, HID_REPORT_TYPE_FEATURE, ds3_readback, sizeof ds3_readback);
}

void tuh_hid_get_report_complete_cb(uint8_t dev, uint8_t idx, uint8_t report_id, uint8_t type, uint16_t len) {
    if (report_id != 0xF5)
        return;
    const uint8_t *r = ds3_readback;
    if (len >= 8)
        note("DualShock 3: it will connect to %02X:%02X:%02X:%02X:%02X:%02X; unplug it and press PS",
             r[2], r[3], r[4], r[5], r[6], r[7]);
    else
        note("DualShock 3: reading its address back failed (%u bytes)", len);
}

// ---- core 1

volatile uint32_t usbhost_beat;

static void core1_main(void) {
    // core 0's flash writes (Bluetooth keys, the Wi-Fi network) pause this core meanwhile; without
    // this, flash_safe_execute refuses them
    flash_safe_execute_core_init();
    sleep_ms(10);
    pio_usb_configuration_t cfg = PIO_USB_DEFAULT_CONFIG;
    cfg.pin_dp = USB_DP;
    cfg.pio_tx_num = USB_PIO;
    cfg.pio_rx_num = USB_PIO;
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &cfg);
    tuh_init(BOARD_TUH_RHPORT);
    host_ready = true;
    for (;;) {
        tuh_task();
        listen_again();
        ds3_pair();
        usbhost_beat++;                                // (main.c's watchdog: this core still runs)
    }
}

bool usbhost_ready(void) {
    return host_ready;
}

void usbhost_start(void) {
    queue_init(&events, sizeof(usb_event), 64);
    queue_init(&notes, USB_NOTE, 64);
    queues_ready = true;
    multicore_launch_core1(core1_main);
}

bool usbhost_note(char line[USB_NOTE]) {
    return queues_ready && queue_try_remove(&notes, line);
}

bool usbhost_event(usb_event *e) {
    return queues_ready && queue_try_remove(&events, e);
}

bool usbhost_pad_name(int i, char *buf, int size) {
    if (i < 0 || i >= USB_PADS || !pads[i].used)
        return false;
    snprintf(buf, (size_t)size, "%s", pads[i].name);
    return true;
}

bool usbhost_pad(int i, uint16_t *buttons) {
    if (i < 0 || i >= USB_PADS || !pads[i].used)
        return false;
    *buttons = pads[i].buttons;
    return true;
}
