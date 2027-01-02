// The I/O controller (Pico 2 W): reads the two SNES ports and the USB-A port (keyboards, mice,
// pads, through a hub too) and Bluetooth pads, and sends what it sees to the console over the link
// (common/link.h), which also carries the console's commands (the Controllers and Wi-Fi pages)
// back. Wi-Fi (wifi.c) joins the network chosen in the console's Wi-Fi page.
//
// Pins (SPEC.md, I/O controller): link UART1 TX on GPIO 4 and RX on GPIO 5, crossed over to the
// console's GPIO 5 and 4; SNES CLOCK on GPIO 10, LATCH on GPIO 11, DATA of port 1 and 2 on GPIO 12
// and 13, all through the level shifter to the pads' 5 V; USB D+ and D- on GPIO 16 and 17. Its own
// USB serial port prints what it sees, for checking the wiring.
//
// Core 0 reads the SNES ports, gives pads their slots and talks on the link; core 1 runs the USB
// host (usbhost.c). The system clock is 120 MHz, since PIO-USB needs a multiple of 12 MHz.

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "hardware/clocks.h"
#include "hardware/pio.h"
#include "hardware/uart.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#include "link.h"
#include "snes.pio.h"
#include "bt.h"
#include "usbhost.h"
#include "wifi.h"
#include "ntp.h"
#include "dial.h"
#include "fwupdate.h"
#include "push.h"
#include "update.h"
#include "hardware/irq.h"
#include "hardware/watchdog.h"

#define LINK_UART uart1
#define LINK_TX 4
#define LINK_RX 5
#define SNES_CLOCK 10
#define SNES_LATCH 11
#define SNES_DATA 12                                   // and 13 for port 2

#define PAD_REFRESH_US 8000                            // pads sent at least this often
#define HELLO_US 500000
#define DEVICES_US 1000000                             // the device list sent at least this often
#define FW_VERSION 12
// The watchdog, on from start-up's end (a new image has kept itself by then, which stops the boot
// ROM's): fed by this loop while core 1 (the USB host) also still goes round, so a hang on either
// core restarts the controller instead of leaving it deaf until a power-off. Nothing in the loop
// waits for long: a flash sector write is the longest, some 60 ms
#define WATCHDOG_MS 8000
#define CORE1_QUIET_US 2000000                         // core 1 not seen going round this long: hung
static bool dog_on, dog_restarted;

static void send(uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t buf[LINK_PAYLOAD_MAX + 4];
    int n = link_encode(buf, type, payload, len);
    uart_write_blocking(LINK_UART, buf, (size_t)n);
}

// Pad slots (SPEC.md, Input): SNES port 1 and 2 take slot 1 and 2 when free; any other pad takes
// the first free slot when it connects; a pad that goes frees its slot. The console's Controllers
// page moves a pad to a slot (move).
#define SOURCES (2 + USB_PADS + BT_PADS)               // SNES port 1, 2, the USB pads, the Bluetooth pads
static int8_t slot_of[SOURCES];
static int8_t source_in[2] = { -1, -1 };

static void source_name(int s, char *buf, int size) {
    if (s < 2) snprintf(buf, (size_t)size, "SNES port %d", s + 1);
    else if (s < 2 + USB_PADS) snprintf(buf, (size_t)size, "USB pad %d", s - 1);
    else snprintf(buf, (size_t)size, "Bluetooth pad %d", s - 1 - USB_PADS);
}

static bool present_now[SOURCES];                      // as tick last saw them

static bool source_present(int s) {
    return present_now[s];
}

static void assign(const bool *here) {
    char name[24];
    for (int s = 0; s < SOURCES; s++) {
        if (!here[s] && slot_of[s] >= 0) {
            source_name(s, name, sizeof name);
            printf("slot %d free (%s gone)\n", slot_of[s] + 1, name);
            source_in[slot_of[s]] = -1;
            slot_of[s] = -1;
        }
    }
    for (int s = 0; s < SOURCES; s++) {
        if (!here[s] || slot_of[s] >= 0)
            continue;
        int slot = s < 2 && source_in[s] < 0 ? s : source_in[0] < 0 ? 0 : source_in[1] < 0 ? 1 : -1;
        if (slot < 0)
            continue;
        slot_of[s] = (int8_t)slot;
        source_in[slot] = (int8_t)s;
        source_name(s, name, sizeof name);
        printf("slot %d: %s\n", slot + 1, name);
    }
}

// Pad s takes the slot; the pad there takes s's old slot, or none (it then waits for a free one)
static void move(int s, int slot) {
    if (s < 0 || s >= SOURCES || slot < 0 || slot > 1 || (slot_of[s] < 0 && !source_present(s)))
        return;
    int old = slot_of[s], other = source_in[slot];
    if (old == slot)
        return;
    if (old >= 0)
        source_in[old] = (int8_t)other;
    if (other >= 0)
        slot_of[other] = (int8_t)old;
    source_in[slot] = (int8_t)s;
    slot_of[s] = (int8_t)slot;
    char name[24];
    source_name(s, name, sizeof name);
    printf("slot %d: %s (moved from the console)\n", slot + 1, name);
}

// ---- the device list for the console (LINK_CTRL_DEVICES)

static void put_device(uint8_t *p, int *n, uint8_t source, uint8_t kind, uint8_t slot, const char *name) {
    int len = (int)strlen(name);
    if (len > LINK_NAME)
        len = LINK_NAME;
    p[(*n)++] = source, p[(*n)++] = kind, p[(*n)++] = slot, p[(*n)++] = (uint8_t)len;
    for (int i = 0; i < len; i++)
        p[(*n)++] = (uint8_t)name[i];
}

static int device_list(uint8_t *p) {
    int n = 0, count = 0;
    p[n++] = LINK_CTRL_DEVICES;
    int left = bt_pairing();
    p[n++] = (uint8_t)(left > 255 ? 255 : left);
    char name[LINK_NAME + 1];
    for (int s = 0; s < SOURCES && count < LINK_DEVICES; s++) {
        uint8_t kind;
        if (s < 2) {
            if (!source_present(s)) continue;
            snprintf(name, sizeof name, "SNES PAD");
            kind = LINK_DEV_SNES;
        } else if (s < 2 + USB_PADS) {
            if (!usbhost_pad_name(s - 2, name, sizeof name)) continue;
            kind = LINK_DEV_USB_PAD;
        } else {
            if (!bt_pad_name(s - 2 - USB_PADS, name, sizeof name)) continue;
            kind = LINK_DEV_BT_PAD;
        }
        put_device(p, &n, (uint8_t)s, kind, (uint8_t)(slot_of[s] + 1), name);
        count++;
    }
    for (int k = usbhost_keyboards(); k > 0 && count < LINK_DEVICES; k--, count++)
        put_device(p, &n, 0xFF, LINK_DEV_KEYBOARD, 0, "KEYBOARD");
    for (int m = usbhost_mice(); m > 0 && count < LINK_DEVICES; m--, count++)
        put_device(p, &n, 0xFF, LINK_DEV_MOUSE, 0, "MOUSE");
    for (int k = bt_keyboards(); k > 0 && count < LINK_DEVICES; k--, count++)
        put_device(p, &n, 0xFF, LINK_DEV_BT_KEYBOARD, 0, "KEYBOARD");
    for (int m = bt_mice(); m > 0 && count < LINK_DEVICES; m--, count++)
        put_device(p, &n, 0xFF, LINK_DEV_BT_MOUSE, 0, "MOUSE");
    return n;
}

// ---- the console's commands

static link_rx rx;

// The link from the console, by interrupt into a ring, as a cart push session's answers can come
// faster than the 1 ms loop would take them out of the UART's 32-byte FIFO
#define RX_RING 1024
static uint8_t rx_ring[RX_RING];
static volatile uint32_t rx_head;
static uint32_t rx_tail;

static void on_uart_rx(void) {
    while (uart_is_readable(LINK_UART)) {
        uint8_t b = (uint8_t)uart_getc(LINK_UART);
        if (rx_head - rx_tail < RX_RING)               // (full: dropped; the CRC throws the packet away)
            rx_ring[rx_head++ % RX_RING] = b;
    }
}

static void command(void) {
    if (rx.type == LINK_FILE || rx.type == LINK_TERM) {
        push_reply(rx.type, rx.data, rx.len);
        return;
    }
    if (rx.type == LINK_NET) {
        dial_bytes(rx.data, rx.len);
        return;
    }
    if (rx.type == LINK_FW) {
        update_link_bytes(rx.data, rx.len);
        return;
    }
    if (rx.type != LINK_CTRL || rx.len < 1)
        return;
    switch (rx.data[0]) {
    case LINK_CTRL_FILE_MORE:
    case LINK_CTRL_TERM_MORE:
        if (rx.len >= 3)
            push_more(rx.data[0] == LINK_CTRL_FILE_MORE ? LINK_FILE : LINK_TERM,
                      (uint32_t)(rx.data[1] | rx.data[2] << 8));
        break;
    case LINK_CTRL_FW_BEGIN:
        update_link_begin(rx.data + 1, (uint8_t)(rx.len - 1), send);
        break;
    case LINK_CTRL_FILE_CLOSE:
        push_close(LINK_FILE);
        break;
    case LINK_CTRL_SLOT:
        if (rx.len >= 3)
            move(rx.data[1], rx.data[2] - 1);
        break;
    case LINK_CTRL_PAIR:
        if (rx.len >= 2)
            bt_pair(rx.data[1]);
        break;
    case LINK_CTRL_FORGET:
        bt_forget();
        break;
    case LINK_CTRL_WIFI_SCAN:
        bt_quiet(true);                                // (the radio's time is the scan's)
        wifi_scan();
        break;
    case LINK_CTRL_WIFI_JOIN: {
        char ssid[33], password[64];
        int n = rx.len, p = 1, len = p < n ? rx.data[p++] : 0;
        if (len > 32 || p + len >= n)
            break;
        memcpy(ssid, rx.data + p, (size_t)len);
        ssid[len] = 0;
        p += len;
        len = rx.data[p++];
        if (len > 63 || p + len > n)
            break;
        memcpy(password, rx.data + p, (size_t)len);
        password[len] = 0;
        wifi_join(ssid, password);
        memset(password, 0, sizeof password);
        memset(rx.data, 0, sizeof rx.data);            // (no copy of the password left behind)
        break;
    }
    case LINK_CTRL_WIFI_FORGET:
        wifi_forget();
        break;
    case LINK_CTRL_REMOTE:
        if (rx.len >= 2)
            wifi_set_push(rx.data[1] != 0);
        break;
    case LINK_CTRL_NET_OPEN:
        if (rx.len >= 5) {
            char host[64];
            int len = rx.len - 4 < (int)sizeof host - 1 ? rx.len - 4 : (int)sizeof host - 1;
            memcpy(host, rx.data + 4, (size_t)len);
            host[len] = 0;
            dial_open(rx.data[1], host, (uint16_t)(rx.data[2] | rx.data[3] << 8));
        }
        break;
    case LINK_CTRL_NET_CLOSE:
        dial_close();
        break;
    case LINK_CTRL_NET_MORE:
        if (rx.len >= 3)
            dial_more((uint32_t)(rx.data[1] | rx.data[2] << 8));
        break;
    case LINK_CTRL_FILE_UPTO:                          // grants as running totals (link.h)
    case LINK_CTRL_TERM_UPTO:
        if (rx.len >= 4)
            push_upto(rx.data[0] == LINK_CTRL_FILE_UPTO ? LINK_FILE : LINK_TERM, rx.data[1],
                      (uint16_t)(rx.data[2] | rx.data[3] << 8));
        break;
    case LINK_CTRL_NET_UPTO:
        if (rx.len >= 4)
            dial_upto(rx.data[1], (uint16_t)(rx.data[2] | rx.data[3] << 8));
        break;
    case LINK_CTRL_SENT:
        if (rx.len >= 5 && rx.data[1] == LINK_NET)
            dial_sent(rx.data[2], (uint16_t)(rx.data[3] | rx.data[4] << 8));
        break;
    case LINK_CTRL_ZONE:
        if (rx.len >= 3)
            wifi_set_zone((int8_t)rx.data[1], rx.data[2]);
        break;
    }
}

// ---- core 0's work, every millisecond from BTstack's run loop (bt_run)

static PIO pio = pio0;
static uint sm;
static uint16_t snes[2], pads[2], last_sent[2] = { 0xFFFF, 0xFFFF };
static uint8_t present, last_present = 0xFF, snes_here;
static uint64_t next_read, last_pads, last_hello, last_lines, last_devices;
static uint8_t last_list[LINK_PAYLOAD_MAX];
static int last_list_len;
static uint8_t last_wifi[48];
static int last_wifi_len;
static uint64_t last_wifi_sent;
static bool reading;

static void tick(void) {
    uint64_t now = time_us_64();
    if (!reading && now >= next_read) {                // start a read of both ports, every 1 ms
        pio_sm_put(pio, sm, 0);
        reading = true;
        next_read += 1000;
        if (next_read < now)
            next_read = now + 1000;
    }
    if (reading && pio_sm_get_rx_fifo_level(pio, sm) >= 2) {
        uint32_t w = pio_sm_get(pio, sm), last = pio_sm_get(pio, sm);
        reading = false;
        for (int p = 0; p < 2; p++) {
            uint16_t b = 0;
            for (int i = 0; i < 12; i++)               // buttons: low is pressed
                if (!((w >> (2 * i + p)) & 1))
                    b |= (uint16_t)(1u << i);
            bool here = !((last >> (30 + p)) & 1);     // the 17th bit: low with a pad
            snes[p] = here ? b : 0;                    // an empty port reads as nothing pressed
            snes_here = (uint8_t)(here ? snes_here | (1u << p) : snes_here & ~(1u << p));
        }
    }
    while (rx_tail != rx_head)                         // the console's commands
        if (link_feed(&rx, rx_ring[rx_tail++ % RX_RING]))
            command();
    bool here[SOURCES];
    uint16_t buttons[SOURCES];
    for (int s = 0; s < SOURCES; s++) {
        buttons[s] = 0;
        if (s < 2) {
            here[s] = (snes_here >> s) & 1;
            buttons[s] = snes[s];
        } else if (s < 2 + USB_PADS) {
            here[s] = usbhost_pad(s - 2, &buttons[s]);
        } else {
            here[s] = bt_pad(s - 2 - USB_PADS, &buttons[s]);
        }
    }
    assign(here);
    memcpy(present_now, here, sizeof present_now);
    present = 0;
    for (int slot = 0; slot < 2; slot++) {
        pads[slot] = source_in[slot] >= 0 ? buttons[source_in[slot]] : 0;
        if (source_in[slot] >= 0)
            present |= (uint8_t)(1u << slot);
    }
    char line[USB_NOTE];
    while (usbhost_note(line)) {                       // to its USB serial, and the console's terminal
        if (stdio_usb_connected())
            printf("usb: %s\n", line);
        uint8_t m[1 + USB_NOTE];
        size_t n = strnlen(line, USB_NOTE);
        n = n > LINK_PAYLOAD_MAX - 1 ? LINK_PAYLOAD_MAX - 1 : n;
        while (n && line[n - 1] == '\n')
            n--;
        m[0] = LINK_CTRL_LOG;
        memcpy(m + 1, line, n);
        send(LINK_CTRL, m, (uint8_t)(n + 1));
    }
    usb_event e;
    while (usbhost_event(&e))                          // keys and mouse movement, as they come
        send(e.type, e.data, e.len);
    while (bt_event(&e))
        send(e.type, e.data, e.len);
    bool changed = pads[0] != last_sent[0] || pads[1] != last_sent[1] || present != last_present;
    if (changed || now - last_pads >= PAD_REFRESH_US) {
        uint8_t p[5] = { (uint8_t)pads[0], (uint8_t)(pads[0] >> 8), (uint8_t)pads[1],
                         (uint8_t)(pads[1] >> 8), present };
        send(LINK_PADS, p, sizeof p);
        if (changed)
            printf("pads %03x %03x, slots with a pad: %s%s\n", pads[0], pads[1],
                   present & 1 ? "1 " : "", present & 2 ? "2" : present & 1 ? "" : "none");
        last_sent[0] = pads[0];
        last_sent[1] = pads[1];
        last_present = present;
        last_pads = now;
    }
    if (now - last_lines >= 2000000) {                 // what is connected, every 2 s
        char what[64 + USB_NOTE], radio[48], s1[24] = "empty", s2[24] = "empty";
        usbhost_describe(what, sizeof what);
        bt_describe(radio, sizeof radio);
        if (source_in[0] >= 0) source_name(source_in[0], s1, sizeof s1);
        if (source_in[1] >= 0) source_name(source_in[1], s2, sizeof s2);
        // (PIO-USB inverts both inputs: gpio_get is 1 for a low line)
        printf("usb: %s; D+ %s D- %s; RP2350 A%d\n", what, gpio_get(16) ? "low" : "high",
               gpio_get(17) ? "low" : "high", rp2350_chip_version());
        printf("bt: %s; slot 1: %s, slot 2: %s\n", radio, s1, s2);
        char wifi[128];
        wifi_describe(wifi, sizeof wifi);
        printf("wifi: %s\n", wifi);
        char joins[320];
        wifi_history(joins, sizeof joins);
        printf("wifi joins: %s\n", joins);
        dial_describe(wifi, sizeof wifi);
        printf("modem: %s\n", wifi);
        push_describe(wifi, sizeof wifi);
        printf("push: %s\n", wifi);
        uint64_t ms;
        int8_t zone;
        uint8_t dst;
        wifi_zone(&zone, &dst);
        if (ntp_now_ms(&ms)) {
            time_t t = (time_t)(ms / 1000);
            struct tm tm;
            gmtime_r(&t, &tm);
            printf("clock: %04d-%02d-%02d %02d:%02d:%02d UTC, from the network %lu min ago; zone UTC%+d:%02d, summer time %s\n",
                   tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                   (unsigned long)ntp_minutes_since(), zone / 4, (zone < 0 ? -zone : zone) % 4 * 15,
                   dst == LINK_DST_EU ? "EU" : dst == LINK_DST_US ? "US" : "none");
        } else {
            printf("clock: not set (no time from the network yet)\n");
        }
        int part = fw_boot_partition();
        printf("firmware: v%d, built %s%s, %s%s\n", FW_VERSION, fw_stamp(),
               dog_restarted ? ", restarted by the watchdog" : "", part < 0 ? "no A/B partitions" : part ? "partition B" : "partition A",
               fw_buy_pending() ? ", being tried" : "");
        last_lines = now;
    }
    wifi_poll();
    ntp_poll();
    dial_poll(send);
    bt_poll();
    push_poll(send);
    update_poll();
    static uint64_t first_tick;
    if (!first_tick)
        first_tick = now;
    else if (first_tick != 1 && now - first_tick > 2000000) {
        first_tick = 1;                                // (once)
        update_keep();                                 // two seconds of this loop: a new image is kept
        watchdog_enable(WATCHDOG_MS, true);
        dog_on = true;
    }
    if (dog_on) {
        static uint32_t beat_seen;
        static uint64_t beat_at;
        uint32_t b = usbhost_beat;
        if (b != beat_seen || !beat_at)
            beat_seen = b, beat_at = now;
        if (now - beat_at < CORE1_QUIET_US)
            watchdog_update();
    }
    uint8_t ws[48];
    ws[0] = LINK_CTRL_WIFI;
    int ws_len = 1 + wifi_status(ws + 1);
    if (ws_len != last_wifi_len || memcmp(ws, last_wifi, (size_t)ws_len) || now - last_wifi_sent >= DEVICES_US) {
        send(LINK_CTRL, ws, (uint8_t)ws_len);
        memcpy(last_wifi, ws, (size_t)ws_len);
        last_wifi_len = ws_len;
        last_wifi_sent = now;
    }
    if (wifi_scanned()) {                              // what a scan found, strongest first
        bt_quiet(false);
        wifi_net nets[WIFI_NETS];
        int count = wifi_networks(nets), n = 0;
        uint8_t p[LINK_PAYLOAD_MAX];
        p[n++] = LINK_CTRL_WIFI_NETS;
        for (int i = 0; i < count && i < LINK_NETS; i++) {
            int len = (int)strlen(nets[i].ssid);
            p[n++] = (uint8_t)nets[i].rssi, p[n++] = nets[i].secured, p[n++] = (uint8_t)len;
            memcpy(p + n, nets[i].ssid, (size_t)len);
            n += len;
        }
        send(LINK_CTRL, p, (uint8_t)n);
        printf("wifi: %d networks found\n", count);
    }
    uint8_t list[LINK_PAYLOAD_MAX];
    int list_len = device_list(list);
    if (list_len != last_list_len || memcmp(list, last_list, (size_t)list_len) ||
        now - last_devices >= DEVICES_US) {
        send(LINK_CTRL, list, (uint8_t)list_len);
        memcpy(last_list, list, (size_t)list_len);
        last_list_len = list_len;
        last_devices = now;
    }
    uint8_t tp[14];                                    // the time, every second and when the zone changes
    uint64_t utc = 0;
    ntp_now_ms(&utc);
    uint32_t since = ntp_minutes_since();
    tp[0] = LINK_CTRL_TIME;
    for (int i = 0; i < 8; i++)
        tp[1 + i] = (uint8_t)(utc >> (8 * i));
    wifi_zone((int8_t *)&tp[9], &tp[10]);
    tp[11] = (uint8_t)(since > 0xFFFF ? 0xFF : since), tp[12] = (uint8_t)(since > 0xFFFF ? 0xFF : since >> 8);
    static uint8_t last_zone[2] = { 0xFF, 0xFF };
    static bool last_known;
    static uint64_t last_time;
    if (now - last_time >= DEVICES_US || memcmp(last_zone, tp + 9, 2) || last_known != (utc != 0)) {
        send(LINK_CTRL, tp, 13);
        memcpy(last_zone, tp + 9, 2);
        last_known = utc != 0;
        last_time = now;
    }
    if (now - last_hello >= HELLO_US) {
        uint8_t h[3 + FW_STAMP_LEN + 6] = { LINK_CTRL_HELLO, LINK_VERSION, FW_VERSION };
        memcpy(h + 3, fw_stamp(), FW_STAMP_LEN);       // its build time
        uint16_t gone = (uint16_t)usbhost_disconnects();
        h[3 + FW_STAMP_LEN] = (uint8_t)rp2350_chip_version();
        h[4 + FW_STAMP_LEN] = (uint8_t)gone;
        h[5 + FW_STAMP_LEN] = (uint8_t)(gone >> 8);
        extern volatile uint32_t pio_usb_se0_disconnects;
        extern volatile uint8_t pio_usb_se0_longest;
        uint16_t se0 = (uint16_t)pio_usb_se0_disconnects;
        h[6 + FW_STAMP_LEN] = (uint8_t)se0;
        h[7 + FW_STAMP_LEN] = (uint8_t)(se0 >> 8);
        h[8 + FW_STAMP_LEN] = pio_usb_se0_longest;
        send(LINK_CTRL, h, sizeof h);
        last_hello = now;
    }
}

int main(void) {
    set_sys_clock_khz(120000, true);
    dog_restarted = watchdog_enable_caused_reboot();   // (not the boot ROM's, for an update)
    stdio_init_all();
    push_init();                                       // (printf to the log port too, once allowed)
    for (int s = 0; s < SOURCES; s++)
        slot_of[s] = -1;
    usbhost_start();
    uart_init(LINK_UART, LINK_BAUD);
    gpio_set_function(LINK_TX, GPIO_FUNC_UART);
    gpio_set_function(LINK_RX, GPIO_FUNC_UART);
    gpio_pull_up(LINK_RX);                             // idle high with no console wired
    irq_set_exclusive_handler(UART1_IRQ, on_uart_rx);
    irq_set_enabled(UART1_IRQ, true);
    uart_set_irq_enables(LINK_UART, true, false);

    sm = (uint)pio_claim_unused_sm(pio, true);
    uint offset = pio_add_program(pio, &snes_program);
    snes_program_init(pio, sm, offset, SNES_CLOCK, SNES_LATCH, SNES_DATA);
    next_read = time_us_64();

    while (!usbhost_ready())                           // (the USB host claims its DMA channel first)
        tight_loop_contents();
    if (bt_start()) {
        wifi_start();
        bt_run(tick);                                  // doesn't return
    }
    for (;;)                                           // without the radio: pads by wire only
        tick();
}
