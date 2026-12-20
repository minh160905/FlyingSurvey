#ifndef FLYING_SURVEY_DB_H
#define FLYING_SURVEY_DB_H

#include <sqlite3.h>
#include "devices.h"
#include "schedule.h"

bool survey_db_load_devices(sqlite3 *db, struct device_registry *devices);
bool survey_db_add_device(sqlite3 *db, int64_t owner, const char *id, const char *name);
bool survey_db_rename_device(sqlite3 *db, const char *id, const char *name);
bool survey_db_delete_device(sqlite3 *db, const char *id);
bool survey_db_load_waypoints(sqlite3 *db, struct schedule_store *schedules);
bool survey_db_replace_waypoints(sqlite3 *db, const char *id,
                                 const struct schedule_waypoint *waypoints, size_t count);
bool survey_db_store_report(sqlite3 *db, const struct proto_telemetry *report);
bool survey_db_read_reports(sqlite3 *db, const char *id, int64_t owner, int64_t before,
                            size_t limit, uint8_t *out, size_t *length);

#endif
