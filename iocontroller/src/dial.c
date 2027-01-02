// The modem's connection (dial.h). lwIP runs polled from core 0's loop, so its callbacks and
// dial_poll never run at the same time. Received data waits in lwIP's pbufs until the console has
// granted room for it, and the TCP window opens only as it is passed on (tcp_recved), so a slow
// console holds the far end back; what the console sends waits in a ring here until TCP takes it.

#include "dial.h"

#include <stdio.h>
#include <string.h>

#include "link.h"
#include "lwip/dns.h"
#include "lwip/tcp.h"
#include "pico/cyw43_arch.h"
#include "pico/time.h"

#define TX_RING 1024                                   // from the console, not yet taken by TCP

static uint8_t id, state, said = 0xFF, said_id;        // said: the state last sent to the console
static struct tcp_pcb *pcb;
static struct pbuf *waiting;                           // received, not yet passed on
static bool remote_done;                               // the far end closed: LINK_NET_CLOSED once waiting is out
static uint16_t port;
// Running totals for this connection (link.h, LINK_CTRL_*_UPTO and LINK_CTRL_SENT), 16 bits wrapping:
static uint16_t to_console, console_upto;              // bytes passed to the console, and what it allows
static bool console_totals;                            // it has sent an UPTO: increments are ignored
static uint16_t from_console, room_told;               // bytes it has sent us (lost ones too), and the
                                                       // total it may send that we last told it
static uint64_t reported;                              // when the last SENT and ROOM_UPTO went
static uint32_t lost_from_console;                     // (status)
static uint8_t tx[TX_RING];
static uint32_t tx_head, tx_count;
static uint32_t freed;                                 // ring space freed, not yet granted back
static uint32_t sent_total;                            // bytes passed to the console
static uint32_t gen;                                   // counts opens: a late DNS answer is for an old one

static uint16_t granted(void) {                        // bytes the console can still take
    uint16_t g = (uint16_t)(console_upto - to_console);
    return g < 0x8000 ? g : 0;
}

static void forget_pcb(void) {
    if (!pcb)
        return;
    tcp_arg(pcb, NULL), tcp_recv(pcb, NULL), tcp_err(pcb, NULL), tcp_sent(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK)
        tcp_abort(pcb);
    pcb = NULL;
}

static void reset(void) {
    forget_pcb();
    if (waiting)
        pbuf_free(waiting);
    waiting = NULL;
    remote_done = false;
    to_console = console_upto = from_console = room_told = 0;
    console_totals = false;
    reported = 0;
    tx_head = tx_count = 0;
    freed = 0;
}

static err_t on_recv(void *arg, struct tcp_pcb *p, struct pbuf *b, err_t err) {
    (void)arg, (void)p, (void)err;
    if (!b) {
        remote_done = true;                            // (dial_poll passes on what is left first)
    } else if (waiting) {
        pbuf_cat(waiting, b);
    } else {
        waiting = b;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)arg;
    printf("modem: connection %s (%d)\n", state == LINK_NET_CONNECTING ? "failed" : "lost", err);
    pcb = NULL;                                        // (already freed)
    state = LINK_NET_CLOSED;
}

static err_t on_connected(void *arg, struct tcp_pcb *p, err_t err) {
    (void)arg, (void)p;
    if (err != ERR_OK) {
        state = LINK_NET_CLOSED;
        return ERR_OK;
    }
    printf("modem: connected\n");
    state = LINK_NET_CONNECTED;
    freed = TX_RING;                                   // the whole ring, granted to the console
    return ERR_OK;
}

static void connect_to(const ip_addr_t *addr) {
    pcb = tcp_new_ip_type(IP_GET_TYPE(addr));
    if (!pcb) {
        state = LINK_NET_CLOSED;
        return;
    }
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    tcp_nagle_disable(pcb);                            // (typed characters go at once)
    if (tcp_connect(pcb, addr, port, on_connected) != ERR_OK) {
        forget_pcb();
        state = LINK_NET_CLOSED;
    }
}

static void on_found(const char *name, const ip_addr_t *addr, void *arg) {
    (void)name;
    if ((uint32_t)(uintptr_t)arg != gen || state != LINK_NET_CONNECTING || pcb)
        return;                                        // for an earlier call, since hung up
    if (!addr) {
        printf("modem: %s not found\n", name);
        state = LINK_NET_CLOSED;
        return;
    }
    connect_to(addr);
}

void dial_open(uint8_t new_id, const char *host, uint16_t new_port) {
    reset();
    id = new_id;
    port = new_port;
    gen++;
    if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) != CYW43_LINK_UP) {
        printf("modem: no network\n");
        state = LINK_NET_CLOSED;
        return;
    }
    printf("modem: dialling %s:%u\n", host, new_port);
    state = LINK_NET_CONNECTING;
    ip_addr_t addr;
    err_t err = dns_gethostbyname(host, &addr, on_found, (void *)(uintptr_t)gen);
    if (err == ERR_OK)
        connect_to(&addr);                             // (a number, or known already)
    else if (err != ERR_INPROGRESS)
        state = LINK_NET_CLOSED;
}

void dial_close(void) {
    if (state != LINK_NET_IDLE)
        printf("modem: hung up\n");
    reset();
    state = LINK_NET_IDLE;
    gen++;
}

void dial_describe(char *buf, int size) {
    static const char *const names[] = { "idle", "connecting", "connected", "closed" };
    snprintf(buf, (size_t)size, "%s, %u waiting, %u granted, tx %lu, window %u, %lu sent, %lu lost from the console",
             state < 4 ? names[state] : "?", waiting ? waiting->tot_len : 0, granted(), (unsigned long)tx_count,
             pcb ? (unsigned)pcb->rcv_wnd : 0, (unsigned long)sent_total, (unsigned long)lost_from_console);
}

void dial_more(uint32_t n) {
    if (!console_totals)                               // (an older console: increments only)
        console_upto = (uint16_t)(console_upto + n);
}

void dial_upto(uint8_t conn, uint16_t total) {
    if (conn == id && state == LINK_NET_CONNECTED) {   // (not one for an earlier connection)
        console_upto = total;
        console_totals = true;
    }
}

void dial_sent(uint8_t conn, uint16_t total) {
    uint16_t lost = (uint16_t)(total - from_console);
    if (conn != id || state != LINK_NET_CONNECTED || !lost || lost >= 0x8000)
        return;
    from_console = total;                              // never coming: room for more
    lost_from_console += lost;
}

void dial_bytes(const uint8_t *data, uint32_t n) {
    if (state != LINK_NET_CONNECTED)
        return;
    from_console = (uint16_t)(from_console + n);
    for (uint32_t i = 0; i < n && tx_count < TX_RING; i++) {   // (the console sends only what it was granted)
        tx[(tx_head + tx_count) % TX_RING] = data[i];
        tx_count++;
    }
}

static void say_state(dial_send_fn send) {
    if (state == said && id == said_id)
        return;
    uint8_t p[3] = { LINK_CTRL_NET_STATE, id, state };
    send(LINK_CTRL, p, sizeof p);
    said = state, said_id = id;
}

void dial_poll(dial_send_fn send) {
    if (state == LINK_NET_CONNECTED && pcb) {
        // to the far end: what TCP has room for, from the ring
        uint32_t room = tcp_sndbuf(pcb);
        bool wrote = false;
        while (tx_count && room) {
            uint32_t n = tx_count, contig = TX_RING - tx_head;
            if (n > contig) n = contig;
            if (n > room) n = room;
            if (tcp_write(pcb, tx + tx_head, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
                break;
            tx_head = (tx_head + n) % TX_RING;
            tx_count -= n;
            room -= n;
            freed += n;
            wrote = true;
        }
        if (wrote)
            tcp_output(pcb);
    }
    say_state(send);                                   // (LINK_NET_CONNECTED before the first byte or grant)
    if (state == LINK_NET_CONNECTED && freed >= 128) {          // room in the ring, granted back
        uint32_t n = freed > 0xFFFF ? 0xFFFF : freed;
        uint8_t p[3] = { LINK_CTRL_NET_ROOM, (uint8_t)n, (uint8_t)(n >> 8) };
        send(LINK_CTRL, p, sizeof p);
        freed -= n;
    }
    if (state == LINK_NET_CONNECTED) {                 // the same as a total (newer consoles), and ours
        uint16_t room = (uint16_t)(from_console + (TX_RING - tx_count));
        uint64_t t = time_us_64();
        if ((uint16_t)(room - room_told) >= 128 || t - reported >= 200000) {
            uint8_t p[4] = { LINK_CTRL_ROOM_UPTO, id, (uint8_t)room, (uint8_t)(room >> 8) };
            send(LINK_CTRL, p, sizeof p);
            room_told = room;
        }
        if (t - reported >= 200000) {                  // what the console counts and never got was lost
            uint8_t p[5] = { LINK_CTRL_SENT, LINK_NET, id, (uint8_t)to_console, (uint8_t)(to_console >> 8) };
            send(LINK_CTRL, p, sizeof p);
            reported = t;
        }
    }
    // to the console: as much as it has granted, a packet at a time
    uint16_t g;
    while (waiting && pcb && (g = granted()) != 0) {
        uint32_t n = waiting->len;
        if (n > g) n = g;
        if (n > LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
        send(LINK_NET, (const uint8_t *)waiting->payload, (uint8_t)n);
        to_console = (uint16_t)(to_console + n);
        sent_total += n;
        tcp_recved(pcb, (u16_t)n);
        waiting = pbuf_free_header(waiting, (u16_t)n);
    }
    if (remote_done && !waiting && state == LINK_NET_CONNECTED) {
        printf("modem: the far end hung up\n");
        forget_pcb();
        state = LINK_NET_CLOSED;
        say_state(send);
    }
}
