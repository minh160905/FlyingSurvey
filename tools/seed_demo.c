#define _POSIX_C_SOURCE 200809L
#include "../src/server/account_tcp.h"
#include "../src/server/survey_db.h"
#include "../src/simulator/telemetry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool add_drone(sqlite3 *db, sqlite3_int64 owner, const char *id,
                      const char *name, int samples, int64_t end)
{
    if (!survey_db_add_device(db, owner, id, name)) return false;
    if (!samples) return true;

    struct sim_drone drone;
    sim_drone_init(&drone, id);
    sim_drone_load_demo_route(&drone);
    struct schedule_waypoint route[SIM_MAX_WAYPOINTS];
    for (size_t i = 0; i < drone.route_len; ++i) {
        route[i] = (struct schedule_waypoint){
            (uint32_t)i + 1, drone.route[i].latitude, drone.route[i].longitude
        };
    }
    if (!survey_db_replace_waypoints(db, id, route, drone.route_len) ||
        !sim_drone_set_power(&drone, true) ||
        !sim_drone_set_controls(&drone, samples > 50 ? 8 : 5, 60)) return false;

    if (sqlite3_exec(db, "BEGIN", NULL, NULL, NULL) != SQLITE_OK) return false;
    for (int i = 0; i < samples; ++i) {
        struct proto_telemetry report;
        sim_drone_step(&drone, 2.0);
        sim_drone_snapshot(&drone, end - 2 * (samples - 1 - i), &report);
        if (!survey_db_store_report(db, &report)) {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            return false;
        }
    }
    return sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK;
}

static bool populate(sqlite3 *db)
{
    struct account_session owner = {0}, guest = {0};
    int64_t end = time(NULL) - 60;
    return account_register(db, "demo_owner", "SurveyDemo01") == ACCOUNT_OK &&
           account_register(db, "demo_guest", "SurveyDemo02") == ACCOUNT_OK &&
           session_login(db, &owner, "demo_owner", "SurveyDemo01") == ACCOUNT_OK &&
           session_login(db, &guest, "demo_guest", "SurveyDemo02") == ACCOUNT_OK &&
           add_drone(db, owner.account_id, "SIM-01", "Hoan Kiem", 105, end) &&
           add_drone(db, owner.account_id, "SIM-02", "Du phong", 0, end) &&
           add_drone(db, guest.account_id, "SIM-03", "Khao sat B", 12, end);
}

int main(int argc, char **argv)
{
    if (argc != 2 || !*argv[1]) {
        fprintf(stderr, "Usage: %s NEW_DATABASE.db\n", argv[0]);
        return 1;
    }
    /* Build privately beside the destination. link() never replaces an existing DB. */
    size_t size = strlen(argv[1]) + sizeof ".XXXXXX";
    char *tmp = malloc(size);
    if (!tmp) return 1;
    snprintf(tmp, size, "%s.XXXXXX", argv[1]);
    int fd = mkstemp(tmp);
    if (fd < 0) {
        perror("seed: mkstemp");
        free(tmp);
        return 1;
    }
    close(fd);
    struct account_tcp service;
    bool ok = account_tcp_open(&service, tmp) == 0;
    if (ok) {
        ok = populate(service.db);
        if (!ok) fprintf(stderr, "seed failed: %s\n", sqlite3_errmsg(service.db));
        if (sqlite3_close(service.db) != SQLITE_OK) ok = false;
    }
    if (ok && link(tmp, argv[1]) != 0) {
        perror(argv[1]);
        ok = false;
    }
    unlink(tmp);
    free(tmp);
    if (!ok) return 1;
    printf("Created %s: 2 accounts, 3 devices, 8 waypoints, 117 reports\n", argv[1]);
    return 0;
}
