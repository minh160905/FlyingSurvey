#ifndef FLYING_SURVEY_PROTOCOL_H
#define FLYING_SURVEY_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

enum {
    PROTO_OPCODE_SIZE = 4,
    PROTO_HEADER_SIZE = 8,
    PROTO_DEVICE_ID_MAX = 32,
    PROTO_STATE_MAX = 16,
    PROTO_TELEMETRY_BODY_SIZE = 96,
    PROTO_REPORT_PAGE_SIZE = 50,
    PROTO_REPORT_CURSOR_SIZE = 8
};

/* Standard 4-byte ASCII opcodes shared between server, client, and simulator. */
#define PROTO_OP_PING "PING"
#define PROTO_OP_PONG "PONG"
/* REGI and LOGI carry username\0password\0; PASS carries
 * current_password\0new_password\0. LOGO has an empty body. */
#define PROTO_OP_REGISTER "REGI"
#define PROTO_OP_LOGIN "LOGI"
#define PROTO_OP_LOGOUT "LOGO"
#define PROTO_OP_PASSWD "PASS"
#define PROTO_OP_DEV_ADD "DADD"
#define PROTO_OP_DEV_UPDATE "DMOD"
#define PROTO_OP_DEV_DELETE "DDEL"
#define PROTO_OP_DEV_LIST "DLST"
#define PROTO_OP_DEV_GET "DGET"
#define PROTO_OP_DEV_POWER "DPWR"
#define PROTO_OP_DEV_CONTROL "DCTL"
#define PROTO_OP_WP_LIST "WGET"
#define PROTO_OP_WP_ADD "WADD"
#define PROTO_OP_WP_UPDATE "WMOD"
#define PROTO_OP_WP_DELETE "WDEL"
/* Complete route snapshot: 32-byte device ID, then big-endian float32 lat/lon pairs. */
#define PROTO_OP_ROUTE_SET "WSET"
#define PROTO_OP_TELEMETRY "TELE"
/* RLAT: device ID. RHIS: device ID + uint64 cursor (zero for first page).
 * RROW: uint64 next cursor (zero at end) followed by fixed-size telemetry records. */
#define PROTO_OP_REPORT_LATEST "RLAT"
#define PROTO_OP_REPORT_HISTORY "RHIS"
#define PROTO_OP_REPORT_ROWS "RROW"
#define PROTO_OP_RESPONSE "RESP"

enum proto_status {
    PROTO_OK = 0,
    PROTO_ERR_INVALID = 1,
    PROTO_ERR_UNAUTHORIZED = 2,
    PROTO_ERR_FORBIDDEN = 3,
    PROTO_ERR_NOT_FOUND = 4,
    PROTO_ERR_CONFLICT = 5,
    PROTO_ERR_OFFLINE = 6,
    PROTO_ERR_TIMEOUT = 7,
    PROTO_ERR_INTERNAL = 8
};

struct proto_header {
    char opcode[PROTO_OPCODE_SIZE];
    uint32_t request_id;
};

struct proto_telemetry {
    char device_id[PROTO_DEVICE_ID_MAX];
    int64_t measured_at;
    double latitude;
    double longitude;
    double altitude_m;
    double speed_m_s;
    double temperature_c;
    double humidity_pct;
    int32_t air_quality_index;
    char operating_state[PROTO_STATE_MAX];
    double battery_pct;
    double remaining_range_m;
};

/* Encodes an 8-byte header (4-byte opcode + big-endian request_id) and body. */
size_t proto_encode_message(uint8_t *out, size_t capacity,
                            const char opcode[PROTO_OPCODE_SIZE],
                            uint32_t request_id,
                            const uint8_t *body, size_t body_len);

/* Decodes header and returns pointer to body inside payload; 0 on success, -1 on error. */
int proto_decode_message(const uint8_t *payload, size_t length,
                         struct proto_header *header,
                         const uint8_t **body, size_t *body_len);

/* Encodes a response message with status code and optional UTF-8 detail text. */
size_t proto_encode_response(uint8_t *out, size_t capacity,
                             uint32_t request_id,
                             enum proto_status status,
                             const char *detail);

/* Decodes a response body (after header) into status and detail string. */
int proto_decode_response(const uint8_t *body, size_t body_len,
                          enum proto_status *status,
                          char *detail, size_t detail_capacity);

/* Encodes/decodes telemetry readings into a compact big-endian binary record. */
size_t proto_encode_telemetry(uint8_t *out, size_t capacity,
                              const struct proto_telemetry *report);

int proto_decode_telemetry(const uint8_t *body, size_t body_len,
                           struct proto_telemetry *report);

const char *proto_status_name(enum proto_status status);

#endif
