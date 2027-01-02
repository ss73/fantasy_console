// Wi-Fi (wifi.h). The radio is the one Bluetooth uses (bt.c starts it); lwIP runs polled in core 0's
// loop, so nothing here runs in an interrupt. The chosen network is kept in the flash sector just
// below BTstack's: a magic word, the name and the password, then remote access and the time zone.
//
// A dropped or not-yet-found network is tried again every 10 s. A refused password is left to the
// radio at first: it reports one whenever a handshake fails, as it does while a router restarts, and
// goes on trying by itself. Only when the refusal has lasted a minute is the network joined again
// from scratch (the radio stops trying when the router sends it away); for a password that hasn't
// worked since start-up, the minute doubles after each such try, up to 5 minutes. A join that stalls
// (still not on the network after 30 s) starts again too: after a dropped network the radio took well
// over 2 minutes to get back by itself, where a fresh join takes seconds. Waiting for an address is
// left alone: DHCP asks again by itself, and the router has taken 30 s to answer. The last changes
// of the join's state, with their times, go in the status output (wifi_history).

#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "hardware/flash.h"
#include "lwip/apps/mdns.h"
#include "lwip/netif.h"
#include "pico/btstack_flash_bank.h"
#include "pico/cyw43_arch.h"
#include "pico/flash.h"
#include "pico/time.h"
#include "push.h"

#define STORE_OFFSET (PICO_FLASH_BANK_STORAGE_OFFSET - FLASH_SECTOR_SIZE)
#define MAGIC 0x49464957u                              // "WIFI"
#define RETRY_US 10000000
#define REFUSED_US 60000000
#define STALLED_US 30000000
#define REFUSED_MAX_US 300000000

typedef struct {
    uint32_t magic;
    char ssid[33];                                     // "": no network chosen
    char password[64];
    uint8_t push;                                      // 1: remote access allowed (push.c); else not
    uint8_t zoned;                                     // 1: zone and dst are set (else erased flash)
    int8_t zone;                                       // quarter hours east of UTC
    uint8_t dst;                                       // LINK_DST_*
} stored;

static stored net;

static bool has_net(void) {
    return net.magic == MAGIC && net.ssid[0];
}
static bool started, joining, refused, worked;        // worked: this password has connected
static uint64_t retry_at, store_at;                    // store_at: a time zone change to keep (0 none)
static uint64_t refused_since, refused_wait;           // refused_wait: before joining again (not worked)

#define HISTORY 12
#define REJOIN 9                                       // (a history entry: joined again from scratch)
static struct { uint32_t ms; int8_t what; } history[HISTORY];   // link states, and REJOIN
static uint32_t nhistory;
static int last_state = 100;
static uint64_t state_since;                           // when last_state began

static void note(int what) {
    history[nhistory % HISTORY].ms = (uint32_t)(time_us_64() / 1000);
    history[nhistory % HISTORY].what = (int8_t)what;
    nhistory++;
}

static wifi_net found[16];
static int nfound;
static bool scanning, scan_done;

// ---- flash

static void store_op(void *param) {
    flash_range_erase(STORE_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(STORE_OFFSET, (const uint8_t *)param, FLASH_PAGE_SIZE);
}

static void store(void) {
    static uint8_t page[FLASH_PAGE_SIZE] __attribute__((aligned(4)));
    _Static_assert(sizeof(stored) <= FLASH_PAGE_SIZE, "a page");
    memset(page, 0xFF, sizeof page);
    memcpy(page, &net, sizeof net);
    int err = flash_safe_execute(store_op, page, UINT32_MAX);
    if (err)
        printf("wifi: couldn't store the network (%d)\n", err);
}

static void load(void) {
    // (untranslated: XIP_BASE is the running partition's start, common/fwupdate.h)
    memcpy(&net, (const void *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + STORE_OFFSET), sizeof net);
    if (net.magic != MAGIC || memchr(net.ssid, 0, sizeof net.ssid) == NULL ||
        memchr(net.password, 0, sizeof net.password) == NULL)
        memset(&net, 0, sizeof net);
}

// ---- joining

static void join(void) {
    if (!started || !has_net())
        return;
    uint32_t auth = net.password[0] ? CYW43_AUTH_WPA2_MIXED_PSK : CYW43_AUTH_OPEN;
    int err = cyw43_arch_wifi_connect_async(net.ssid, net.password[0] ? net.password : NULL, auth);
    printf("wifi: joining %s%s\n", net.ssid, err ? " (couldn't start)" : "");
    joining = true;
    refused = false;
    retry_at = time_us_64() + RETRY_US;
}

void wifi_start(void) {
    load();
    cyw43_arch_enable_sta_mode();
    // no power saving: the console runs from mains, and saving costs hundreds of milliseconds a
    // reply (the radio sleeps between beacons)
    cyw43_wifi_pm(&cyw43_state, CYW43_NONE_PM);
    started = true;
    mdns_resp_init();                                  // retro-console.local, once it has an address
    mdns_resp_add_netif(&cyw43_state.netif[CYW43_ITF_STA], CYW43_HOST_NAME);
    push_allow(net.push == 1);
    if (has_net())
        join();
    else
        printf("wifi: no network chosen (the console's Wi-Fi page)\n");
}

static int link_status(void) {
    return started ? cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) : CYW43_LINK_DOWN;
}

void wifi_poll(void) {
    if (!started)
        return;
    if (store_at && time_us_64() >= store_at) {        // (once the menu has stopped changing it)
        store_at = 0;
        store();
    }
    if (scanning && !cyw43_wifi_scan_active(&cyw43_state)) {
        scanning = false;
        scan_done = true;
    }
    if (!has_net())
        return;
    int s = link_status();
    if (s != last_state) {
        last_state = s;
        state_since = time_us_64();
        note(s);
    }
    if (s == CYW43_LINK_JOIN && time_us_64() - state_since >= STALLED_US) {
        printf("wifi: %s: joining for %lu s, starting again\n", net.ssid, (unsigned long)(STALLED_US / 1000000));
        note(REJOIN);
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        join();
        state_since = time_us_64();                    // (the state may read the same after the new start)
        return;
    }
    if (s == CYW43_LINK_BADAUTH) {
        uint64_t now = time_us_64(), wait = worked ? REFUSED_US : refused_wait ? refused_wait : REFUSED_US;
        if (!refused) {                                // the refusal starts
            refused = true;
            refused_since = now;
            printf("wifi: %s: password refused; joining again in %lu s unless it recovers\n", net.ssid,
                   (unsigned long)(wait / 1000000));
        }
        if (now - refused_since >= wait) {
            if (!worked)
                refused_wait = wait * 2 > REFUSED_MAX_US ? REFUSED_MAX_US : wait * 2;
            note(REJOIN);
            cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
            join();
        }
        return;
    }
    refused = false;                                   // (the radio got past it by itself)
    if (s == CYW43_LINK_UP) {
        joining = false;
        worked = true;
        refused_wait = 0;
        return;
    }
    bool down = s == CYW43_LINK_DOWN || s == CYW43_LINK_FAIL || s == CYW43_LINK_NONET;
    if (down && time_us_64() >= retry_at)
        join();
}

// ---- scanning

static int scan_result(void *env, const cyw43_ev_scan_result_t *r) {
    (void)env;
    if (!r->ssid_len || r->ssid_len > 32)
        return 0;
    char ssid[33];
    memcpy(ssid, r->ssid, r->ssid_len);
    ssid[r->ssid_len] = 0;
    for (int i = 0; i < nfound; i++) {                 // one line per name, its strongest signal
        if (strcmp(found[i].ssid, ssid) == 0) {
            if (r->rssi > found[i].rssi)
                found[i].rssi = (int8_t)r->rssi;
            return 0;
        }
    }
    if (nfound < (int)(sizeof found / sizeof found[0])) {
        wifi_net *n = &found[nfound++];
        memcpy(n->ssid, ssid, sizeof ssid);
        n->rssi = (int8_t)(r->rssi < -127 ? -127 : r->rssi);
        n->secured = r->auth_mode != CYW43_AUTH_OPEN;
    }
    return 0;
}

void wifi_scan(void) {
    if (!started || scanning)
        return;
    cyw43_wifi_scan_options_t opts;
    memset(&opts, 0, sizeof opts);
    nfound = 0;
    int err = cyw43_wifi_scan(&cyw43_state, &opts, NULL, scan_result);
    scanning = err == 0;
    if (err) {
        printf("wifi: the scan didn't start (%d)\n", err);
        scan_done = true;                              // (an empty list)
    }
}

bool wifi_scanned(void) {
    bool d = scan_done;
    scan_done = false;
    return d;
}

int wifi_networks(wifi_net *out) {
    wifi_net sorted[16];
    memcpy(sorted, found, sizeof(wifi_net) * (size_t)nfound);
    for (int i = 1; i < nfound; i++)                   // strongest first
        for (int j = i; j > 0 && sorted[j].rssi > sorted[j - 1].rssi; j--) {
            wifi_net t = sorted[j];
            sorted[j] = sorted[j - 1];
            sorted[j - 1] = t;
        }
    int n = nfound < WIFI_NETS ? nfound : WIFI_NETS;
    memcpy(out, sorted, sizeof(wifi_net) * (size_t)n);
    return n;
}

// ---- choosing

void wifi_join(const char *ssid, const char *password) {
    if (!started || !ssid[0] || strlen(ssid) > 32 || strlen(password) > 63)
        return;
    if (has_net())
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    uint8_t push = net.push;
    memset(&net, 0, sizeof net);
    net.magic = MAGIC;
    net.push = push;
    strcpy(net.ssid, ssid);
    strcpy(net.password, password);
    store();
    worked = false;
    refused_wait = 0;
    join();
}

bool wifi_push(void) {
    return net.push == 1;
}

void wifi_set_push(bool on) {
    if (!started || (net.push == 1) == on)
        return;
    if (net.magic != MAGIC) {                          // (nothing stored yet)
        memset(&net, 0, sizeof net);
        net.magic = MAGIC;
    }
    net.push = on ? 1 : 0;
    store();
    push_allow(on);
}

void wifi_forget(void) {
    if (!started)
        return;
    if (has_net())
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
    stored keep = net;                                 // (remote access and the time zone stay)
    memset(&net, 0, sizeof net);
    net.magic = MAGIC;
    net.push = keep.push;
    net.zoned = keep.zoned, net.zone = keep.zone, net.dst = keep.dst;
    store();
    joining = refused = worked = false;
    refused_wait = 0;
    printf("wifi: network forgotten\n");
}

void wifi_zone(int8_t *zone, uint8_t *dst) {
    bool ok = net.magic == MAGIC && net.zoned == 1 && net.zone >= -48 && net.zone <= 56 && net.dst <= LINK_DST_US;
    *zone = ok ? net.zone : 0;
    *dst = ok ? net.dst : LINK_DST_NONE;
}

void wifi_set_zone(int8_t zone, uint8_t dst) {
    if (!started || zone < -48 || zone > 56 || dst > LINK_DST_US)
        return;
    if (net.magic != MAGIC) {
        memset(&net, 0, sizeof net);
        net.magic = MAGIC;
    }
    net.zoned = 1, net.zone = zone, net.dst = dst;
    store_at = time_us_64() + 2000000;
}

// ---- status

static uint8_t state(void) {
    if (!started)
        return LINK_WIFI_NO_RADIO;
    if (!has_net())
        return LINK_WIFI_OFF;
    switch (link_status()) {
    case CYW43_LINK_UP: return LINK_WIFI_CONNECTED;
    case CYW43_LINK_BADAUTH: return LINK_WIFI_BAD_PASSWORD;
    case CYW43_LINK_NONET: return LINK_WIFI_NOT_FOUND;
    case CYW43_LINK_FAIL: return LINK_WIFI_FAILED;
    default: return LINK_WIFI_CONNECTING;
    }
}

int wifi_status(uint8_t *p) {
    int n = 0;
    uint8_t s = state();
    int32_t rssi = 0;
    if (s == LINK_WIFI_CONNECTED)
        cyw43_wifi_get_rssi(&cyw43_state, &rssi);
    const ip4_addr_t *ip = netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]);
    uint32_t a = s == LINK_WIFI_CONNECTED ? ip4_addr_get_u32(ip) : 0;   // (network order)
    p[n++] = (uint8_t)(s | (scanning ? LINK_WIFI_SCANNING : 0) | (net.push == 1 ? LINK_WIFI_REMOTE : 0));
    p[n++] = (uint8_t)(int8_t)(rssi < -127 ? -127 : rssi > 0 ? 0 : rssi);
    p[n++] = (uint8_t)a, p[n++] = (uint8_t)(a >> 8), p[n++] = (uint8_t)(a >> 16), p[n++] = (uint8_t)(a >> 24);
    int len = (int)strlen(net.ssid);
    p[n++] = (uint8_t)len;
    memcpy(p + n, net.ssid, (size_t)len);
    return n + len;
}

void wifi_history(char *buf, int size) {
    int n = snprintf(buf, (size_t)size, "%lu changes", (unsigned long)nhistory);
    uint32_t first = nhistory > HISTORY ? nhistory - HISTORY : 0;
    for (uint32_t i = first; i < nhistory && n < size; i++) {
        int w = history[i % HISTORY].what;
        const char *name = w == REJOIN ? "joined again" : w == CYW43_LINK_DOWN ? "down" : w == CYW43_LINK_JOIN ? "joining"
                         : w == CYW43_LINK_NOIP ? "no address yet" : w == CYW43_LINK_UP ? "up"
                         : w == CYW43_LINK_FAIL ? "failed" : w == CYW43_LINK_NONET ? "not found"
                         : w == CYW43_LINK_BADAUTH ? "refused" : "?";
        uint32_t ms = history[i % HISTORY].ms;
        n += snprintf(buf + n, (size_t)(size - n), "%s %lu.%lu s %s", i == first ? ":" : ",",
                      (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100), name);
    }
}

void wifi_describe(char *buf, int size) {
    static const char *const names[] = { "no network chosen", "joining", "connected", "wrong password",
                                         "network not found", "failed", "no radio" };
    uint8_t p[48];
    wifi_status(p);
    uint8_t s = p[0] & 0x3F;
    if (s == LINK_WIFI_CONNECTED)
        snprintf(buf, (size_t)size, "%s, %s, %u.%u.%u.%u, %d dBm; remote access %s", names[s], net.ssid, p[2], p[3],
                 p[4], p[5], (int8_t)p[1], net.push == 1 ? "on" : "off");
    else
        snprintf(buf, (size_t)size, "%s%s%s", s < 7 ? names[s] : "?", net.ssid[0] ? ", " : "", net.ssid);
}
