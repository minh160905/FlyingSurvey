#ifndef FLYING_SURVEY_SCHEDULE_H
#define FLYING_SURVEY_SCHEDULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

enum {
    SCHEDULE_MAX_DEVICES = 64,
    SCHEDULE_MAX_WAYPOINTS = 32
};

enum schedule_result {
    SCHEDULE_OK = 0,
    SCHEDULE_INVALID,
    SCHEDULE_DUPLICATE,
    SCHEDULE_NOT_FOUND,
    SCHEDULE_FULL
};

struct schedule_waypoint {
    uint32_t position;
    double latitude;
    double longitude;
};

struct device_schedule {
    bool active;
    char device_id[PROTO_DEVICE_ID_MAX];
    struct schedule_waypoint waypoints[SCHEDULE_MAX_WAYPOINTS];
    size_t count;
};

struct schedule_store {
    struct device_schedule schedules[SCHEDULE_MAX_DEVICES];
};

void schedule_store_init(struct schedule_store *store);

enum schedule_result schedule_add_waypoint(struct schedule_store *store,
                                           const char *device_id,
                                           uint32_t position,
                                           double latitude, double longitude);

enum schedule_result schedule_update_waypoint(struct schedule_store *store,
                                              const char *device_id,
                                              uint32_t position,
                                              double latitude, double longitude);

enum schedule_result schedule_delete_waypoint(struct schedule_store *store,
                                              const char *device_id,
                                              uint32_t position);

/* Copies waypoints sorted by position ascending into out; returns total count. */
size_t schedule_list_waypoints(const struct schedule_store *store,
                               const char *device_id,
                               struct schedule_waypoint *out, size_t max_out);

/* Clears all waypoints for a device (e.g. when deleting the device). */
void schedule_clear_device(struct schedule_store *store, const char *device_id);

/* Replaces a device's schedule with the standard 4-waypoint Hanoi demo route. */
enum schedule_result schedule_load_demo_route(struct schedule_store *store,
                                              const char *device_id);

#endif
