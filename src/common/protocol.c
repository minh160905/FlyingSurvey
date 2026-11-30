#include "protocol.h"

#include <math.h>
#include <string.h>

static void put_u16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)(v >> 8);
    dst[1] = (uint8_t)v;
}

static uint16_t get_u16(const uint8_t *src)
{
    return (uint16_t)(((uint16_t)src[0] << 8) | src[1]);
}

static void put_u32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v >> 24);
    dst[1] = (uint8_t)(v >> 16);
    dst[2] = (uint8_t)(v >> 8);
    dst[3] = (uint8_t)v;
}

static uint32_t get_u32(const uint8_t *src)
{
    return ((uint32_t)src[0] << 24) | ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) | (uint32_t)src[3];
}

static void put_u64(uint8_t *dst, uint64_t v)
{
    for (int i = 7; i >= 0; --i) {
        dst[i] = (uint8_t)(v & 0xffu);
        v >>= 8;
    }
}

static uint64_t get_u64(const uint8_t *src)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | (uint64_t)src[i];
    }
    return v;
}

static void put_f32(uint8_t *dst, double value)
{
    float f = (float)value;
    uint32_t bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    put_u32(dst, bits);
}

static double get_f32(const uint8_t *src)
{
    uint32_t bits = get_u32(src);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return (double)f;
}

size_t proto_encode_message(uint8_t *out, size_t capacity,
                            const char opcode[PROTO_OPCODE_SIZE],
                            uint32_t request_id,
                            const uint8_t *body, size_t body_len)
{
    if (!out || !opcode) return 0;
    if (body_len > 0 && !body) return 0;
    size_t total = PROTO_HEADER_SIZE + body_len;
    if (total > capacity) return 0;

    memcpy(out, opcode, PROTO_OPCODE_SIZE);
    put_u32(out + PROTO_OPCODE_SIZE, request_id);
    if (body_len > 0) {
        memcpy(out + PROTO_HEADER_SIZE, body, body_len);
    }
    return total;
}

int proto_decode_message(const uint8_t *payload, size_t length,
                         struct proto_header *header,
                         const uint8_t **body, size_t *body_len)
{
    if (!payload || !header || length < PROTO_HEADER_SIZE) return -1;
    memcpy(header->opcode, payload, PROTO_OPCODE_SIZE);
    header->request_id = get_u32(payload + PROTO_OPCODE_SIZE);
    if (body) *body = payload + PROTO_HEADER_SIZE;
    if (body_len) *body_len = length - PROTO_HEADER_SIZE;
    return 0;
}

size_t proto_encode_response(uint8_t *out, size_t capacity,
                             uint32_t request_id,
                             enum proto_status status,
                             const char *detail)
{
    size_t detail_len = detail ? strlen(detail) : 0;
    if (detail_len > UINT16_MAX) return 0;
    size_t body_len = 4 + detail_len;
    if (PROTO_HEADER_SIZE + body_len > capacity) return 0;

    memcpy(out, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE);
    put_u32(out + PROTO_OPCODE_SIZE, request_id);
    put_u16(out + PROTO_HEADER_SIZE, (uint16_t)status);
    put_u16(out + PROTO_HEADER_SIZE + 2, (uint16_t)detail_len);
    if (detail_len > 0) {
        memcpy(out + PROTO_HEADER_SIZE + 4, detail, detail_len);
    }
    return PROTO_HEADER_SIZE + body_len;
}

int proto_decode_response(const uint8_t *body, size_t body_len,
                          enum proto_status *status,
                          char *detail, size_t detail_capacity)
{
    if (!body || !status || body_len < 4) return -1;
    uint16_t raw_status = get_u16(body);
    uint16_t detail_len = get_u16(body + 2);
    if ((size_t)detail_len + 4 != body_len) return -1;
    if (raw_status > PROTO_ERR_INTERNAL) return -1;

    *status = (enum proto_status)raw_status;
    if (detail && detail_capacity > 0) {
        size_t copy_len = detail_len < detail_capacity - 1 ? detail_len : detail_capacity - 1;
        if (copy_len > 0) memcpy(detail, body + 4, copy_len);
        detail[copy_len] = '\0';
    }
    return 0;
}

static int valid_telemetry(const struct proto_telemetry *r)
{
    if (!r || r->device_id[0] == '\0' || r->operating_state[0] == '\0') return 0;
    if (!isfinite(r->latitude) || r->latitude < -90.0 || r->latitude > 90.0) return 0;
    if (!isfinite(r->longitude) || r->longitude < -180.0 || r->longitude > 180.0) return 0;
    if (!isfinite(r->battery_pct) || r->battery_pct < 0.0 || r->battery_pct > 100.0) return 0;
    if (!isfinite(r->remaining_range_m) || r->remaining_range_m < 0.0) return 0;
    if (!isfinite(r->speed_m_s) || r->speed_m_s < 0.0) return 0;
    if (!isfinite(r->altitude_m) || !isfinite(r->temperature_c) || !isfinite(r->humidity_pct)) return 0;
    return 1;
}

static size_t bounded_len(const char *s, size_t max_len)
{
    size_t n = 0;
    while (n < max_len && s[n] != '\0') ++n;
    return n;
}

size_t proto_encode_telemetry(uint8_t *out, size_t capacity,
                              const struct proto_telemetry *report)
{
    if (!out || capacity < PROTO_TELEMETRY_BODY_SIZE || !valid_telemetry(report)) return 0;
    memset(out, 0, PROTO_TELEMETRY_BODY_SIZE);

    size_t id_len = bounded_len(report->device_id, PROTO_DEVICE_ID_MAX - 1);
    size_t st_len = bounded_len(report->operating_state, PROTO_STATE_MAX - 1);
    memcpy(out, report->device_id, id_len);
    put_u64(out + 32, (uint64_t)report->measured_at);
    put_f32(out + 40, report->latitude);
    put_f32(out + 44, report->longitude);
    put_f32(out + 48, report->altitude_m);
    put_f32(out + 52, report->speed_m_s);
    put_f32(out + 56, report->temperature_c);
    put_f32(out + 60, report->humidity_pct);
    put_u32(out + 64, (uint32_t)report->air_quality_index);
    memcpy(out + 68, report->operating_state, st_len);
    put_f32(out + 84, report->battery_pct);
    put_f32(out + 88, report->remaining_range_m);
    put_u32(out + 92, 0); /* reserved */
    return PROTO_TELEMETRY_BODY_SIZE;
}

int proto_decode_telemetry(const uint8_t *body, size_t body_len,
                           struct proto_telemetry *report)
{
    if (!body || !report || body_len != PROTO_TELEMETRY_BODY_SIZE) return -1;
    memset(report, 0, sizeof(*report));

    memcpy(report->device_id, body, PROTO_DEVICE_ID_MAX - 1);
    report->device_id[PROTO_DEVICE_ID_MAX - 1] = '\0';
    report->measured_at = (int64_t)get_u64(body + 32);
    report->latitude = get_f32(body + 40);
    report->longitude = get_f32(body + 44);
    report->altitude_m = get_f32(body + 48);
    report->speed_m_s = get_f32(body + 52);
    report->temperature_c = get_f32(body + 56);
    report->humidity_pct = get_f32(body + 60);
    report->air_quality_index = (int32_t)get_u32(body + 64);
    memcpy(report->operating_state, body + 68, PROTO_STATE_MAX - 1);
    report->operating_state[PROTO_STATE_MAX - 1] = '\0';
    report->battery_pct = get_f32(body + 84);
    report->remaining_range_m = get_f32(body + 88);

    return valid_telemetry(report) ? 0 : -1;
}

const char *proto_status_name(enum proto_status status)
{
    switch (status) {
    case PROTO_OK: return "OK";
    case PROTO_ERR_INVALID: return "INVALID";
    case PROTO_ERR_UNAUTHORIZED: return "UNAUTHORIZED";
    case PROTO_ERR_FORBIDDEN: return "FORBIDDEN";
    case PROTO_ERR_NOT_FOUND: return "NOT_FOUND";
    case PROTO_ERR_CONFLICT: return "CONFLICT";
    case PROTO_ERR_OFFLINE: return "OFFLINE";
    case PROTO_ERR_TIMEOUT: return "TIMEOUT";
    case PROTO_ERR_INTERNAL: return "INTERNAL";
    default: return "UNKNOWN";
    }
}
