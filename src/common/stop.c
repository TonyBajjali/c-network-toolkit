#include "stop.h"

#include "net.h"

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <unistd.h>

static int stop_pipe[2];

static void request_stop(int signal_number)
{
    int saved = errno;
    char byte = 0;

    (void)signal_number;
    /* write() is async-signal-safe. A full pipe already means "stop". */
    if (write(stop_pipe[1], &byte, 1) < 0) {
        /* Nothing useful can be done inside a signal handler. */
    }
    errno = saved;
}

int stop_on_signals(void)
{
    struct sigaction action = {0};

    if (pipe(stop_pipe) != 0)
        return -1;
    if (!net_set_nonblocking(stop_pipe[1], true))
        return -1;

    action.sa_handler = request_stop;
    /* A second signal gets the default action and ends the program at once. */
    action.sa_flags = (int)SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 ||
        sigaction(SIGTERM, &action, NULL) != 0)
        return -1;
    return stop_pipe[0];
}
