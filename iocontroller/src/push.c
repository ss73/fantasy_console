// Cart push (push.h). One client at a time; what it sends waits in lwIP's buffers until the console
// grants room for it, and the TCP window is opened only as bytes are forwarded, so a fast sender
// is held back by TCP itself. All of it runs in core 0's loop (lwIP is polled).

#include "push.h"

#include <stdio.h>

#include "link.h"
#include "lwip/tcp.h"

#define CHUNK 200                                      // bytes in a LINK_FILE packet

static struct tcp_pcb *listener, *client;
static struct pbuf *waiting;                           // from the client, not yet forwarded
static uint32_t credit;                                // what the console can still take
static bool opened, closed;                            // to tell the console at the next poll
static uint32_t granted, forwarded, replied;           // for the log

void push_close(void);

static void drop_client(void) {
    if (waiting)
        pbuf_free(waiting);
    waiting = NULL;
    client = NULL;
    credit = 0;
    closed = true;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg, (void)err;
    if (!p) {                                          // the client has finished
        tcp_arg(pcb, NULL), tcp_recv(pcb, NULL), tcp_err(pcb, NULL);
        tcp_close(pcb);
        drop_client();
        return ERR_OK;
    }
    if (waiting)
        pbuf_cat(waiting, p);
    else
        waiting = p;
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)arg, (void)err;                              // (the pcb is already freed)
    drop_client();
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    if (client) {                                      // one at a time
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    client = pcb;
    credit = 0;
    opened = true;
    closed = false;
    tcp_nagle_disable(pcb);                            // (the console's answers are short lines)
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    printf("push: a client connected\n");
    return ERR_OK;
}

void push_allow(bool on) {
    if (on && !listener) {
        struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
        if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, PUSH_PORT) != ERR_OK) {
            if (pcb)
                tcp_close(pcb);
            printf("push: couldn't listen on port %d\n", PUSH_PORT);
            return;
        }
        listener = tcp_listen_with_backlog(pcb, 1);
        tcp_accept(listener, on_accept);
        printf("push: on, port %d\n", PUSH_PORT);
    } else if (!on && listener) {
        if (client) {
            push_close();
            closed = true;                             // (the console is told)
        }
        tcp_close(listener);
        listener = NULL;
        printf("push: off\n");
    }
}

void push_poll(push_send_fn send) {
    if (opened) {
        uint8_t m = LINK_CTRL_FILE_OPEN;
        send(LINK_CTRL, &m, 1);
        opened = false;
    }
    while (client && waiting && credit) {
        uint16_t n = waiting->len;                     // from the first pbuf of the chain
        if (n > CHUNK) n = CHUNK;
        if (n > credit) n = (uint16_t)credit;
        send(LINK_FILE, (const uint8_t *)waiting->payload, (uint8_t)n);
        credit -= n;
        forwarded += n;
        tcp_recved(client, n);
        waiting = pbuf_free_header(waiting, n);
    }
    if (closed) {
        uint8_t m = LINK_CTRL_FILE_CLOSE;
        send(LINK_CTRL, &m, 1);
        closed = false;
        printf("push: the client went (console granted %lu, forwarded %lu, answered %lu bytes)\n",
               (unsigned long)granted, (unsigned long)forwarded, (unsigned long)replied);
        granted = forwarded = replied = 0;
    }
}

void push_more(uint32_t n) {
    if (client)
        credit += n;
    granted += n;
}

void push_reply(const uint8_t *data, int len) {
    if (!client)
        return;
    replied += (uint32_t)len;
    tcp_write(client, data, (u16_t)len, TCP_WRITE_FLAG_COPY);
    tcp_output(client);
}

void push_close(void) {
    if (!client)
        return;
    struct tcp_pcb *pcb = client;
    tcp_arg(pcb, NULL), tcp_recv(pcb, NULL), tcp_err(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK)
        tcp_abort(pcb);
    drop_client();
    closed = false;                                    // (the console knows)
}
