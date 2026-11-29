#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../common/frame.h"

enum { READ_BATCH = 4096 };

static volatile sig_atomic_t stop_requested;

static void request_stop(int signum)
{
    (void)signum;
    stop_requested = 1;
}

struct peer {
    struct frame_reader reader;
    /* One PONG per PING, plus room for a PING begun in the previous read. */
    uint8_t outgoing[READ_BATCH + FRAME_HEADER_SIZE + 8];
    size_t sent;
    size_t queued;
};

static void received_frame(const uint8_t *payload, size_t length, void *context)
{
    struct peer *peer = context;
    if ((length == 4 || length == 8) && memcmp(payload, "PING", 4) == 0) {
        uint8_t reply[8] = {'P', 'O', 'N', 'G'};
        if (length == 8) memcpy(reply + 4, payload + 4, 4);
        peer->queued += frame_encode(peer->outgoing + peer->queued,
                                     sizeof(peer->outgoing) - peer->queued,
                                     reply, length);
    }
}

static bool retry_io(void)
{
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

static bool service_peer(struct pollfd *socket, struct peer *peer)
{
    if (socket->revents & (POLLERR | POLLNVAL)) return false;

    if (peer->sent < peer->queued) {
        ssize_t n = send(socket->fd, peer->outgoing + peer->sent,
                         peer->queued - peer->sent, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (n < 0) return retry_io();
        if (n == 0) return false;
        peer->sent += (size_t)n;
        if (peer->sent == peer->queued) {
            peer->sent = peer->queued = 0;
            socket->events = POLLIN;
        }
        return true;
    }

    uint8_t chunk[READ_BATCH];
    ssize_t n = recv(socket->fd, chunk, sizeof(chunk), MSG_DONTWAIT);
    if (n < 0) return retry_io();
    if (n == 0) {
        if (peer->reader.used) fprintf(stderr, "server: incomplete frame on fd %d\n", socket->fd);
        return false;
    }
    if (frame_feed(&peer->reader, chunk, (size_t)n, received_frame, peer) < 0) {
        fprintf(stderr, "server: invalid frame length on fd %d\n", socket->fd);
        return false;
    }
    /* Drain this batch before reading more from this socket. */
    if (peer->queued) socket->events = POLLOUT;
    return true;
}

static int serve(int listener)
{
    enum { MAX_CLIENTS = 64 };
    struct pollfd sockets[MAX_CLIENTS + 1];
    struct peer *peers = calloc(MAX_CLIENTS, sizeof(*peers));
    if (!peers) {
        perror("server: frame buffers");
        return EXIT_FAILURE;
    }
    sockets[0] = (struct pollfd){.fd = listener, .events = POLLIN};
    for (int i = 1; i <= MAX_CLIENTS; ++i) {
        sockets[i] = (struct pollfd){.fd = -1, .events = POLLIN};
    }

    while (!stop_requested) {
        /* Bound shutdown latency if SIGTERM arrives just before poll(). */
        if (poll(sockets, MAX_CLIENTS + 1, 500) < 0) {
            if (errno == EINTR) continue;
            perror("server: poll");
            break;
        }
        if (sockets[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "server: listener unavailable\n");
            break;
        }
        if (sockets[0].revents & POLLIN) {
            int fd = accept(listener, NULL, NULL);
            if (fd >= 0) {
                int slot = 1;
                while (slot <= MAX_CLIENTS && sockets[slot].fd >= 0) ++slot;
                if (slot <= MAX_CLIENTS) {
                    sockets[slot] = (struct pollfd){.fd = fd, .events = POLLIN};
                } else {
                    close(fd);
                }
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR &&
                       errno != ECONNABORTED) {
                perror("server: accept");
                break;
            }
        }

        for (int i = 1; i <= MAX_CLIENTS; ++i) {
            if (!sockets[i].revents) continue;
            if (service_peer(&sockets[i], &peers[i - 1])) continue;
            close(sockets[i].fd);
            sockets[i] = (struct pollfd){.fd = -1, .events = POLLIN};
            peers[i - 1] = (struct peer){0};
        }
    }
    for (int i = 1; i <= MAX_CLIENTS; ++i) {
        if (sockets[i].fd >= 0) close(sockets[i].fd);
    }
    free(peers);
    return stop_requested ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char *argv[])
{
    struct sigaction action = {.sa_handler = request_stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) < 0) {
        perror("server: sigaction");
        return EXIT_FAILURE;
    }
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

    char *port_end;
    long port = strtol(port_text, &port_end, 10);
    if (port_text[0] < '0' || port_text[0] > '9' || *port_end != '\0' ||
        port < 1 || port > UINT16_MAX) {
        fprintf(stderr, "server: invalid port '%s' (expected 1-65535)\n", port_text);
        return EXIT_FAILURE;
    }

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
    };
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        fprintf(stderr, "server: invalid IPv4 address '%s'\n", host);
        return EXIT_FAILURE;
    }

    int listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (listener == -1) {
        perror("server: socket");
        return EXIT_FAILURE;
    }

    if (bind(listener, (const struct sockaddr *)&address, sizeof(address)) == -1) {
        fprintf(stderr, "server: bind %s:%ld: %s\n", host, port, strerror(errno));
        close(listener);
        return EXIT_FAILURE;
    }

    if (listen(listener, SOMAXCONN) == -1) {
        fprintf(stderr, "server: listen %s:%ld: %s\n", host, port, strerror(errno));
        close(listener);
        return EXIT_FAILURE;
    }

    printf("Listening on %s:%ld\n", host, port);
    fflush(stdout);

    int status = serve(listener);
    close(listener);
    return status;
}
