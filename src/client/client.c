#include "client.h"

#include "cache.h"
#include "net.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CACHE_PATH 4096
#define MAX_HEAD 16384
#define COPY_BUFFER 16384

struct response {
    int status;
    bool has_length;
    unsigned long length;
    bool is_chunked;
};

static bool print_cached(const char *root, const char *path, bool *found)
{
    char buffer[COPY_BUFFER];
    const char *name;
    size_t count;
    FILE *file = NULL;

    int folder = cache_open_folder(root, path, false, &name);
    int descriptor = folder < 0 ? -1 : cache_open_file(folder, name);
    if (folder >= 0)
        close(folder);
    if (descriptor >= 0) {
        file = fdopen(descriptor, "rb");
        if (file == NULL)
            close(descriptor);
    }
    *found = file != NULL;
    if (file == NULL)
        return false;

    fprintf(stderr, "from cache: %s/%s\n", root, path);
    while ((count = fread(buffer, 1, sizeof buffer, file)) > 0)
        fwrite(buffer, 1, count, stdout);
    bool complete = !ferror(file) && fflush(stdout) == 0;
    fclose(file);
    return complete;
}

static int send_request(const url *address, int timeout_ms)
{
    char request[URL_MAX_PATH + HTTP_MAX_HOST + 128];
    char port[8] = "";
    struct sockaddr_in server;

    if (!net_resolve(address->host, address->port, &server)) {
        fprintf(stderr, "http-client: host not found: %s\n", address->host);
        return -1;
    }
    int fd = net_connect(&server, timeout_ms);
    if (fd < 0) {
        fprintf(stderr, "http-client: cannot connect to %s:%u: %s\n",
                address->host, (unsigned)address->port, strerror(errno));
        return -1;
    }

    if (address->port != 80)
        snprintf(port, sizeof port, ":%u", (unsigned)address->port);
    int length = snprintf(request, sizeof request,
                          "GET %s HTTP/1.0\r\nHost: %s%s\r\n"
                          "Connection: close\r\n\r\n",
                          address->path, address->host, port);
    if (!net_set_timeout(fd, timeout_ms) ||
        !net_send_all(fd, request, (size_t)length)) {
        fputs("http-client: the request could not be sent\n", stderr);
        close(fd);
        return -1;
    }
    return fd;
}

static ssize_t receive(int fd, char *buffer, size_t capacity)
{
    ssize_t received;

    do {
        received = recv(fd, buffer, capacity, 0);
    } while (received < 0 && errno == EINTR);
    return received;
}

/* head must be zero-terminated and end with a blank line. */
static bool parse_response(char *head, struct response *response)
{
    *response = (struct response){0};
    if (strncmp(head, "HTTP/1.", 7) != 0 ||
        sscanf(head + 7, "%*1[0-9] %3d", &response->status) != 1 ||
        response->status < 100)
        return false;

    char *line = strstr(head, "\r\n");
    if (line == NULL)
        return false;
    line += 2;
    while (strncmp(line, "\r\n", 2) != 0) {
        char *end = strstr(line, "\r\n");
        if (end == NULL)
            return false;
        *end = '\0';
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            const char *value = line + 15;
            value += strspn(value, " \t");
            if (!net_parse_number(value, 0, (unsigned long)-1, &response->length))
                return false;
            response->has_length = true;
        } else if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
            response->is_chunked = true;
        }
        line = end + 2;
    }
    return true;
}

/* Reads the head. Body bytes that arrived with it are moved to the front of
 * the buffer and counted in *body_length. */
static bool read_response_head(int fd, char buffer[MAX_HEAD + 1],
                               size_t *body_length, struct response *response)
{
    size_t used = 0, head_length = 0;

    while (head_length == 0) {
        ssize_t received =
            used < MAX_HEAD ? receive(fd, buffer + used, MAX_HEAD - used) : 0;
        if (received <= 0)
            return false;
        used += (size_t)received;
        head_length = http_head_length(buffer, used);
    }

    char *head = malloc(head_length + 1);
    if (head == NULL)
        return false;
    memcpy(head, buffer, head_length);
    head[head_length] = '\0';
    bool valid = strlen(head) == head_length && parse_response(head, response);
    free(head);

    *body_length = used - head_length;
    memmove(buffer, buffer + head_length, *body_length);
    return valid;
}

/* Copies the body to standard output and, if save is not NULL, to the file.
 * Returns true when the whole body arrived and was written. */
static bool copy_body(int fd, char *buffer, size_t available,
                      const struct response *response, FILE *save)
{
    unsigned long total = 0;
    bool written = true;

    for (;;) {
        if (response->has_length && available > response->length - total)
            available = response->length - total;
        if (available > 0) {
            fwrite(buffer, 1, available, stdout);
            if (save != NULL && fwrite(buffer, 1, available, save) != available)
                written = false;
            total += available;
        }
        if (response->has_length && total == response->length)
            break;

        ssize_t received = receive(fd, buffer, MAX_HEAD);
        if (received < 0)
            return false;
        if (received == 0)
            return written && !response->has_length;
        available = (size_t)received;
    }
    return written;
}

/* Downloads into a temporary file that gets its real name only when complete,
 * so an interrupted download never looks like a cached page. */
static bool save_body(int fd, char *buffer, size_t available,
                      const struct response *response, const char *root,
                      const char *path)
{
    char temporary[32];
    const char *name;
    FILE *file = NULL;

    int folder = cache_open_folder(root, path, true, &name);
    int descriptor = folder < 0 ? -1 : cache_create_temporary(folder, temporary);
    if (descriptor >= 0)
        file = fdopen(descriptor, "wb");
    if (file == NULL) {
        fprintf(stderr, "http-client: cannot save %s/%s: %s\n", root, path,
                strerror(errno));
        if (descriptor >= 0) {
            close(descriptor);
            unlinkat(folder, temporary, 0);
        }
        if (folder >= 0)
            close(folder);
        copy_body(fd, buffer, available, response, NULL);
        return false;
    }

    bool complete = copy_body(fd, buffer, available, response, file);
    if (fclose(file) != 0)
        complete = false;
    bool saved = complete && renameat(folder, temporary, folder, name) == 0;
    if (!saved)
        unlinkat(folder, temporary, 0);
    close(folder);
    if (saved)
        fprintf(stderr, "saved: %s/%s\n", root, path);
    else
        fputs(complete ? "http-client: the page could not be saved\n"
                       : "http-client: the download is incomplete, not saved\n",
              stderr);
    return saved;
}

int client_get(const url *address, const char *cache_root, int timeout_ms)
{
    char path[MAX_CACHE_PATH], buffer[MAX_HEAD + 1];
    struct response response;
    size_t available;
    bool found, succeeded = false;

    if (!url_cache_path(address, path, sizeof path)) {
        fputs("http-client: this URL cannot be stored safely\n", stderr);
        return -1;
    }
    bool printed = print_cached(cache_root, path, &found);
    if (found)
        return printed ? 0 : -1;

    int fd = send_request(address, timeout_ms);
    if (fd < 0)
        return -1;

    if (!read_response_head(fd, buffer, &available, &response)) {
        fputs("http-client: the server sent no valid HTTP response\n", stderr);
    } else if (response.is_chunked) {
        fputs("http-client: chunked responses are not supported\n", stderr);
    } else if (response.status != 200) {
        fprintf(stderr, "http-client: the server answered %d; nothing was saved\n",
                response.status);
        copy_body(fd, buffer, available, &response, NULL);
    } else {
        succeeded =
            save_body(fd, buffer, available, &response, cache_root, path);
    }
    close(fd);
    if (fflush(stdout) != 0 || ferror(stdout))
        succeeded = false;
    return succeeded ? 0 : -1;
}
