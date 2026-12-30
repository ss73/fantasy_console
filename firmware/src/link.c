// The link to the I/O controller (link.h)

#include "link.h"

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
#define RING_BITS 8                                    // 256 bytes: several frames of traffic
#define SILENT_US 100000                               // no packet this long: the controller is gone

// in scratch X, which has room, so the Lua heap keeps every byte of main RAM it had
static uint8_t __scratch_x("link") ring[1u << RING_BITS] __attribute__((aligned(1u << RING_BITS)));
static int dma_ch = -1;
static uint32_t rd;                                    // bytes read so far (mod the ring)
static link_rx __scratch_x("link") rx;
static link_state st;
static uint64_t last_packet;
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
static uint32_t t_head, t_tail, t_asked;
static bool t_open;

static void term_bytes(void) {
    for (int i = 0; i < rx.len && t_head - t_tail < TERM_BUF; i++)
        tbuf[t_head++ % TERM_BUF] = rx.data[i];
    t_asked = rx.len > t_asked ? 0 : t_asked - rx.len;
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
    if (!t_open || t_asked || t_head != t_tail)
        return;
    uint8_t m[3] = { LINK_CTRL_TERM_MORE, 64, 0 };
    link_send(LINK_CTRL, m, 3);
    t_asked = 64;
}

// ---- the cart push stream

#define FILE_BUF 512
static uint8_t fbuf[FILE_BUF];
static uint32_t f_head, f_tail;                        // bytes in fbuf: f_head - f_tail
static uint32_t f_asked;                               // granted and not yet come
static bool f_open;

static void file_bytes(void) {
    for (int i = 0; i < rx.len && f_head - f_tail < FILE_BUF; i++)
        fbuf[f_head++ % FILE_BUF] = rx.data[i];
    f_asked = rx.len > f_asked ? 0 : f_asked - rx.len;
}

bool link_file_open(void) {
    return f_open;
}

int link_file_getc(void) {
    return f_tail == f_head ? -1 : fbuf[f_tail++ % FILE_BUF];
}

int link_file_pending(void) {
    return (int)(f_head - f_tail + f_asked);
}

void link_file_grant(int n) {
    int room = FILE_BUF - link_file_pending();
    if (n > room)
        n = room;
    if (!f_open || n <= 0)
        return;
    uint8_t m[3] = { LINK_CTRL_FILE_MORE, (uint8_t)n, (uint8_t)(n >> 8) };
    link_send(LINK_CTRL, m, 3);
    f_asked += (uint32_t)n;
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
    uint8_t m = LINK_CTRL_FILE_CLOSE;
    link_send(LINK_CTRL, &m, 1);
    f_open = false;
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
    case LINK_CTRL:
        if (rx.len >= 1 && rx.data[0] == LINK_CTRL_FILE_OPEN) {
            f_open = true;
            f_head = f_tail = f_asked = 0;
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_FILE_CLOSE) {
            f_open = false;
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_TERM_OPEN) {
            t_open = true;
            t_head = t_tail = t_asked = 0;
        } else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_TERM_CLOSE) {
            t_open = false;
        } else if (rx.len >= 3 && rx.data[0] == LINK_CTRL_HELLO)
            st.version = rx.data[2];
        else if (rx.len >= 2 && rx.data[0] == LINK_CTRL_DEVICES)
            devices();
        else if (rx.len >= 8 && rx.data[0] == LINK_CTRL_WIFI)
            wifi();
        else if (rx.len >= 1 && rx.data[0] == LINK_CTRL_WIFI_NETS)
            nets();
        else if (rx.len >= 13 && rx.data[0] == LINK_CTRL_TIME)
            time_msg();
        break;
    }
}

const link_state *link_poll(link_key_fn key, link_mouse_fn mouse) {
    if (dma_ch < 0)
        return &st;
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
        st.wifi = LINK_WIFI_NO_RADIO;
        f_open = false;
        t_open = false;
    }
    term_grant();
    return &st;
}

uint32_t link_bad_packets(void) {
    return rx.bad;
}
