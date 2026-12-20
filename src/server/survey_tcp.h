#ifndef FLYING_SURVEY_SURVEY_TCP_H
#define FLYING_SURVEY_SURVEY_TCP_H

#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"
#include "devices.h"
#include "router.h"
#include "schedule.h"
#include "session.h"
#include "survey_db.h"

struct survey_tcp {
    struct session_store *sessions;
    sqlite3 *db;
    struct device_registry devices;
    struct schedule_store schedules;
    struct command_router router;
    struct report_history history;
};

struct survey_dispatch_result {
    enum proto_status status;
    char detail[DEVICE_MAX_COUNT * (PROTO_DEVICE_ID_MAX + 3 * DEVICE_NAME_MAX + sizeof(":OFFLINE;"))];
    bool has_forward;
    bool sync_route;
    bool disconnect_device;
    int forward_fd;
    uint32_t forward_id;
    size_t report_rows_len;
    uint8_t report_rows[PROTO_REPORT_CURSOR_SIZE + PROTO_REPORT_PAGE_SIZE * PROTO_TELEMETRY_BODY_SIZE];
};

bool survey_tcp_is_device_crud_opcode(const char opcode[PROTO_OPCODE_SIZE]);

size_t survey_tcp_encode_route(const struct survey_tcp *service, int device_fd,
                               uint8_t *out, size_t capacity);

/* Initializes device, schedule, router, and report stores bound to sessions. */
void survey_tcp_init(struct survey_tcp *service, struct session_store *sessions,
                     int64_t cmd_timeout_ms);

/* Handles DADD, DMOD, DDEL, DLST, DGET, DPWR, DCTL, WGET, WADD, WMOD, WDEL, TELE.
 * Returns true if opcode is a survey opcode, false otherwise (e.g. auth/PING). */
bool survey_tcp_is_survey_opcode(const char opcode[PROTO_OPCODE_SIZE]);

/* Dispatches a decoded survey message from fd at timestamp now_ms. */
struct survey_dispatch_result survey_tcp_dispatch(struct survey_tcp *service,
                                                  int fd, int64_t now_ms,
                                                  const struct proto_header *header,
                                                  const uint8_t *body,
                                                  size_t body_len);

/* Cleans up device online state & pending commands when a socket disconnects. */
size_t survey_tcp_on_disconnect(struct survey_tcp *service, int fd,
                                struct pending_command *failed_cmds,
                                size_t max_failed);

#endif
