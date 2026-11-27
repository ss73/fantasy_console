/* Modem: a Hayes-style AT modem over one TCP connection, as the I/O controller
 * presents Wi-Fi to carts ($9FB0-$9FBF).
 *
 * In command mode, bytes written to MDM_DATA form an AT command line (echoed
 * back) and replies are read from MDM_DATA. ATDT host:port opens a TCP
 * connection; once CONNECT arrives, data passes through until the remote end
 * closes (NO CARRIER), the program hangs up, or "+++" is written with a
 * one-second pause after it. Network data is not deterministic, so carts
 * should not depend on its timing. */
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include "machine.h"

#define GUARD_FRAMES 60         /* one second of silence after "+++" */

void modem_reset(machine *m)
{
    modem *d = &m->mdm;
    bool allowed = d->allowed;
    if (d->carrier || d->dialling) { if (m->host.net_close) m->host.net_close(m->host.ctx); }
    memset(d, 0, sizeof *d);
    d->allowed = allowed;
    d->command_mode = true;
    d->echo = true;
}

void machine_set_network_allowed(machine *m, bool allowed) { m->mdm.allowed = allowed; }

static void rx_put(machine *m, uint8_t b)
{
    modem *d = &m->mdm;
    if (d->rx_count == MODEM_BUF) { d->overflow = true; return; }
    d->rx[(d->rx_head + d->rx_count) % MODEM_BUF] = b;
    d->rx_count++;
    if (d->ctrl & 1) machine_raise_irq(m, IRQ_IO);
}

static void reply(machine *m, const char *s)
{
    rx_put(m, '\r');
    rx_put(m, '\n');
    while (*s) rx_put(m, (uint8_t)*s++);
    rx_put(m, '\r');
    rx_put(m, '\n');
}

static void hang_up(machine *m)
{
    modem *d = &m->mdm;
    if ((d->carrier || d->dialling) && m->host.net_close) m->host.net_close(m->host.ctx);
    d->carrier = d->dialling = false;
    d->command_mode = true;
    d->tx_count = 0;
}

/* Runs one AT command line. */
static void run_command(machine *m)
{
    modem *d = &m->mdm;
    char line[64];
    size_t n = 0;
    for (size_t i = 0; i < d->cmd_len && n < sizeof line - 1; i++) line[n++] = (char)toupper((unsigned char)d->cmd[i]);
    line[n] = 0;
    d->cmd_len = 0;
    char *p = line;
    while (*p == ' ') p++;
    if (!*p) return;
    if (strncmp(p, "AT", 2) != 0) { reply(m, "ERROR"); return; }
    p += 2;
    while (*p == ' ') p++;

    if (!*p || !strcmp(p, "Z")) { reply(m, "OK"); return; }
    if (!strcmp(p, "I") || !strcmp(p, "I0")) { reply(m, "PICO RETRO MODEM V0"); reply(m, "OK"); return; }
    if (!strcmp(p, "E0") || !strcmp(p, "E1")) { d->echo = p[1] == '1'; reply(m, "OK"); return; }
    if (!strcmp(p, "H") || !strcmp(p, "H0")) { hang_up(m); reply(m, "OK"); return; }
    if (!strcmp(p, "O") && d->carrier) { d->command_mode = false; reply(m, "CONNECT"); return; }
    if (p[0] == 'D') {
        p++;
        if (*p == 'T' || *p == 'P') p++;
        while (*p == ' ') p++;
        /* host:port (host names are case-insensitive, so the upper-cased
         * command line is lowered again) */
        char host[48];
        const char *colon = strrchr(p, ':');
        int port = colon ? atoi(colon + 1) : 23;
        size_t hl = colon ? (size_t)(colon - p) : strlen(p);
        if (!hl || hl >= sizeof host || port <= 0 || port > 65535) { reply(m, "ERROR"); return; }
        for (size_t i = 0; i < hl; i++) host[i] = (char)tolower((unsigned char)p[i]);
        host[hl] = 0;
        if (!d->allowed || !m->host.net_open) { reply(m, "NO CARRIER"); return; }
        if (d->carrier || d->dialling) hang_up(m);
        if (m->host.net_open(m->host.ctx, host, port) != 0) { reply(m, "NO CARRIER"); return; }
        d->dialling = true;
        return;                     /* CONNECT or NO CARRIER follows from modem_service */
    }
    reply(m, "ERROR");
}

void modem_service(machine *m)
{
    modem *d = &m->mdm;
    d->frames++;

    /* "+++" followed by the guard time returns to command mode */
    if (d->plus_count == 3 && d->frames - d->plus_frame >= GUARD_FRAMES) {
        d->plus_count = 0;
        d->command_mode = true;
        reply(m, "OK");
    }
    if (!m->host.net_state) return;

    int state = (d->dialling || d->carrier) ? m->host.net_state(m->host.ctx) : 0;
    if (d->dialling) {
        if (state == 2) {
            d->dialling = false;
            d->carrier = true;
            d->command_mode = false;
            reply(m, "CONNECT");
        } else if (state == 3 || state == 0) {
            d->dialling = false;
            m->host.net_close(m->host.ctx);
            reply(m, "NO CARRIER");
        }
        return;
    }
    if (!d->carrier) return;

    if (d->tx_count) {                      /* send what the program wrote */
        uint8_t buf[MODEM_BUF];
        uint16_t tail = (uint16_t)((d->tx_head + MODEM_BUF - d->tx_count) % MODEM_BUF);
        for (uint16_t i = 0; i < d->tx_count; i++) buf[i] = d->tx[(tail + i) % MODEM_BUF];
        uint32_t sent = m->host.net_send(m->host.ctx, buf, d->tx_count);
        d->tx_count = (uint16_t)(d->tx_count - (sent > d->tx_count ? d->tx_count : sent));
    }
    uint16_t room = (uint16_t)(MODEM_BUF - d->rx_count);
    if (room) {                              /* receive into the free space */
        uint8_t buf[MODEM_BUF];
        uint32_t got = m->host.net_recv(m->host.ctx, buf, room);
        for (uint32_t i = 0; i < got; i++) rx_put(m, buf[i]);
    }
    if (m->host.net_state(m->host.ctx) == 3) {
        m->host.net_close(m->host.ctx);
        d->carrier = false;
        d->command_mode = true;
        reply(m, "NO CARRIER");
    }
}

uint8_t modem_read(machine *m, uint8_t r)
{
    modem *d = &m->mdm;
    switch (r) {
    case 0x0: {
        if (!d->rx_count) return 0;
        uint8_t b = d->rx[d->rx_head];
        d->rx_head = (uint16_t)((d->rx_head + 1) % MODEM_BUF);
        d->rx_count--;
        return b;
    }
    case 0x1: {
        bool online = m->host.net_open != NULL;
        return (uint8_t)((d->rx_count ? 0x01 : 0) |
                         ((d->command_mode || d->tx_count < MODEM_BUF) ? 0x02 : 0) |
                         (d->carrier ? 0x04 : 0) | (d->overflow ? 0x08 : 0) |
                         (d->allowed ? 0x40 : 0) | (online ? 0x80 : 0));
    }
    case 0x3: return (uint8_t)(d->rx_count > 255 ? 255 : d->rx_count);
    default: return 0;
    }
}

void modem_write(machine *m, uint8_t r, uint8_t v)
{
    modem *d = &m->mdm;
    if (r == 0x2) {                          /* MDM_CTRL */
        d->ctrl = v & 1;
        if (v & 2) hang_up(m);
        if ((v & 4) && d->carrier) d->command_mode = true;
        if (v & 8) d->overflow = false;
        return;
    }
    if (r != 0x0) return;

    if (d->command_mode) {
        if (d->echo) rx_put(m, v);
        if (v == '\r' || v == '\n') { if (d->cmd_len) run_command(m); return; }
        if ((v == 8 || v == 127) && d->cmd_len) { d->cmd_len--; return; }
        if (v >= 32 && d->cmd_len < sizeof d->cmd - 1) d->cmd[d->cmd_len++] = (char)v;
        return;
    }
    /* data mode: "+++" after a pause, then a pause, escapes to command mode */
    if (v == '+' && (d->plus_count > 0 || d->frames - d->last_write_frame >= GUARD_FRAMES)) {
        d->plus_count++;
        d->plus_frame = d->frames;
    } else {
        d->plus_count = 0;
    }
    d->last_write_frame = d->frames;
    if (d->tx_count < MODEM_BUF) {
        d->tx[d->tx_head] = v;
        d->tx_head = (uint16_t)((d->tx_head + 1) % MODEM_BUF);
        d->tx_count++;
    }
}
