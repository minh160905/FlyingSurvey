#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../common/frame.h"

/* One heartbeat is outstanding at a time. Both messages are fixed-size frames. */
static int heartbeat_loop(int fd)
{
    uint8_t ping[FRAME_HEADER_SIZE + 4], pong[sizeof(ping)];
    frame_encode(ping, sizeof(ping), (const uint8_t *)"PING", 4);
    frame_encode(pong, sizeof(pong), (const uint8_t *)"PONG", 4);
    for (;;) {
        size_t sent = 0;
        while (sent < sizeof(ping)) {
            ssize_t n = send(fd, ping + sent, sizeof(ping) - sent, MSG_NOSIGNAL);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                perror("simulator: send PING");
                return EXIT_FAILURE;
            }
            sent += (size_t)n;
        }
        uint8_t reply[sizeof(pong)];
        size_t received = 0;
        while (received < sizeof(reply)) {
            ssize_t n = recv(fd, reply + received, sizeof(reply) - received, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                if (n < 0) perror("simulator: recv PONG");
                else fprintf(stderr, "simulator: server disconnected\n");
                return EXIT_FAILURE;
            }
            received += (size_t)n;
        }
        if (memcmp(reply, pong, sizeof(pong)) != 0) {
            fprintf(stderr, "simulator: expected framed PONG\n");
            return EXIT_FAILURE;
        }
        puts("PONG");
        fflush(stdout);
        sleep(1);
    }
}

int main(int argc, char *argv[])
{
    const struct option options[] = {
        {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},
        {0, 0, NULL, 0},
    };
    const char *host = "127.0.0.1";
    const char *port_text = NULL;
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
            return EXIT_FAILURE;
        }
    }

    if (port_text == NULL || optind != argc) {
        fprintf(stderr, "Usage: %s [--host IPv4] --port PORT\n", argv[0]);
        return EXIT_FAILURE;
    }

    errno = 0;
    char *port_end;
    long port = strtol(port_text, &port_end, 10);
    if (errno == ERANGE || port_text[0] < '0' || port_text[0] > '9' ||
        *port_end != '\0' || port < 1 || port > UINT16_MAX) {
        fprintf(stderr, "simulator: invalid port '%s' (expected 1-65535)\n", port_text);
        return EXIT_FAILURE;
    }

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
    };
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "simulator: invalid IPv4 address '%s'\n", host);
        return EXIT_FAILURE;
    }

    int connection = socket(AF_INET, SOCK_STREAM, 0);
    if (connection == -1) {
        perror("simulator: socket");
        return EXIT_FAILURE;
    }

    if (connect(connection, (const struct sockaddr *)&address, sizeof(address)) == -1) {
        fprintf(stderr, "simulator: connect %s:%ld: %s\n", host, port, strerror(errno));
        close(connection);
        return EXIT_FAILURE;
    }

    printf("Connected to %s:%ld\n", host, port);
    fflush(stdout);

    int status = heartbeat_loop(connection);
    close(connection);
    return status;
}
