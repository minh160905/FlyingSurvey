#ifndef FLYING_SURVEY_ROUTER_H
#define FLYING_SURVEY_ROUTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

enum {
    ROUTER_MAX_PENDING = 128,
    ROUTER_DEFAULT_CMD_TIMEOUT_MS = 3000,
    REPORT_HISTORY_CAPACITY = 256
};

struct pending_command {
    bool active;
    uint32_t forward_id;
    int client_fd;
    uint32_t client_request_id;
    int device_fd;
    char device_id[PROTO_DEVICE_ID_MAX];
    char opcode[PROTO_OPCODE_SIZE];
    bool power_on;
    double speed_m_s;
    double altitude_m;
    int64_t deadline_ms;
};

struct command_router {
    struct pending_command items[ROUTER_MAX_PENDING];
    uint32_t next_forward_id;
    int64_t timeout_ms;
};

struct report_history {
    struct proto_telemetry items[REPORT_HISTORY_CAPACITY];
    size_t head;
    size_t count;
};

void command_router_init(struct command_router *router, int64_t timeout_ms);

/* Registers an in-flight command forwarded from client_fd to device_fd.
 * Returns a non-zero forward_id on success, or 0 if full/invalid. */
uint32_t command_router_track(struct command_router *router,
                              int client_fd, uint32_t client_request_id,
                              int device_fd, const char *device_id,
                              const char opcode[PROTO_OPCODE_SIZE],
                              int64_t now_ms);

/* Resolves and removes a pending command when the device replies with forward_id. */
bool command_router_resolve(struct command_router *router,
                            int device_fd, uint32_t forward_id,
                            struct pending_command *out);

/* Collects and removes all commands whose deadline_ms <= now_ms (PROTO_ERR_TIMEOUT). */
size_t command_router_expire(struct command_router *router, int64_t now_ms,
                             struct pending_command *out, size_t max_out);

/* Collects and removes all commands awaiting a disconnected device_fd (PROTO_ERR_OFFLINE). */
size_t command_router_fail_device(struct command_router *router, int device_fd,
                                  struct pending_command *out, size_t max_out);

/* Drops pending commands originated by a disconnected client_fd. */
size_t command_router_drop_client(struct command_router *router, int client_fd);

size_t command_router_pending_count(const struct command_router *router);

/* Bounded ring buffer for storing periodic telemetry reports per server. */
void report_history_init(struct report_history *history);

bool report_history_append(struct report_history *history,
                           const struct proto_telemetry *report);

bool report_history_latest(const struct report_history *history,
                           const char *device_id,
                           struct proto_telemetry *out);

/* Copies up to max_out most recent reports for device_id (newest first). */
size_t report_history_query(const struct report_history *history,
                            const char *device_id,
                            struct proto_telemetry *out, size_t max_out);

#endif
