// Updating this controller's firmware (update.h). The image is written a 4 KB sector at a time as it
// arrives, each with flash_safe_execute (core 1, the USB host, waits meanwhile: some 60 ms a
// sector). Over TCP, TCP holds back the rest, as the window opens only as bytes are taken; over the
// link (from the console's card) the console sends only what is granted, a sector at a time, each
// once the last is written, as this core takes nothing from the UART while it writes.

#include "update.h"

#include "link.h"

#include <stdio.h>
#include <string.h>

#include "fwupdate.h"
#include "hardware/flash.h"
#include "lwip/tcp.h"
#include "pico/flash.h"
#include "pico/time.h"

static const char marker[] = FW_MARKER_IO;

static struct tcp_pcb *listener, *client;
static struct pbuf *waiting;                           // from the client, not yet taken
static uint8_t head[12];                               // "RCFW", size, CRC
static uint32_t got_head, size, crc, done;
static bool headed;
static fw_partition part;
static uint8_t sector[FLASH_SECTOR_SIZE] __attribute__((aligned(4)));   // also the boot ROM's work area
static uint32_t filled;
static uint64_t restart_at;                            // 0: not restarting
static bool from_link;                                 // the image comes over the link, not TCP
static uint64_t link_heard;                            // when its last bytes came (a console that restarts
                                                       // midway leaves it waiting: 5 s, and it is given up)
static update_send_fn link_send;

static void link_answer(uint8_t code, const char *why) {
    uint8_t p[2 + 80];
    int n = (int)strlen(why);
    if (n > 80) n = 80;
    p[0] = LINK_CTRL_FW_ANSWER, p[1] = code;
    memcpy(p + 2, why, (size_t)n);
    link_send(LINK_CTRL, p, (uint8_t)(2 + n));
}

// Grants come in pieces the link's receive ring holds (main.c: 1 KB, drained once a loop, which can
// take a few milliseconds), never past the sector being filled: that is written before the next
#define LINK_PIECE 768
static uint32_t link_owed;                             // granted and not yet come

static void link_grant(void) {
    if (!from_link || link_owed || done >= size || restart_at)
        return;
    uint32_t n = LINK_PIECE;
    if (n > sizeof sector - filled) n = sizeof sector - filled;
    if (n > size - done) n = size - done;
    uint8_t p[3] = { LINK_CTRL_FW_MORE, (uint8_t)(n & 0xFF), (uint8_t)(n >> 8) };
    link_send(LINK_CTRL, p, 3);
    link_owed = n;
}

static void say(const char *text) {
    if (client) {
        tcp_write(client, text, (u16_t)strlen(text), TCP_WRITE_FLAG_COPY);
        tcp_output(client);
    }
}

static void drop(void) {
    if (waiting)
        pbuf_free(waiting);
    waiting = NULL;
    client = NULL;
    got_head = done = filled = size = 0;
    headed = false;
}

static void hang_up(void) {
    struct tcp_pcb *pcb = client;
    if (!pcb)
        return;
    tcp_arg(pcb, NULL), tcp_recv(pcb, NULL), tcp_err(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK)
        tcp_abort(pcb);
    drop();
}

static void fail(const char *why) {
    printf("update: %s\n", why);
    if (from_link) {
        link_answer(LINK_FW_ERR, why);
        from_link = false;
        got_head = done = filled = size = 0;
        headed = false;
        return;
    }
    char line[96];
    snprintf(line, sizeof line, "ERR %s\n", why);
    say(line);
    hang_up();
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg, (void)pcb, (void)err;
    if (!p) {
        if (done < size || !got_head)
            printf("update: the client went before the end\n");
        hang_up();
    } else if (waiting) {
        pbuf_cat(waiting, p);
    } else {
        waiting = p;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)arg, (void)err;                              // (the pcb is already freed)
    drop();
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    if (client || restart_at || from_link) {           // one at a time
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    client = pcb;
    got_head = done = filled = size = 0;
    headed = false;
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    printf("update: a client connected\n");
    return ERR_OK;
}

void update_allow(bool on) {
    if (on && !listener) {
        struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_ANY);
        if (!pcb || tcp_bind(pcb, IP_ANY_TYPE, UPDATE_PORT) != ERR_OK) {
            if (pcb)
                tcp_close(pcb);
            printf("update: couldn't listen on port %d\n", UPDATE_PORT);
            return;
        }
        listener = tcp_listen_with_backlog(pcb, 1);
        tcp_accept(listener, on_accept);
    } else if (!on && listener) {
        hang_up();
        tcp_close(listener);
        listener = NULL;
    }
}

static void write_op(void *param) {
    uint32_t ofs = *(const uint32_t *)param;
    flash_range_erase(ofs, FLASH_SECTOR_SIZE);
    flash_range_program(ofs, sector, FLASH_SECTOR_SIZE);
}

static bool write_sector(void) {                       // sector[] to its place in the partition
    memset(sector + filled, 0xFF, sizeof sector - filled);
    uint32_t ofs = part.start + ((done - 1) & ~(FLASH_SECTOR_SIZE - 1));
    filled = 0;
    return flash_safe_execute(write_op, &ofs, UINT32_MAX) == PICO_OK;
}

static void header(void) {
    if (memcmp(head, "RCFW", 4)) {
        fail("not a firmware update");
        return;
    }
    memcpy(&size, head + 4, 4);
    memcpy(&crc, head + 8, 4);
    const char *why = fw_target(&part, sector, sizeof sector);
    if (!why && (!size || size > part.size))
        why = "too large for the partition";
    if (why) {
        fail(why);
        return;
    }
    printf("update: %lu bytes into flash at %luK%s\n", (unsigned long)size, (unsigned long)(part.start / 1024),
           from_link ? ", from the console's card" : "");
    if (from_link) {
        link_answer(LINK_FW_OK, "");
        link_grant();
    } else {
        say("OK\n");
    }
}

static bool progress(void);

void update_poll(void) {
    if (from_link && !restart_at && time_us_64() - link_heard > 5000000) {
        printf("update: the console stopped sending\n");
        from_link = false;
        got_head = done = filled = size = 0;
        headed = false;
    }
    if (restart_at) {
        if (time_us_64() >= restart_at)
            fw_restart(&part);
        return;
    }
    while (client && waiting) {
        uint16_t n = waiting->len;                     // from the first pbuf of the chain
        const uint8_t *data = waiting->payload;
        uint16_t take;
        if (got_head < sizeof head) {                  // the header
            take = (uint16_t)(sizeof head - got_head < n ? sizeof head - got_head : n);
            memcpy(head + got_head, data, take);
            got_head += take;
        } else {                                       // the image, a sector at a time
            take = (uint16_t)(size - done < n ? size - done : n);
            if (take > sizeof sector - filled)
                take = (uint16_t)(sizeof sector - filled);
            memcpy(sector + filled, data, take);
            filled += take;
            done += take;
        }
        tcp_recved(client, take);
        waiting = pbuf_free_header(waiting, take);
        if (got_head < sizeof head)
            continue;
        if (!headed) {                                 // (just complete)
            headed = true;
            header();
            continue;
        }
        if (!progress())
            return;
        if (!take)
            break;
    }
}

// After bytes of the image: a full sector (or the last) is written, the whole image checked. False
// once it is over, either way
static bool progress(void) {
    if (filled == sizeof sector || (done == size && filled)) {
        if (!write_sector()) {
            fail("flash write failed");
            return false;
        }
    }
    if (done == size) {
        const char *why = fw_check(&part, size, crc, marker, sector, sizeof sector);
        if (why) {
            fail(why);
            return false;
        }
        printf("update: checked, restarting into it\n");
        if (from_link) {
            link_answer(LINK_FW_DONE, "");
        } else {
            say("DONE\n");
            if (waiting)
                pbuf_free(waiting);
            waiting = NULL;
        }
        restart_at = time_us_64() + 300000;            // (the answer goes out first)
        return false;
    }
    return true;
}

void update_link_begin(const uint8_t *data, uint8_t len, update_send_fn send) {
    link_send = send;
    if (len < 8) return;
    if (client || restart_at) {
        from_link = true;                              // (just for the answer)
        link_answer(LINK_FW_ERR, client ? "an update over wi-fi is going on" : "restarting");
        from_link = false;
        return;
    }
    from_link = true;
    link_owed = 0;
    link_heard = time_us_64();
    memcpy(head, "RCFW", 4);
    memcpy(head + 4, data, 8);
    got_head = sizeof head;
    done = filled = 0;
    headed = true;
    header();                                          // (a refusal ends from_link)
}

void update_link_bytes(const uint8_t *data, uint8_t len) {
    if (!from_link || restart_at)
        return;
    link_heard = time_us_64();
    while (len && from_link && done < size) {
        uint32_t take = size - done < len ? size - done : len;
        if (take > sizeof sector - filled)
            take = sizeof sector - filled;
        memcpy(sector + filled, data, take);
        filled += take, done += take, data += take, len = (uint8_t)(len - take);
        link_owed = take > link_owed ? 0 : link_owed - take;
        if (!progress())
            break;
    }
    link_grant();                                      // (once what was granted has all come)
}

static int bought;

static void buy_op(void *param) {
    (void)param;
    bought = fw_buy(sector, sizeof sector);
}

void update_keep(void) {
    if (!fw_buy_pending())
        return;
    int err = flash_safe_execute(buy_op, NULL, UINT32_MAX);
    if (err || bought)
        printf("update: couldn't keep this firmware (%d, %d): the old one comes back at the next start\n", err,
               bought);
    else
        printf("update: this firmware is kept (partition %c)\n", fw_boot_partition() == 1 ? 'B' : 'A');
}
