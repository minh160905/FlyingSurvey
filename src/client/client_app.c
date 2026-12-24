#define _POSIX_C_SOURCE 200809L
#include "client_app.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static void set_message(struct client_app *app, const char *msg)
{
    snprintf(app->last_message, sizeof(app->last_message), "%s", msg ? msg : "");
}

static void clear_session_state(struct client_app *app)
{
    app->logged_in = false;
    app->username[0] = '\0';
    app->selected_device[0] = '\0';
    app->device_count = 0;
    app->waypoint_count = 0;
    app->has_latest_report = false;
    app->history_count = 0;
    app->report_cursor = 0;
    app->last_detail[0] = '\0';
}

static void on_unsolicited_telemetry(const struct proto_telemetry *report, void *ctx)
{
    struct client_app *app = ctx;
    if (!app || !report) return;
    app->latest_report = *report;
    app->has_latest_report = true;
}

void client_app_init(struct client_app *app, const char *host, uint16_t port, int timeout_ms)
{
    if (!app) return;
    memset(app, 0, sizeof(*app));
    client_transport_init(&app->transport, host, port, timeout_ms);
    client_transport_set_telemetry_cb(&app->transport, on_unsolicited_telemetry, app);
    set_message(app, "Sẵn sàng kết nối máy chủ.");
}

void client_app_close(struct client_app *app)
{
    if (!app) return;
    client_transport_disconnect(&app->transport);
    clear_session_state(app);
}

static bool send_expect_resp(struct client_app *app,
                             const char opcode[PROTO_OPCODE_SIZE],
                             const uint8_t *body, size_t body_len,
                             bool require_session,
                             enum proto_status *out_status,
                             char *out_detail, size_t detail_cap)
{
    struct client_reply reply;
    enum client_transport_err err = client_transport_request(&app->transport, opcode,
                                                             body, body_len, &reply);
    if (err != CLIENT_TR_OK) {
        if (err == CLIENT_TR_ERR_DISCONNECTED && app->logged_in) {
            clear_session_state(app);
            set_message(app, "Mất kết nối. Vui lòng đăng nhập lại.");
        } else {
            set_message(app, client_transport_error_vi(err));
        }
        return false;
    }

    if (memcmp(reply.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) != 0) {
        set_message(app, "Phản hồi từ máy chủ không hợp lệ.");
        return false;
    }

    enum proto_status status = PROTO_ERR_INTERNAL;
    if (proto_decode_response(reply.body, reply.body_len, &status, out_detail, detail_cap) != 0) {
        set_message(app, "Không thể giải mã phản hồi từ máy chủ.");
        return false;
    }

    if (out_status) *out_status = status;
    if (require_session && status == PROTO_ERR_UNAUTHORIZED) {
        clear_session_state(app);
        set_message(app, "Phiên đã kết thúc. Vui lòng đăng nhập lại.");
        return false;
    }
    return true;
}

static void format_status_error(struct client_app *app, enum proto_status status,
                                const char *detail)
{
    const char *base = client_status_message_vi(status);
    if (detail && detail[0] != '\0') {
        snprintf(app->last_message, sizeof(app->last_message), "%s: %s", base, detail);
    } else {
        snprintf(app->last_message, sizeof(app->last_message), "%s.", base);
    }
}

bool client_app_ping(struct client_app *app)
{
    if (!app) return false;
    struct client_reply reply;
    enum client_transport_err err = client_transport_request(&app->transport, PROTO_OP_PING,
                                                             NULL, 0, &reply);
    if (err != CLIENT_TR_OK) {
        if (err == CLIENT_TR_ERR_DISCONNECTED && app->logged_in) {
            clear_session_state(app);
        }
        set_message(app, client_transport_error_vi(err));
        return false;
    }
    if (memcmp(reply.opcode, PROTO_OP_PONG, PROTO_OPCODE_SIZE) != 0) {
        set_message(app, "Máy chủ trả về phản hồi khác PONG.");
        return false;
    }
    snprintf(app->last_message, sizeof(app->last_message),
             "Đã nhận PONG cho yêu cầu #%u.", reply.request_id);
    return true;
}

bool client_app_register(struct client_app *app, const char *username, const char *password)
{
    if (!app || !username || !password || !*username || !*password) {
        if (app) set_message(app, "Vui lòng nhập đầy đủ tên đăng nhập và mật khẩu.");
        return false;
    }
    uint8_t body[256];
    size_t len = client_encode_account_fields(body, sizeof(body), username, password);
    if (len == 0) {
        set_message(app, "Thông tin tài khoản không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_REGISTER, body, len, false, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status == PROTO_OK) {
        set_message(app, "Đăng ký thành công. Vui lòng đăng nhập.");
        return true;
    }
    if (status == PROTO_ERR_CONFLICT) {
        set_message(app, "Tên đăng nhập đã tồn tại.");
    } else if (status == PROTO_ERR_INVALID) {
        set_message(app, "Tên đăng nhập cần 3-32 ký tự (chữ, số, _); mật khẩu 8-128 byte.");
    } else {
        format_status_error(app, status, detail);
    }
    return false;
}

bool client_app_login(struct client_app *app, const char *username, const char *password)
{
    if (!app || !username || !password || !*username || !*password) {
        if (app) set_message(app, "Vui lòng nhập đầy đủ tên đăng nhập và mật khẩu.");
        return false;
    }
    uint8_t body[256];
    size_t len = client_encode_account_fields(body, sizeof(body), username, password);
    if (len == 0) {
        set_message(app, "Thông tin đăng nhập không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_LOGIN, body, len, false, &status, detail, sizeof(detail))) {
        if (app->transport.fd >= 0) {
            /* Reset connection after ambiguous login timeout. */
            client_transport_disconnect(&app->transport);
        }
        return false;
    }
    if (status == PROTO_OK) {
        app->logged_in = true;
        snprintf(app->username, sizeof(app->username), "%s", username);
        set_message(app, "Đăng nhập thành công.");
        return true;
    }
    if (status == PROTO_ERR_UNAUTHORIZED) {
        set_message(app, "Tên đăng nhập hoặc mật khẩu không đúng.");
    } else {
        format_status_error(app, status, detail);
    }
    return false;
}

bool client_app_logout(struct client_app *app)
{
    if (!app) return false;
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    bool ok = send_expect_resp(app, PROTO_OP_LOGOUT, NULL, 0, true, &status, detail, sizeof(detail));
    if (!ok) {
        client_transport_disconnect(&app->transport);
        clear_session_state(app);
        return false;
    }
    clear_session_state(app);
    if (status == PROTO_OK) {
        set_message(app, "Đã đăng xuất.");
        return true;
    }
    format_status_error(app, status, detail);
    return false;
}

bool client_app_change_password(struct client_app *app,
                                const char *current_pw,
                                const char *new_pw,
                                const char *confirm_pw)
{
    if (!app || !current_pw || !new_pw || !confirm_pw) return false;
    if (strcmp(new_pw, confirm_pw) != 0) {
        set_message(app, "Mật khẩu mới và xác nhận không khớp.");
        return false;
    }
    uint8_t body[300];
    size_t len = client_encode_account_fields(body, sizeof(body), current_pw, new_pw);
    if (len == 0) {
        set_message(app, "Mật khẩu không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_PASSWD, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status == PROTO_OK) {
        set_message(app, "Đã đổi mật khẩu thành công.");
        return true;
    }
    if (status == PROTO_ERR_FORBIDDEN) {
        set_message(app, "Mật khẩu hiện tại không đúng.");
    } else {
        format_status_error(app, status, detail);
    }
    return false;
}

bool client_app_list_devices(struct client_app *app)
{
    if (!app) return false;
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[FRAME_MAX_PAYLOAD] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_LIST, NULL, 0, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    size_t count = 0;
    if (client_parse_device_list(detail, app->devices, CLIENT_MAX_DEVICES, &count) != 0) {
        set_message(app, "Không thể phân tích danh sách thiết bị.");
        return false;
    }
    app->device_count = count;
    snprintf(app->last_message, sizeof(app->last_message), "Đã tải %zu thiết bị.", count);
    return true;
}

bool client_app_add_device(struct client_app *app, const char *device_id, const char *name)
{
    if (!app) return false;
    uint8_t body[128];
    size_t len = client_encode_device_fields(body, sizeof(body), device_id,
                                             (name && *name) ? name : device_id);
    if (len == 0) {
        set_message(app, "Mã thiết bị hoặc tên thiết bị không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_ADD, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->selected_device, sizeof(app->selected_device), "%s", device_id);
    snprintf(app->last_message, sizeof(app->last_message), "Đã thêm thiết bị %s.", device_id);
    return true;
}

bool client_app_update_device(struct client_app *app, const char *device_id, const char *name)
{
    if (!app) return false;
    uint8_t body[128];
    size_t len = client_encode_device_fields(body, sizeof(body), device_id, name);
    if (len == 0) {
        set_message(app, "Mã thiết bị hoặc tên mới không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_UPDATE, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->last_message, sizeof(app->last_message), "Đã cập nhật thiết bị %s.", device_id);
    return true;
}

bool client_app_delete_device(struct client_app *app, const char *device_id)
{
    if (!app) return false;
    uint8_t body[PROTO_DEVICE_ID_MAX];
    size_t len = client_encode_device_id(body, sizeof(body), device_id);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_DELETE, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    if (strcmp(app->selected_device, device_id) == 0) {
        app->selected_device[0] = '\0';
        app->waypoint_count = 0;
        app->has_latest_report = false;
        app->history_count = 0;
        app->report_cursor = 0;
    }
    snprintf(app->last_message, sizeof(app->last_message), "Đã xóa thiết bị %s.", device_id);
    return true;
}

bool client_app_get_device(struct client_app *app, const char *device_id)
{
    if (!app) return false;
    uint8_t body[PROTO_DEVICE_ID_MAX];
    size_t len = client_encode_device_id(body, sizeof(body), device_id);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[sizeof(app->last_detail)] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_GET, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->last_detail, sizeof(app->last_detail), "%s", detail);
    snprintf(app->last_message, sizeof(app->last_message), "Thông tin thiết bị: %.200s", detail);
    return true;
}

bool client_app_set_power(struct client_app *app, const char *device_id, bool power_on)
{
    if (!app) return false;
    uint8_t body[CLIENT_POWER_BODY_SIZE];
    size_t len = client_encode_power_command(body, sizeof(body), device_id, power_on);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_POWER, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->last_message, sizeof(app->last_message),
             "Đã %s thiết bị %s.", power_on ? "BẬT" : "TẮT", device_id);
    return true;
}

bool client_app_set_controls(struct client_app *app, const char *device_id,
                             double speed_m_s, double altitude_m)
{
    if (!app) return false;
    uint8_t body[CLIENT_CONTROL_BODY_SIZE];
    size_t len = client_encode_control_command(body, sizeof(body), device_id,
                                               speed_m_s, altitude_m);
    if (len == 0) {
        set_message(app, "Thông số không hợp lệ (tốc độ 0-30 m/s, độ cao 0-500 m).");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, PROTO_OP_DEV_CONTROL, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->last_message, sizeof(app->last_message),
             "Đã thiết lập %.1f m/s, %.1f m cho %s.", speed_m_s, altitude_m, device_id);
    return true;
}

bool client_app_list_waypoints(struct client_app *app, const char *device_id)
{
    if (!app) return false;
    uint8_t body[PROTO_DEVICE_ID_MAX];
    size_t len = client_encode_device_id(body, sizeof(body), device_id);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[FRAME_MAX_PAYLOAD] = {0};
    if (!send_expect_resp(app, PROTO_OP_WP_LIST, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    size_t count = 0;
    if (client_parse_waypoint_list(device_id, detail, app->waypoints,
                                   CLIENT_MAX_WAYPOINTS, &count) != 0) {
        set_message(app, "Lịch bay trả về không hợp lệ.");
        return false;
    }
    app->waypoint_count = count;
    if (count > 0) {
        snprintf(app->last_message, sizeof(app->last_message),
                 "Đã tải %zu chặng bay của %s.", count, device_id);
    } else {
        snprintf(app->last_message, sizeof(app->last_message),
                 "Thiết bị %s chưa có chặng bay.", device_id);
    }
    return true;
}

static bool send_waypoint_op(struct client_app *app, const char opcode[PROTO_OPCODE_SIZE],
                             const char *device_id, uint32_t position,
                             double latitude, double longitude, const char *verb)
{
    if (!app) return false;
    struct client_waypoint wp;
    memset(&wp, 0, sizeof(wp));
    if (device_id) snprintf(wp.device_id, sizeof(wp.device_id), "%s", device_id);
    wp.position = position;
    wp.latitude = latitude;
    wp.longitude = longitude;

    uint8_t body[CLIENT_WAYPOINT_BODY_SIZE];
    size_t len = client_encode_waypoint(body, sizeof(body), &wp);
    if (len == 0) {
        set_message(app, "Chặng bay không hợp lệ (thứ tự >= 1, lat -90..90, lon -180..180).");
        return false;
    }
    enum proto_status status = PROTO_ERR_INTERNAL;
    char detail[256] = {0};
    if (!send_expect_resp(app, opcode, body, len, true, &status, detail, sizeof(detail))) {
        return false;
    }
    if (status != PROTO_OK) {
        format_status_error(app, status, detail);
        return false;
    }
    snprintf(app->last_message, sizeof(app->last_message),
             "Đã %s chặng #%u của %s.", verb, position, device_id);
    return true;
}

bool client_app_add_waypoint(struct client_app *app, const char *device_id,
                             uint32_t position, double latitude, double longitude)
{
    return send_waypoint_op(app, PROTO_OP_WP_ADD, device_id, position, latitude, longitude, "thêm");
}

bool client_app_update_waypoint(struct client_app *app, const char *device_id,
                                uint32_t position, double latitude, double longitude)
{
    return send_waypoint_op(app, PROTO_OP_WP_UPDATE, device_id, position, latitude, longitude, "sửa");
}

bool client_app_delete_waypoint(struct client_app *app, const char *device_id,
                                uint32_t position)
{
    return send_waypoint_op(app, PROTO_OP_WP_DELETE, device_id, position, 0.0, 0.0, "xóa");
}

static bool fetch_reports_common(struct client_app *app, const char opcode[PROTO_OPCODE_SIZE],
                                 const uint8_t *body, size_t body_len,
                                 const char *device_id, bool latest_only)
{
    struct client_reply reply;
    enum client_transport_err err = client_transport_request(&app->transport, opcode,
                                                             body, body_len, &reply);
    if (err != CLIENT_TR_OK) {
        if (err == CLIENT_TR_ERR_DISCONNECTED && app->logged_in) {
            clear_session_state(app);
            set_message(app, "Mất kết nối. Vui lòng đăng nhập lại.");
        } else {
            set_message(app, client_transport_error_vi(err));
        }
        return false;
    }

    if (memcmp(reply.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0) {
        enum proto_status status = PROTO_ERR_INTERNAL;
        char detail[256] = {0};
        if (proto_decode_response(reply.body, reply.body_len, &status, detail, sizeof(detail)) != 0) {
            set_message(app, "Phản hồi báo cáo không hợp lệ.");
            return false;
        }
        if (status == PROTO_ERR_UNAUTHORIZED) {
            clear_session_state(app);
            set_message(app, "Phiên đã kết thúc. Vui lòng đăng nhập lại.");
            return false;
        }
        format_status_error(app, status, detail);
        return false;
    }

    if (memcmp(reply.opcode, PROTO_OP_REPORT_ROWS, PROTO_OPCODE_SIZE) != 0) {
        set_message(app, "Phản hồi báo cáo không đúng loại RROW.");
        return false;
    }

    uint64_t next_cursor = 0;
    struct proto_telemetry rows[PROTO_REPORT_PAGE_SIZE];
    size_t count = 0;
    if (client_decode_report_rows(reply.body, reply.body_len, &next_cursor,
                                  rows, PROTO_REPORT_PAGE_SIZE, &count) != 0) {
        set_message(app, "Không thể giải mã danh sách báo cáo.");
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(rows[i].device_id, device_id) != 0) {
            set_message(app, "Báo cáo không khớp với thiết bị được chọn.");
            return false;
        }
    }

    if (latest_only) {
        if (count > 0) {
            app->latest_report = rows[0];
            app->has_latest_report = true;
            set_message(app, "Đã tải báo cáo mới nhất.");
        } else {
            app->has_latest_report = false;
            set_message(app, "Thiết bị chưa có báo cáo.");
        }
    } else {
        app->history_count = count;
        if (count > 0) {
            memcpy(app->history, rows, count * sizeof(rows[0]));
        }
        app->report_cursor = next_cursor;
        if (count > 0) {
            snprintf(app->last_message, sizeof(app->last_message), "Đã tải %zu báo cáo.", count);
        } else {
            set_message(app, "Thiết bị chưa có báo cáo.");
        }
    }
    return true;
}

bool client_app_fetch_latest_report(struct client_app *app, const char *device_id)
{
    if (!app) return false;
    uint8_t body[PROTO_DEVICE_ID_MAX];
    size_t len = client_encode_device_id(body, sizeof(body), device_id);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    return fetch_reports_common(app, PROTO_OP_REPORT_LATEST, body, len, device_id, true);
}

bool client_app_fetch_report_history(struct client_app *app, const char *device_id,
                                     uint64_t cursor)
{
    if (!app) return false;
    uint8_t body[CLIENT_REPORT_HISTORY_BODY_SIZE];
    size_t len = client_encode_report_history(body, sizeof(body), device_id, cursor);
    if (len == 0) {
        set_message(app, "Mã thiết bị không hợp lệ.");
        return false;
    }
    return fetch_reports_common(app, PROTO_OP_REPORT_HISTORY, body, len, device_id, false);
}

void client_app_format_report(const struct proto_telemetry *report, char *out, size_t out_cap)
{
    if (!report || !out || out_cap == 0) return;
    char time_buf[32];
    time_t t = (time_t)report->measured_at;
    struct tm utc_tm;
    if (gmtime_r(&t, &utc_tm)) {
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", &utc_tm);
    } else {
        snprintf(time_buf, sizeof(time_buf), "%lld", (long long)report->measured_at);
    }
    snprintf(out, out_cap,
             "%s UTC | [%s | %s] GPS (%.5f, %.5f) | Cao %.1fm | Tốc độ %.1fm/s | "
             "Nhiệt độ %.1fC | Độ ẩm %.0f%% | AQI %d | Pin %.1f%% (còn %.0fm)",
             time_buf, report->device_id, report->operating_state,
             report->latitude, report->longitude, report->altitude_m,
             report->speed_m_s, report->temperature_c, report->humidity_pct,
             report->air_quality_index, report->battery_pct, report->remaining_range_m);
}
