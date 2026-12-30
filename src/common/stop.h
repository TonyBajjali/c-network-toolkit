/* Turns SIGINT and SIGTERM into a readable file descriptor. */
#ifndef STOP_H
#define STOP_H

/* Installs the handlers once. The returned descriptor becomes readable when
 * a stop signal arrives, so it can be watched by poll() or select() together
 * with sockets. The same signal a second time ends the program immediately.
 * Returns -1 on failure. */
int stop_on_signals(void);

#endif
