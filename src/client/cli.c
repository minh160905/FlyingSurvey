#define _POSIX_C_SOURCE 200809L
#include "cli.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static void trim_newline(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
        s[--len] = '\0';
    }
}

static bool read_line_with_poll(struct client_app *app, FILE *in, FILE *out,
                                const char *prompt, char *buf, size_t cap,
                                bool mask_input)
{
    if (prompt) {
        fputs(prompt, out);
        fflush(out);
    }

    int in_fd = fileno(in);
    bool is_tty = (in_fd >= 0 && isatty(in_fd));
    struct termios saved_term;
    bool echoed_off = false;

    if (mask_input && is_tty && tcgetattr(in_fd, &saved_term) == 0) {
        struct termios noecho = saved_term;
        noecho.c_lflag &= (tcflag_t)~ECHO;
        if (tcsetattr(in_fd, TCSANOW, &noecho) == 0) {
            echoed_off = true;
        }
    }

    /* Poll stdin and connected socket together so unsolicited TELE is processed. */
    while (in_fd >= 0 && client_transport_is_connected(&app->transport)) {
        struct pollfd fds[2] = {
            {.fd = in_fd, .events = POLLIN},
            {.fd = client_transport_fd(&app->transport), .events = POLLIN},
        };
        int rc = poll(fds, 2, 200);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (rc == 0) continue;
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            enum client_transport_err err = client_transport_poll_unsolicited(&app->transport, 0);
            if (err == CLIENT_TR_ERR_DISCONNECTED && app->logged_in) {
                fprintf(out, "\n[Thông báo] Mất kết nối tới máy chủ. Phiên đã kết thúc.\n");
                app->logged_in = false;
                app->username[0] = '\0';
                if (prompt) {
                    fputs(prompt, out);
                    fflush(out);
                }
            }
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            break;
        }
    }

    bool ok = fgets(buf, (int)cap, in) != NULL;
    if (echoed_off) {
        tcsetattr(in_fd, TCSANOW, &saved_term);
        fputc('\n', out);
        fflush(out);
    }
    if (ok) trim_newline(buf);
    return ok;
}

static bool prompt_device_id(struct client_app *app, FILE *in, FILE *out,
                             char out_id[PROTO_DEVICE_ID_MAX])
{
    char prompt[96];
    if (app->selected_device[0] != '\0') {
        snprintf(prompt, sizeof(prompt), "Mã thiết bị [%s]: ", app->selected_device);
    } else {
        snprintf(prompt, sizeof(prompt), "Mã thiết bị: ");
    }
    char buf[PROTO_DEVICE_ID_MAX];
    if (!read_line_with_poll(app, in, out, prompt, buf, sizeof(buf), false)) return false;
    if (buf[0] == '\0' && app->selected_device[0] != '\0') {
        snprintf(out_id, PROTO_DEVICE_ID_MAX, "%s", app->selected_device);
        return true;
    }
    memcpy(out_id, buf, PROTO_DEVICE_ID_MAX);
    out_id[PROTO_DEVICE_ID_MAX - 1] = '\0';
    return out_id[0] != '\0';
}

static bool parse_u32(const char *s, uint32_t *out)
{
    if (!s || !*s) return false;
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v > UINT32_MAX) return false;
    *out = (uint32_t)v;
    return true;
}

static bool parse_double(const char *s, double *out)
{
    if (!s || !*s) return false;
    char *end = NULL;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0') return false;
    *out = v;
    return true;
}

static void print_devices(const struct client_app *app, FILE *out)
{
    if (app->device_count == 0) {
        fprintf(out, "  (Chưa có thiết bị nào)\n");
        return;
    }
    fprintf(out, "  %-16s | %-28s | %s\n", "Mã thiết bị", "Tên thiết bị", "Trạng thái");
    fprintf(out, "  -----------------+------------------------------+-----------\n");
    for (size_t i = 0; i < app->device_count; ++i) {
        fprintf(out, "  %-16s | %-28s | %s\n",
                app->devices[i].id, app->devices[i].name, app->devices[i].state);
    }
}

static void print_waypoints(const struct client_app *app, FILE *out)
{
    if (app->waypoint_count == 0) {
        fprintf(out, "  (Chưa có chặng bay nào)\n");
        return;
    }
    fprintf(out, "  %-8s | %-12s | %-12s\n", "Thứ tự", "Vĩ độ (Lat)", "Kinh độ (Lon)");
    fprintf(out, "  ---------+--------------+--------------\n");
    for (size_t i = 0; i < app->waypoint_count; ++i) {
        fprintf(out, "  %-8u | %12.5f | %12.5f\n",
                app->waypoints[i].position,
                app->waypoints[i].latitude,
                app->waypoints[i].longitude);
    }
}

static void print_history(const struct client_app *app, FILE *out)
{
    if (app->history_count == 0) {
        fprintf(out, "  (Không có báo cáo)\n");
        return;
    }
    for (size_t i = 0; i < app->history_count; ++i) {
        char line[320];
        client_app_format_report(&app->history[i], line, sizeof(line));
        fprintf(out, "  [%zu] %s\n", i + 1, line);
    }
}

static void print_guest_menu(FILE *out)
{
    fprintf(out, "\n=== FLYING SURVEY (Chưa đăng nhập) ===\n");
    fprintf(out, "  1. Đăng nhập\n");
    fprintf(out, "  2. Đăng ký tài khoản\n");
    fprintf(out, "  3. Gửi PING kiểm tra kết nối\n");
    fprintf(out, "  0. Thoát\n");
}

static void print_session_menu(const struct client_app *app, FILE *out)
{
    fprintf(out, "\n=== FLYING SURVEY | Tài khoản: %s", app->username);
    if (app->selected_device[0] != '\0') {
        fprintf(out, " | Thiết bị chọn: %s", app->selected_device);
    }
    fprintf(out, " ===\n");
    fprintf(out, "  [Thiết bị]   1. Danh sách   2. Thêm   3. Sửa tên   4. Xóa   5. Chi tiết\n");
    fprintf(out, "  [Điều khiển] 6. Bật/Tắt     7. Đặt tốc độ & độ cao\n");
    fprintf(out, "  [Lịch bay]   8. Xem lịch    9. Thêm chặng   10. Sửa chặng   11. Xóa chặng\n");
    fprintf(out, "  [Báo cáo]    12. Mới nhất   13. Lịch sử (phân trang)\n");
    fprintf(out, "  [Tài khoản]  14. Đổi mật khẩu   15. Đăng xuất   0. Thoát\n");
}

static int handle_guest_choice(struct client_app *app, int choice, FILE *in, FILE *out)
{
    char user[64], pass[160];
    switch (choice) {
    case 0:
        return 1;
    case 1:
        if (!read_line_with_poll(app, in, out, "Tên đăng nhập: ", user, sizeof(user), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Mật khẩu: ", pass, sizeof(pass), true)) return 1;
        client_app_login(app, user, pass);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 2:
        if (!read_line_with_poll(app, in, out, "Tên đăng nhập mới: ", user, sizeof(user), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Mật khẩu (8-128 ký tự): ", pass, sizeof(pass), true)) return 1;
        client_app_register(app, user, pass);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 3:
        client_app_ping(app);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    default:
        fprintf(out, "-> Lựa chọn không hợp lệ.\n");
        return 0;
    }
}

static int handle_session_choice(struct client_app *app, int choice, FILE *in, FILE *out)
{
    char dev_id[PROTO_DEVICE_ID_MAX] = {0};
    char buf1[160], buf2[160], buf3[160];

    switch (choice) {
    case 0:
        return 1;
    case 1:
        if (client_app_list_devices(app)) {
            fprintf(out, "-> %s\n", app->last_message);
            print_devices(app, out);
            if (app->device_count > 0 && app->selected_device[0] == '\0') {
                snprintf(app->selected_device, sizeof(app->selected_device), "%s", app->devices[0].id);
            }
        } else {
            fprintf(out, "-> %s\n", app->last_message);
        }
        return 0;
    case 2:
        if (!read_line_with_poll(app, in, out, "Mã thiết bị mới (vd SIM-01): ", dev_id, sizeof(dev_id), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Tên thiết bị: ", buf1, sizeof(buf1), false)) return 1;
        client_app_add_device(app, dev_id, buf1);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 3:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (!read_line_with_poll(app, in, out, "Tên mới: ", buf1, sizeof(buf1), false)) return 1;
        if (client_app_update_device(app, dev_id, buf1)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        }
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 4:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        client_app_delete_device(app, dev_id);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 5:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (client_app_get_device(app, dev_id)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        }
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 6:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (!read_line_with_poll(app, in, out, "Bật hay Tắt? (1=Bật, 0=Tắt): ", buf1, sizeof(buf1), false)) return 1;
        if (strcmp(buf1, "1") != 0 && strcmp(buf1, "0") != 0) {
            fprintf(out, "-> Vui lòng nhập 1 hoặc 0.\n");
            return 0;
        }
        if (client_app_set_power(app, dev_id, buf1[0] == '1')) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        }
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 7: {
        double speed = 0.0, alt = 0.0;
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (!read_line_with_poll(app, in, out, "Tốc độ (0-30 m/s): ", buf1, sizeof(buf1), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Độ cao (0-500 m): ", buf2, sizeof(buf2), false)) return 1;
        if (!parse_double(buf1, &speed) || !parse_double(buf2, &alt)) {
            fprintf(out, "-> Giá trị số không hợp lệ.\n");
            return 0;
        }
        if (client_app_set_controls(app, dev_id, speed, alt)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        }
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    }
    case 8:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (client_app_list_waypoints(app, dev_id)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
            fprintf(out, "-> %s\n", app->last_message);
            print_waypoints(app, out);
        } else {
            fprintf(out, "-> %s\n", app->last_message);
        }
        return 0;
    case 9:
    case 10: {
        uint32_t pos = 0;
        double lat = 0.0, lon = 0.0;
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (!read_line_with_poll(app, in, out, "Thứ tự chặng (>=1): ", buf1, sizeof(buf1), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Vĩ độ (-90..90): ", buf2, sizeof(buf2), false)) return 1;
        if (!read_line_with_poll(app, in, out, "Kinh độ (-180..180): ", buf3, sizeof(buf3), false)) return 1;
        if (!parse_u32(buf1, &pos) || !parse_double(buf2, &lat) || !parse_double(buf3, &lon)) {
            fprintf(out, "-> Thông số chặng bay không hợp lệ.\n");
            return 0;
        }
        bool ok = (choice == 9)
            ? client_app_add_waypoint(app, dev_id, pos, lat, lon)
            : client_app_update_waypoint(app, dev_id, pos, lat, lon);
        if (ok) snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    }
    case 11: {
        uint32_t pos = 0;
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (!read_line_with_poll(app, in, out, "Thứ tự chặng cần xóa: ", buf1, sizeof(buf1), false)) return 1;
        if (!parse_u32(buf1, &pos)) {
            fprintf(out, "-> Thứ tự chặng không hợp lệ.\n");
            return 0;
        }
        if (client_app_delete_waypoint(app, dev_id, pos)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
        }
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    }
    case 12:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        if (client_app_fetch_latest_report(app, dev_id)) {
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
            fprintf(out, "-> %s\n", app->last_message);
            if (app->has_latest_report) {
                char line[320];
                client_app_format_report(&app->latest_report, line, sizeof(line));
                fprintf(out, "  %s\n", line);
            }
        } else {
            fprintf(out, "-> %s\n", app->last_message);
        }
        return 0;
    case 13:
        if (!prompt_device_id(app, in, out, dev_id)) return 0;
        uint64_t cursor = 0;
        for (;;) {
            if (!client_app_fetch_report_history(app, dev_id, cursor)) {
                fprintf(out, "-> %s\n", app->last_message);
                break;
            }
            snprintf(app->selected_device, sizeof(app->selected_device), "%s", dev_id);
            fprintf(out, "-> %s\n", app->last_message);
            print_history(app, out);
            if (app->report_cursor == 0) break;
            if (!read_line_with_poll(app, in, out, "Xem trang cũ hơn? (y/N): ", buf1, sizeof(buf1), false)) return 1;
            if (buf1[0] != 'y' && buf1[0] != 'Y') break;
            cursor = app->report_cursor;
        }
        return 0;
    case 14:
        if (!read_line_with_poll(app, in, out, "Mật khẩu hiện tại: ", buf1, sizeof(buf1), true)) return 1;
        if (!read_line_with_poll(app, in, out, "Mật khẩu mới: ", buf2, sizeof(buf2), true)) return 1;
        if (!read_line_with_poll(app, in, out, "Nhập lại mật khẩu mới: ", buf3, sizeof(buf3), true)) return 1;
        client_app_change_password(app, buf1, buf2, buf3);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    case 15:
        client_app_logout(app);
        fprintf(out, "-> %s\n", app->last_message);
        return 0;
    default:
        fprintf(out, "-> Lựa chọn không hợp lệ.\n");
        return 0;
    }
}

int client_cli_run(struct client_app *app, FILE *in, FILE *out)
{
    if (!app || !in || !out) return 1;
    char line[64];
    for (;;) {
        if (!app->logged_in) {
            print_guest_menu(out);
        } else {
            print_session_menu(app, out);
        }
        if (!read_line_with_poll(app, in, out, "Chọn chức năng: ", line, sizeof(line), false)) {
            break;
        }
        if (line[0] == '\0') continue;
        char *end = NULL;
        errno = 0;
        long choice = strtol(line, &end, 10);
        if (errno != 0 || end == line || *end != '\0') {
            fprintf(out, "-> Vui lòng nhập số tương ứng trong menu.\n");
            continue;
        }
        int done = app->logged_in
            ? handle_session_choice(app, (int)choice, in, out)
            : handle_guest_choice(app, (int)choice, in, out);
        if (done) break;
    }
    return 0;
}
