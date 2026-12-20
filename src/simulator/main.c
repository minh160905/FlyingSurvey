#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "agent.h"

static bool send_frame(int fd, const uint8_t *frame, size_t length)
{
    while (length > 0) {
        ssize_t sent = send(fd, frame, length, MSG_NOSIGNAL);
        if (sent < 0 && errno == EINTR) continue;
        if (sent <= 0) return false;
        frame += sent;
        length -= (size_t)sent;
    }
    return true;
}

struct simulator {
    struct sim_agent agent;
    int fd;
    bool send_failed;
};

static void receive_payload(const uint8_t *payload, size_t length, void *context)
{
    struct simulator *sim = context;
    if (sim->send_failed) return;
    if (length == PROTO_OPCODE_SIZE && memcmp(payload, PROTO_OP_PONG, length) == 0) {
        puts("PONG");
        fflush(stdout);
        return;
    }
    uint8_t reply[128];
    size_t bytes = sim_agent_handle_payload(&sim->agent, payload, length, reply, sizeof(reply));
    sim->send_failed = !send_frame(sim->fd, reply, bytes);
}

static int run_simulator(int fd, const char *device_id)
{
    struct simulator sim = {.fd = fd};
    sim_agent_init(&sim.agent, device_id, 2.0);
    sim_drone_set_route(&sim.agent.drone, NULL, 0);
    struct frame_reader reader = {0};
    struct pollfd socket = {.fd = fd, .events = POLLIN};
    struct timespec previous;
    if (clock_gettime(CLOCK_MONOTONIC, &previous) != 0) return EXIT_FAILURE;
    double heartbeat = 1.0;
    uint8_t ping[FRAME_HEADER_SIZE + PROTO_OPCODE_SIZE];
    frame_encode(ping, sizeof(ping), (const uint8_t *)PROTO_OP_PING, PROTO_OPCODE_SIZE);
    for (;;) {
        if (heartbeat >= 1.0) {
            if (!send_frame(fd, ping, sizeof(ping))) break;
            heartbeat = 0.0;
        }
        int ready = poll(&socket, 1, 100);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (socket.revents & (POLLERR | POLLNVAL))) break;
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) break;
        double elapsed = difftime(now.tv_sec, previous.tv_sec) +
                         (now.tv_nsec - previous.tv_nsec) / 1e9;
        previous = now;
        heartbeat += elapsed;
        uint8_t report[FRAME_HEADER_SIZE + PROTO_HEADER_SIZE + PROTO_TELEMETRY_BODY_SIZE];
        size_t bytes = sim_agent_tick(&sim.agent, elapsed, (int64_t)time(NULL), report, sizeof(report));
        if (!send_frame(fd, report, bytes)) break;
        if (socket.revents & (POLLIN | POLLHUP)) {
            uint8_t chunk[4096];
            ssize_t got = recv(fd, chunk, sizeof(chunk), 0);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0 || frame_feed(&reader, chunk, (size_t)got, receive_payload, &sim) < 0 ||
                sim.send_failed) break;
        }
    }
    fprintf(stderr, "simulator: connection closed or socket I/O failed\n");
    return EXIT_FAILURE;
}

int main(int argc, char *argv[])
{
    const struct option options[] = {
        {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},
        {"device-id", required_argument, NULL, 'd'},
        {0, 0, NULL, 0},
    };
    const char *host = "127.0.0.1";
    const char *port_text = NULL;
    const char *device_id = "SIM-01";
    int option;

    while ((option = getopt_long(argc, argv, "", options, NULL)) != -1) {
        switch (option) {
        case 'H':
            host = optarg;
            break;
        case 'p':
            port_text = optarg;
            break;
        case 'd':
            device_id = optarg;
            break;
        default:
            return EXIT_FAILURE;
        }
    }

    if (port_text == NULL || optind != argc) {
        fprintf(stderr, "Usage: %s [--host IPv4] --port PORT [--device-id ID]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (device_id[0] == '\0' || strlen(device_id) >= PROTO_DEVICE_ID_MAX ||
        device_id[strspn(device_id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")] != '\0') {
        fprintf(stderr, "simulator: invalid device ID\n");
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

    struct timeval send_timeout = {.tv_sec = 3};
    if (setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout)) != 0) {
        perror("simulator: set send timeout");
        close(connection);
        return EXIT_FAILURE;
    }
    int status = run_simulator(connection, device_id);
    close(connection);
    return status;
}
