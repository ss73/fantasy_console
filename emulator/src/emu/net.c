/* Network for the modem: one non-blocking TCP connection (POSIX sockets).
 * On the console this is the I/O controller's Wi-Fi; here it is the host's network. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "net.h"

static int fd = -1;
static int state;               /* 0 idle, 1 connecting, 2 connected, 3 failed or closed */

static void net_close(void *ctx)
{
    (void)ctx;
    if (fd >= 0) close(fd);
    fd = -1;
    state = 0;
}

static int net_open(void *ctx, const char *host, int port)
{
    net_close(ctx);
    char service[8];
    snprintf(service, sizeof service, "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, service, &hints, &res) != 0 || !res) return -1;   /* name lookup blocks briefly */
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc == 0) { state = 2; return 0; }
    if (errno == EINPROGRESS) { state = 1; return 0; }
    net_close(ctx);
    return -1;
}

static int net_state(void *ctx)
{
    (void)ctx;
    if (state == 1) {
        struct pollfd p = { fd, POLLOUT, 0 };
        if (poll(&p, 1, 0) > 0) {
            int err = 0;
            socklen_t len = sizeof err;
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
            state = err ? 3 : 2;
        }
    }
    return state;
}

static uint32_t net_send(void *ctx, const uint8_t *src, uint32_t len)
{
    (void)ctx;
    if (state != 2) return 0;
    ssize_t n = send(fd, src, len, 0);
    if (n < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK) state = 3;
        return 0;
    }
    return (uint32_t)n;
}

static uint32_t net_recv(void *ctx, uint8_t *dst, uint32_t max)
{
    (void)ctx;
    if (state != 2) return 0;
    ssize_t n = recv(fd, dst, max, 0);
    if (n > 0) return (uint32_t)n;
    if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) state = 3;   /* closed or failed */
    return 0;
}

void emu_net_install(host_if *hi)
{
    signal(SIGPIPE, SIG_IGN);    /* a closed socket must not end the emulator */
    hi->net_open = net_open;
    hi->net_state = net_state;
    hi->net_send = net_send;
    hi->net_recv = net_recv;
    hi->net_close = net_close;
}
