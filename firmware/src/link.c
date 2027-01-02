// The link to the I/O controller (link.h)

#include "link.h"

#include "fwupdate.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdio.h"
#include "pico/stdio/driver.h"

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "pico/platform.h"
#include "pico/time.h"


#define LINK_UART uart1
#define LINK_TX 4
#define LINK_RX 5
#define RING_BITS 10                                   // 1 KB: about 0.6 s of the controller's usual traffic
#define SILENT_US 100000                               // no packet this long: the controller is gone

// The DMA ring the UART fills. The console's loop sometimes goes 200 ms without polling the link (reading
// the card, for one), and a ring that wraps meanwhile loses packets without a trace: 256 bytes once lost a
// cart push client's LINK_CTRL_FILE_OPEN, which left the client waiting forever. In main RAM (scratch X
// has no room for it), taken from the Lua heap's lua_extra in console.c
static uint8_t ring[1u << RING_BITS] __attribute__((aligned(1u << RING_BITS)));
static int dma_ch = -1;
static uint32_t rd;                                    // bytes read so far (mod the ring)
static link_rx __scratch_x("link") rx;
static link_state st;
static uint64_t last_packet;
static uint32_t fw_granted;                            // LINK_FW bytes the I/O controller can take
static int fw_answer = -1;                             // its last LINK_CTRL_FW_ANSWER (-1: none yet)
static char fw_why[64];
static stdio_driver_t term_driver;                     // (below)

void link_init(void) {
    uart_init(LINK_UART, LINK_BAUD);
    gpio_set_function(LINK_TX, GPIO_FUNC_UART);
    gpio_set_function(LINK_RX, GPIO_FUNC_UART);
    gpio_pull_up(LINK_RX);                             // idle high with no controller wired
    uart_set_fifo_enabled(LINK_UART, true);
    dma_ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config((uint)dma_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, RING_BITS);      // wrap the write address
    channel_config_set_dreq(&c, uart_get_dreq(LINK_UART, false));
    dma_channel_configure((uint)dma_ch, &c, ring, &uart_get_hw(LINK_UART)->dr,
                          dma_encode_endless_transfer_count(), true);
    stdio_set_driver_enabled(&term_driver, true);   // (silent until a client connects)
}

// ---- the terminal over the network: an stdio driver beside USB's, so whatever the console prints
// goes to a connected client too, and its keys come in as USB serial's do (getchar)

#define TERM_BUF 256
static uint8_t tbuf[TERM_BUF];
static uint32_t t_head, t_tail;
static uint16_t t_rx, t_upto;                          // keys come and allowed this session (running totals:
                                                       // link.h, LINK_CTRL_*_UPTO and LINK_CTRL_SENT)
static bool t_open;
static uint8_t t_session;

static uint16_t ahead_of(uint16_t upto, uint16_t got) {   // granted and not yet come
    uint16_t a = (uint16_t)(upto - got);
    return a < 0x8000 ? a : 0;
}

static void caught_up(uint16_t *got, uint16_t *allowed, uint16_t total, uint32_t *lost) {   // a LINK_CTRL_SENT
    uint16_t missing = (uint16_t)(total - *got);
    if (missing && missing < 0x8000) {                 // sent and never come: lost on the way
        *got = total;
        *lost += missing;
    }
    if ((uint16_t)(*allowed - *got) >= 0x8000)         // (a session taken up again from scratch here: its
        *allowed = *got;                               // grants go on from the sender's total)
}

static void upto(uint8_t what, uint8_t session, uint16_t total) {
    uint8_t m[4] = { what, session, (uint8_t)total, (uint8_t)(total >> 8) };
    link_send(LINK_CTRL, m, sizeof m);
}

static void term_bytes(void) {
    for (int i = 0; i < rx.len && t_head - t_tail < TERM_BUF; i++)
        tbuf[t_head++ % TERM_BUF] = rx.data[i];
    t_rx = (uint16_t)(t_rx + rx.len);
}

static void term_out(const char *buf, int len) {
    while (t_open && dma_ch >= 0 && len > 0) {
        int n = len > 200 ? 200 : len;
        uint8_t pkt[LINK_PAYLOAD_MAX + 4];
        int size = link_encode(pkt, LINK_TERM, (const uint8_t *)buf, (uint8_t)n);
        uart_write_blocking(LINK_UART, pkt, (size_t)size);
        buf += n, len -= n;
    }
}

static int term_in(char *buf, int len) {
    int n = 0;
    while (n < len && t_tail != t_head)
        buf[n++] = (char)tbuf[t_tail++ % TERM_BUF];
    return n ? n : PICO_ERROR_NO_DATA;
}

static stdio_driver_t term_driver = {
    .out_chars = term_out,
    .in_chars = term_in,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = PICO_STDIO_DEFAULT_CRLF,
#endif
};

static void term_grant(void) {                         // a frame's worth of keys at a time (the ring)
    if (!t_open || ahead_of(t_upto, t_rx) || t_head != t_tail)
        return;
    uint8_t m[3] = { LINK_CTRL_TERM_MORE, 64, 0 };    // (for an older I/O controller)
    link_send(LINK_CTRL, m, 3);
    t_upto = (uint16_t)(t_upto + 64);
    upto(LINK_CTRL_TERM_UPTO, t_session, t_upto);
}

// ---- the cart push stream

#define FILE_BUF 512
static uint8_t fbuf[FILE_BUF];
static uint32_t f_head, f_tail;                        // bytes in fbuf: f_head - f_tail
static uint16_t f_rx, f_upto;                          // bytes come and allowed this session (running totals)
static uint32_t lost;                                  // bytes of the streams lost on the link (status)
static bool f_open;
static uint8_t f_session, f_ended;                     // this session's number; the last one the console ended
static uint64_t last_poll, longest_gap;               // (diagnostics: the ring holds 1 KB, 3.4 ms at full rate)
static uint32_t big_gaps;

static void file_bytes(void) {
    for (int i = 0; i < rx.len && f_head - f_tail < FILE_BUF; i++)
        fbuf[f_head++ % FILE_BUF] = rx.data[i];
    f_rx = (uint16_t)(f_rx + rx.len);
}

bool link_file_open(void) {
    return f_open;
}

int link_file_getc(void) {
    return f_tail == f_head ? -1 : fbuf[f_tail++ % FILE_BUF];
}

int link_file_pending(void) {
    return (int)(f_head - f_tail + ahead_of(f_upto, f_rx));
}

void link_file_grant(int n) {
    int room = FILE_BUF - link_file_pending();
    if (n > room)
        n = room;
    if (!f_open || n <= 0)
        return;
    uint8_t m[3] = { LINK_CTRL_FILE_MORE, (uint8_t)n, (uint8_t)(n >> 8) };   // (for an older I/O controller)
    link_send(LINK_CTRL, m, 3);
    f_upto = (uint16_t)(f_upto + n);
    upto(LINK_CTRL_FILE_UPTO, f_session, f_upto);
}

void link_file_write(const uint8_t *data, int len) {
    while (f_open && len > 0) {
        int n = len > 200 ? 200 : len;
        link_send(LINK_FILE, data, (uint8_t)n);
        data += n, len -= n;
    }
}

void link_file_close(void) {
    if (!f_open)
        return;
    f_ended = f_session;                               // (PUSH_STATE may name it until the I/O side hears)
    uint8_t m = LINK_CTRL_FILE_CLOSE;
    link_send(LINK_CTRL, &m, 1);
    f_open = false;
}

static void file_session(uint8_t n) {                 // a cart push client, from scratch
    f_open = true;
    f_head = f_tail = 0;
    f_rx = f_upto = 0;
    f_session = n;
    f_ended = 0;
}

static void term_session(uint8_t n) {
    t_open = true;
    t_head = t_tail = 0;
    t_rx = t_upto = 0;
    t_session = n;
}

static void devices(void) {
    int n = 0, p = 2;
    st.pairing = rx.data[1];
    while (n < LINK_DEVICES && p + 4 <= rx.len) {
        link_device *d = &st.device[n];
        int len = rx.data[p + 3];
        if (len > LINK_NAME || p + 4 + len > rx.len)
            break;
        d->source = rx.data[p], d->kind = rx.data[p + 1], d->slot = rx.data[p + 2];
        for (int i = 0; i < len; i++)
            d->name[i] = (char)rx.data[p + 4 + i];
        d->name[len] = 0;
        p += 4 + len;
        n++;
    }
    st.devices = (uint8_t)n;
    st.devices_seq++;
}

static void wifi(void) {
    st.wifi = rx.data[1];
    st.wifi_rssi = (int8_t)rx.data[2];
    for (int i = 0; i < 4; i++)
        st.wifi_ip[i] = rx.data[3 + i];
    int len = rx.data[7];
    if (len > 32 || 8 + len > rx.len)
        len = 0;
    memcpy(st.wifi_ssid, rx.data + 8, (size_t)len);
    st.wifi_ssid[len] = 0;
    st.wifi_seq++;
}

// ---- the modem's connection (link.h, link_net_*): what the I/O controller has sent waits in n_buf
// until the modem takes it (modem_service, once a frame). Grants go out as link_poll empties the
// ring, never leaving more than NET_FRAME bytes on their way, so they always fit the DMA ring beside
// the rest of the traffic: 128 bytes a frame, 7.7 KB/s

#define NET_FRAME 128
static uint8_t n_buf[2 * NET_FRAME];
static uint16_t n_head, n_count;
static uint8_t n_id, n_state;                          // LINK_NET_*
static uint16_t n_rx, n_upto;                          // bytes come from it and allowed it (running totals)
static uint16_t n_sent, n_room_upto;                   // bytes sent it and what it allows us
static bool n_room_totals;                             // it has sent a ROOM_UPTO: increments are ignored
static uint32_t n_in, n_out, n_dropped;                // bytes from the link, to the modem, thrown away

static void net_reset(void) {
    n_head = n_count = 0;
    n_rx = n_upto = n_sent = n_room_upto = 0;
    n_room_totals = false;
}

static void net_bytes(void) {
    if (n_state != LINK_NET_CONNECTED)
        return;                                        // (the end of an earlier connection)
    n_in += rx.len;
    for (int i = 0; i < rx.len; i++) {
        if (n_count == sizeof n_buf) {
            n_dropped++;
            continue;
        }
        n_buf[(n_head + n_count) % sizeof n_buf] = rx.data[i];
        n_count++;
    }
    n_rx = (uint16_t)(n_rx + rx.len);
}

static void net_ctrl(void) {
    if (rx.data[0] == LINK_CTRL_NET_STATE && rx.len >= 3 && rx.data[1] == n_id && n_state != LINK_NET_IDLE &&
        n_state != LINK_NET_CLOSED)
        n_state = rx.data[2];
    else if (rx.data[0] == LINK_CTRL_NET_ROOM && rx.len >= 3 && n_state == LINK_NET_CONNECTED && !n_room_totals)
        n_room_upto = (uint16_t)(n_room_upto + (rx.data[1] | rx.data[2] << 8));   // (an older I/O controller)
}

int link_net_open(void *ctx, const char *host, int port) {
    (void)ctx;
    link_net_close(NULL);
    if (!st.alive || st.version < 10 || (st.wifi & 0x3F) != LINK_WIFI_CONNECTED) {
        printf("modem: %s\n", !st.alive ? "no I/O controller" : st.version < 10 ? "the I/O controller needs an update"
                                                                              : "no network (the Wi-Fi page)");
        return -1;                                     // (NO CARRIER at once)
    }
    printf("modem: dialling %s:%d\n", host, port);
    uint8_t p[LINK_PAYLOAD_MAX];
    int len = (int)strlen(host);
    if (len > LINK_PAYLOAD_MAX - 4)
        return -1;
    n_id++;
    net_reset();
    n_state = LINK_NET_CONNECTING;
    p[0] = LINK_CTRL_NET_OPEN, p[1] = n_id, p[2] = (uint8_t)port, p[3] = (uint8_t)(port >> 8);
    memcpy(p + 4, host, (size_t)len);
    link_send(LINK_CTRL, p, (uint8_t)(4 + len));
    return 0;
}

int link_net_state(void *ctx) {
    (void)ctx;
    return n_state;
}

uint32_t link_net_send(void *ctx, const uint8_t *src, uint32_t len) {
    (void)ctx;
    if (n_state != LINK_NET_CONNECTED)
        return 0;
    uint32_t sent = 0, room;
    while (sent < len && (room = ahead_of(n_room_upto, n_sent)) != 0) {
        uint32_t n = len - sent;
        if (n > room) n = room;
        if (n > LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
        link_send(LINK_NET, src + sent, (uint8_t)n);
        sent += n;
        n_sent = (uint16_t)(n_sent + n);
    }
    return sent;
}

uint32_t link_net_recv(void *ctx, uint8_t *dst, uint32_t max) {
    (void)ctx;
    uint32_t got = 0;
    while (got < max && n_count) {
        dst[got++] = n_buf[n_head];
        n_head = (uint16_t)((n_head + 1) % sizeof n_buf);
        n_count--;
    }
    n_out += got;
    return got;
}

static void net_grant(void) {                          // from link_poll, the ring just emptied
    if (n_state != LINK_NET_CONNECTED)
        return;
    uint32_t asked = ahead_of(n_upto, n_rx);
    uint32_t n = asked < NET_FRAME ? NET_FRAME - asked : 0, space = sizeof n_buf - n_count;
    space = space > asked ? space - asked : 0;
    if (n > space)
        n = space;                                     // (the cart is reading slowly: n_buf is the limit)
    if (n < 32)
        return;
    uint8_t p[3] = { LINK_CTRL_NET_MORE, (uint8_t)n, (uint8_t)(n >> 8) };   // (for an older I/O controller)
    link_send(LINK_CTRL, p, sizeof p);
    n_upto = (uint16_t)(n_upto + n);
    upto(LINK_CTRL_NET_UPTO, n_id, n_upto);
}

void link_file_describe(char *buf, int size) {
    snprintf(buf, (size_t)size, "push %s, %lu buffered, %u asked; longest link gap %lu us, %lu over 20 ms; %lu stream bytes lost",
             f_open ? "open" : "closed", (unsigned long)(f_head - f_tail), ahead_of(f_upto, f_rx),
             (unsigned long)longest_gap, (unsigned long)big_gaps, (unsigned long)lost);
    longest_gap = 0;
}

void link_net_describe(char *buf, int size) {
    static const char *const names[] = { "idle", "connecting", "connected", "closed" };
    snprintf(buf, (size_t)size, "link %s, %u buffered, %u asked, room %u; in %lu, out %lu, dropped %lu",
             n_state < 4 ? names[n_state] : "?", n_count, ahead_of(n_upto, n_rx), ahead_of(n_room_upto, n_sent),
             (unsigned long)n_in, (unsigned long)n_out, (unsigned long)n_dropped);
}

void link_net_close(void *ctx) {
    (void)ctx;
    if (n_state != LINK_NET_IDLE) {
        uint8_t c = LINK_CTRL_NET_CLOSE;
        link_send(LINK_CTRL, &c, 1);
    }
    n_state = LINK_NET_IDLE;
    net_reset();
}

static uint64_t clock_ms, clock_at;                  // UTC when the last time came, and time_us_64 then

static void time_msg(void) {
    uint64_t ms = 0;
    for (int i = 0; i < 8; i++)
        ms |= (uint64_t)rx.data[1 + i] << (8 * i);
    if (ms) {                                          // (0: the I/O controller hasn't got it yet; ours runs on)
        clock_ms = ms;
        clock_at = time_us_64();
    }
    st.zone = (int8_t)rx.data[9];
    st.dst = rx.data[10];
    st.time_minutes = (uint16_t)(rx.data[11] | rx.data[12] << 8);
    st.time_seq++;
}

bool link_clock(uint64_t *utc_ms, int8_t *zone, uint8_t *dst) {
    if (!clock_ms)
        return false;
    *utc_ms = clock_ms + (time_us_64() - clock_at) / 1000;
    *zone = st.zone;
    *dst = st.dst;
    return true;
}

static void nets(void) {
    int n = 0, p = 1;
    while (n < LINK_NETS && p + 3 <= rx.len) {
        int len = rx.data[p + 2];
        if (len > 32 || p + 3 + len > rx.len)
            break;
        link_net *w = &st.net[n++];
        w->rssi = (int8_t)rx.data[p];
        w->secured = rx.data[p + 1] != 0;
        memcpy(w->ssid, rx.data + p + 3, (size_t)len);
        w->ssid[len] = 0;
        p += 3 + len;
    }
    st.nets = (uint8_t)n;
    st.wifi_seq++;
    st.nets_seq++;
}

void link_send(uint8_t type, const uint8_t *payload, uint8_t len) {
    if (dma_ch < 0)
        return;
    uint8_t buf[LINK_PAYLOAD_MAX + 4];
    int n = link_encode(buf, type, payload, len);
    uart_write_blocking(LINK_UART, buf, (size_t)n);
}

static uint32_t key_events;                            // keys from the I/O controller (status)

uint32_t link_key_events(void) { return key_events; }

static void packet(link_key_fn key, link_mouse_fn mouse) {
    last_packet = time_us_64();
    st.alive = true;
    switch (rx.type) {
    case LINK_PADS:
        if (rx.len >= 5) {
            st.pad[0] = (uint16_t)(rx.data[0] | rx.data[1] << 8);
            st.pad[1] = (uint16_t)(rx.data[2] | rx.data[3] << 8);
            st.present = rx.data[4];
        }
        break;
    case LINK_KEY:
        key_events++;
        if (rx.len >= 2 && key)
            key(rx.data[0], rx.data[1] & 1);
        break;
    case LINK_MOUSE:
        if (rx.len >= 6 && mouse)
            mouse((int16_t)(rx.data[0] | rx.data[1] << 8), (int16_t)(rx.data[2] | rx.data[3] << 8),
                  (int8_t)rx.data[5], rx.data[4]);
        break;
    case LINK_FILE:
        if (f_open)
            file_bytes();
        break;
    case LINK_TERM:
        if (t_open)
            term_bytes();
        break;
    case LINK_NET:
        net_bytes();
        break;
    case LINK_CTRL:
        if (rx.len >= 1 && rx.data[0] == LINK_CTRL_FILE_OPEN) {
            file_session(rx.len >= 2 ? rx.data[1] : 0);
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_FILE_CLOSE) {
            f_open = false;
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_TERM_OPEN) {
            term_session(rx.len >= 2 ? rx.data[1] : 0);
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_TERM_CLOSE) {
            t_open = false;
        } else if (rx.len >= 3 && rx.data[0] == LINK_CTRL_PUSH_STATE) {
            // who the I/O side says is connected: catch up if an OPEN or CLOSE was lost
            if (!rx.data[1])
                f_open = false;
            else if ((!f_open || rx.data[1] != f_session) && rx.data[1] != f_ended)
                file_session(rx.data[1]);
            if (!rx.data[2])
                t_open = false;
            else if (!t_open || rx.data[2] != t_session)
                term_session(rx.data[2]);
        } else if (rx.len >= 3 && rx.data[0] == LINK_CTRL_HELLO) {
            st.version = rx.data[2];
            if (rx.len >= 3 + FW_STAMP_LEN) {
                memcpy(st.stamp, rx.data + 3, FW_STAMP_LEN);
                st.stamp[FW_STAMP_LEN] = 0;
                if (rx.len >= 3 + FW_STAMP_LEN + 3) {
                    st.chip = rx.data[3 + FW_STAMP_LEN];
                    st.usb_gone = (uint16_t)(rx.data[4 + FW_STAMP_LEN] | rx.data[5 + FW_STAMP_LEN] << 8);
                    if (rx.len >= 3 + FW_STAMP_LEN + 6) {
                        st.usb_se0_gone = (uint16_t)(rx.data[6 + FW_STAMP_LEN] | rx.data[7 + FW_STAMP_LEN] << 8);
                        st.usb_se0_longest = rx.data[8 + FW_STAMP_LEN];
                    }
                }
            } else {
                st.stamp[0] = 0;
            }
        } else if (rx.len >= 3 && rx.data[0] == LINK_CTRL_FW_MORE) {
            fw_granted += (uint32_t)(rx.data[1] | rx.data[2] << 8);
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_LOG) {
            printf("io: %.*s\n", rx.len - 1, (const char *)rx.data + 1);
        } else if (rx.len >= 2 && rx.data[0] == LINK_CTRL_FW_ANSWER) {
            fw_answer = rx.data[1];
            int n = rx.len - 2 < (int)sizeof fw_why - 1 ? rx.len - 2 : (int)sizeof fw_why - 1;
            memcpy(fw_why, rx.data + 2, (size_t)n);
            fw_why[n] = 0;
        }
        else if (rx.len >= 2 && rx.data[0] == LINK_CTRL_DEVICES)
            devices();
        else if (rx.len >= 8 && rx.data[0] == LINK_CTRL_WIFI)
            wifi();
        else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_WIFI_NETS)
            nets();
        else if (rx.len >= 13 && rx.data[0] == LINK_CTRL_TIME)
            time_msg();
        else if (rx.len >= 1 && rx.data[0] >= LINK_CTRL_NET_STATE && rx.data[0] <= LINK_CTRL_NET_ROOM)
            net_ctrl();
        else if (rx.len >= 4 && rx.data[0] == LINK_CTRL_ROOM_UPTO) {
            if (rx.data[1] == n_id && n_state == LINK_NET_CONNECTED) {
                n_room_upto = (uint16_t)(rx.data[2] | rx.data[3] << 8);
                n_room_totals = true;
            }
        } else if (rx.len >= 5 && rx.data[0] == LINK_CTRL_SENT) {   // a sender's running total (link.h)
            uint16_t total = (uint16_t)(rx.data[3] | rx.data[4] << 8);
            if (rx.data[1] == LINK_FILE && f_open && rx.data[2] == f_session)
                caught_up(&f_rx, &f_upto, total, &lost);
            else if (rx.data[1] == LINK_TERM && t_open && rx.data[2] == t_session)
                caught_up(&t_rx, &t_upto, total, &lost);
            else if (rx.data[1] == LINK_NET && n_state == LINK_NET_CONNECTED && rx.data[2] == n_id)
                caught_up(&n_rx, &n_upto, total, &lost);
        }
        break;
    }
}

const link_state *link_poll(link_key_fn key, link_mouse_fn mouse) {
    if (dma_ch < 0)
        return &st;
    uint64_t now_us = time_us_64();
    if (last_poll && now_us - last_poll > longest_gap)
        longest_gap = now_us - last_poll;
    if (last_poll && now_us - last_poll > 20000)
        big_gaps++;
    last_poll = now_us;
    uint32_t wr = (uint32_t)((uintptr_t)dma_hw->ch[dma_ch].write_addr - (uintptr_t)ring);
    while (rd != wr) {
        if (link_feed(&rx, ring[rd]))
            packet(key, mouse);
        rd = (rd + 1) & ((1u << RING_BITS) - 1);
    }
    if (st.alive && time_us_64() - last_packet > SILENT_US) {
        st.alive = false;                              // never a stuck button
        st.pad[0] = st.pad[1] = 0;
        st.present = 0;
        st.devices = 0;
        st.pairing = 0;
        st.version = 0;
        st.stamp[0] = 0;
        st.wifi = LINK_WIFI_NO_RADIO;
        f_open = false;
        t_open = false;
        if (n_state == LINK_NET_CONNECTING || n_state == LINK_NET_CONNECTED)
            n_state = LINK_NET_CLOSED;                 // (NO CARRIER)
    }
    term_grant();
    net_grant();
    static uint64_t reported;
    if (now_us - reported >= 200000) {                 // every 200 ms: grants still waited for again (one
        reported = now_us;                             // may have been lost), and what we have sent
        if (f_open && ahead_of(f_upto, f_rx))
            upto(LINK_CTRL_FILE_UPTO, f_session, f_upto);
        if (t_open && ahead_of(t_upto, t_rx))
            upto(LINK_CTRL_TERM_UPTO, t_session, t_upto);
        if (n_state == LINK_NET_CONNECTED) {
            if (ahead_of(n_upto, n_rx))
                upto(LINK_CTRL_NET_UPTO, n_id, n_upto);
            uint8_t m[5] = { LINK_CTRL_SENT, LINK_NET, n_id, (uint8_t)n_sent, (uint8_t)(n_sent >> 8) };
            link_send(LINK_CTRL, m, sizeof m);
        }
    }
    return &st;
}

// ---- an image for the I/O controller, from the card (LINK_FW)

void link_fw_begin(uint32_t size, uint32_t crc) {
    uint8_t p[9] = { LINK_CTRL_FW_BEGIN };
    memcpy(p + 1, &size, 4);
    memcpy(p + 5, &crc, 4);
    fw_granted = 0;
    fw_answer = -1;
    fw_why[0] = 0;
    link_send(LINK_CTRL, p, sizeof p);
}

uint32_t link_fw_granted(void) {
    return fw_granted;
}

void link_fw_send(const uint8_t *data, uint32_t n) {
    while (n) {
        uint32_t k = n > 240 ? 240 : n;
        link_send(LINK_FW, data, (uint8_t)k);
        data += k, n -= k;
        fw_granted = k > fw_granted ? 0 : fw_granted - k;
    }
}

int link_fw_answer(const char **why) {
    *why = fw_why;
    return fw_answer;
}

uint32_t link_bad_packets(void) {
    return rx.bad;
}
