#define _POSIX_C_SOURCE 200809L
#include <schema_sql.h>
#include <sqlite3.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void exec_ok(sqlite3 *db, const char *sql)
{
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        fprintf(stderr, "SQL failed (%d): %s\n  %s\n", rc, err ? err : "", sql);
        sqlite3_free(err);
        assert(rc == SQLITE_OK);
    }
}

static void exec_constraint(sqlite3 *db, const char *sql)
{
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    assert(rc == SQLITE_CONSTRAINT);
}

int main(void)
{
    char dir_tmpl[] = "/tmp/flying_survey_db_XXXXXX";
    assert(mkdtemp(dir_tmpl) != NULL);
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "%s/survey.db", dir_tmpl);

    /* 1. Initialize schema and seed records. */
    sqlite3 *db = NULL;
    assert(sqlite3_open(db_path, &db) == SQLITE_OK);
    exec_ok(db, survey_schema_sql);
    exec_ok(db, "INSERT INTO accounts VALUES (1, 'pilot', 'test-hash');");
    exec_constraint(db, "INSERT INTO accounts(username, password_hash) VALUES ('pilot', 'other');");
    exec_ok(db, "INSERT INTO devices(id, owner_id) VALUES ('SIM-01', 1);");
    exec_ok(db, "INSERT INTO waypoints(device_id, position, latitude, longitude) VALUES ('SIM-01', 2, 21.02, 105.82);");
    exec_ok(db, "INSERT INTO waypoints(device_id, position, latitude, longitude) VALUES ('SIM-01', 1, 21.01, 105.81);");
    exec_ok(db, "INSERT INTO reports(device_id, measured_at, temperature_c) VALUES ('SIM-01', 1700000000, 23.5);");
    assert(sqlite3_close(db) == SQLITE_OK);

    /* 2. Reopen, reapply schema, verify data preserved and ordered. */
    assert(sqlite3_open(db_path, &db) == SQLITE_OK);
    exec_ok(db, survey_schema_sql);

    sqlite3_stmt *stmt = NULL;
    assert(sqlite3_prepare_v2(db,
        "SELECT a.username, d.id, r.measured_at, r.temperature_c "
        "FROM devices d JOIN accounts a ON a.id = d.owner_id "
        "JOIN reports r ON r.device_id = d.id", -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW);
    assert(strcmp((const char *)sqlite3_column_text(stmt, 0), "pilot") == 0);
    assert(strcmp((const char *)sqlite3_column_text(stmt, 1), "SIM-01") == 0);
    assert(sqlite3_column_int64(stmt, 2) == 1700000000);
    sqlite3_finalize(stmt);

    assert(sqlite3_prepare_v2(db,
        "SELECT position FROM waypoints WHERE device_id='SIM-01' ORDER BY position",
        -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == 1);
    assert(sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_int(stmt, 0) == 2);
    assert(sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);

    /* 3. Verify foreign keys and constraints. */
    exec_ok(db, "PRAGMA foreign_keys = ON;");
    exec_constraint(db, "INSERT INTO devices(id, owner_id) VALUES ('SIM-02', 99);");
    exec_constraint(db, "INSERT INTO waypoints VALUES ('missing', 1, 0, 0);");
    exec_constraint(db, "INSERT INTO reports(device_id, measured_at) VALUES ('missing', 123);");
    exec_constraint(db, "DELETE FROM accounts WHERE id = 1;");
    exec_constraint(db, "DELETE FROM devices WHERE id = 'SIM-01';");
    exec_constraint(db, "INSERT INTO waypoints VALUES ('SIM-01', 1, 0, 0);");
    exec_constraint(db, "INSERT INTO waypoints VALUES ('SIM-01', 0, 0, 0);");
    exec_constraint(db, "INSERT INTO reports(device_id) VALUES ('SIM-01');");

    assert(sqlite3_close(db) == SQLITE_OK);
    unlink(db_path);
    rmdir(dir_tmpl);
    puts("PASS: SQLite schema persistence, foreign keys, and constraints");
    return 0;
}
