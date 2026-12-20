#include "survey_tcp.h"

#include <stdio.h>
#include <string.h>

static uint32_t read_u32(const uint8_t *src)
{
    return ((uint32_t)src[0] << 24) | ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) | (uint32_t)src[3];
}

static double read_f32(const uint8_t *src)
{
    uint32_t bits = read_u32(src);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return (double)f;
}

static void write_f32(uint8_t *out, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    out[0] = (uint8_t)(bits >> 24);
    out[1] = (uint8_t)(bits >> 16);
    out[2] = (uint8_t)(bits >> 8);
    out[3] = (uint8_t)bits;
}

size_t survey_tcp_encode_route(const struct survey_tcp *service, int device_fd,
                               uint8_t *out, size_t capacity)
{
    const struct device_record *device = device_find_by_fd(&service->devices, device_fd);
    if (!device) return 0;
    struct schedule_waypoint route[SCHEDULE_MAX_WAYPOINTS];
    size_t count = schedule_list_waypoints(&service->schedules, device->id,
                                           route, SCHEDULE_MAX_WAYPOINTS);
    uint8_t body[PROTO_DEVICE_ID_MAX + 8 * SCHEDULE_MAX_WAYPOINTS] = {0};
    memcpy(body, device->id, strlen(device->id));
    for (size_t i = 0; i < count; ++i) {
        write_f32(body + PROTO_DEVICE_ID_MAX + 8 * i, (float)route[i].latitude);
        write_f32(body + PROTO_DEVICE_ID_MAX + 8 * i + 4, (float)route[i].longitude);
    }
    return proto_encode_message(out, capacity, PROTO_OP_ROUTE_SET, 0, body,
                                PROTO_DEVICE_ID_MAX + 8 * count);
}

static bool read_two_strings(const uint8_t *body, size_t len,
                             const char **first, const char **second)
{
    if (!body || len < 2 || body[len - 1] != '\0') return false;
    const uint8_t *sep = memchr(body, '\0', len - 1);
    if (!sep) return false;
    size_t rem = len - (size_t)(sep + 1 - body);
    if (rem == 0 || memchr(sep + 1, '\0', rem - 1) != NULL) return false;
    *first = (const char *)body;
    *second = (const char *)(sep + 1);
    return true;
}

static bool read_fixed_id(const uint8_t *src, size_t len, char out[PROTO_DEVICE_ID_MAX])
{
    if (!src || len < PROTO_DEVICE_ID_MAX) return false;
    memcpy(out, src, PROTO_DEVICE_ID_MAX - 1);
    out[PROTO_DEVICE_ID_MAX - 1] = '\0';
    return out[0] != '\0';
}

static enum proto_status map_device_result(enum device_result r)
{
    switch (r) {
    case DEVICE_OK: return PROTO_OK;
    case DEVICE_INVALID: return PROTO_ERR_INVALID;
    case DEVICE_DUPLICATE: return PROTO_ERR_CONFLICT;
    case DEVICE_NOT_FOUND: return PROTO_ERR_NOT_FOUND;
    case DEVICE_FORBIDDEN: return PROTO_ERR_FORBIDDEN;
    case DEVICE_OFFLINE: return PROTO_ERR_OFFLINE;
    case DEVICE_FULL: return PROTO_ERR_INTERNAL;
    }
    return PROTO_ERR_INTERNAL;
}

static enum proto_status map_schedule_result(enum schedule_result r)
{
    switch (r) {
    case SCHEDULE_OK: return PROTO_OK;
    case SCHEDULE_INVALID: return PROTO_ERR_INVALID;
    case SCHEDULE_DUPLICATE: return PROTO_ERR_CONFLICT;
    case SCHEDULE_NOT_FOUND: return PROTO_ERR_NOT_FOUND;
    case SCHEDULE_FULL: return PROTO_ERR_INTERNAL;
    }
    return PROTO_ERR_INTERNAL;
}

void survey_tcp_init(struct survey_tcp *service, struct session_store *sessions,
                     int64_t cmd_timeout_ms)
{
    if (!service) return;
    memset(service, 0, sizeof(*service));
    service->sessions = sessions;
    device_registry_init(&service->devices);
    schedule_store_init(&service->schedules);
    command_router_init(&service->router, cmd_timeout_ms);
    report_history_init(&service->history);
}

bool survey_tcp_is_device_crud_opcode(const char opcode[PROTO_OPCODE_SIZE])
{
    return memcmp(opcode, PROTO_OP_DEV_ADD, PROTO_OPCODE_SIZE) == 0 ||
           memcmp(opcode, PROTO_OP_DEV_UPDATE, PROTO_OPCODE_SIZE) == 0 ||
           memcmp(opcode, PROTO_OP_DEV_DELETE, PROTO_OPCODE_SIZE) == 0 ||
           memcmp(opcode, PROTO_OP_DEV_LIST, PROTO_OPCODE_SIZE) == 0 ||
           memcmp(opcode, PROTO_OP_DEV_GET, PROTO_OPCODE_SIZE) == 0;
}

bool survey_tcp_is_survey_opcode(const char opcode[PROTO_OPCODE_SIZE])
{
    if (!opcode) return false;
    static const char *const ops[] = {
        PROTO_OP_DEV_POWER,
        PROTO_OP_DEV_CONTROL, PROTO_OP_WP_LIST, PROTO_OP_WP_ADD,
        PROTO_OP_WP_UPDATE, PROTO_OP_WP_DELETE, PROTO_OP_TELEMETRY,
        PROTO_OP_REPORT_LATEST, PROTO_OP_REPORT_HISTORY
    };
    if (survey_tcp_is_device_crud_opcode(opcode)) return true;
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); ++i) {
        if (memcmp(opcode, ops[i], PROTO_OPCODE_SIZE) == 0) return true;
    }
    return false;
}

static struct survey_dispatch_result handle_telemetry(struct survey_tcp *service,
                                                      int fd,
                                                      const uint8_t *body,
                                                      size_t body_len)
{
    struct survey_dispatch_result res = {.status = PROTO_ERR_INVALID};
    struct proto_telemetry report;
    if (proto_decode_telemetry(body, body_len, &report) != 0) return res;

    bool newly_connected = device_find_by_fd(&service->devices, fd) == NULL;
    enum device_result attach = device_attach_fd(&service->devices, report.device_id, fd);
    if (attach != DEVICE_OK) {
        res.status = map_device_result(attach);
        return res;
    }
    if (service->db && !survey_db_store_report(service->db, &report)) {
        if (newly_connected) device_detach_fd(&service->devices, fd, NULL, 0);
        res.status = PROTO_ERR_INTERNAL;
        return res;
    }
    enum device_result rec = device_record_telemetry(&service->devices, &report);
    if (rec != DEVICE_OK) {
        res.status = map_device_result(rec);
        return res;
    }
    report_history_append(&service->history, &report);
    res.status = PROTO_OK;
    res.sync_route = newly_connected;
    res.forward_fd = fd;
    return res;
}

static void format_device_list(const struct device_record *list, size_t count,
                               char *out, size_t cap)
{
    size_t pos = 0;
    out[0] = '\0';
    for (size_t i = 0; i < count && pos + 1 < cap; ++i) {
        char name[3 * DEVICE_NAME_MAX];
        char *escaped = name;
        for (const char *ch = list[i].name; *ch; ++ch) {
            switch (*ch) {
            case '%': memcpy(escaped, "%25", 3); escaped += 3; break;
            case ':': memcpy(escaped, "%3A", 3); escaped += 3; break;
            case ';': memcpy(escaped, "%3B", 3); escaped += 3; break;
            default: *escaped++ = *ch; break;
            }
        }
        *escaped = '\0';
        int written = snprintf(out + pos, cap - pos, "%s%s:%s:%s",
                               i > 0 ? ";" : "",
                               list[i].id, name,
                               list[i].online ? "ONLINE" : "OFFLINE");
        if (written < 0 || (size_t)written >= cap - pos) break;
        pos += (size_t)written;
    }
}

static void format_waypoint_list(const struct schedule_waypoint *list, size_t count,
                                 char *out, size_t cap)
{
    size_t pos = 0;
    out[0] = '\0';
    for (size_t i = 0; i < count && pos + 1 < cap; ++i) {
        int written = snprintf(out + pos, cap - pos, "%s%u,%.5f,%.5f",
                               i > 0 ? ";" : "",
                               list[i].position, list[i].latitude, list[i].longitude);
        if (written < 0 || (size_t)written >= cap - pos) break;
        pos += (size_t)written;
    }
}

struct survey_dispatch_result survey_tcp_dispatch(struct survey_tcp *service,
                                                  int fd, int64_t now_ms,
                                                  const struct proto_header *header,
                                                  const uint8_t *body,
                                                  size_t body_len)
{
    struct survey_dispatch_result res = {.status = PROTO_ERR_INVALID};
    if (!service || !header) return res;

    /* Periodic telemetry comes from the flying device connection without user login. */
    if (memcmp(header->opcode, PROTO_OP_TELEMETRY, PROTO_OPCODE_SIZE) == 0) {
        if (session_lookup(service->sessions, fd, now_ms / 1000)) {
            res.status = PROTO_ERR_FORBIDDEN;
            return res;
        }
        return handle_telemetry(service, fd, body, body_len);
    }

    const struct session_entry *session = session_lookup(service->sessions, fd, now_ms / 1000);
    if (!session) {
        res.status = PROTO_ERR_UNAUTHORIZED;
        return res;
    }

    const char *op = header->opcode;
    const char *first = NULL;
    const char *second = NULL;
    char dev_id[PROTO_DEVICE_ID_MAX];

    bool latest = memcmp(op, PROTO_OP_REPORT_LATEST, PROTO_OPCODE_SIZE) == 0;
    if (latest || memcmp(op, PROTO_OP_REPORT_HISTORY, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX + (latest ? 0u : PROTO_REPORT_CURSOR_SIZE) ||
            !read_fixed_id(body, body_len, dev_id)) return res;
        struct device_record record;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &record);
        res.status = map_device_result(dr);
        if (dr != DEVICE_OK) return res;
        uint64_t cursor = 0;
        for (size_t i = PROTO_DEVICE_ID_MAX; i < body_len; ++i) {
            cursor = (cursor << 8) | body[i];
        }
        if (cursor > INT64_MAX) {
            res.status = PROTO_ERR_INVALID;
            return res;
        }
        if (!service->db || !survey_db_read_reports(service->db, dev_id, session->account_id,
                                                   (int64_t)cursor, latest ? 1 : PROTO_REPORT_PAGE_SIZE,
                                                   res.report_rows, &res.report_rows_len)) {
            res.status = PROTO_ERR_INTERNAL;
        }
        return res;
    }

    if (memcmp(op, PROTO_OP_DEV_ADD, PROTO_OPCODE_SIZE) == 0) {
        if (!read_two_strings(body, body_len, &first, &second)) return res;
        res.status = map_device_result(device_add(&service->devices, session->account_id,
                                                  first, second));
        if (res.status == PROTO_OK && service->db &&
            !survey_db_add_device(service->db, session->account_id, first, second)) {
            device_delete(&service->devices, session->account_id, first);
            res.status = PROTO_ERR_INTERNAL;
        }
        return res;
    }
    if (memcmp(op, PROTO_OP_DEV_UPDATE, PROTO_OPCODE_SIZE) == 0) {
        if (!read_two_strings(body, body_len, &first, &second)) return res;
        struct device_record previous;
        enum device_result dr = device_get(&service->devices, session->account_id, first, &previous);
        if (dr == DEVICE_OK) dr = device_update(&service->devices, session->account_id, first, second);
        res.status = map_device_result(dr);
        if (dr == DEVICE_OK && service->db && !survey_db_rename_device(service->db, first, second)) {
            device_update(&service->devices, session->account_id, first, previous.name);
            res.status = PROTO_ERR_INTERNAL;
        }
        return res;
    }
    if (memcmp(op, PROTO_OP_DEV_DELETE, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX || !read_fixed_id(body, body_len, dev_id)) return res;
        struct device_record record;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &record);
        if (dr == DEVICE_OK) {
            if (service->db && !survey_db_delete_device(service->db, dev_id)) {
                res.status = PROTO_ERR_INTERNAL;
                return res;
            }
            dr = device_delete(&service->devices, session->account_id, dev_id);
            if (dr == DEVICE_OK) {
                schedule_clear_device(&service->schedules, dev_id);
                res.disconnect_device = record.online;
                res.forward_fd = record.fd;
            }
        }
        res.status = map_device_result(dr);
        return res;
    }
    if (memcmp(op, PROTO_OP_DEV_LIST, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != 0) return res;
        struct device_record list[DEVICE_MAX_COUNT];
        size_t count = device_list_for_owner(&service->devices, session->account_id,
                                             list, DEVICE_MAX_COUNT);
        format_device_list(list, count, res.detail, sizeof(res.detail));
        res.status = PROTO_OK;
        return res;
    }
    if (memcmp(op, PROTO_OP_DEV_GET, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX || !read_fixed_id(body, body_len, dev_id)) return res;
        struct device_record rec;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &rec);
        res.status = map_device_result(dr);
        if (dr == DEVICE_OK) {
            snprintf(res.detail, sizeof(res.detail), "%s|%s|%s|%s|%.1f|%.1f",
                     rec.id, rec.name, rec.online ? "ONLINE" : "OFFLINE",
                     rec.power_on ? "ON" : "OFF",
                     rec.target_speed_m_s, rec.target_altitude_m);
        }
        return res;
    }
    bool power_command = memcmp(op, PROTO_OP_DEV_POWER, PROTO_OPCODE_SIZE) == 0;
    if (power_command || memcmp(op, PROTO_OP_DEV_CONTROL, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX + (power_command ? 1u : 8u) ||
            !read_fixed_id(body, body_len, dev_id)) return res;
        bool power_on = false;
        double speed = 0, altitude = 0;
        if (power_command) {
            if (body[PROTO_DEVICE_ID_MAX] > 1) return res;
            power_on = body[PROTO_DEVICE_ID_MAX] == 1;
        } else {
            speed = read_f32(body + PROTO_DEVICE_ID_MAX);
            altitude = read_f32(body + PROTO_DEVICE_ID_MAX + 4);
            if (!(speed >= 0 && speed <= 30 && altitude >= 0 && altitude <= 500)) return res;
        }
        struct device_record rec;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &rec);
        res.status = map_device_result(dr);
        if (dr != DEVICE_OK) return res;
        if (!rec.online) {
            res.status = PROTO_ERR_OFFLINE;
            return res;
        }
        uint32_t fwd = command_router_track(&service->router, fd, header->request_id,
                                            rec.fd, dev_id, op, now_ms);
        if (!fwd) {
            res.status = PROTO_ERR_INTERNAL;
            return res;
        }
        for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
            struct pending_command *command = &service->router.items[i];
            if (!command->active || command->forward_id != fwd) continue;
            command->power_on = power_on;
            command->speed_m_s = speed;
            command->altitude_m = altitude;
            break;
        }
        res.has_forward = true;
        res.forward_fd = rec.fd;
        res.forward_id = fwd;
        return res;
    }

    /* Waypoint operations require device ownership. */
    if (memcmp(op, PROTO_OP_WP_LIST, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX || !read_fixed_id(body, body_len, dev_id)) return res;
        struct device_record rec;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &rec);
        if (dr != DEVICE_OK) {
            res.status = map_device_result(dr);
            return res;
        }
        struct schedule_waypoint wps[SCHEDULE_MAX_WAYPOINTS];
        size_t count = schedule_list_waypoints(&service->schedules, dev_id,
                                               wps, SCHEDULE_MAX_WAYPOINTS);
        format_waypoint_list(wps, count, res.detail, sizeof(res.detail));
        res.status = PROTO_OK;
        return res;
    }
    if (memcmp(op, PROTO_OP_WP_ADD, PROTO_OPCODE_SIZE) == 0 ||
        memcmp(op, PROTO_OP_WP_UPDATE, PROTO_OPCODE_SIZE) == 0 ||
        memcmp(op, PROTO_OP_WP_DELETE, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != PROTO_DEVICE_ID_MAX + 12 || !read_fixed_id(body, body_len, dev_id)) {
            return res;
        }
        struct device_record rec;
        enum device_result dr = device_get(&service->devices, session->account_id, dev_id, &rec);
        if (dr != DEVICE_OK) {
            res.status = map_device_result(dr);
            return res;
        }
        uint32_t pos = read_u32(body + PROTO_DEVICE_ID_MAX);
        double lat = read_f32(body + PROTO_DEVICE_ID_MAX + 4);
        double lon = read_f32(body + PROTO_DEVICE_ID_MAX + 8);
        struct schedule_store updated = service->schedules;
        enum schedule_result sr;
        if (memcmp(op, PROTO_OP_WP_ADD, PROTO_OPCODE_SIZE) == 0) {
            sr = schedule_add_waypoint(&updated, dev_id, pos, lat, lon);
        } else if (memcmp(op, PROTO_OP_WP_UPDATE, PROTO_OPCODE_SIZE) == 0) {
            sr = schedule_update_waypoint(&updated, dev_id, pos, lat, lon);
        } else {
            sr = schedule_delete_waypoint(&updated, dev_id, pos);
        }
        res.status = map_schedule_result(sr);
        if (sr != SCHEDULE_OK) return res;

        if (service->db) {
            struct schedule_waypoint route[SCHEDULE_MAX_WAYPOINTS];
            size_t count = schedule_list_waypoints(&updated, dev_id, route, SCHEDULE_MAX_WAYPOINTS);
            if (!survey_db_replace_waypoints(service->db, dev_id, route, count)) {
                res.status = PROTO_ERR_INTERNAL;
                return res;
            }
        }
        service->schedules = updated;
        res.sync_route = rec.online;
        res.forward_fd = rec.fd;
        return res;
    }

    return res;
}

size_t survey_tcp_on_disconnect(struct survey_tcp *service, int fd,
                                struct pending_command *failed_cmds,
                                size_t max_failed)
{
    if (!service || fd < 0) return 0;
    command_router_drop_client(&service->router, fd);
    device_detach_fd(&service->devices, fd, NULL, 0);
    return command_router_fail_device(&service->router, fd, failed_cmds, max_failed);
}
