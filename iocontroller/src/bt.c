// Bluetooth (bt.h): Bluepad32 as a "custom platform" on the SDK's BTstack. Everything here runs on
// core 0 in BTstack's run loop, which also calls the rest of core 0's work (main.c) every
// millisecond, so no Bluetooth callback ever runs inside an interrupt or alongside it.
//
// Bluepad32 finds and connects pads itself (classic and BLE) and gives each report as a
// uni_gamepad_t: D-pad bits, face buttons by position (A bottom, B right, X left, Y top), shoulders,
// triggers, Select and Start, and the sticks from -512 to 511. A DualShock 3 can't be paired over
// the air: it is told the console's address over USB (usbhost.c) and then connects by itself.
//
// Keyboards and mice become key and mouse events for the link, as USB ones do (usbhost.c).
//
// New pads are taken only while pairing is on (bt_pair, from the console's Controllers page), and
// only then does the radio look for devices: looking takes the airtime Wi-Fi needs to find and join
// networks. Paired classic pads (DualShock 3 and 4), whose keys BTstack keeps in flash, connect to
// us whenever they are switched on; paired BLE pads need pairing turned on to be found again.

#include "bt.h"

#include <stdio.h>
#include <string.h>

#include "ble/le_device_db.h"
#include "btstack_run_loop.h"
#include "pico/cyw43_arch.h"
#include "pico/time.h"
#include "uni.h"
#include "link.h"
#include "usbhost.h"

volatile bool bt_addr_ready;
static const char *bt_state = "starting";
volatile uint8_t bt_addr[6];

// SNES bits (common/link.h, LINK_PADS)
enum { S_B = 1 << 0, S_Y = 1 << 1, S_SELECT = 1 << 2, S_START = 1 << 3, S_UP = 1 << 4,
       S_DOWN = 1 << 5, S_LEFT = 1 << 6, S_RIGHT = 1 << 7, S_A = 1 << 8, S_X = 1 << 9,
       S_L = 1 << 10, S_R = 1 << 11 };

static struct {
    uni_hid_device_t *dev;                             // NULL: free
    uint16_t buttons;
} pads[BT_PADS];

// keyboards and mice
#define BT_INPUTS 4
static struct {
    uni_hid_device_t *dev;                             // NULL: free
    bool keyboard;                                     // else a mouse
    uni_keyboard_t last;                               // the keyboard's state before
} inputs[BT_INPUTS];

#define EVENTS 32                                      // for main.c to send, in order
static usb_event events[EVENTS];
static unsigned ev_head, ev_tail;

static void event(uint8_t type, const uint8_t *data, uint8_t len) {
    if (ev_head - ev_tail >= EVENTS)
        return;                                        // (full: dropped)
    usb_event *e = &events[ev_head++ % EVENTS];
    e->type = type, e->len = len;
    memcpy(e->data, data, len);
}

static void key(uint8_t usage, bool released) {
    uint8_t d[2] = { usage, released ? 1 : 0 };
    event(LINK_KEY, d, 2);
}

static bool has(const uint8_t *keys, uint8_t k) {
    for (int i = 0; i < UNI_KEYBOARD_PRESSED_KEYS_MAX; i++)
        if (keys[i] == k)
            return true;
    return false;
}

static void keyboard_state(uni_keyboard_t *last, const uni_keyboard_t *kb) {
    uint8_t changed = kb->modifiers ^ last->modifiers;
    for (int b = 0; b < 8; b++)
        if (changed & (1 << b))
            key((uint8_t)(224 + b), !(kb->modifiers & (1 << b)));
    for (int i = 0; i < UNI_KEYBOARD_PRESSED_KEYS_MAX; i++)
        if (last->pressed_keys[i] > 3 && !has(kb->pressed_keys, last->pressed_keys[i]))
            key(last->pressed_keys[i], true);
    for (int i = 0; i < UNI_KEYBOARD_PRESSED_KEYS_MAX; i++)
        if (kb->pressed_keys[i] > 3 && !has(last->pressed_keys, kb->pressed_keys[i]))
            key(kb->pressed_keys[i], false);
    *last = *kb;
}

static int16_t clamp16(int32_t v) {
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static void mouse_state(const uni_mouse_t *m) {
    int16_t dx = clamp16(m->delta_x), dy = clamp16(m->delta_y);
    uint8_t d[6] = { (uint8_t)dx, (uint8_t)(dx >> 8), (uint8_t)dy, (uint8_t)(dy >> 8),
                     (uint8_t)m->buttons, (uint8_t)m->scroll_wheel };
    event(LINK_MOUSE, d, 6);
}

static int input_of(uni_hid_device_t *d) {
    for (int i = 0; i < BT_INPUTS; i++)
        if (inputs[i].dev == d)
            return i;
    return -1;
}

static uint64_t pair_until;                            // new pads are taken until then (time_us_64)

// A pad paired before: a classic link key or a BLE bond for its address
static bool paired(bd_addr_t addr) {
    link_key_t key;
    link_key_type_t type;
    if (gap_get_link_key_for_bd_addr(addr, key, &type))
        return true;
    for (int i = 0; i < le_device_db_max_count(); i++) {
        int addr_type = 0;
        bd_addr_t a;
        sm_key_t irk;
        memset(a, 0, sizeof a);
        le_device_db_info(i, &addr_type, a, irk);
        if (memcmp(a, addr, sizeof a) == 0)
            return true;
    }
    return false;
}

static int pad_of(uni_hid_device_t *d) {
    for (int i = 0; i < BT_PADS; i++)
        if (pads[i].dev == d)
            return i;
    return -1;
}

static uint16_t snes_of(const uni_gamepad_t *gp) {
    uint16_t s = 0;
    if (gp->dpad & DPAD_UP) s |= S_UP;
    if (gp->dpad & DPAD_DOWN) s |= S_DOWN;
    if (gp->dpad & DPAD_LEFT) s |= S_LEFT;
    if (gp->dpad & DPAD_RIGHT) s |= S_RIGHT;
    if (gp->axis_x < -256) s |= S_LEFT;                // the left stick, past half way, as the D-pad
    if (gp->axis_x > 256) s |= S_RIGHT;
    if (gp->axis_y < -256) s |= S_UP;
    if (gp->axis_y > 256) s |= S_DOWN;
    if (gp->buttons & BUTTON_A) s |= S_B;              // by position: bottom, right, left, top
    if (gp->buttons & BUTTON_B) s |= S_A;
    if (gp->buttons & BUTTON_X) s |= S_Y;
    if (gp->buttons & BUTTON_Y) s |= S_X;
    if (gp->buttons & (BUTTON_SHOULDER_L | BUTTON_TRIGGER_L)) s |= S_L;
    if (gp->buttons & (BUTTON_SHOULDER_R | BUTTON_TRIGGER_R)) s |= S_R;
    if (gp->misc_buttons & MISC_BUTTON_SELECT) s |= S_SELECT;
    if (gp->misc_buttons & MISC_BUTTON_START) s |= S_START;
    return s;
}

// ---- Bluepad32's platform callbacks

static void p_init(int argc, const char **argv) {
    (void)argc, (void)argv;
}

static void p_init_complete(void) {
    bd_addr_t a;
    gap_local_bd_addr(a);
    for (int i = 0; i < 6; i++)
        bt_addr[i] = a[i];
    bt_addr_ready = true;
    printf("bt: ready, address %s; pads that know it connect when switched on\n", bd_addr_to_str(a));
    uni_bt_stop_scanning_unsafe();                     // (only while pairing: bt_pair)
    uni_bt_list_keys_unsafe();
}

static uni_error_t p_discovered(bd_addr_t addr, const char *name, uint16_t cod, uint8_t rssi) {
    (void)rssi, (void)cod;
    if (!bt_pairing() && !paired(addr))                // a new pad: only while pairing
        return UNI_ERROR_IGNORE_DEVICE;
    printf("bt: found %s (%s)\n", bd_addr_to_str(addr), name ? name : "");
    return UNI_ERROR_SUCCESS;
}

static void p_connected(uni_hid_device_t *d) {
    printf("bt: %s connected\n", bd_addr_to_str(d->conn.btaddr));
}

static void p_disconnected(uni_hid_device_t *d) {
    int i = pad_of(d);
    if (i >= 0) {
        pads[i].dev = NULL;
        pads[i].buttons = 0;
    }
    if ((i = input_of(d)) >= 0) {
        if (inputs[i].keyboard) {                      // whatever it held is let go
            uni_keyboard_t none;
            memset(&none, 0, sizeof none);
            keyboard_state(&inputs[i].last, &none);
        }
        inputs[i].dev = NULL;
    }
    printf("bt: %s disconnected\n", bd_addr_to_str(d->conn.btaddr));
}

static uni_error_t p_ready(uni_hid_device_t *d) {
    if (d->parent)                                     // a pad's touchpad as a mouse: left alone
        return UNI_ERROR_SUCCESS;
    if (uni_hid_device_is_keyboard(d) || uni_hid_device_is_mouse(d)) {
        int k = input_of(NULL);
        if (k < 0) {
            printf("bt: %s: no room for another keyboard or mouse\n", bd_addr_to_str(d->conn.btaddr));
            return UNI_ERROR_NO_SLOTS;
        }
        inputs[k].dev = d;
        inputs[k].keyboard = uni_hid_device_is_keyboard(d);
        memset(&inputs[k].last, 0, sizeof inputs[k].last);
        printf("bt: %s: %s (%s)\n", inputs[k].keyboard ? "keyboard" : "mouse", d->name[0] ? d->name : "no name",
               bd_addr_to_str(d->conn.btaddr));
        return UNI_ERROR_SUCCESS;
    }
    int i = pad_of(NULL);
    if (i < 0) {
        printf("bt: %s: no room for another pad\n", bd_addr_to_str(d->conn.btaddr));
        return UNI_ERROR_NO_SLOTS;
    }
    pads[i].dev = d;
    pads[i].buttons = 0;
    printf("bt: pad %d: %s (%s)\n", i + 1, d->name[0] ? d->name : "no name", bd_addr_to_str(d->conn.btaddr));
    if (d->report_parser.set_player_leds)
        d->report_parser.set_player_leds(d, (uint8_t)(1 << i));
    return UNI_ERROR_SUCCESS;
}

static void p_controller_data(uni_hid_device_t *d, uni_controller_t *ctl) {
    int i = pad_of(d);
    if (i >= 0 && ctl->klass == UNI_CONTROLLER_CLASS_GAMEPAD)
        pads[i].buttons = snes_of(&ctl->gamepad);
    if ((i = input_of(d)) >= 0) {
        if (ctl->klass == UNI_CONTROLLER_CLASS_KEYBOARD)
            keyboard_state(&inputs[i].last, &ctl->keyboard);
        else if (ctl->klass == UNI_CONTROLLER_CLASS_MOUSE)
            mouse_state(&ctl->mouse);
    }
}

static const uni_property_t *p_property(uni_property_idx_t idx) {
    (void)idx;
    return NULL;
}

static void p_oob(uni_platform_oob_event_t event, void *data) {
    (void)event, (void)data;
}

static struct uni_platform platform = {
    .name = "Pico Retro Console I/O controller",
    .init = p_init,
    .on_init_complete = p_init_complete,
    .on_device_discovered = p_discovered,
    .on_device_connected = p_connected,
    .on_device_disconnected = p_disconnected,
    .on_device_ready = p_ready,
    .on_controller_data = p_controller_data,
    .get_property = p_property,
    .on_oob_event = p_oob,
};

// ---- the run loop

static btstack_timer_source_t timer;
static void (*tick_fn)(void);

static void on_timer(btstack_timer_source_t *t) {
    tick_fn();
    btstack_run_loop_set_timer(t, 1);
    btstack_run_loop_add_timer(t);
}

bool bt_start(void) {
    if (cyw43_arch_init()) {
        printf("bt: the radio didn't start\n");
        bt_state = "the radio didn't start";
        return false;
    }
    uni_platform_set_custom(&platform);
    uni_init(0, NULL);
    return true;
}

void bt_run(void (*tick)(void)) {
    tick_fn = tick;
    btstack_run_loop_set_timer_handler(&timer, on_timer);
    btstack_run_loop_set_timer(&timer, 1);
    btstack_run_loop_add_timer(&timer);
    btstack_run_loop_execute();
}

void bt_describe(char *buf, int size) {
    int n = 0;
    for (int i = 0; i < BT_PADS; i++)
        n += pads[i].dev != NULL;
    if (bt_addr_ready)
        snprintf(buf, (size_t)size, "%02X:%02X:%02X:%02X:%02X:%02X, %d pads", bt_addr[0], bt_addr[1],
                 bt_addr[2], bt_addr[3], bt_addr[4], bt_addr[5], n);
    else
        snprintf(buf, (size_t)size, "%s", bt_state);
}

bool bt_pad_name(int i, char *buf, int size) {
    if (i < 0 || i >= BT_PADS || !pads[i].dev)
        return false;
    uni_hid_device_t *d = pads[i].dev;
    const char *model = uni_gamepad_get_model_name(d->controller_type);
    // the model ("DualShock 4") says more than what most pads call themselves ("Wireless Controller")
    snprintf(buf, (size_t)size, "%s", model && strcmp(model, "Unknown") ? model : d->name[0] ? d->name : "PAD");
    for (char *c = buf; *c; c++)
        if (*c >= 'a' && *c <= 'z')
            *c = (char)(*c - 32);
    return true;
}

static bool quiet, looking;

static void look(void) {                               // the radio looks for devices while pairing
    bool want = bt_addr_ready && !quiet && bt_pairing() > 0;
    if (want == looking)
        return;
    looking = want;
    if (want)
        uni_bt_start_scanning_and_autoconnect_unsafe();
    else
        uni_bt_stop_scanning_unsafe();
}

void bt_pair(int seconds) {
    pair_until = seconds > 0 ? time_us_64() + (uint64_t)seconds * 1000000 : 0;
    printf("bt: %s\n", seconds > 0 ? "pairing: new devices are taken" : "pairing over");
    look();
}

void bt_poll(void) {
    if (looking && bt_pairing() == 0)
        printf("bt: pairing over\n");
    look();
}

int bt_pairing(void) {
    uint64_t now = time_us_64();
    return pair_until > now ? (int)((pair_until - now + 999999) / 1000000) : 0;
}

void bt_quiet(bool q) {
    quiet = q;
    look();
}

void bt_forget(void) {
    if (!bt_addr_ready)
        return;
    for (int i = 0; i < BT_PADS; i++)
        if (pads[i].dev)
            uni_hid_device_disconnect(pads[i].dev);
    for (int i = 0; i < BT_INPUTS; i++)
        if (inputs[i].dev)
            uni_hid_device_disconnect(inputs[i].dev);
    uni_bt_del_keys_unsafe();
    printf("bt: every paired device forgotten\n");
}

bool bt_event(usb_event *e) {
    if (ev_tail == ev_head)
        return false;
    *e = events[ev_tail++ % EVENTS];
    return true;
}

int bt_keyboards(void) {
    int n = 0;
    for (int i = 0; i < BT_INPUTS; i++)
        n += inputs[i].dev && inputs[i].keyboard;
    return n;
}

int bt_mice(void) {
    int n = 0;
    for (int i = 0; i < BT_INPUTS; i++)
        n += inputs[i].dev && !inputs[i].keyboard;
    return n;
}

bool bt_pad(int i, uint16_t *buttons) {
    if (i < 0 || i >= BT_PADS || !pads[i].dev)
        return false;
    *buttons = pads[i].buttons;
    return true;
}
