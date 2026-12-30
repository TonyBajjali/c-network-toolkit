#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

bool net_parse_number(const char *text, unsigned long min, unsigned long max,
                      unsigned long *value)
{
    unsigned long result = 0;

    if (*text == '\0')
        return false;
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9')
            return false;
        unsigned long digit = (unsigned long)(*text - '0');
        if (result > (ULONG_MAX - digit) / 10)
            return false;
        result = result * 10 + digit;
    }
    if (result < min || result > max)
        return false;
    *value = result;
    return true;
}

static int close_and_fail(int fd)
{
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int net_listen(const char *address, uint16_t port, uint16_t *bound_port)
{
    struct sockaddr_in local = {0};
    socklen_t length = sizeof local;
    int reuse = 1;

    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    if (inet_pton(AF_INET, address, &local.sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse) != 0 ||
        bind(fd, (struct sockaddr *)&local, sizeof local) != 0 ||
        listen(fd, SOMAXCONN) != 0 ||
        getsockname(fd, (struct sockaddr *)&local, &length) != 0 ||
        !net_set_nonblocking(fd, true))
        return close_and_fail(fd);

    *bound_port = ntohs(local.sin_port);
    return fd;
}

bool net_resolve(const char *host, uint16_t port, struct sockaddr_in *result)
{
    struct addrinfo hints = {0};
    struct addrinfo *found = NULL;

    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &found) != 0)
        return false;

    memcpy(result, found->ai_addr, sizeof *result);
    result->sin_port = htons(port);
    /* Linux connects to 127.0.0.1 when asked for 0.0.0.0. Callers must see the
     * address that is really used, because the proxy filters by it. */
    if (result->sin_addr.s_addr == htonl(INADDR_ANY))
        result->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    freeaddrinfo(found);
    return true;
}

int net_connect(const struct sockaddr_in *peer, int timeout_ms)
{
    long long deadline = net_now_ms() + timeout_ms;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
        return -1;
    if (!net_set_nonblocking(fd, true))
        return close_and_fail(fd);

    if (connect(fd, (const struct sockaddr *)peer, sizeof *peer) != 0) {
        if (errno != EINPROGRESS && errno != EINTR)
            return close_and_fail(fd);

        int ready = net_wait(fd, POLLOUT, deadline);
        if (ready == 0)
            errno = ETIMEDOUT;
        if (ready <= 0)
            return close_and_fail(fd);

        int problem = 0;
        socklen_t length = sizeof problem;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &problem, &length) != 0)
            return close_and_fail(fd);
        if (problem != 0) {
            errno = problem;
            return close_and_fail(fd);
        }
    }

    if (!net_set_nonblocking(fd, false))
        return close_and_fail(fd);
    return fd;
}

bool net_set_nonblocking(int fd, bool enabled)
{
    int flags = fcntl(fd, F_GETFL, 0);

    if (flags < 0)
        return false;
    flags = enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return fcntl(fd, F_SETFL, flags) == 0;
}

bool net_set_timeout(int fd, int timeout_ms)
{
    struct timeval limit;

    limit.tv_sec = timeout_ms / 1000;
    limit.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit) == 0;
}

bool net_send_all(int fd, const void *data, size_t length)
{
    const char *next = data;

    while (length > 0) {
        ssize_t sent = send(fd, next, length, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        next += sent;
        length -= (size_t)sent;
    }
    return true;
}

long long net_now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int net_wait(int fd, short events, long long deadline_ms)
{
    for (;;) {
        long long remaining = deadline_ms - net_now_ms();
        if (remaining < 0)
            remaining = 0;
        if (remaining > INT_MAX)
            remaining = INT_MAX;

        struct pollfd watched = {.fd = fd, .events = events};
        int ready = poll(&watched, 1, (int)remaining);
        if (ready > 0)
            return 1;
        if (ready == 0)
            return 0;
        if (errno != EINTR)
            return -1;
    }
}
