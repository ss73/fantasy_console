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

#include <stdio.h>
#include <string.h>

#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pico/util/queue.h"
#include "pio_usb.h"
#include "tusb.h"

#include "link.h"

#define USB_DP 16                                      // and D- on 17
#define USB_PIO 1                                      // PIO 0 reads the SNES ports

// SNES bits (common/link.h, LINK_PADS)
enum { S_B = 1 << 0, S_Y = 1 << 1, S_SELECT = 1 << 2, S_START = 1 << 3, S_UP = 1 << 4,
       S_DOWN = 1 << 5, S_LEFT = 1 << 6, S_RIGHT = 1 << 7, S_A = 1 << 8, S_X = 1 << 9,
       S_L = 1 << 10, S_R = 1 << 11 };

static queue_t events;                                 // core 1 -> core 0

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
} pad;

static pad pads[USB_PADS];

// Which SNES button each HID button (1, 2, ...) is. Most pads number their face buttons from the
// bottom one clockwise, as an Xbox pad's A, B, X, Y: bottom is SNES B, right is A, left Y, top X.
static const uint16_t map_generic[16] = { S_B, S_A, S_Y, S_X, S_L, S_R, S_L, S_R, S_SELECT, S_START };
// The common USB SNES lookalikes (DragonRise 0079:0011): X, A, B, Y, L, R, -, -, Select, Start
static const uint16_t map_snes_clone[16] = { S_X, S_A, S_B, S_Y, S_L, S_R, 0, 0, S_SELECT, S_START };
// Sony DualShock 4 and DualSense: Square, Cross, Circle, Triangle, L1, R1, L2, R2, Share, Options
static const uint16_t map_sony[16] = { S_Y, S_B, S_A, S_X, S_L, S_R, S_L, S_R, S_SELECT, S_START };

static const struct { uint16_t vid, pid; const uint16_t *map; } known[] = {
    { 0x0079, 0x0011, map_snes_clone },
    { 0x054C, 0x05C4, map_sony }, { 0x054C, 0x09CC, map_sony }, { 0x054C, 0x0CE6, map_sony },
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
                    if (to && !to->size) {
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

static void pad_report(pad *pd, const uint8_t *r, uint16_t len) {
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

static volatile int mice;

int usbhost_devices(void) {
    return devices;
}

void usbhost_describe(char *buf, int size) {
    int k = 0, p = 0;
    for (int i = 0; i < 4; i++)
        k += keyboards[i].dev != 0;
    for (int i = 0; i < USB_PADS; i++)
        p += pads[i].used;
    snprintf(buf, (size_t)size, "%d devices: %d keyboards, %d mice, %d pads", devices, k, mice, p);
}

void tuh_mount_cb(uint8_t dev) {
    devices++;
    uint16_t vid = 0, pid = 0;
    tuh_vid_pid_get(dev, &vid, &pid);
    printf("usb: device %u connected, %04x:%04x\n", dev, vid, pid);
}

void tuh_umount_cb(uint8_t dev) {
    devices--;
    printf("usb: device %u disconnected\n", dev);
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
                printf("usb: keyboard (device %u)\n", dev);
                break;
            }
        }
    } else if (proto == HID_ITF_PROTOCOL_MOUSE) {
        printf("usb: mouse (device %u)\n", dev);
        mice++;
    } else {
        pad *pd = NULL;
        for (int i = 0; i < USB_PADS && !pd; i++)
            if (!pads[i].used)
                pd = &pads[i];
        if (!pd || !parse_pad(pd, desc, len)) {
            printf("usb: HID interface %u of device %u: not a keyboard, mouse or pad\n", idx, dev);
            return;
        }
        pd->dev = dev, pd->idx = idx, pd->buttons = 0, pd->map = map_generic;
        for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
            if (known[i].vid == vid && known[i].pid == pid)
                pd->map = known[i].map;
        int nb = 0;
        for (int i = 0; i < 16; i++)
            nb += pd->button[i].size != 0;
        printf("usb: pad (device %u): %d buttons%s%s%s\n", dev, nb, pd->x.size ? ", X" : "",
               pd->y.size ? ", Y" : "", pd->hat.size ? ", hat" : "");
        pd->used = true;
    }
    tuh_hid_receive_report(dev, idx);
}

void tuh_hid_umount_cb(uint8_t dev, uint8_t idx) {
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

// ---- core 1

static void core1_main(void) {
    sleep_ms(10);
    pio_usb_configuration_t cfg = PIO_USB_DEFAULT_CONFIG;
    cfg.pin_dp = USB_DP;
    cfg.pio_tx_num = USB_PIO;
    cfg.pio_rx_num = USB_PIO;
    tuh_configure(BOARD_TUH_RHPORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &cfg);
    tuh_init(BOARD_TUH_RHPORT);
    for (;;)
        tuh_task();
}

void usbhost_start(void) {
    queue_init(&events, sizeof(usb_event), 64);
    multicore_launch_core1(core1_main);
}

bool usbhost_event(usb_event *e) {
    return queue_try_remove(&events, e);
}

bool usbhost_pad(int i, uint16_t *buttons) {
    if (i < 0 || i >= USB_PADS || !pads[i].used)
        return false;
    *buttons = pads[i].buttons;
    return true;
}
