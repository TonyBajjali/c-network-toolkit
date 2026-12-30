#include "proxy.h"

#include "http.h"
#include "net.h"
#include "thread_pool.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define RELAY_BUFFER 16384
#define DRAIN_MS 500

struct connection {
    int client;
    const proxy_options *options;
};

/* Reads until the end of the headers. The time limit covers the whole head, so
 * a client that sends one byte at a time cannot hold a worker for long.
 * Returns 0, an HTTP status, or -1 when the client left without a request. */
static int read_head(int client, char *head, size_t *length, int timeout_ms)
{
    long long deadline = net_now_ms() + timeout_ms;
    size_t used = 0;

    while (used < HTTP_MAX_HEAD) {
        int ready = net_wait(client, POLLIN, deadline);
        if (ready <= 0)
            return ready == 0 ? 408 : -1;

        ssize_t received = recv(client, head + used, HTTP_MAX_HEAD - used, 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received < 0)
            return -1;
        if (received == 0)
            return used == 0 ? -1 : 400;
        used += (size_t)received;

        *length = http_head_length(head, used);
        if (*length > 0)
            return 0;
    }
    return 431;
}

/* Copies the response until the origin server closes the connection. Returns
 * 0, or an HTTP status if it failed before anything reached the client. */
static int relay_response(int origin, int client)
{
    char buffer[RELAY_BUFFER];
    bool started = false;

    for (;;) {
        ssize_t received = recv(origin, buffer, sizeof buffer, 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received <= 0) {
            if (started)
                return 0;
            bool timed_out =
                received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
            return timed_out ? 504 : 500;
        }
        started = true;
        if (!net_send_all(client, buffer, (size_t)received))
            return 0;
    }
}

/* Serves one request. Returns 0 or the HTTP status of the error page to send. */
static int serve(int client, const proxy_options *options)
{
    char head[HTTP_MAX_HEAD], forward[HTTP_MAX_FORWARD];
    size_t head_length = 0;
    http_request request;
    struct sockaddr_in origin_address;

    int status = read_head(client, head, &head_length, options->timeout_ms);
    if (status != 0)
        return status;
    status = http_parse_request(head, head_length, &request);
    if (status != 0)
        return status;

    if (filter_blocks_host(options->rules, request.host))
        return 403;
    if (!net_resolve(request.host, request.port, &origin_address))
        return 404;
    /* The connection below uses this exact address, so a second DNS answer
     * cannot lead around the filter. */
    if (filter_blocks_address(options->rules, origin_address.sin_addr))
        return 403;

    size_t forward_length = http_build_forward(head, head_length, &request,
                                               forward, sizeof forward);
    if (forward_length == 0)
        return 431;

    int origin = net_connect(&origin_address, options->timeout_ms);
    if (origin < 0)
        return errno == ETIMEDOUT ? 504 : 500;
    if (!net_set_timeout(origin, options->timeout_ms) ||
        !net_send_all(origin, forward, forward_length))
        status = 500;
    else
        status = relay_response(origin, client);
    close(origin);
    return status;
}

static void send_error(int client, int status)
{
    char page[1024];
    size_t length = http_error_page(status, page, sizeof page);

    net_send_all(client, page, length);
}

/* Closing a socket with unread input resets the connection, and the client
 * could lose the error page. Reading the rest first, briefly, avoids that. */
static void drain(int client)
{
    char ignored[4096];
    long long deadline = net_now_ms() + DRAIN_MS;

    shutdown(client, SHUT_WR);
    while (net_wait(client, POLLIN, deadline) == 1 &&
           recv(client, ignored, sizeof ignored, 0) > 0) {
    }
}

static void handle_connection(void *argument)
{
    struct connection *connection = argument;
    int client = connection->client;

    int status = serve(client, connection->options);
    if (status > 0) {
        send_error(client, status);
        drain(client);
    }
    close(client);
    free(connection);
}

static void hand_over(thread_pool *pool, int client, const proxy_options *options)
{
    struct connection *connection = NULL;

    if (net_set_nonblocking(client, false) &&
        net_set_timeout(client, options->timeout_ms))
        connection = malloc(sizeof *connection);
    if (connection != NULL) {
        connection->client = client;
        connection->options = options;
        if (thread_pool_submit(pool, handle_connection, connection))
            return;
        free(connection);
    }

    /* Reading what already arrived lowers the chance that close() resets the
     * connection. A full drain() here would hold up every other client. */
    char ignored[HTTP_MAX_HEAD];
    send_error(client, 503);
    recv(client, ignored, sizeof ignored, MSG_DONTWAIT);
    close(client);
}

static void accept_connections(int listener, int stop_fd, thread_pool *pool,
                               const proxy_options *options)
{
    struct pollfd watched[2] = {
        {.fd = listener, .events = POLLIN},
        {.fd = stop_fd, .events = POLLIN},
    };
    unsigned long accepted = 0;

    while (options->max_requests == 0 || accepted < options->max_requests) {
        if (poll(watched, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            return;
        }
        if (watched[1].revents != 0)
            return;

        int client = accept(listener, NULL, NULL);
        if (client >= 0) {
            accepted++;
            hand_over(pool, client, options);
        } else if (errno == EMFILE || errno == ENFILE) {
            /* Out of descriptors: wait for a worker to finish, or for stop. */
            poll(&watched[1], 1, 100);
        }
        /* Other errors concern a connection that is already gone. */
    }
}

int proxy_run(const proxy_options *options, int stop_fd)
{
    uint16_t port;
    int listener = net_listen(options->address, options->port, &port);

    if (listener < 0) {
        fprintf(stderr, "proxy: cannot listen on %s:%u: %s\n", options->address,
                (unsigned)options->port, strerror(errno));
        return -1;
    }
    thread_pool *pool = thread_pool_create(options->workers, options->queue_limit);
    if (pool == NULL) {
        fprintf(stderr, "proxy: cannot start %zu workers\n", options->workers);
        close(listener);
        return -1;
    }

    printf("proxy listening on %s:%u\n", options->address, (unsigned)port);
    fflush(stdout);
    accept_connections(listener, stop_fd, pool, options);

    close(listener);
    thread_pool_destroy(pool);
    return 0;
}
