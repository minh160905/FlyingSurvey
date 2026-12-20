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
#include <time.h>
#include <unistd.h>
#include "../common/frame.h"
#include "account_tcp.h"
#include "survey_tcp.h"

enum {
    READ_BATCH = 4096,
    RESPONSE_PREFIX_SIZE = PROTO_HEADER_SIZE + 4,
    MAX_CLIENTS = SESSION_MAX_ACTIVE,
    MAX_OUTGOING = 8 * 1024 * 1024,
    DEVICE_COMMAND_TIMEOUT_MS = 2500,
    POLL_INTERVAL_MS = 200
};

static volatile sig_atomic_t stop_requested;

static void request_stop(int signum)
{
    (void)signum;
    stop_requested = 1;
}

struct peer {
    struct frame_reader reader;
    uint8_t *outgoing;
    size_t capacity;
    size_t sent;
    size_t queued;
    bool queue_full;
};

struct server {
    struct account_tcp *accounts;
    struct survey_tcp survey;
    struct pollfd sockets[MAX_CLIENTS + 1];
    struct peer *peers;
};

struct received_context {
    struct server *server;
    struct peer *peer;
    int fd;
};

static bool queue_reply(struct peer *peer, const uint8_t *reply, size_t length)
{
    if (length == 0 || length > FRAME_MAX_PAYLOAD) return false;
    size_t required = peer->queued + FRAME_HEADER_SIZE + length;
    if (peer->sent && required > peer->capacity) {
        memmove(peer->outgoing, peer->outgoing + peer->sent, peer->queued - peer->sent);
        peer->queued -= peer->sent;
        required -= peer->sent;
        peer->sent = 0;
    }
    if (required > MAX_OUTGOING) return false;
    if (required > peer->capacity) {
        size_t capacity = peer->capacity ? 2 * peer->capacity : READ_BATCH;
        if (capacity < required) capacity = required;
        if (capacity > MAX_OUTGOING) capacity = MAX_OUTGOING;
        uint8_t *buffer = realloc(peer->outgoing, capacity);
        if (!buffer) return false;
        peer->outgoing = buffer;
        peer->capacity = capacity;
    }
    peer->queued += frame_encode(peer->outgoing + peer->queued,
                                 peer->capacity - peer->queued, reply, length);
    return true;
}

static bool queue_to_fd(struct server *server, int fd, const uint8_t *payload, size_t length)
{
    if (fd < 0) return false;
    for (int i = 1; i <= MAX_CLIENTS; ++i) {
        if (server->sockets[i].fd != fd) continue;
        struct peer *peer = &server->peers[i - 1];
        if (peer->queue_full) return false;
        peer->queue_full = !queue_reply(peer, payload, length);
        server->sockets[i].events = POLLOUT;
        return !peer->queue_full;
    }
    return false;
}

static void complete_command(struct server *server, const struct pending_command *command,
                             enum proto_status status, const char *detail)
{
    uint8_t reply[RESPONSE_PREFIX_SIZE + 128];
    size_t length = proto_encode_response(reply, sizeof(reply), command->client_request_id,
                                          status, detail);
    queue_to_fd(server, command->client_fd, reply, length);
}

static void handle_device_ack(struct server *server, int fd, uint32_t forward_id,
                              const uint8_t *body, size_t body_len)
{
    char detail[128];
    enum proto_status status;
    if (proto_decode_response(body, body_len, &status, detail, sizeof(detail)) != 0) return;
    struct pending_command command;
    if (!command_router_resolve(&server->survey.router, fd, forward_id, &command)) return;
    if (status == PROTO_OK) {
        const struct device_record *device = device_find_by_fd(&server->survey.devices, fd);
        if (!device || strcmp(device->id, command.device_id) != 0) {
            status = PROTO_ERR_OFFLINE;
            detail[0] = '\0';
        } else if (memcmp(command.opcode, PROTO_OP_DEV_POWER, PROTO_OPCODE_SIZE) == 0) {
            device_set_power(&server->survey.devices, device->owner_id, device->id, command.power_on);
        } else {
            device_set_controls(&server->survey.devices, device->owner_id, device->id,
                                command.speed_m_s, command.altitude_m);
        }
    }
    complete_command(server, &command, status, detail);
}

static void received_frame(const uint8_t *payload, size_t length, void *context)
{
    struct received_context *received = context;
    struct server *server = received->server;
    struct peer *peer = received->peer;
    if (peer->queue_full) return;

    struct survey_dispatch_result result = {.status = PROTO_ERR_INTERNAL};
    uint8_t reply[RESPONSE_PREFIX_SIZE + sizeof(result.detail)];
    size_t reply_len;
    if ((length == PROTO_OPCODE_SIZE || length == PROTO_HEADER_SIZE) &&
        memcmp(payload, PROTO_OP_PING, PROTO_OPCODE_SIZE) == 0) {
        memcpy(reply, PROTO_OP_PONG, PROTO_OPCODE_SIZE);
        memcpy(reply + PROTO_OPCODE_SIZE, payload + PROTO_OPCODE_SIZE,
               length - PROTO_OPCODE_SIZE);
        reply_len = length;
    } else {
        struct proto_header header;
        const uint8_t *body;
        size_t body_len;
        if (proto_decode_message(payload, length, &header, &body, &body_len) != 0) return;
        if (memcmp(header.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0) {
            handle_device_ack(server, received->fd, header.request_id, body, body_len);
            return;
        }
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
            bool telemetry = memcmp(header.opcode, PROTO_OP_TELEMETRY, PROTO_OPCODE_SIZE) == 0;
            bool device_peer = device_find_by_fd(&server->survey.devices, received->fd) != NULL;
            if (device_peer && !telemetry) {
                result.status = PROTO_ERR_FORBIDDEN;
            } else if (survey_tcp_is_survey_opcode(header.opcode)) {
                int64_t now_ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
                result = survey_tcp_dispatch(&server->survey, received->fd, now_ms,
                                             &header, body, body_len);
                if (result.disconnect_device) {
                    for (int i = 1; i <= MAX_CLIENTS; ++i) {
                        if (server->sockets[i].fd == result.forward_fd) {
                            server->peers[i - 1].queue_full = true;
                            break;
                        }
                    }
                }
                if (result.sync_route) {
                    uint8_t route[PROTO_HEADER_SIZE + PROTO_DEVICE_ID_MAX + 8 * SCHEDULE_MAX_WAYPOINTS];
                    size_t route_len = survey_tcp_encode_route(&server->survey, result.forward_fd,
                                                               route, sizeof(route));
                    queue_to_fd(server, result.forward_fd, route, route_len);
                }
                if (result.has_forward) {
                    uint8_t command[PROTO_HEADER_SIZE + PROTO_DEVICE_ID_MAX + 8];
                    size_t command_len = proto_encode_message(command, sizeof(command), header.opcode,
                                                              result.forward_id, body, body_len);
                    if (queue_to_fd(server, result.forward_fd, command, command_len)) return;
                    command_router_resolve(&server->survey.router, result.forward_fd,
                                           result.forward_id, NULL);
                    result.status = PROTO_ERR_OFFLINE;
                }
            } else {
                result.status = account_tcp_dispatch(server->accounts, received->fd, now.tv_sec,
                                                     &header, body, body_len);
            }
        }
        if (result.status == PROTO_OK && result.report_rows_len) {
            reply_len = proto_encode_message(reply, sizeof(reply), PROTO_OP_REPORT_ROWS,
                                             header.request_id, result.report_rows, result.report_rows_len);
        } else {
            reply_len = proto_encode_response(reply, sizeof(reply), header.request_id,
                                              result.status, result.detail);
        }
    }

    if (!peer->queue_full) peer->queue_full = !queue_reply(peer, reply, reply_len);
}

static bool retry_io(void)
{
    return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
}

static bool service_peer(struct server *server, int slot)
{
    struct pollfd *socket = &server->sockets[slot];
    struct peer *peer = &server->peers[slot - 1];
    if (peer->queue_full) return false;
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
    struct received_context received = {
        .server = server, .peer = peer, .fd = socket->fd
    };
    if (frame_feed(&peer->reader, chunk, (size_t)n, received_frame, &received) < 0) {
        fprintf(stderr, "server: invalid frame length on fd %d\n", socket->fd);
        return false;
    }
    /* Drain this batch before reading more from this socket. */
    if (peer->queued) socket->events = POLLOUT;
    return !peer->queue_full;
}

static int serve(int listener, struct account_tcp *accounts)
{
    struct server server = {.accounts = accounts};
    survey_tcp_init(&server.survey, &accounts->sessions, DEVICE_COMMAND_TIMEOUT_MS);
    server.survey.db = accounts->db;
    if (!survey_db_load_devices(accounts->db, &server.survey.devices)) {
        fprintf(stderr, "server: cannot load devices from database\n");
        return EXIT_FAILURE;
    }
    if (!survey_db_load_waypoints(accounts->db, &server.survey.schedules)) {
        fprintf(stderr, "server: cannot load flight schedules from database\n");
        return EXIT_FAILURE;
    }
    struct pollfd *sockets = server.sockets;
    struct peer *peers = calloc(MAX_CLIENTS, sizeof(*peers));
    if (!peers) {
        perror("server: frame buffers");
        return EXIT_FAILURE;
    }
    server.peers = peers;
    sockets[0] = (struct pollfd){.fd = listener, .events = POLLIN};
    for (int i = 1; i <= MAX_CLIENTS; ++i) {
        sockets[i] = (struct pollfd){.fd = -1, .events = POLLIN};
    }

    while (!stop_requested) {
        /* Bound shutdown latency if SIGTERM arrives just before poll(). */
        if (poll(sockets, MAX_CLIENTS + 1, POLL_INTERVAL_MS) < 0) {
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

        struct pending_command pending[ROUTER_MAX_PENDING];
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
            int64_t now_ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
            size_t count = command_router_expire(&server.survey.router, now_ms,
                                                 pending, ROUTER_MAX_PENDING);
            for (size_t n = 0; n < count; ++n) {
                complete_command(&server, &pending[n], PROTO_ERR_TIMEOUT, NULL);
            }
        }
        for (int i = 1; i <= MAX_CLIENTS; ++i) {
            if (sockets[i].fd < 0 || (!sockets[i].revents && !peers[i - 1].queue_full)) continue;
            if (service_peer(&server, i)) continue;
            session_revoke(&accounts->sessions, sockets[i].fd);
            size_t count = survey_tcp_on_disconnect(&server.survey, sockets[i].fd,
                                                   pending, ROUTER_MAX_PENDING);
            for (size_t n = 0; n < count; ++n) {
                complete_command(&server, &pending[n], PROTO_ERR_OFFLINE, NULL);
            }
            close(sockets[i].fd);
            sockets[i] = (struct pollfd){.fd = -1, .events = POLLIN};
            free(peers[i - 1].outgoing);
            peers[i - 1] = (struct peer){0};
        }
    }
    for (int i = 1; i <= MAX_CLIENTS; ++i) {
        if (sockets[i].fd >= 0) close(sockets[i].fd);
        free(peers[i - 1].outgoing);
    }
    free(peers);
    return stop_requested ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char *argv[])
{
    struct sigaction action = {.sa_handler = request_stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) < 0 || sigaction(SIGINT, &action, NULL) < 0) {
        perror("server: sigaction");
        return EXIT_FAILURE;
    }
    const struct option options[] = {
        {"host", required_argument, NULL, 'H'},
        {"port", required_argument, NULL, 'p'},
        {"db", required_argument, NULL, 'd'},
        {0, 0, NULL, 0},
    };
    const char *host = "127.0.0.1";
    const char *port_text = NULL;
    const char *db_path = "flying-survey.db";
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
            db_path = optarg;
            break;
        default:
            return EXIT_FAILURE;
        }
    }

    if (port_text == NULL || optind != argc) {
        fprintf(stderr, "Usage: %s [--host IPv4] --port PORT [--db PATH]\n", argv[0]);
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

    struct account_tcp accounts;
    if (account_tcp_open(&accounts, db_path) < 0) {
        close(listener);
        return EXIT_FAILURE;
    }

    printf("Listening on %s:%ld\n", host, port);
    fflush(stdout);

    int status = serve(listener, &accounts);
    close(listener);
    sqlite3_close(accounts.db);
    return status;
}
