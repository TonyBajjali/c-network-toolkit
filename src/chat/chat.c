#include "chat.h"

#include "net.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#define READ_BUFFER 4096

struct message {
    struct message *next;
    size_t length;
    size_t sent; /* a socket may accept only part of a message at a time */
    char data[];
};

struct client {
    struct client *next;
    int fd;
    bool leaving; /* removed after the current pass over the list */
    struct message *first;
    struct message *last;
    size_t queued_bytes; /* memory held by the queue */
};

struct chat_room {
    struct client *clients;
    size_t size;
    bool accepting; /* false while the process has no free descriptors */
};

chat_room *chat_room_create(void)
{
    chat_room *room = calloc(1, sizeof *room);

    if (room != NULL)
        room->accepting = true;
    return room;
}

static void free_client(struct client *client)
{
    while (client->first != NULL) {
        struct message *next = client->first->next;
        free(client->first);
        client->first = next;
    }
    close(client->fd);
    free(client);
}

void chat_room_destroy(chat_room *room)
{
    if (room == NULL)
        return;
    while (room->clients != NULL) {
        struct client *next = room->clients->next;
        free_client(room->clients);
        room->clients = next;
    }
    free(room);
}

bool chat_room_add(chat_room *room, int fd)
{
    /* FD_SET with a larger descriptor would write outside the fd_set. */
    if (fd < 0 || fd >= FD_SETSIZE || !net_set_nonblocking(fd, true))
        return false;

    struct client *client = calloc(1, sizeof *client);
    if (client == NULL)
        return false;
    client->fd = fd;
    client->next = room->clients;
    room->clients = client;
    room->size++;
    return true;
}

size_t chat_room_size(const chat_room *room)
{
    return room->size;
}

static bool enqueue(struct client *client, const char *data, size_t length)
{
    struct message *message;

    if (sizeof *message + length > CHAT_MAX_QUEUED - client->queued_bytes)
        return false;
    message = malloc(sizeof *message + length);
    if (message == NULL)
        return false;
    message->next = NULL;
    message->length = length;
    message->sent = 0;
    memcpy(message->data, data, length);

    if (client->last == NULL)
        client->first = message;
    else
        client->last->next = message;
    client->last = message;
    client->queued_bytes += sizeof *message + length;
    return true;
}

void chat_room_broadcast(chat_room *room, int sender, const char *data,
                         size_t length)
{
    if (length == 0)
        return;
    for (struct client *c = room->clients; c != NULL; c = c->next) {
        if (c->fd != sender && !c->leaving && !enqueue(c, data, length))
            c->leaving = true;
    }
}

/* Sends as much as the socket accepts now. The rest stays queued. */
static void send_queued(struct client *client)
{
    while (client->first != NULL) {
        struct message *message = client->first;
        ssize_t sent = send(client->fd, message->data + message->sent,
                            message->length - message->sent, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                client->leaving = true;
            return;
        }
        message->sent += (size_t)sent;
        if (message->sent < message->length)
            return;

        client->first = message->next;
        if (client->first == NULL)
            client->last = NULL;
        client->queued_bytes -= sizeof *message + message->length;
        free(message);
    }
}

static void receive_message(chat_room *room, struct client *client)
{
    char buffer[READ_BUFFER];
    ssize_t received = recv(client->fd, buffer, sizeof buffer, 0);

    if (received > 0)
        chat_room_broadcast(room, client->fd, buffer, (size_t)received);
    else if (received == 0 ||
             (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
        client->leaving = true;
}

static void accept_client(chat_room *room, int listener)
{
    int fd = accept(listener, NULL, NULL);

    if (fd < 0) {
        /* The listener would stay readable, so stop watching it until a
         * client leaves and frees a descriptor. */
        if ((errno == EMFILE || errno == ENFILE) && room->size > 0)
            room->accepting = false;
        return;
    }
    if (!chat_room_add(room, fd)) {
        close(fd);
        return;
    }
    fprintf(stderr, "client %d joined, %zu online\n", fd, room->size);
}

static void remove_leaving(chat_room *room)
{
    struct client **link = &room->clients;

    while (*link != NULL) {
        struct client *client = *link;
        if (!client->leaving) {
            link = &client->next;
            continue;
        }
        *link = client->next;
        room->size--;
        room->accepting = true;
        fprintf(stderr, "client %d left, %zu online\n", client->fd, room->size);
        free_client(client);
    }
}

static void watch(int fd, fd_set *set, int *highest)
{
    if (fd < 0)
        return;
    FD_SET(fd, set);
    if (fd > *highest)
        *highest = fd;
}

bool chat_room_step(chat_room *room, int listener, int stop_fd)
{
    fd_set readable, writable;
    int highest = -1;

    FD_ZERO(&readable);
    FD_ZERO(&writable);
    if (!room->accepting)
        listener = -1;
    watch(listener, &readable, &highest);
    watch(stop_fd, &readable, &highest);
    for (const struct client *c = room->clients; c != NULL; c = c->next) {
        watch(c->fd, &readable, &highest);
        /* Sockets are nearly always writable. Watching them without data to
         * send would turn this into a busy loop. */
        if (c->first != NULL)
            watch(c->fd, &writable, &highest);
    }

    if (select(highest + 1, &readable, &writable, NULL, NULL) < 0) {
        if (errno == EINTR)
            return true;
        perror("select");
        return false;
    }
    if (stop_fd >= 0 && FD_ISSET(stop_fd, &readable))
        return false;

    for (struct client *c = room->clients; c != NULL; c = c->next) {
        if (FD_ISSET(c->fd, &writable))
            send_queued(c);
        if (!c->leaving && FD_ISSET(c->fd, &readable))
            receive_message(room, c);
    }
    remove_leaving(room);
    if (listener >= 0 && FD_ISSET(listener, &readable))
        accept_client(room, listener);
    return true;
}

int chat_run(const char *address, uint16_t port, int stop_fd)
{
    uint16_t bound_port;
    int listener = net_listen(address, port, &bound_port);

    if (listener < 0) {
        fprintf(stderr, "chat-server: cannot listen on %s:%u: %s\n", address,
                (unsigned)port, strerror(errno));
        return -1;
    }
    chat_room *room = chat_room_create();
    if (room == NULL) {
        fputs("chat-server: out of memory\n", stderr);
        close(listener);
        return -1;
    }

    printf("chat-server listening on %s:%u\n", address, (unsigned)bound_port);
    fflush(stdout);
    while (chat_room_step(room, listener, stop_fd)) {
    }

    chat_room_destroy(room);
    close(listener);
    return 0;
}
