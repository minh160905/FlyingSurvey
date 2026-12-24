#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cli.h"
#include "client_app.h"

int main(int argc, char *argv[])
{
    signal(SIGPIPE, SIG_IGN);

    const struct option options[] = {
        {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},
        {0, 0, NULL, 0},
    };
    const char *host = "127.0.0.1";
    const char *port_text = "9000";
    int option;

    while ((option = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (option) {
        case 'H':
            host = optarg;
            break;
        case 'p':
            port_text = optarg;
            break;
        default:
            fprintf(stderr, "Usage: %s [--host IPv4] [--port PORT]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (optind != argc) {
        fprintf(stderr, "Usage: %s [--host IPv4] [--port PORT]\n", argv[0]);
        return EXIT_FAILURE;
    }

    errno = 0;
    char *end = NULL;
    long port = strtol(port_text, &end, 10);
    if (errno == ERANGE || port_text[0] < '0' || port_text[0] > '9' ||
        *end != '\0' || port < 1 || port > UINT16_MAX) {
        fprintf(stderr, "client: invalid port '%s' (expected 1-65535)\n", port_text);
        return EXIT_FAILURE;
    }

    struct client_app app;
    client_app_init(&app, host, (uint16_t)port, 3000);
    int rc = client_cli_run(&app, stdin, stdout);
    client_app_close(&app);
    return rc == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
