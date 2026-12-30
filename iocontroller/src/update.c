// Updating this controller's firmware (update.h). The image is written a 4 KB sector at a time as it
// arrives, each with flash_safe_execute (core 1, the USB host, waits meanwhile: some 60 ms a
// sector); TCP holds back the rest, as the window opens only as bytes are taken.

#include "update.h"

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
    char line[96];
    snprintf(line, sizeof line, "ERR %s\n", why);
    say(line);
    printf("update: %s\n", why);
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
    if (client || restart_at) {                        // one at a time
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
    printf("update: %lu bytes into flash at %luK\n", (unsigned long)size, (unsigned long)(part.start / 1024));
    say("OK\n");
}

void update_poll(void) {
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
        if (filled == sizeof sector || (done == size && filled)) {
            if (!write_sector()) {
                fail("flash write failed");
                return;
            }
        }
        if (done == size) {
            const char *why = fw_check(&part, size, crc, marker, sector, sizeof sector);
            if (why) {
                fail(why);
                return;
            }
            printf("update: checked, restarting into it\n");
            say("DONE\n");
            restart_at = time_us_64() + 300000;        // (the answer goes out first)
            if (waiting)
                pbuf_free(waiting);
            waiting = NULL;
            return;
        }
        if (!take)
            break;
    }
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
