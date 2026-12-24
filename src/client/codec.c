#include "codec.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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

static bool trim_span(const char *text, const char **start, size_t *length)
{
    if (!text) return false;
    const char *begin = text;
    while (*begin && isspace((unsigned char)*begin)) ++begin;
    const char *end = begin + strlen(begin);
    while (end > begin && isspace((unsigned char)end[-1])) --end;
    *start = begin;
    *length = (size_t)(end - begin);
    return *length > 0;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void percent_decode(const char *src, size_t src_len, char *dst, size_t dst_cap)
{
    size_t out = 0;
    for (size_t i = 0; i < src_len && out + 1 < dst_cap; ++i) {
        if (src[i] == '%' && i + 2 < src_len) {
            int hi = hex_value(src[i + 1]);
            int lo = hex_value(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[out++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[out++] = src[i];
    }
    if (dst_cap > 0) dst[out] = '\0';
}

size_t client_encode_account_fields(uint8_t *out, size_t capacity,
                                    const char *first, const char *second)
{
    if (!out || !first || !second) return 0;
    size_t len1 = strlen(first);
    size_t len2 = strlen(second);
    size_t total = len1 + 1 + len2 + 1;
    if (total > capacity) return 0;
    memcpy(out, first, len1 + 1);
    memcpy(out + len1 + 1, second, len2 + 1);
    return total;
}

size_t client_encode_device_fields(uint8_t *out, size_t capacity,
                                   const char *device_id, const char *name)
{
    const char *id_start = NULL;
    const char *name_start = NULL;
    size_t id_len = 0;
    size_t name_len = 0;
    if (!out || !trim_span(device_id, &id_start, &id_len) ||
        !trim_span(name, &name_start, &name_len)) {
        return 0;
    }
    if (id_len >= PROTO_DEVICE_ID_MAX || name_len >= CLIENT_DEVICE_NAME_MAX) {
        return 0;
    }
    size_t total = id_len + 1 + name_len + 1;
    if (total > capacity) return 0;
    memcpy(out, id_start, id_len);
    out[id_len] = '\0';
    memcpy(out + id_len + 1, name_start, name_len);
    out[id_len + 1 + name_len] = '\0';
    return total;
}

size_t client_encode_device_id(uint8_t *out, size_t capacity, const char *device_id)
{
    const char *start = NULL;
    size_t len = 0;
    if (!out || capacity < PROTO_DEVICE_ID_MAX || !trim_span(device_id, &start, &len)) {
        return 0;
    }
    if (len >= PROTO_DEVICE_ID_MAX) return 0;
    memset(out, 0, PROTO_DEVICE_ID_MAX);
    memcpy(out, start, len);
    return PROTO_DEVICE_ID_MAX;
}

size_t client_encode_power_command(uint8_t *out, size_t capacity,
                                   const char *device_id, bool power_on)
{
    if (!out || capacity < CLIENT_POWER_BODY_SIZE) return 0;
    if (client_encode_device_id(out, capacity, device_id) != PROTO_DEVICE_ID_MAX) return 0;
    out[PROTO_DEVICE_ID_MAX] = power_on ? 1u : 0u;
    return CLIENT_POWER_BODY_SIZE;
}

size_t client_encode_control_command(uint8_t *out, size_t capacity,
                                     const char *device_id,
                                     double speed_m_s, double altitude_m)
{
    if (!out || capacity < CLIENT_CONTROL_BODY_SIZE) return 0;
    if (!isfinite(speed_m_s) || speed_m_s < 0.0 || speed_m_s > 30.0) return 0;
    if (!isfinite(altitude_m) || altitude_m < 0.0 || altitude_m > 500.0) return 0;
    if (client_encode_device_id(out, capacity, device_id) != PROTO_DEVICE_ID_MAX) return 0;
    put_f32(out + PROTO_DEVICE_ID_MAX, speed_m_s);
    put_f32(out + PROTO_DEVICE_ID_MAX + 4, altitude_m);
    return CLIENT_CONTROL_BODY_SIZE;
}

size_t client_encode_waypoint(uint8_t *out, size_t capacity,
                              const struct client_waypoint *wp)
{
    if (!out || !wp || capacity < CLIENT_WAYPOINT_BODY_SIZE) return 0;
    if (wp->position < 1) return 0;
    if (!isfinite(wp->latitude) || wp->latitude < -90.0 || wp->latitude > 90.0) return 0;
    if (!isfinite(wp->longitude) || wp->longitude < -180.0 || wp->longitude > 180.0) return 0;
    if (client_encode_device_id(out, capacity, wp->device_id) != PROTO_DEVICE_ID_MAX) return 0;
    put_u32(out + PROTO_DEVICE_ID_MAX, wp->position);
    put_f32(out + PROTO_DEVICE_ID_MAX + 4, wp->latitude);
    put_f32(out + PROTO_DEVICE_ID_MAX + 8, wp->longitude);
    return CLIENT_WAYPOINT_BODY_SIZE;
}

int client_decode_waypoint(const uint8_t *body, size_t body_len,
                           struct client_waypoint *out)
{
    if (!body || !out || body_len != CLIENT_WAYPOINT_BODY_SIZE) return -1;
    memset(out, 0, sizeof(*out));
    memcpy(out->device_id, body, PROTO_DEVICE_ID_MAX - 1);
    out->device_id[PROTO_DEVICE_ID_MAX - 1] = '\0';
    out->position = get_u32(body + PROTO_DEVICE_ID_MAX);
    out->latitude = get_f32(body + PROTO_DEVICE_ID_MAX + 4);
    out->longitude = get_f32(body + PROTO_DEVICE_ID_MAX + 8);
    if (out->device_id[0] == '\0' || out->position < 1 ||
        !isfinite(out->latitude) || out->latitude < -90.0 || out->latitude > 90.0 ||
        !isfinite(out->longitude) || out->longitude < -180.0 || out->longitude > 180.0) {
        return -1;
    }
    return 0;
}

size_t client_encode_report_history(uint8_t *out, size_t capacity,
                                    const char *device_id, uint64_t cursor)
{
    if (!out || capacity < CLIENT_REPORT_HISTORY_BODY_SIZE) return 0;
    if (client_encode_device_id(out, capacity, device_id) != PROTO_DEVICE_ID_MAX) return 0;
    put_u64(out + PROTO_DEVICE_ID_MAX, cursor);
    return CLIENT_REPORT_HISTORY_BODY_SIZE;
}

int client_decode_report_rows(const uint8_t *body, size_t body_len,
                              uint64_t *next_cursor,
                              struct proto_telemetry *out_rows, size_t max_rows,
                              size_t *out_count)
{
    if (!body || !next_cursor || !out_count) return -1;
    if (body_len < PROTO_REPORT_CURSOR_SIZE) return -1;
    size_t payload_bytes = body_len - PROTO_REPORT_CURSOR_SIZE;
    if (payload_bytes % PROTO_TELEMETRY_BODY_SIZE != 0) return -1;

    size_t count = payload_bytes / PROTO_TELEMETRY_BODY_SIZE;
    if (count > max_rows) return -1;
    if (count > 0 && !out_rows) return -1;

    *next_cursor = get_u64(body);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *record = body + PROTO_REPORT_CURSOR_SIZE + i * PROTO_TELEMETRY_BODY_SIZE;
        if (proto_decode_telemetry(record, PROTO_TELEMETRY_BODY_SIZE, &out_rows[i]) != 0) {
            return -1;
        }
    }
    *out_count = count;
    return 0;
}

int client_parse_device_list(const char *detail,
                             struct client_device_summary *out, size_t max_out,
                             size_t *out_count)
{
    if (!out_count) return -1;
    *out_count = 0;
    if (!detail) return 0;

    const char *start = NULL;
    size_t len = 0;
    if (!trim_span(detail, &start, &len)) return 0;

    size_t count = 0;
    const char *p = detail;
    while (*p != '\0') {
        const char *semi = strchr(p, ';');
        size_t item_len = semi ? (size_t)(semi - p) : strlen(p);
        if (item_len > 0) {
            const char *c1 = memchr(p, ':', item_len);
            if (c1) {
                size_t id_len = (size_t)(c1 - p);
                const char *after_c1 = c1 + 1;
                size_t rem = item_len - id_len - 1;
                const char *c2 = memchr(after_c1, ':', rem);
                if (c2) {
                    if (count >= max_out || !out) return -1;
                    size_t name_len = (size_t)(c2 - after_c1);
                    size_t state_len = rem - name_len - 1;
                    struct client_device_summary *item = &out[count];
                    memset(item, 0, sizeof(*item));
                    size_t id_copy = id_len < sizeof(item->id) - 1 ? id_len : sizeof(item->id) - 1;
                    memcpy(item->id, p, id_copy);
                    item->id[id_copy] = '\0';
                    percent_decode(after_c1, name_len, item->name, sizeof(item->name));
                    size_t st_copy = state_len < sizeof(item->state) - 1 ? state_len : sizeof(item->state) - 1;
                    memcpy(item->state, c2 + 1, st_copy);
                    item->state[st_copy] = '\0';
                    ++count;
                }
            }
        }
        if (!semi) break;
        p = semi + 1;
    }
    *out_count = count;
    return 0;
}

static int compare_waypoints(const void *a, const void *b)
{
    const struct client_waypoint *wa = a;
    const struct client_waypoint *wb = b;
    if (wa->position < wb->position) return -1;
    if (wa->position > wb->position) return 1;
    return 0;
}

int client_parse_waypoint_list(const char *device_id, const char *detail,
                               struct client_waypoint *out, size_t max_out,
                               size_t *out_count)
{
    if (!device_id || !out_count) return -1;
    *out_count = 0;
    if (!detail) return 0;

    const char *start = NULL;
    size_t trimmed_len = 0;
    if (!trim_span(detail, &start, &trimmed_len)) return 0;

    size_t count = 0;
    const char *p = detail;
    while (*p != '\0') {
        const char *semi = strchr(p, ';');
        size_t item_len = semi ? (size_t)(semi - p) : strlen(p);
        if (item_len > 0) {
            if (item_len >= 128) return -1;
            char buf[128];
            memcpy(buf, p, item_len);
            buf[item_len] = '\0';

            char *comma1 = strchr(buf, ',');
            char *comma2 = comma1 ? strchr(comma1 + 1, ',') : NULL;
            if (!comma1 || !comma2 || strchr(comma2 + 1, ',') != NULL) return -1;
            *comma1 = '\0';
            *comma2 = '\0';

            char *end1 = NULL;
            char *end2 = NULL;
            char *end3 = NULL;
            errno = 0;
            unsigned long pos = strtoul(buf, &end1, 10);
            if (errno != 0 || end1 == buf || *end1 != '\0' || pos < 1 || pos > UINT32_MAX) {
                return -1;
            }
            errno = 0;
            double lat = strtod(comma1 + 1, &end2);
            if (errno != 0 || end2 == comma1 + 1 || *end2 != '\0' ||
                !isfinite(lat) || lat < -90.0 || lat > 90.0) {
                return -1;
            }
            errno = 0;
            double lon = strtod(comma2 + 1, &end3);
            if (errno != 0 || end3 == comma2 + 1 || *end3 != '\0' ||
                !isfinite(lon) || lon < -180.0 || lon > 180.0) {
                return -1;
            }
            if (count >= max_out || !out) return -1;
            struct client_waypoint *wp = &out[count++];
            memset(wp, 0, sizeof(*wp));
            size_t id_len = strlen(device_id);
            if (id_len >= sizeof(wp->device_id)) id_len = sizeof(wp->device_id) - 1;
            memcpy(wp->device_id, device_id, id_len);
            wp->position = (uint32_t)pos;
            wp->latitude = lat;
            wp->longitude = lon;
        }
        if (!semi) break;
        p = semi + 1;
    }

    if (count > 1) {
        qsort(out, count, sizeof(*out), compare_waypoints);
    }
    *out_count = count;
    return 0;
}

const char *client_status_message_vi(enum proto_status status)
{
    switch (status) {
    case PROTO_OK: return "Thành công";
    case PROTO_ERR_INVALID: return "Dữ liệu không hợp lệ";
    case PROTO_ERR_UNAUTHORIZED: return "Phiên đăng nhập không hợp lệ";
    case PROTO_ERR_FORBIDDEN: return "Không có quyền thao tác thiết bị này";
    case PROTO_ERR_NOT_FOUND: return "Không tìm thấy thiết bị hoặc chặng bay";
    case PROTO_ERR_CONFLICT: return "Mã thiết bị hoặc thứ tự chặng đã tồn tại";
    case PROTO_ERR_OFFLINE: return "Thiết bị đang ngoại tuyến";
    case PROTO_ERR_TIMEOUT: return "Hết thời gian chờ thiết bị xác nhận";
    case PROTO_ERR_INTERNAL: return "Lỗi máy chủ nội bộ";
    default: return "Lỗi không xác định";
    }
}
