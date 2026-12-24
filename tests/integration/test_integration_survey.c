#define _POSIX_C_SOURCE 200809L
#include "../../src/client/codec.h"
#include "../../src/client/transport.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pid_t g_server_pid = 0;
static pid_t g_sim_pid = 0;

static void stop_pid(pid_t *pid)
{
    if (*pid > 0) {
        kill(*pid, SIGTERM);
        waitpid(*pid, NULL, 0);
        *pid = 0;
    }
}

static void cleanup_all(void)
{
    stop_pid(&g_sim_pid);
    stop_pid(&g_server_pid);
}

static uint16_t pick_free_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    uint16_t port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

static FILE *launch_and_wait(const char *binary, char *const args[],
                             pid_t *out_pid, const char *expected_substr)
{
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execv(binary, args);
        perror(binary);
        _exit(127);
    }
    close(pipefd[1]);
    *out_pid = pid;
    FILE *log = fdopen(pipefd[0], "r");
    assert(log != NULL);
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), log)) {
        if (strstr(line, expected_substr) != NULL) {
            found = 1;
            break;
        }
    }
    assert(found);
    return log;
}

static FILE *start_server(const char *binary, uint16_t port, const char *db_path)
{
    char port_str[16], expected[64];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    snprintf(expected, sizeof(expected), "Listening on 127.0.0.1:%u", (unsigned)port);
    char *args[] = {
        (char *)binary, "--host", "127.0.0.1", "--port", port_str, "--db", (char *)db_path, NULL
    };
    return launch_and_wait(binary, args, &g_server_pid, expected);
}

static FILE *start_simulator(const char *binary, uint16_t port, const char *device_id)
{
    char port_str[16], expected[64];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    snprintf(expected, sizeof(expected), "Connected to 127.0.0.1:%u", (unsigned)port);
    char *args[] = {
        (char *)binary, "--host", "127.0.0.1", "--port", port_str,
        "--device-id", (char *)device_id, NULL
    };
    return launch_and_wait(binary, args, &g_sim_pid, expected);
}

static void expect_resp(struct client_transport *tr, enum proto_status expected,
                        const char opcode[PROTO_OPCODE_SIZE],
                        const uint8_t *body, size_t body_len,
                        char *detail, size_t detail_cap)
{
    struct client_reply reply;
    assert(client_transport_request(tr, opcode, body, body_len, &reply) == CLIENT_TR_OK);
    assert(memcmp(reply.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0);
    enum proto_status status = PROTO_ERR_INTERNAL;
    assert(proto_decode_response(reply.body, reply.body_len, &status, detail, detail_cap) == 0);
    assert(status == expected);
}

static size_t expect_rows(struct client_transport *tr, const char opcode[PROTO_OPCODE_SIZE],
                          const uint8_t *body, size_t body_len,
                          struct proto_telemetry *out_rows, size_t max_rows)
{
    struct client_reply reply;
    assert(client_transport_request(tr, opcode, body, body_len, &reply) == CLIENT_TR_OK);
    assert(memcmp(reply.opcode, PROTO_OP_REPORT_ROWS, PROTO_OPCODE_SIZE) == 0);
    uint64_t next_cursor = 0;
    size_t count = 0;
    assert(client_decode_report_rows(reply.body, reply.body_len, &next_cursor,
                                     out_rows, max_rows, &count) == 0);
    return count;
}

static void sleep_ms(int ms)
{
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static void wait_for_online(struct client_transport *tr, const char *device_id)
{
    uint8_t body[PROTO_DEVICE_ID_MAX];
    assert(client_encode_device_id(body, sizeof(body), device_id) == sizeof(body));
    for (int i = 0; i < 50; ++i) {
        char detail[512] = {0};
        expect_resp(tr, PROTO_OK, PROTO_OP_DEV_GET, body, sizeof(body), detail, sizeof(detail));
        if (strstr(detail, "|ONLINE|") != NULL) return;
        sleep_ms(200);
    }
    assert(0 && "Device did not come ONLINE in time");
}

static void wait_for_state(struct client_transport *tr, const char *device_id,
                           const char *expected_state, double expected_speed, double expected_alt)
{
    uint8_t body[PROTO_DEVICE_ID_MAX];
    assert(client_encode_device_id(body, sizeof(body), device_id) == sizeof(body));
    for (int i = 0; i < 60; ++i) {
        struct proto_telemetry rows[4];
        size_t n = expect_rows(tr, PROTO_OP_REPORT_LATEST, body, sizeof(body), rows, 4);
        if (n > 0 && strcmp(rows[0].device_id, device_id) == 0 &&
            strcmp(rows[0].operating_state, expected_state) == 0) {
            if (expected_speed < 0.0 ||
                (fabs(rows[0].speed_m_s - expected_speed) < 0.1 &&
                 fabs(rows[0].altitude_m - expected_alt) < 0.1)) {
                return;
            }
        }
        sleep_ms(200);
    }
    assert(0 && "Expected telemetry state was not reported in time");
}

static void expect_nonzero_exit(const char *binary, char *const args[])
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);
        execv(binary, args);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    assert(WIFEXITED(status) && WEXITSTATUS(status) != 0);
}

int main(int argc, char *argv[])
{
    assert(argc == 3);
    atexit(cleanup_all);
    alarm(60);

    /* Exercise CLI validation and connect-failure paths for server and simulator. */
    char *srv_no_args[] = {argv[1], NULL};
    char *srv_bad_port[] = {argv[1], "--port", "99999", NULL};
    char *srv_bad_host[] = {argv[1], "--host", "999.999.999.999", "--port", "9000", NULL};
    expect_nonzero_exit(argv[1], srv_no_args);
    expect_nonzero_exit(argv[1], srv_bad_port);
    expect_nonzero_exit(argv[1], srv_bad_host);

    uint16_t closed_port = pick_free_port();
    char closed_port_str[16];
    snprintf(closed_port_str, sizeof(closed_port_str), "%u", (unsigned)closed_port);
    char *sim_no_args[] = {argv[2], NULL};
    char *sim_bad_port[] = {argv[2], "--port", "0", NULL};
    char *sim_bad_host[] = {argv[2], "--host", "bad_ip", "--port", "9000", NULL};
    char *sim_refused[] = {argv[2], "--host", "127.0.0.1", "--port", closed_port_str, NULL};
    expect_nonzero_exit(argv[2], sim_no_args);
    expect_nonzero_exit(argv[2], sim_bad_port);
    expect_nonzero_exit(argv[2], sim_bad_host);
    expect_nonzero_exit(argv[2], sim_refused);

    char dir_tmpl[] = "/tmp/flying_survey_e2e_XXXXXX";
    assert(mkdtemp(dir_tmpl) != NULL);
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "%s/survey.db", dir_tmpl);

    uint8_t body[128];
    char detail[1024];
    struct proto_telemetry rows[PROTO_REPORT_PAGE_SIZE];

    /* Phase 1: Register, login, device CRUD, access control, waypoint CRUD */
    uint16_t port = pick_free_port();
    FILE *srv_log = start_server(argv[1], port, db_path);

    struct client_transport owner, stranger;
    client_transport_init(&owner, "127.0.0.1", port, 5000);
    client_transport_init(&stranger, "127.0.0.1", port, 5000);

    size_t n = client_encode_account_fields(body, sizeof(body), "pilot_1", "password_123");
    expect_resp(&owner, PROTO_OK, PROTO_OP_REGISTER, body, n, NULL, 0);
    expect_resp(&owner, PROTO_OK, PROTO_OP_LOGIN, body, n, NULL, 0);

    n = client_encode_account_fields(body, sizeof(body), "pilot_2", "password_123");
    expect_resp(&stranger, PROTO_OK, PROTO_OP_REGISTER, body, n, NULL, 0);
    n = client_encode_device_id(body, sizeof(body), "SIM-01");
    expect_resp(&stranger, PROTO_ERR_UNAUTHORIZED, PROTO_OP_REPORT_LATEST, body, n, NULL, 0);
    n = client_encode_account_fields(body, sizeof(body), "pilot_2", "password_123");
    expect_resp(&stranger, PROTO_OK, PROTO_OP_LOGIN, body, n, NULL, 0);

    n = client_encode_device_fields(body, sizeof(body), "SIM-01", "Hanoi Drone");
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_ADD, body, n, NULL, 0);
    n = client_encode_device_fields(body, sizeof(body), "SIM-TMP", "Temp Drone");
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_ADD, body, n, NULL, 0);
    n = client_encode_device_fields(body, sizeof(body), "SIM-01", "Hanoi Drone v2");
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_UPDATE, body, n, NULL, 0);

    n = client_encode_device_id(body, sizeof(body), "SIM-01");
    expect_resp(&stranger, PROTO_ERR_FORBIDDEN, PROTO_OP_DEV_GET, body, n, NULL, 0);
    n = client_encode_power_command(body, sizeof(body), "SIM-01", true);
    expect_resp(&stranger, PROTO_ERR_FORBIDDEN, PROTO_OP_DEV_POWER, body, n, NULL, 0);
    n = client_encode_report_history(body, sizeof(body), "SIM-01", 0);
    expect_resp(&stranger, PROTO_ERR_FORBIDDEN, PROTO_OP_REPORT_HISTORY, body, n, NULL, 0);

    n = client_encode_device_id(body, sizeof(body), "SIM-01");
    assert(expect_rows(&owner, PROTO_OP_REPORT_LATEST, body, n, rows, 4) == 0);

    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_LIST, NULL, 0, detail, sizeof(detail));
    struct client_device_summary devs[8];
    size_t dev_count = 0;
    assert(client_parse_device_list(detail, devs, 8, &dev_count) == 0 && dev_count == 2);

    struct client_waypoint wp = {.position = 2, .latitude = 21.0310, .longitude = 105.8565};
    strcpy(wp.device_id, "SIM-01");
    n = client_encode_waypoint(body, sizeof(body), &wp);
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_ADD, body, n, NULL, 0);
    wp.position = 1; wp.latitude = 21.0285; wp.longitude = 105.8542;
    n = client_encode_waypoint(body, sizeof(body), &wp);
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_ADD, body, n, NULL, 0);
    wp.position = 3; wp.latitude = 21.0330; wp.longitude = 105.8520;
    n = client_encode_waypoint(body, sizeof(body), &wp);
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_ADD, body, n, NULL, 0);
    wp.position = 2; wp.latitude = 21.0315; wp.longitude = 105.8570;
    n = client_encode_waypoint(body, sizeof(body), &wp);
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_UPDATE, body, n, NULL, 0);
    wp.position = 3; wp.latitude = 0.0; wp.longitude = 0.0;
    n = client_encode_waypoint(body, sizeof(body), &wp);
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_DELETE, body, n, NULL, 0);

    n = client_encode_device_id(body, sizeof(body), "SIM-01");
    expect_resp(&owner, PROTO_OK, PROTO_OP_WP_LIST, body, n, detail, sizeof(detail));
    struct client_waypoint wps[8];
    size_t wp_count = 0;
    assert(client_parse_waypoint_list("SIM-01", detail, wps, 8, &wp_count) == 0);
    assert(wp_count == 2 && wps[0].position == 1 && wps[1].position == 2);

    n = client_encode_power_command(body, sizeof(body), "SIM-01", true);
    expect_resp(&owner, PROTO_ERR_OFFLINE, PROTO_OP_DEV_POWER, body, n, NULL, 0);
    n = client_encode_device_id(body, sizeof(body), "SIM-TMP");
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_DELETE, body, n, NULL, 0);

    client_transport_disconnect(&owner);
    client_transport_disconnect(&stranger);
    stop_pid(&g_server_pid);
    fclose(srv_log);

    /* Phase 2: Restart server, verify restored route, run simulator & remote control */
    port = pick_free_port();
    srv_log = start_server(argv[1], port, db_path);
    client_transport_init(&owner, "127.0.0.1", port, 5000);

    n = client_encode_account_fields(body, sizeof(body), "pilot_1", "password_123");
    expect_resp(&owner, PROTO_OK, PROTO_OP_LOGIN, body, n, NULL, 0);
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_LIST, NULL, 0, detail, sizeof(detail));
    assert(client_parse_device_list(detail, devs, 8, &dev_count) == 0 && dev_count == 1);
    assert(strcmp(devs[0].id, "SIM-01") == 0);

    FILE *sim_log = start_simulator(argv[2], port, "SIM-01");
    wait_for_online(&owner, "SIM-01");
    wait_for_state(&owner, "SIM-01", "OFF", -1.0, -1.0);

    n = client_encode_control_command(body, sizeof(body), "SIM-01", 18.0, 5.0);
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_CONTROL, body, n, NULL, 0);
    n = client_encode_power_command(body, sizeof(body), "SIM-01", true);
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_POWER, body, n, NULL, 0);
    wait_for_state(&owner, "SIM-01", "FLYING", 18.0, 5.0);

    n = client_encode_power_command(body, sizeof(body), "SIM-01", false);
    expect_resp(&owner, PROTO_OK, PROTO_OP_DEV_POWER, body, n, NULL, 0);
    wait_for_state(&owner, "SIM-01", "OFF", -1.0, -1.0);

    stop_pid(&g_sim_pid);
    fclose(sim_log);
    client_transport_disconnect(&owner);
    stop_pid(&g_server_pid);
    fclose(srv_log);

    /* Phase 3: Restart server again and verify telemetry history persisted in SQLite */
    port = pick_free_port();
    srv_log = start_server(argv[1], port, db_path);
    client_transport_init(&owner, "127.0.0.1", port, 5000);
    n = client_encode_account_fields(body, sizeof(body), "pilot_1", "password_123");
    expect_resp(&owner, PROTO_OK, PROTO_OP_LOGIN, body, n, NULL, 0);
    n = client_encode_report_history(body, sizeof(body), "SIM-01", 0);
    size_t rcount = expect_rows(&owner, PROTO_OP_REPORT_HISTORY, body, n, rows, PROTO_REPORT_PAGE_SIZE);
    assert(rcount >= 2);
    assert(strcmp(rows[0].operating_state, "OFF") == 0);
    int saw_flying = 0;
    for (size_t i = 0; i < rcount; ++i) {
        assert(strcmp(rows[i].device_id, "SIM-01") == 0);
        if (strcmp(rows[i].operating_state, "FLYING") == 0) saw_flying = 1;
    }
    assert(saw_flying);

    client_transport_disconnect(&owner);
    stop_pid(&g_server_pid);
    fclose(srv_log);

    unlink(db_path);
    rmdir(dir_tmpl);
    puts("PASS: E2E device CRUD, waypoints, simulator control, telemetry, and SQLite persistence");
    return 0;
}
