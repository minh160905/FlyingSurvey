#include "survey_db.h"

#include <stdio.h>
#include <string.h>

static bool change(sqlite3 *db, const char *sql, const char *id, const char *name, int64_t owner)
{
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;
    bool ok = sqlite3_bind_text(stmt, 1, id, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
              (!name || sqlite3_bind_text(stmt, 2, name, -1, SQLITE_TRANSIENT) == SQLITE_OK) &&
              (!owner || sqlite3_bind_int64(stmt, 2, owner) == SQLITE_OK) &&
              sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

static bool finish(sqlite3 *db, bool ok)
{
    if (ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) return true;
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return false;
}

bool survey_db_load_devices(sqlite3 *db, struct device_registry *devices)
{
    const char *sql = "SELECT d.id,d.owner_id,COALESCE(l.name,d.id) FROM devices d "
                      "LEFT JOIN device_labels l ON l.device_id=d.id";
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(stmt, 0);
        const char *name = (const char *)sqlite3_column_text(stmt, 2);
        if (device_add(devices, sqlite3_column_int64(stmt, 1), id, name) != DEVICE_OK) break;
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool survey_db_rename_device(sqlite3 *db, const char *id, const char *name)
{
    return change(db, "INSERT INTO device_labels(device_id,name) VALUES(?1,?2) "
                      "ON CONFLICT(device_id) DO UPDATE SET name=excluded.name", id, name, 0);
}

bool survey_db_add_device(sqlite3 *db, int64_t owner, const char *id, const char *name)
{
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return false;
    return finish(db, change(db, "INSERT INTO devices(id,owner_id) VALUES(?1,?2)", id, NULL, owner)
                      && survey_db_rename_device(db, id, name));
}

bool survey_db_delete_device(sqlite3 *db, const char *id)
{
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return false;
    return finish(db, change(db, "DELETE FROM reports WHERE device_id=?1", id, NULL, 0) &&
                      change(db, "DELETE FROM waypoints WHERE device_id=?1", id, NULL, 0) &&
                      change(db, "DELETE FROM devices WHERE id=?1", id, NULL, 0));
}

bool survey_db_load_waypoints(sqlite3 *db, struct schedule_store *schedules)
{
    const char *sql = "SELECT device_id,position,latitude,longitude FROM waypoints "
                      "ORDER BY device_id,position";
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;

    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const char *id = (const char *)sqlite3_column_text(stmt, 0);
        sqlite3_int64 position = sqlite3_column_int64(stmt, 1);
        if (position < 1 || position > UINT32_MAX ||
            schedule_add_waypoint(schedules, id, (uint32_t)position,
                                  sqlite3_column_double(stmt, 2),
                                  sqlite3_column_double(stmt, 3)) != SCHEDULE_OK) {
            break;
        }
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool survey_db_replace_waypoints(sqlite3 *db, const char *id,
                                 const struct schedule_waypoint *waypoints, size_t count)
{
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) return false;
    bool ok = change(db, "DELETE FROM waypoints WHERE device_id=?1", id, NULL, 0);
    if (ok && count > 0) {
        const char *sql = "INSERT INTO waypoints(device_id,position,latitude,longitude) "
                          "VALUES(?1,?2,?3,?4)";
        sqlite3_stmt *stmt = NULL;
        ok = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK;
        for (size_t i = 0; ok && i < count; ++i) {
            const struct schedule_waypoint *waypoint = &waypoints[i];
            ok = sqlite3_bind_text(stmt, 1, id, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
                 sqlite3_bind_int64(stmt, 2, waypoint->position) == SQLITE_OK &&
                 sqlite3_bind_double(stmt, 3, waypoint->latitude) == SQLITE_OK &&
                 sqlite3_bind_double(stmt, 4, waypoint->longitude) == SQLITE_OK &&
                 sqlite3_step(stmt) == SQLITE_DONE &&
                 sqlite3_reset(stmt) == SQLITE_OK;
        }
        sqlite3_finalize(stmt);
    }
    return finish(db, ok);
}

bool survey_db_store_report(sqlite3 *db, const struct proto_telemetry *report)
{
    const char *sql = "INSERT INTO reports(device_id,measured_at,latitude,longitude,altitude_m,"
                      "speed_m_s,temperature_c,humidity_pct,air_quality_index,operating_state,"
                      "battery_pct,remaining_range_m) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12)";
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, report->device_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, report->measured_at);
    sqlite3_bind_double(stmt, 3, report->latitude);
    sqlite3_bind_double(stmt, 4, report->longitude);
    sqlite3_bind_double(stmt, 5, report->altitude_m);
    sqlite3_bind_double(stmt, 6, report->speed_m_s);
    sqlite3_bind_double(stmt, 7, report->temperature_c);
    sqlite3_bind_double(stmt, 8, report->humidity_pct);
    sqlite3_bind_int(stmt, 9, report->air_quality_index);
    sqlite3_bind_text(stmt, 10, report->operating_state, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 11, report->battery_pct);
    sqlite3_bind_double(stmt, 12, report->remaining_range_m);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

bool survey_db_read_reports(sqlite3 *db, const char *id, int64_t owner, int64_t before,
                            size_t limit, uint8_t *out, size_t *length)
{
    const char *sql = "SELECT r.id,measured_at,latitude,longitude,altitude_m,speed_m_s,"
                      "temperature_c,humidity_pct,air_quality_index,operating_state,battery_pct,"
                      "remaining_range_m FROM reports r JOIN devices d ON d.id=r.device_id "
                      "WHERE r.device_id=?1 AND d.owner_id=?2 AND (?3=0 OR r.id<?3) "
                      "ORDER BY r.id DESC LIMIT ?4";
    sqlite3_stmt *stmt;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, owner);
    sqlite3_bind_int64(stmt, 3, before);
    sqlite3_bind_int64(stmt, 4, (sqlite3_int64)limit + 1);

    int rc;
    uint64_t last = 0, next = 0;
    size_t count = 0;
    size_t used = PROTO_REPORT_CURSOR_SIZE;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (count == limit) {
            next = last;
            break;
        }
        struct proto_telemetry report = {
            .measured_at = sqlite3_column_int64(stmt, 1),
            .latitude = sqlite3_column_double(stmt, 2),
            .longitude = sqlite3_column_double(stmt, 3),
            .altitude_m = sqlite3_column_double(stmt, 4),
            .speed_m_s = sqlite3_column_double(stmt, 5),
            .temperature_c = sqlite3_column_double(stmt, 6),
            .humidity_pct = sqlite3_column_double(stmt, 7),
            .air_quality_index = sqlite3_column_int(stmt, 8),
            .battery_pct = sqlite3_column_double(stmt, 10),
            .remaining_range_m = sqlite3_column_double(stmt, 11),
        };
        const char *state = (const char *)sqlite3_column_text(stmt, 9);
        snprintf(report.device_id, sizeof(report.device_id), "%s", id);
        snprintf(report.operating_state, sizeof(report.operating_state), "%s",
                 state && *state ? state : "UNKNOWN");
        size_t bytes = proto_encode_telemetry(out + used, PROTO_TELEMETRY_BODY_SIZE, &report);
        if (!bytes) break;
        used += bytes;
        ++count;
        last = (uint64_t)sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE && !next) return false;
    for (size_t i = 0; i < PROTO_REPORT_CURSOR_SIZE; ++i) {
        out[PROTO_REPORT_CURSOR_SIZE - 1 - i] = (uint8_t)(next >> (8 * i));
    }
    *length = used;
    return true;
}
