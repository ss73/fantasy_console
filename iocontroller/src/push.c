// Remote access (push.h). What a client sends waits in lwIP's buffers until the console grants room
// for it, and the TCP window is opened only as bytes are forwarded, so a fast sender is held back by
// TCP itself. All of it runs in core 0's loop (lwIP is polled); printf output for the log port is
// kept in a ring and sent from there too.

#include "push.h"
#include "update.h"

#include <stdio.h>
#include <string.h>

#include "link.h"
#include "lwip/tcp.h"
#include "pico/stdio/driver.h"
#include "pico/time.h"

#define CHUNK 200                                      // bytes in a LINK_FILE or LINK_TERM packet

typedef struct {
    uint16_t port;
    uint8_t link_type;                                 // LINK_FILE or LINK_TERM; 0: the log port
    uint8_t ctrl_open, ctrl_close;                     // what tells the console
    const char *what;
    struct tcp_pcb *listener, *client;
    struct pbuf *waiting;                              // from the client, not yet forwarded
    uint16_t sent, upto;                               // bytes forwarded this session, and what the console
                                                       // allows (running totals: link.h, LINK_CTRL_*_UPTO)
    bool totals;                                       // it has sent an UPTO: increments are ignored
    uint64_t reported;                                 // when the last LINK_CTRL_SENT went
    bool opened, closed;                               // to tell the console at the next poll
    uint8_t session;                                   // the client's number (LINK_CTRL_PUSH_STATE); 0: none
} server;
static uint8_t sessions;                               // numbers handed out

static server servers[] = {
    { .port = PUSH_PORT, .link_type = LINK_FILE, .ctrl_open = LINK_CTRL_FILE_OPEN,
      .ctrl_close = LINK_CTRL_FILE_CLOSE, .what = "cart push" },
    { .port = TERM_PORT, .link_type = LINK_TERM, .ctrl_open = LINK_CTRL_TERM_OPEN,
      .ctrl_close = LINK_CTRL_TERM_CLOSE, .what = "console terminal" },
    { .port = LOG_PORT, .what = "I/O log" },
};
#define SERVERS (int)(sizeof servers / sizeof servers[0])

static uint16_t credit_of(const server *s) {          // what the console can still take
    uint16_t c = (uint16_t)(s->upto - s->sent);
    return c < 0x8000 ? c : 0;                         // (behind: a grant not yet caught up)
}

static server *of_type(uint8_t link_type) {
    for (int i = 0; i < SERVERS; i++)
        if (servers[i].link_type == link_type)
            return &servers[i];
    return NULL;
}

static void drop_client(server *s) {
    if (s->waiting)
        pbuf_free(s->waiting);
    s->waiting = NULL;
    s->client = NULL;
    s->sent = s->upto = 0;
    s->totals = false;
    s->session = 0;
    s->closed = true;
}

static void let_go(server *s) {                        // closes our end of the client
    struct tcp_pcb *pcb = s->client;
    if (!pcb)
        return;
    tcp_arg(pcb, NULL), tcp_recv(pcb, NULL), tcp_err(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK)
        tcp_abort(pcb);
    drop_client(s);
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    server *s = arg;
    (void)err;
    if (!p) {                                          // the client has finished
        let_go(s);
        return ERR_OK;
    }
    if (!s->link_type) {                               // (the log port takes nothing)
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
    } else if (s->waiting) {
        pbuf_cat(s->waiting, p);
    } else {
        s->waiting = p;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)err;                                         // (the pcb is already freed)
    drop_client(arg);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    server *s = arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    if (s->client) {                                   // one at a time
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    s->client = pcb;
    s->sent = s->upto = 0;
    s->totals = false;
    if (++sessions == 0)
        sessions = 1;
    s->session = sessions;
    s->opened = true;
    s->closed = false;
    tcp_nagle_disable(pcb);                            // (answers and keys are short)
    tcp_arg(pcb, s);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    printf("push: %s client connected\n", s->what);
    return ERR_OK;
}

// ---- this controller's printf, for the log port

#define LOG_RING 4096
static char log_ring[LOG_RING];
static uint32_t log_head, log_tail;

static void log_out(const char *buf, int len) {
    if (!servers[2].client)
        return;                                        // (nobody to read it)
    for (int i = 0; i < len; i++) {
        if (log_head - log_tail == LOG_RING)
            log_tail++;                                // (full: the oldest goes)
        log_ring[log_head++ % LOG_RING] = buf[i];
    }
}

static stdio_driver_t log_driver = {
    .out_chars = log_out,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = true,
#endif
};

void push_init(void) {
    stdio_set_driver_enabled(&log_driver, true);
}

// ----

void push_allow(bool on) {
    for (int i = 0; i < SERVERS; i++) {
        server *s = &servers[i];
        if (on && !s->listener) {
            struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
            if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, s->port) != ERR_OK) {
                if (pcb)
                    tcp_close(pcb);
                printf("push: couldn't listen on port %d\n", s->port);
                continue;
            }
            s->listener = tcp_listen_with_backlog(pcb, 1);
            tcp_arg(s->listener, s);
            tcp_accept(s->listener, on_accept);
        } else if (!on && s->listener) {
            let_go(s);                                 // (the console is told at the next poll)
            tcp_close(s->listener);
            s->listener = NULL;
        }
    }
    update_allow(on);
    printf("push: remote access %s (ports %d, %d, %d, %d)\n", on ? "on" : "off", PUSH_PORT, TERM_PORT, LOG_PORT,
           UPDATE_PORT);
}

void push_poll(push_send_fn send) {
    for (int i = 0; i < SERVERS; i++) {
        server *s = &servers[i];
        if (s->opened) {
            s->opened = false;
            uint8_t m[2] = { s->ctrl_open, s->session };
            if (s->link_type)
                send(LINK_CTRL, m, 2);
        }
        uint16_t credit;
        while (s->client && s->waiting && (credit = credit_of(s)) != 0) {
            uint16_t n = s->waiting->len;              // from the first pbuf of the chain
            if (n > CHUNK) n = CHUNK;
            if (n > credit) n = credit;
            send(s->link_type, (const uint8_t *)s->waiting->payload, (uint8_t)n);
            s->sent = (uint16_t)(s->sent + n);
            tcp_recved(s->client, n);
            s->waiting = pbuf_free_header(s->waiting, n);
        }
        uint64_t t = time_us_64();
        if (s->client && s->link_type && t - s->reported >= 200000) {   // the running total: what the
            uint8_t m[5] = { LINK_CTRL_SENT, s->link_type, s->session,    // console counts and never got
                             (uint8_t)s->sent, (uint8_t)(s->sent >> 8) }; // was lost (link.h)
            send(LINK_CTRL, m, sizeof m);
            s->reported = t;
        }
        if (s->closed) {
            s->closed = false;
            if (s->link_type)
                send(LINK_CTRL, &s->ctrl_close, 1);
            printf("push: %s client went\n", s->what);
        }
    }
    static uint64_t last_state;                        // who is connected, repeated (link.h)
    uint64_t now = time_us_64();
    if (now - last_state >= 500000) {
        uint8_t m[3] = { LINK_CTRL_PUSH_STATE, servers[0].session, servers[1].session };
        send(LINK_CTRL, m, 3);
        last_state = now;
    }
    server *lg = &servers[2];                          // the log: as much as TCP takes now
    while (lg->client && log_tail != log_head) {
        uint32_t n = log_head - log_tail, at = log_tail % LOG_RING;
        if (n > LOG_RING - at) n = LOG_RING - at;      // (up to the ring's end)
        u16_t room = tcp_sndbuf(lg->client);
        if (n > room) n = room;
        if (!n || tcp_write(lg->client, log_ring + at, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK)
            break;
        log_tail += n;
        tcp_output(lg->client);
    }
}

void push_more(uint8_t link_type, uint32_t n) {
    server *s = of_type(link_type);
    if (s && s->client && !s->totals)                  // (an older console: increments only)
        s->upto = (uint16_t)(s->upto + n);
}

void push_upto(uint8_t link_type, uint8_t session, uint16_t total) {
    server *s = of_type(link_type);
    if (s && s->client && session == s->session) {     // (not one for a client since gone)
        s->upto = total;
        s->totals = true;
    }
}

void push_reply(uint8_t link_type, const uint8_t *data, int len) {
    server *s = of_type(link_type);
    if (!s || !s->client)
        return;
    tcp_write(s->client, data, (u16_t)len, TCP_WRITE_FLAG_COPY);   // (no room: dropped)
    tcp_output(s->client);
}

void push_describe(char *buf, int size) {
    int n = 0;
    for (int i = 0; i < SERVERS && n < size; i++) {
        const server *s = &servers[i];
        if (!s->client)
            n += snprintf(buf + n, (size_t)(size - n), "%s%d none", i ? "; " : "", s->port);
        else
            n += snprintf(buf + n, (size_t)(size - n), "%s%d client, credit %lu, %u waiting", i ? "; " : "", s->port,
                          (unsigned long)credit_of(s), s->waiting ? s->waiting->tot_len : 0);
    }
}

void push_close(uint8_t link_type) {
    server *s = of_type(link_type);
    if (!s || !s->client)
        return;
    let_go(s);
    s->closed = false;                                 // (the console knows)
}
