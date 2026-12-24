#define _POSIX_C_SOURCE 200809L
#include "../src/client/cli.h"
#include "../src/client/client_app.h"
#include "../src/common/frame.h"
#include "../src/common/protocol.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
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
    assert(listen(fd, 4) == 0);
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

struct mock_app_server {
    int listener;
    bool stop_after_one_client;
};

static void respond_status(int peer, uint32_t req_id, enum proto_status st, const char *detail)
{
    uint8_t payload[512];
    size_t n = proto_encode_response(payload, sizeof(payload), req_id, st, detail);
    assert(n > 0);
    send_frame(peer, payload, n);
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
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_LOGIN, 4) == 0) {
        if (strcmp((const char *)body, "bad") == 0) {
            respond_status(peer, hdr.request_id, PROTO_ERR_UNAUTHORIZED, NULL);
        } else {
            respond_status(peer, hdr.request_id, PROTO_OK, NULL);
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_LIST, 4) == 0) {
        respond_status(peer, hdr.request_id, PROTO_OK, "SIM-01:Drone%2001:ONLINE");
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_GET, 4) == 0) {
        respond_status(peer, hdr.request_id, PROTO_OK, "SIM-01|Drone 01|ONLINE|ON");
    } else if (memcmp(hdr.opcode, PROTO_OP_WP_LIST, 4) == 0) {
        respond_status(peer, hdr.request_id, PROTO_OK, "2,21.031,105.856;1,21.0285,105.8542");
    } else if (memcmp(hdr.opcode, PROTO_OP_REPORT_LATEST, 4) == 0 ||
               memcmp(hdr.opcode, PROTO_OP_REPORT_HISTORY, 4) == 0) {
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
        strcpy(t.device_id, "SIM-01");
        strcpy(t.operating_state, "FLYING");
        uint8_t rbody[PROTO_REPORT_CURSOR_SIZE + PROTO_TELEMETRY_BODY_SIZE] = {0};
        assert(proto_encode_telemetry(rbody + PROTO_REPORT_CURSOR_SIZE,
                                      PROTO_TELEMETRY_BODY_SIZE, &t) == PROTO_TELEMETRY_BODY_SIZE);
        uint8_t out[256];
        size_t n = proto_encode_message(out, sizeof(out), PROTO_OP_REPORT_ROWS,
                                        hdr.request_id, rbody, sizeof(rbody));
        send_frame(peer, out, n);
    } else {
        respond_status(peer, hdr.request_id, PROTO_OK, NULL);
    }
}

static void *run_mock_server(void *arg)
{
    struct mock_app_server *srv = arg;
    int peer = accept(srv->listener, NULL, NULL);
    if (peer < 0) return NULL;
    struct frame_reader reader = {0};
    uint8_t buf[4096];
    for (;;) {
        ssize_t n = recv(peer, buf, sizeof(buf), 0);
        if (n <= 0) break;
        assert(frame_feed(&reader, buf, (size_t)n, on_server_frame, &peer) == 0);
    }
    close(peer);
    return NULL;
}

static void test_client_app_operations(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_app_server srv = {.listener = listener, .stop_after_one_client = true};
    pthread_t th;
    assert(pthread_create(&th, NULL, run_mock_server, &srv) == 0);

    struct client_app app;
    client_app_init(&app, "127.0.0.1", port, 2000);

    assert(client_app_ping(&app));
    assert(!client_app_register(&app, "dup", "password123"));
    assert(client_app_register(&app, "pilot_1", "password123"));
    assert(!client_app_login(&app, "bad", "password123"));
    assert(client_app_login(&app, "pilot_1", "password123"));
    assert(app.logged_in && strcmp(app.username, "pilot_1") == 0);

    assert(client_app_add_device(&app, "SIM-01", "Drone 01"));
    assert(client_app_list_devices(&app) && app.device_count == 1);
    assert(strcmp(app.devices[0].name, "Drone 01") == 0);
    assert(client_app_update_device(&app, "SIM-01", "Drone 02"));
    assert(client_app_get_device(&app, "SIM-01"));
    assert(strstr(app.last_detail, "ONLINE") != NULL);

    assert(client_app_set_power(&app, "SIM-01", true));
    assert(client_app_set_controls(&app, "SIM-01", 12.0, 60.0));
    assert(!client_app_set_controls(&app, "SIM-01", 99.0, 60.0));

    assert(client_app_add_waypoint(&app, "SIM-01", 1, 21.0285, 105.8542));
    assert(client_app_update_waypoint(&app, "SIM-01", 1, 21.0290, 105.8545));
    assert(client_app_list_waypoints(&app, "SIM-01") && app.waypoint_count == 2);
    assert(app.waypoints[0].position == 1 && app.waypoints[1].position == 2);
    assert(client_app_delete_waypoint(&app, "SIM-01", 2));

    assert(client_app_fetch_latest_report(&app, "SIM-01") && app.has_latest_report);
    assert(app.latest_report.air_quality_index == 36);
    assert(client_app_fetch_report_history(&app, "SIM-01", 0) && app.history_count == 1);

    char formatted[320];
    client_app_format_report(&app.latest_report, formatted, sizeof(formatted));
    assert(strstr(formatted, "AQI 36") != NULL);

    assert(!client_app_change_password(&app, "password123", "newpass123", "mismatch"));
    assert(client_app_change_password(&app, "password123", "newpass123", "newpass123"));
    assert(client_app_delete_device(&app, "SIM-01"));
    assert(client_app_logout(&app) && !app.logged_in);

    client_app_close(&app);
    pthread_join(th, NULL);
    close(listener);
}

static void test_cli_scripted_session(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_app_server srv = {.listener = listener, .stop_after_one_client = true};
    pthread_t th;
    assert(pthread_create(&th, NULL, run_mock_server, &srv) == 0);

    const char *script =
        "3\n"
        "2\npilot_1\npassword123\n"
        "1\npilot_1\npassword123\n"
        "2\nSIM-01\nDrone 01\n"
        "1\n"
        "5\n\n"
        "6\n\n1\n"
        "7\n\n12.0\n60.0\n"
        "9\n\n1\n21.0285\n105.8542\n"
        "8\n\n"
        "12\n\n"
        "13\n\n"
        "15\n"
        "0\n";
    char in_copy[512];
    strcpy(in_copy, script);
    char out_buf[8192] = {0};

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
    assert(strstr(out_buf, "Đã đăng xuất") != NULL);

    pthread_join(th, NULL);
    close(listener);
}

int main(void)
{
    test_client_app_operations();
    test_cli_scripted_session();
    puts("PASS: client_app operations and scripted CLI workflow");
    return 0;
}
