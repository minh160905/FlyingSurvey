#ifndef FLYING_SURVEY_CLIENT_CODEC_H
#define FLYING_SURVEY_CLIENT_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

enum {
    CLIENT_MAX_DEVICES = 64,
    CLIENT_DEVICE_NAME_MAX = 64,
    CLIENT_DEVICE_STATE_MAX = 16,
    CLIENT_MAX_WAYPOINTS = 32,
    CLIENT_POWER_BODY_SIZE = PROTO_DEVICE_ID_MAX + 1,
    CLIENT_CONTROL_BODY_SIZE = PROTO_DEVICE_ID_MAX + 8,
    CLIENT_WAYPOINT_BODY_SIZE = PROTO_DEVICE_ID_MAX + 12,
    CLIENT_REPORT_HISTORY_BODY_SIZE = PROTO_DEVICE_ID_MAX + PROTO_REPORT_CURSOR_SIZE
};

struct client_device_summary {
    char id[PROTO_DEVICE_ID_MAX];
    char name[CLIENT_DEVICE_NAME_MAX];
    char state[CLIENT_DEVICE_STATE_MAX];
};

struct client_waypoint {
    char device_id[PROTO_DEVICE_ID_MAX];
    uint32_t position;
    double latitude;
    double longitude;
};

/* Encodes first\0second\0 for REGI, LOGI, PASS. Returns byte count or 0 on error. */
size_t client_encode_account_fields(uint8_t *out, size_t capacity,
                                    const char *first, const char *second);

/* Encodes trimmed device_id\0name\0 for DADD, DMOD. Returns byte count or 0 on error. */
size_t client_encode_device_fields(uint8_t *out, size_t capacity,
                                   const char *device_id, const char *name);

/* Encodes trimmed, NUL-padded 32-byte device_id for DDEL, DGET, WGET, RLAT. */
size_t client_encode_device_id(uint8_t *out, size_t capacity, const char *device_id);

/* Encodes DPWR body: 32-byte device_id + 1-byte boolean. */
size_t client_encode_power_command(uint8_t *out, size_t capacity,
                                   const char *device_id, bool power_on);

/* Encodes DCTL body: 32-byte device_id + float32 speed (0..30) + float32 altitude (0..500). */
size_t client_encode_control_command(uint8_t *out, size_t capacity,
                                     const char *device_id,
                                     double speed_m_s, double altitude_m);

/* Encodes/decodes WADD, WMOD, WDEL waypoint body (44 bytes). */
size_t client_encode_waypoint(uint8_t *out, size_t capacity,
                              const struct client_waypoint *wp);
int client_decode_waypoint(const uint8_t *body, size_t body_len,
                           struct client_waypoint *out);

/* Encodes RHIS body: 32-byte device_id + uint64 cursor. */
size_t client_encode_report_history(uint8_t *out, size_t capacity,
                                    const char *device_id, uint64_t cursor);

/* Decodes RROW body: uint64 next_cursor + array of proto_telemetry records. */
int client_decode_report_rows(const uint8_t *body, size_t body_len,
                              uint64_t *next_cursor,
                              struct proto_telemetry *out_rows, size_t max_rows,
                              size_t *out_count);

/* Parses DLST detail ("id:escaped_name:STATE;...") with %XX unescaping. */
int client_parse_device_list(const char *detail,
                             struct client_device_summary *out, size_t max_out,
                             size_t *out_count);

/* Parses WGET detail ("pos,lat,lon;...") and sorts ascending by position. */
int client_parse_waypoint_list(const char *device_id, const char *detail,
                               struct client_waypoint *out, size_t max_out,
                               size_t *out_count);

/* Returns human-readable Vietnamese description for protocol status codes. */
const char *client_status_message_vi(enum proto_status status);

#endif
