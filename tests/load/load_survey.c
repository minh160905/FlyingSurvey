#define _POSIX_C_SOURCE 200809L
#include "../../src/client/codec.h"
#include "../../src/client/transport.h"
#include "../../src/common/frame.h"
#include "../../src/common/protocol.h"

#include <arpa/inet.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pid_t g_server_pid = 0;

static void stop_server(void)
{
    if (g_server_pid > 0) {
        kill(g_server_pid, SIGTERM);
        waitpid(g_server_pid, NULL, 0);
        g_server_pid = 0;
    }
}

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static uint16_t pick_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(fd, (struct sockaddr *)&addr, sizeof(addr));
    socklen_t len = sizeof(addr);
    getsockname(fd, (struct sockaddr *)&addr, &len);
    uint16_t port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

struct sim_worker_arg {
    uint16_t port;
    int index;
    double end_time;
    size_t sent_reports;
    size_t errors;
};

static void *sim_worker(void *arg)
{
    struct sim_worker_arg *w = arg;
    struct client_transport tr;
    client_transport_init(&tr, "127.0.0.1", w->port, 3000);
    if (client_transport_connect(&tr) != CLIENT_TR_OK) {
        w->errors++;
        return NULL;
    }

    char dev_id[PROTO_DEVICE_ID_MAX];
    snprintf(dev_id, sizeof(dev_id), "LOAD-%02d", w->index);

    struct proto_telemetry t = {
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 50.0,
        .speed_m_s = 12.0,
        .temperature_c = 28.0,
        .humidity_pct = 62.0,
        .air_quality_index = 35,
        .battery_pct = 90.0,
        .remaining_range_m = 4500.0,
    };
    strcpy(t.device_id, dev_id);
    strcpy(t.operating_state, "FLYING");

    while (now_sec() < w->end_time) {
        t.measured_at = (int64_t)time(NULL);
        uint8_t tbody[PROTO_TELEMETRY_BODY_SIZE];
        proto_encode_telemetry(tbody, sizeof(tbody), &t);
        uint8_t payload[256], wire[256];
        size_t plen = proto_encode_message(payload, sizeof(payload), PROTO_OP_TELEMETRY, 0, tbody, sizeof(tbody));
        size_t wlen = frame_encode(wire, sizeof(wire), payload, plen);
        size_t sent = 0;
        int ok = 1;
        while (sent < wlen) {
            ssize_t n = send(tr.fd, wire + sent, wlen - sent, MSG_NOSIGNAL);
            if (n <= 0) {
                ok = 0;
                break;
            }
            sent += (size_t)n;
        }
        if (!ok) {
            w->errors++;
            break;
        }
        w->sent_reports++;
        struct timespec nap = {.tv_sec = 0, .tv_nsec = 500000000L};
        nanosleep(&nap, NULL);
    }

    client_transport_disconnect(&tr);
    return NULL;
}

struct client_worker_arg {
    uint16_t port;
    int index;
    int total_sims;
    double end_time;
    double *latencies_ms;
    size_t latency_cap;
    size_t count;
    size_t errors;
};

static void *client_worker(void *arg)
{
    struct client_worker_arg *w = arg;
    struct client_transport tr;
    client_transport_init(&tr, "127.0.0.1", w->port, 3000);

    uint8_t body[128];
    size_t n = client_encode_account_fields(body, sizeof(body), "load_owner", "load_password");
    struct client_reply reply;
    if (client_transport_request(&tr, PROTO_OP_LOGIN, body, n, &reply) != CLIENT_TR_OK) {
        w->errors++;
        return NULL;
    }

    int iter = 0;
    while (now_sec() < w->end_time) {
        char dev_id[PROTO_DEVICE_ID_MAX];
        snprintf(dev_id, sizeof(dev_id), "LOAD-%02d", (w->index + iter++) % w->total_sims);
        n = client_encode_device_id(body, sizeof(body), dev_id);
        double t0 = now_sec();
        enum client_transport_err err = client_transport_request(&tr, PROTO_OP_REPORT_LATEST, body, n, &reply);
        double dt_ms = (now_sec() - t0) * 1000.0;
        if (err == CLIENT_TR_OK) {
            if (w->count < w->latency_cap) {
                w->latencies_ms[w->count++] = dt_ms;
            }
        } else {
            w->errors++;
        }
        struct timespec nap = {.tv_sec = 0, .tv_nsec = 100000000L};
        nanosleep(&nap, NULL);
    }

    client_transport_disconnect(&tr);
    return NULL;
}

static int cmp_double(const void *a, const void *b)
{
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double percentile(const double *sorted, size_t n, double pct)
{
    if (n == 0) return 0.0;
    size_t idx = (size_t)((pct / 100.0) * (double)(n - 1));
    return sorted[idx];
}

int main(int argc, char *argv[])
{
    signal(SIGPIPE, SIG_IGN);
    const char *server_bin = "./bin/server";
    int simulators = 10;
    int clients = 5;
    int duration = 5;

    const struct option opts[] = {
        {"server", required_argument, NULL, 's'},
        {"simulators", required_argument, NULL, 'm'},
        {"clients", required_argument, NULL, 'c'},
        {"duration", required_argument, NULL, 'd'},
        {0, 0, NULL, 0},
    };
    int opt;
    while ((opt = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        if (opt == 's') server_bin = optarg;
        else if (opt == 'm') simulators = atoi(optarg);
        else if (opt == 'c') clients = atoi(optarg);
        else if (opt == 'd') duration = atoi(optarg);
    }
    if (simulators < 1) simulators = 1;
    if (simulators > 40) simulators = 40;
    if (clients < 1) clients = 1;
    if (clients > 20) clients = 20;
    if (duration < 1) duration = 1;

    atexit(stop_server);
    char dir_tmpl[] = "/tmp/flying_load_XXXXXX";
    if (!mkdtemp(dir_tmpl)) return EXIT_FAILURE;
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "%s/load.db", dir_tmpl);

    uint16_t port = pick_port();
    int pipefd[2];
    if (pipe(pipefd) != 0) return EXIT_FAILURE;
    pid_t pid = fork();
    if (pid == 0) {
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execl(server_bin, server_bin, "--host", "127.0.0.1", "--port", port_str,
              "--db", db_path, (char *)NULL);
        _exit(127);
    }
    close(pipefd[1]);
    g_server_pid = pid;
    FILE *log = fdopen(pipefd[0], "r");
    char line[256];
    while (fgets(line, sizeof(line), log)) {
        if (strstr(line, "Listening on ") != NULL) break;
    }

    /* Seed one owner account and N devices */
    struct client_transport setup;
    client_transport_init(&setup, "127.0.0.1", port, 5000);
    uint8_t body[128];
    struct client_reply reply;
    size_t n = client_encode_account_fields(body, sizeof(body), "load_owner", "load_password");
    client_transport_request(&setup, PROTO_OP_REGISTER, body, n, &reply);
    client_transport_request(&setup, PROTO_OP_LOGIN, body, n, &reply);
    for (int i = 0; i < simulators; ++i) {
        char dev_id[PROTO_DEVICE_ID_MAX];
        snprintf(dev_id, sizeof(dev_id), "LOAD-%02d", i);
        n = client_encode_device_fields(body, sizeof(body), dev_id, dev_id);
        client_transport_request(&setup, PROTO_OP_DEV_ADD, body, n, &reply);
    }
    client_transport_disconnect(&setup);

    double end_time = now_sec() + (double)duration;
    struct sim_worker_arg *sim_args = calloc((size_t)simulators, sizeof(*sim_args));
    pthread_t *sim_threads = calloc((size_t)simulators, sizeof(*sim_threads));
    for (int i = 0; i < simulators; ++i) {
        sim_args[i] = (struct sim_worker_arg){.port = port, .index = i, .end_time = end_time};
        pthread_create(&sim_threads[i], NULL, sim_worker, &sim_args[i]);
    }

    size_t cap_per_client = (size_t)duration * 20 + 64;
    struct client_worker_arg *cli_args = calloc((size_t)clients, sizeof(*cli_args));
    pthread_t *cli_threads = calloc((size_t)clients, sizeof(*cli_threads));
    for (int i = 0; i < clients; ++i) {
        cli_args[i] = (struct client_worker_arg){
            .port = port, .index = i, .total_sims = simulators, .end_time = end_time,
            .latencies_ms = calloc(cap_per_client, sizeof(double)),
            .latency_cap = cap_per_client,
        };
        pthread_create(&cli_threads[i], NULL, client_worker, &cli_args[i]);
    }

    size_t total_reports = 0, total_errors = 0, total_reqs = 0;
    for (int i = 0; i < simulators; ++i) {
        pthread_join(sim_threads[i], NULL);
        total_reports += sim_args[i].sent_reports;
        total_errors += sim_args[i].errors;
    }
    for (int i = 0; i < clients; ++i) {
        pthread_join(cli_threads[i], NULL);
        total_reqs += cli_args[i].count;
        total_errors += cli_args[i].errors;
    }

    double *all_lat = calloc(total_reqs ? total_reqs : 1, sizeof(double));
    size_t pos = 0;
    for (int i = 0; i < clients; ++i) {
        memcpy(all_lat + pos, cli_args[i].latencies_ms, cli_args[i].count * sizeof(double));
        pos += cli_args[i].count;
        free(cli_args[i].latencies_ms);
    }
    qsort(all_lat, total_reqs, sizeof(double), cmp_double);

    stop_server();
    fclose(log);

    long long sqlite_reports = 0;
    sqlite3 *db = NULL;
    if (sqlite3_open(db_path, &db) == SQLITE_OK) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM reports", -1, &stmt, NULL) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) sqlite_reports = sqlite3_column_int64(stmt, 0);
            sqlite3_finalize(stmt);
        }
        sqlite3_close(db);
    }

    double total_ops = (double)(total_reqs + total_reports + total_errors);
    double err_rate = total_ops > 0 ? (double)total_errors / total_ops : 0.0;
    printf("{\n"
           "  \"simulators\": %d,\n"
           "  \"clients\": %d,\n"
           "  \"duration_s\": %d,\n"
           "  \"client_requests\": %zu,\n"
           "  \"telemetry_sent\": %zu,\n"
           "  \"sqlite_reports\": %lld,\n"
           "  \"errors\": %zu,\n"
           "  \"error_rate\": %.4f,\n"
           "  \"latency_ms\": {\"p50\": %.2f, \"p95\": %.2f, \"p99\": %.2f}\n"
           "}\n",
           simulators, clients, duration, total_reqs, total_reports,
           sqlite_reports, total_errors, err_rate,
           percentile(all_lat, total_reqs, 50.0),
           percentile(all_lat, total_reqs, 95.0),
           percentile(all_lat, total_reqs, 99.0));

    free(all_lat);
    free(sim_args);
    free(sim_threads);
    free(cli_args);
    free(cli_threads);
    unlink(db_path);
    rmdir(dir_tmpl);
    if (!total_reqs || !total_reports || sqlite_reports != (long long)total_reports) {
        fprintf(stderr, "Load test failed: missing requests or incomplete SQLite telemetry\n");
        return EXIT_FAILURE;
    }
    return total_errors == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
