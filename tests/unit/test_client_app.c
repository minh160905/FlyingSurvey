#define _POSIX_C_SOURCE 200809L
#include "../../src/client/cli.h"
#include "../../src/client/client_app.h"
#include "../../src/common/frame.h"
#include "../../src/common/protocol.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int open_listener(uint16_t *out_port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    assert(listen(fd, 8) == 0);
    *out_port = ntohs(addr.sin_port);
    return fd;
}

static void send_frame(int fd, const uint8_t *payload, size_t plen)
{
    uint8_t wire[FRAME_HEADER_SIZE + FRAME_MAX_PAYLOAD];
    size_t wlen = frame_encode(wire, sizeof(wire), payload, plen);
    assert(wlen > 0);
    size_t sent = 0;
    while (sent < wlen) {
        ssize_t n = send(fd, wire + sent, wlen - sent, MSG_NOSIGNAL);
        assert(n > 0);
        sent += (size_t)n;
    }
}

static void respond_status(int peer, uint32_t req_id, enum proto_status st, const char *detail)
{
    uint8_t payload[512];
    size_t n = proto_encode_response(payload, sizeof(payload), req_id, st, detail);
    assert(n > 0);
    send_frame(peer, payload, n);
}

static void send_report_rows(int peer, uint32_t req_id, const char *dev_id,
                             uint64_t next_cursor, int include_row)
{
    uint8_t rbody[PROTO_REPORT_CURSOR_SIZE + PROTO_TELEMETRY_BODY_SIZE] = {0};
    for (int i = 7; i >= 0; --i) {
        rbody[i] = (uint8_t)(next_cursor & 0xffu);
        next_cursor >>= 8;
    }
    size_t body_len = PROTO_REPORT_CURSOR_SIZE;
    if (include_row) {
        struct proto_telemetry t = {
            .measured_at = 1765500000,
            .latitude = 21.0285,
            .longitude = 105.8542,
            .altitude_m = 60.0,
            .speed_m_s = 12.0,
            .temperature_c = 28.0,
            .humidity_pct = 64.0,
            .air_quality_index = 36,
            .battery_pct = 92.0,
            .remaining_range_m = 4600.0,
        };
        strcpy(t.device_id, dev_id);
        strcpy(t.operating_state, "FLYING");
        assert(proto_encode_telemetry(rbody + PROTO_REPORT_CURSOR_SIZE,
                                      PROTO_TELEMETRY_BODY_SIZE, &t) == PROTO_TELEMETRY_BODY_SIZE);
        body_len += PROTO_TELEMETRY_BODY_SIZE;
    }
    uint8_t out[256];
    size_t n = proto_encode_message(out, sizeof(out), PROTO_OP_REPORT_ROWS,
                                    req_id, rbody, body_len);
    send_frame(peer, out, n);
}

static void on_server_frame(const uint8_t *payload, size_t len, void *ctx)
{
    int peer = *(int *)ctx;
    struct proto_header hdr;
    const uint8_t *body = NULL;
    size_t body_len = 0;
    assert(proto_decode_message(payload, len, &hdr, &body, &body_len) == 0);

    if (memcmp(hdr.opcode, PROTO_OP_PING, 4) == 0) {
        uint8_t out[16];
        size_t n = proto_encode_message(out, sizeof(out), PROTO_OP_PONG, hdr.request_id, NULL, 0);
        send_frame(peer, out, n);
    } else if (memcmp(hdr.opcode, PROTO_OP_REGISTER, 4) == 0) {
        if (strcmp((const char *)body, "dup") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_CONFLICT, "exists");
        } else if (strcmp((const char *)body, "inv") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_INVALID, NULL);
        } else if (strcmp((const char *)body, "err") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_INTERNAL, "db fail");
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_LOGIN, 4) == 0) {
        if (strcmp((const char *)body, "bad") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_UNAUTHORIZED, NULL);
        } else if (strcmp((const char *)body, "err") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_INTERNAL, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_PASSWD, 4) == 0) {
        if (strcmp((const char *)body, "wrong") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_FORBIDDEN, NULL);
        } else if (strcmp((const char *)body, "expired") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_UNAUTHORIZED, NULL);
        } else if (strcmp((const char *)body, "err") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_INVALID, "short");
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_LIST, 4) == 0) {
        respond_status(peer, hdr.request_id, PROTO_OK, "SIM-01:Drone%2001:ONLINE");
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_ADD, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_DEV_UPDATE, 4) == 0) {
        if (strcmp((const char *)body, "CONFLICT") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_CONFLICT, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_DELETE, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_DEV_GET, 4) == 0) {
        if (strncmp((const char *)body, "FORBID", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_FORBIDDEN, NULL);
        } else if (strncmp((const char *)body, "UNAUTH", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_UNAUTHORIZED, NULL);
        } else if (memcmp(hdr.opcode, PROTO_OP_DEV_GET, 4) == 0) {
            respond_status(peer, hdr.request_id, PROTO_OK, "SIM-01|Drone 01|ONLINE|ON");
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_POWER, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_DEV_CONTROL, 4) == 0) {
        if (strncmp((const char *)body, "OFFLINE", 7) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_OFFLINE, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_WP_LIST, 4) == 0) {
        if (strncmp((const char *)body, "EMPTY", 5) == 0) {
            respond_status(peer, hdr.request_id, PROTO_OK, "");
        } else if (strncmp((const char *)body, "BADWP", 5) == 0) {
            respond_status(peer, hdr.request_id, PROTO_OK, "not_a_wp");
        } else if (strncmp((const char *)body, "FORBID", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_FORBIDDEN, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, "2,21.031,105.856;1,21.0285,105.8542");
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_WP_ADD, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_WP_UPDATE, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_WP_DELETE, 4) == 0) {
        if (strncmp((const char *)body, "FORBID", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_FORBIDDEN, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_REPORT_LATEST, 4) == 0) {
        if (strncmp((const char *)body, "EMPTY", 5) == 0) {
            send_report_rows(peer, hdr.request_id, "EMPTY", 0, 0);
        } else if (strncmp((const char *)body, "FORBID", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_FORBIDDEN, NULL);
        } else if (strncmp((const char *)body, "UNAUTH", 6) == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_UNAUTHORIZED, NULL);
        } else if (strncmp((const char *)body, "MISMATCH", 8) == 0) {
            send_report_rows(peer, hdr.request_id, "OTHER-01", 0, 1);
        } else {
            send_report_rows(peer, hdr.request_id, "SIM-01", 0, 1);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_REPORT_HISTORY, 4) == 0) {
        uint64_t cursor = body[PROTO_DEVICE_ID_MAX + 7];
        if (strncmp((const char *)body, "EMPTY", 5) == 0) {
            send_report_rows(peer, hdr.request_id, "EMPTY", 0, 0);
        } else if (cursor == 0) {
            send_report_rows(peer, hdr.request_id, "SIM-01", 42, 1);
        } else {
            send_report_rows(peer, hdr.request_id, "SIM-01", 0, 1);
        }
    } else {
        respond_status(peer, hdr.request_id, PROTO_OK, NULL);
    }
}

struct mock_app_server {
    int listener;
    int max_clients;
};

static void *run_mock_server(void *arg)
{
    struct mock_app_server *srv = arg;
    for (int c = 0; c < srv->max_clients; ++c) {
        int peer = accept(srv->listener, NULL, NULL);
        if (peer < 0) break;
        struct frame_reader reader = {0};
        uint8_t buf[4096];
        for (;;) {
            ssize_t n = recv(peer, buf, sizeof(buf), 0);
            if (n <= 0) break;
            assert(frame_feed(&reader, buf, (size_t)n, on_server_frame, &peer) == 0);
        }
        close(peer);
    }
    return NULL;
}

static void test_client_app_operations_and_errors(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_app_server srv = {.listener = listener, .max_clients = 1};
    pthread_t th;
    assert(pthread_create(&th, NULL, run_mock_server, &srv) == 0);

    struct client_app app;
    client_app_init(&app, "127.0.0.1", port, 2000);

    /* Validation & account errors */
    assert(!client_app_register(&app, "", "pass"));
    assert(!client_app_login(&app, "", "pass"));
    assert(client_app_ping(&app));
    assert(!client_app_register(&app, "dup", "password123"));
    assert(!client_app_register(&app, "inv", "password123"));
    assert(!client_app_register(&app, "err", "password123"));
    assert(client_app_register(&app, "pilot_1", "password123"));

    assert(!client_app_login(&app, "bad", "password123"));
    assert(!client_app_login(&app, "err", "password123"));
    assert(client_app_login(&app, "pilot_1", "password123"));
    assert(app.logged_in && strcmp(app.username, "pilot_1") == 0);

    /* Device CRUD + errors */
    assert(!client_app_add_device(&app, "", "bad"));
    assert(!client_app_add_device(&app, "CONFLICT", "dup"));
    assert(client_app_add_device(&app, "SIM-01", "Drone 01"));
    assert(client_app_list_devices(&app) && app.device_count == 1);
    assert(strcmp(app.devices[0].name, "Drone 01") == 0);
    assert(!client_app_update_device(&app, "", "x"));
    assert(!client_app_update_device(&app, "CONFLICT", "x"));
    assert(client_app_update_device(&app, "SIM-01", "Drone 02"));
    assert(!client_app_get_device(&app, ""));
    assert(!client_app_get_device(&app, "FORBID"));
    assert(client_app_get_device(&app, "SIM-01"));
    assert(strstr(app.last_detail, "ONLINE") != NULL);

    /* Control + offline errors */
    assert(!client_app_set_power(&app, "", true));
    assert(!client_app_set_power(&app, "OFFLINE", true));
    assert(client_app_set_power(&app, "SIM-01", true));
    assert(client_app_set_power(&app, "SIM-01", false));
    assert(!client_app_set_controls(&app, "SIM-01", 99.0, 60.0));
    assert(!client_app_set_controls(&app, "OFFLINE", 10.0, 60.0));
    assert(client_app_set_controls(&app, "SIM-01", 12.0, 60.0));

    /* Waypoints + empty/invalid/forbidden */
    assert(!client_app_list_waypoints(&app, ""));
    assert(!client_app_list_waypoints(&app, "FORBID"));
    assert(!client_app_list_waypoints(&app, "BADWP"));
    assert(client_app_list_waypoints(&app, "EMPTY") && app.waypoint_count == 0);
    assert(client_app_list_waypoints(&app, "SIM-01") && app.waypoint_count == 2);
    assert(!client_app_add_waypoint(&app, "SIM-01", 0, 21.0, 105.0));
    assert(!client_app_add_waypoint(&app, "FORBID", 1, 21.0, 105.0));
    assert(client_app_add_waypoint(&app, "SIM-01", 1, 21.0285, 105.8542));
    assert(client_app_update_waypoint(&app, "SIM-01", 1, 21.0290, 105.8545));
    assert(client_app_delete_waypoint(&app, "SIM-01", 2));

    /* Reports: latest, empty, forbidden, mismatch, paginated history */
    assert(!client_app_fetch_latest_report(&app, ""));
    assert(!client_app_fetch_latest_report(&app, "FORBID"));
    assert(!client_app_fetch_latest_report(&app, "MISMATCH"));
    assert(client_app_fetch_latest_report(&app, "EMPTY") && !app.has_latest_report);
    assert(client_app_fetch_latest_report(&app, "SIM-01") && app.has_latest_report);
    assert(!client_app_fetch_report_history(&app, "", 0));
    assert(client_app_fetch_report_history(&app, "EMPTY", 0) && app.history_count == 0);
    assert(client_app_fetch_report_history(&app, "SIM-01", 0) && app.history_count == 1 && app.report_cursor == 42);
    assert(client_app_fetch_report_history(&app, "SIM-01", 42) && app.history_count == 1 && app.report_cursor == 0);

    char formatted[320];
    client_app_format_report(&app.latest_report, formatted, sizeof(formatted));
    assert(strstr(formatted, "AQI 36") != NULL);

    /* Password change & session expiry (UNAUTHORIZED resets logged_in) */
    assert(!client_app_change_password(&app, "password123", "newpass123", "mismatch"));
    assert(!client_app_change_password(&app, "wrong", "newpass123", "newpass123"));
    assert(!client_app_change_password(&app, "err", "newpass123", "newpass123"));
    assert(client_app_change_password(&app, "password123", "newpass123", "newpass123"));
    assert(!client_app_change_password(&app, "expired", "newpass123", "newpass123"));
    assert(!app.logged_in);

    /* Re-login and test UNAUTHORIZED on report & device get */
    assert(client_app_login(&app, "pilot_1", "password123"));
    assert(!client_app_fetch_latest_report(&app, "UNAUTH") && !app.logged_in);
    assert(client_app_login(&app, "pilot_1", "password123"));
    assert(!client_app_delete_device(&app, ""));
    assert(!client_app_delete_device(&app, "FORBID"));
    assert(client_app_delete_device(&app, "SIM-01"));
    assert(client_app_logout(&app) && !app.logged_in);

    client_app_close(&app);
    pthread_join(th, NULL);
    close(listener);
}

static void test_cli_full_menu_and_binary(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_app_server srv = {.listener = listener, .max_clients = 2};
    pthread_t th;
    assert(pthread_create(&th, NULL, run_mock_server, &srv) == 0);

    /* Script exercising EVERY guest & session menu item + invalid inputs + pagination */
    const char *script =
        "abc\n"
        "99\n"
        "3\n"
        "2\npilot_1\npassword123\n"
        "1\npilot_1\npassword123\n"
        "99\n"
        "1\n"
        "2\nSIM-01\nDrone 01\n"
        "3\n\nDrone 02\n"
        "5\n\n"
        "6\n\n9\n"
        "6\n\n1\n"
        "7\n\nnotnum\n60\n"
        "7\n\n12.0\n60.0\n"
        "9\n\nbad\n21.0\n105.0\n"
        "9\n\n1\n21.0285\n105.8542\n"
        "10\n\n1\n21.0290\n105.8545\n"
        "8\n\n"
        "11\n\nbad\n"
        "11\n\n1\n"
        "12\n\n"
        "13\n\ny\n"
        "14\npassword123\nnewpass123\nnewpass123\n"
        "4\n\n"
        "15\n"
        "0\n";
    char in_copy[1024];
    strcpy(in_copy, script);
    char out_buf[16384] = {0};

    FILE *in = fmemopen(in_copy, strlen(in_copy), "r");
    FILE *out = fmemopen(out_buf, sizeof(out_buf) - 1, "w");
    assert(in && out);

    struct client_app app;
    client_app_init(&app, "127.0.0.1", port, 2000);
    assert(client_cli_run(&app, in, out) == 0);
    client_app_close(&app);
    fclose(in);
    fclose(out);

    assert(strstr(out_buf, "PONG") != NULL);
    assert(strstr(out_buf, "SIM-01") != NULL);
    assert(strstr(out_buf, "AQI 36") != NULL);
    assert(strstr(out_buf, "Đã đổi mật khẩu") != NULL);
    assert(strstr(out_buf, "Đã xóa thiết bị SIM-01") != NULL);
    assert(strstr(out_buf, "Đã đăng xuất") != NULL);

    /* Also run the compiled client binary if available (covers src/client/main.c). */
    const char *client_bin = getenv("CLIENT_BIN");
    if (client_bin && access(client_bin, X_OK) == 0) {
        /* 1. Invalid port exits non-zero */
        pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            freopen("/dev/null", "w", stderr);
            execl(client_bin, client_bin, "--port", "99999", (char *)NULL);
            _exit(127);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        assert(WIFEXITED(status) && WEXITSTATUS(status) != 0);

        /* 2. Valid host/port runs PING and exits cleanly */
        int pfd[2];
        assert(pipe(pfd) == 0);
        pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            char port_str[16];
            snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
            close(pfd[1]);
            dup2(pfd[0], STDIN_FILENO);
            close(pfd[0]);
            freopen("/dev/null", "w", stdout);
            execl(client_bin, client_bin, "--host", "127.0.0.1", "--port", port_str, (char *)NULL);
            _exit(127);
        }
        close(pfd[0]);
        const char *ping_exit = "3\n0\n";
        assert(write(pfd[1], ping_exit, strlen(ping_exit)) == (ssize_t)strlen(ping_exit));
        close(pfd[1]);
        waitpid(pid, &status, 0);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    } else {
        /* Satisfy second accept in mock server */
        struct client_transport dummy;
        client_transport_init(&dummy, "127.0.0.1", port, 1000);
        assert(client_transport_connect(&dummy) == CLIENT_TR_OK);
        client_transport_disconnect(&dummy);
    }

    pthread_join(th, NULL);
    close(listener);
}

static void test_client_app_disconnect_paths(void)
{
    uint16_t closed_port = 0;
    int tmp = open_listener(&closed_port);
    close(tmp);

    struct client_app app;
    client_app_init(&app, "127.0.0.1", closed_port, 500);
    assert(!client_app_ping(&app));
    assert(!client_app_register(&app, "pilot_1", "password123"));
    assert(!client_app_login(&app, "pilot_1", "password123"));

    /* Simulate active session losing connection on RESP, RROW, PING, and LOGOUT */
    app.logged_in = true;
    strcpy(app.username, "pilot_1");
    assert(!client_app_list_devices(&app));
    assert(!client_app_fetch_latest_report(&app, "SIM-01"));
    assert(!client_app_logout(&app));
    assert(!app.logged_in);
    client_app_close(&app);
}

int main(void)
{
    test_client_app_operations_and_errors();
    test_cli_full_menu_and_binary();
    test_client_app_disconnect_paths();
    puts("PASS: client_app operations, error paths, and full CLI workflow");
    return 0;
}
