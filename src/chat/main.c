#include "chat.h"
#include "net.h"
#include "stop.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void print_usage(FILE *output)
{
    fputs("Usage: chat-server [options]\n"
          "  -b ADDRESS  address to listen on (default 127.0.0.1)\n"
          "  -p PORT     port, 0 to choose a free one (default 9000)\n"
          "  -h          show this help\n",
          output);
}

int main(int argc, char *argv[])
{
    const char *address = "127.0.0.1";
    unsigned long port = 9000;
    int option;

    while ((option = getopt(argc, argv, "b:p:h")) != -1) {
        switch (option) {
        case 'b':
            address = optarg;
            break;
        case 'p':
            if (!net_parse_number(optarg, 0, UINT16_MAX, &port)) {
                fprintf(stderr, "chat-server: invalid port: %s\n", optarg);
                return 2;
            }
            break;
        case 'h':
            print_usage(stdout);
            return EXIT_SUCCESS;
        default:
            print_usage(stderr);
            return 2;
        }
    }
    if (optind != argc) {
        print_usage(stderr);
        return 2;
    }

    int stop_fd = stop_on_signals();
    if (stop_fd < 0) {
        perror("chat-server: signals");
        return EXIT_FAILURE;
    }
    return chat_run(address, (uint16_t)port, stop_fd) == 0 ? EXIT_SUCCESS
                                                           : EXIT_FAILURE;
}
