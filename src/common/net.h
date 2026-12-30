/* Small wrappers around the POSIX socket API (IPv4 only). */
#ifndef NET_H
#define NET_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Parses a whole string of decimal digits. Signs, spaces and overflow fail. */
bool net_parse_number(const char *text, unsigned long min, unsigned long max,
                      unsigned long *value);

/* Opens a non-blocking listening socket. Port 0 lets the system choose;
 * *bound_port receives the real port. Returns the socket or -1. */
int net_listen(const char *address, uint16_t port, uint16_t *bound_port);

/* Looks up the first IPv4 address of a host. Safe to call from any thread. */
bool net_resolve(const char *host, uint16_t port, struct sockaddr_in *result);

/* Connects within timeout_ms. Returns a blocking socket, or -1 with errno set
 * (ETIMEDOUT when time ran out). */
int net_connect(const struct sockaddr_in *peer, int timeout_ms);

bool net_set_nonblocking(int fd, bool enabled);

/* Limits how long one blocking send or receive may take. */
bool net_set_timeout(int fd, int timeout_ms);

/* Sends every byte, or returns false. Never raises SIGPIPE. */
bool net_send_all(int fd, const void *data, size_t length);

/* Monotonic clock in milliseconds. */
long long net_now_ms(void);

/* Waits for poll events until the deadline.
 * Returns 1 when ready, 0 on timeout, -1 on error. */
int net_wait(int fd, short events, long long deadline_ms);

#endif
