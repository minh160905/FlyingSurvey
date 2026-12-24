#ifndef FLYING_SURVEY_CLIENT_TRANSPORT_H
#define FLYING_SURVEY_CLIENT_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/frame.h"
#include "../common/protocol.h"

enum client_transport_err {
    CLIENT_TR_OK = 0,
    CLIENT_TR_ERR_INVALID,
    CLIENT_TR_ERR_CONNECT,
    CLIENT_TR_ERR_DISCONNECTED,
    CLIENT_TR_ERR_TIMEOUT,
    CLIENT_TR_ERR_PROTOCOL
};

typedef void (*client_telemetry_callback)(const struct proto_telemetry *report, void *ctx);

struct client_reply {
    enum client_transport_err err;
    char opcode[PROTO_OPCODE_SIZE];
    uint32_t request_id;
    uint8_t body[FRAME_MAX_PAYLOAD];
    size_t body_len;
};

struct client_transport {
    char host[128];
    uint16_t port;
    int timeout_ms;
    int fd;
    uint32_t next_request_id;
    struct frame_reader reader;
    client_telemetry_callback on_telemetry;
    void *on_telemetry_ctx;
};

void client_transport_init(struct client_transport *tr,
                           const char *host, uint16_t port, int timeout_ms);

void client_transport_set_telemetry_cb(struct client_transport *tr,
                                       client_telemetry_callback cb, void *ctx);

enum client_transport_err client_transport_connect(struct client_transport *tr);

void client_transport_disconnect(struct client_transport *tr);

bool client_transport_is_connected(const struct client_transport *tr);

int client_transport_fd(const struct client_transport *tr);

/* Polls for unsolicited frames (e.g. TELE) or server disconnect up to timeout_ms. */
enum client_transport_err client_transport_poll_unsolicited(struct client_transport *tr,
                                                            int timeout_ms);

/* Sends a framed request and waits for the matching request_id reply within timeout_ms. */
enum client_transport_err client_transport_request(struct client_transport *tr,
                                                   const char opcode[PROTO_OPCODE_SIZE],
                                                   const uint8_t *body, size_t body_len,
                                                   struct client_reply *reply);

const char *client_transport_error_vi(enum client_transport_err err);

#endif
