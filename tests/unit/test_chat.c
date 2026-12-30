#include "check.h"
#include "chat.h"

#include <stdlib.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define PEOPLE 3

struct table {
    chat_room *room;
    int inside[PEOPLE]; /* owned by the room */
    int outside[PEOPLE];
};

static void table_open(struct table *table)
{
    struct timeval limit = {.tv_sec = 5};

    table->room = chat_room_create();
    for (int i = 0; i < PEOPLE; i++) {
        int pair[2];
        CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        setsockopt(pair[1], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
        CHECK(chat_room_add(table->room, pair[0]));
        table->inside[i] = pair[0];
        table->outside[i] = pair[1];
    }
}

static void table_close(struct table *table)
{
    chat_room_destroy(table->room);
    for (int i = 0; i < PEOPLE; i++)
        close(table->outside[i]);
}

static bool is_silent(int fd)
{
    char byte;
    return recv(fd, &byte, 1, MSG_DONTWAIT) < 0;
}

static void test_sender_gets_no_copy(void)
{
    struct table table;
    char text[16];

    table_open(&table);
    CHECK(send(table.outside[0], "Hello", 5, 0) == 5);
    chat_room_step(table.room, -1, -1); /* receives */
    chat_room_step(table.room, -1, -1); /* sends */
    CHECK(recv(table.outside[1], text, sizeof text, 0) == 5 &&
          memcmp(text, "Hello", 5) == 0);
    CHECK(recv(table.outside[2], text, sizeof text, 0) == 5);
    CHECK(is_silent(table.outside[0]));
    table_close(&table);
}

/* Far more data than one socket buffer holds, so send() is partial. */
static void test_large_message_arrives_whole(void)
{
    size_t length = 2 * 1024 * 1024, received = 0;
    char *data = malloc(length), *copy = malloc(length);
    struct table table;

    for (size_t i = 0; i < length; i++)
        data[i] = (char)(i * 31 >> 3);
    table_open(&table);
    chat_room_broadcast(table.room, table.inside[0], data, length);
    /* Person 2 leaves, so that every step has room to write to person 1. */
    close(table.outside[2]);
    table.outside[2] = -1;
    while (received < length) {
        chat_room_step(table.room, -1, -1);
        ssize_t count;
        while (received < length &&
               (count = recv(table.outside[1], copy + received,
                             length - received, MSG_DONTWAIT)) > 0)
            received += (size_t)count;
    }
    CHECK(memcmp(data, copy, length) == 0);
    CHECK(chat_room_size(table.room) == 2);
    table_close(&table);
    free(copy);
    free(data);
}

static void test_overloaded_client_is_removed(void)
{
    static char block[65536];
    struct table table;

    table_open(&table);
    /* Nobody reads. The two receivers reach the limit, the sender stays. */
    for (size_t sent = 0; sent <= CHAT_MAX_QUEUED; sent += sizeof block)
        chat_room_broadcast(table.room, table.inside[0], block, sizeof block);
    CHECK(send(table.outside[0], "x", 1, 0) == 1);
    chat_room_step(table.room, -1, -1);
    CHECK(chat_room_size(table.room) == 1);
    table_close(&table);
}

/* Each queued message also needs memory for its bookkeeping, which counts
 * towards the limit. Otherwise one-byte messages could use far more memory. */
static void test_tiny_messages_count_fully(void)
{
    struct table table;

    table_open(&table);
    for (size_t i = 0; i < CHAT_MAX_QUEUED / 16 + 1; i++)
        chat_room_broadcast(table.room, table.inside[0], "x", 1);
    CHECK(send(table.outside[0], "x", 1, 0) == 1);
    chat_room_step(table.room, -1, -1);
    CHECK(chat_room_size(table.room) == 1);
    table_close(&table);
}

static void test_leaving_and_stopping(void)
{
    struct table table;
    int stop[2];

    table_open(&table);
    CHECK(pipe(stop) == 0);
    shutdown(table.outside[1], SHUT_RDWR);
    CHECK(chat_room_step(table.room, -1, stop[0]));
    CHECK(chat_room_size(table.room) == 2);
    CHECK(write(stop[1], "x", 1) == 1);
    CHECK(!chat_room_step(table.room, -1, stop[0]));
    CHECK(!chat_room_add(table.room, FD_SETSIZE));
    table_close(&table);
    close(stop[0]);
    close(stop[1]);
}

int main(void)
{
    test_sender_gets_no_copy();
    test_large_message_arrives_whole();
    test_overloaded_client_is_removed();
    test_tiny_messages_count_fully();
    test_leaving_and_stopping();
    return check_report("chat room");
}
