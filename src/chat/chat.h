/* A chat server that serves every client from one thread with select(). */
#ifndef CHAT_H
#define CHAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A client whose waiting messages need more memory than this is disconnected. */
#define CHAT_MAX_QUEUED ((size_t)4 * 1024 * 1024)

typedef struct chat_room chat_room;

chat_room *chat_room_create(void);
/* Closes every client socket. */
void chat_room_destroy(chat_room *room);

/* The room takes over the socket. Returns false, leaving the socket open,
 * when select() cannot watch it or memory ran out. */
bool chat_room_add(chat_room *room, int fd);
size_t chat_room_size(const chat_room *room);

/* Queues data for every client except the sender. */
void chat_room_broadcast(chat_room *room, int sender, const char *data,
                         size_t length);

/* Waits until something can be done and does it. listener and stop_fd are
 * watched too; either may be -1. Returns false when the server should stop. */
bool chat_room_step(chat_room *room, int listener, int stop_fd);

/* Listens and runs until stop_fd becomes readable. Returns 0 or -1. */
int chat_run(const char *address, uint16_t port, int stop_fd);

#endif
