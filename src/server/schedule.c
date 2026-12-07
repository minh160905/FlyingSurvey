#include "schedule.h"

#include <math.h>
#include <string.h>

static bool valid_id(const char *id)
{
    if (!id) return false;
    size_t n = strlen(id);
    return n >= 2 && n < PROTO_DEVICE_ID_MAX;
}

static bool valid_coords(double lat, double lon)
{
    return isfinite(lat) && isfinite(lon) &&
           lat >= -90.0 && lat <= 90.0 &&
           lon >= -180.0 && lon <= 180.0;
}

static struct device_schedule *find_schedule_mut(struct schedule_store *store,
                                                 const char *device_id)
{
    if (!store || !device_id) return NULL;
    for (size_t i = 0; i < SCHEDULE_MAX_DEVICES; ++i) {
        if (store->schedules[i].active &&
            strcmp(store->schedules[i].device_id, device_id) == 0) {
            return &store->schedules[i];
        }
    }
    return NULL;
}

static const struct device_schedule *find_schedule_const(const struct schedule_store *store,
                                                         const char *device_id)
{
    if (!store || !device_id) return NULL;
    for (size_t i = 0; i < SCHEDULE_MAX_DEVICES; ++i) {
        if (store->schedules[i].active &&
            strcmp(store->schedules[i].device_id, device_id) == 0) {
            return &store->schedules[i];
        }
    }
    return NULL;
}

static struct device_schedule *get_or_create(struct schedule_store *store,
                                             const char *device_id)
{
    struct device_schedule *sched = find_schedule_mut(store, device_id);
    if (sched) return sched;
    for (size_t i = 0; i < SCHEDULE_MAX_DEVICES; ++i) {
        if (!store->schedules[i].active) {
            memset(&store->schedules[i], 0, sizeof(store->schedules[i]));
            store->schedules[i].active = true;
            memcpy(store->schedules[i].device_id, device_id, strlen(device_id) + 1);
            return &store->schedules[i];
        }
    }
    return NULL;
}

void schedule_store_init(struct schedule_store *store)
{
    if (!store) return;
    memset(store, 0, sizeof(*store));
}

enum schedule_result schedule_add_waypoint(struct schedule_store *store,
                                           const char *device_id,
                                           uint32_t position,
                                           double latitude, double longitude)
{
    if (!store || !valid_id(device_id) || position < 1 || !valid_coords(latitude, longitude)) {
        return SCHEDULE_INVALID;
    }
    struct device_schedule *sched = get_or_create(store, device_id);
    if (!sched) return SCHEDULE_FULL;

    for (size_t i = 0; i < sched->count; ++i) {
        if (sched->waypoints[i].position == position) return SCHEDULE_DUPLICATE;
    }
    if (sched->count >= SCHEDULE_MAX_WAYPOINTS) return SCHEDULE_FULL;

    /* Insert keeping waypoints sorted ascending by position. */
    size_t idx = sched->count;
    while (idx > 0 && sched->waypoints[idx - 1].position > position) {
        sched->waypoints[idx] = sched->waypoints[idx - 1];
        --idx;
    }
    sched->waypoints[idx] = (struct schedule_waypoint){
        .position = position,
        .latitude = latitude,
        .longitude = longitude
    };
    sched->count += 1;
    return SCHEDULE_OK;
}

enum schedule_result schedule_update_waypoint(struct schedule_store *store,
                                              const char *device_id,
                                              uint32_t position,
                                              double latitude, double longitude)
{
    if (!store || !valid_id(device_id) || position < 1 || !valid_coords(latitude, longitude)) {
        return SCHEDULE_INVALID;
    }
    struct device_schedule *sched = find_schedule_mut(store, device_id);
    if (!sched) return SCHEDULE_NOT_FOUND;

    for (size_t i = 0; i < sched->count; ++i) {
        if (sched->waypoints[i].position == position) {
            sched->waypoints[i].latitude = latitude;
            sched->waypoints[i].longitude = longitude;
            return SCHEDULE_OK;
        }
    }
    return SCHEDULE_NOT_FOUND;
}

enum schedule_result schedule_delete_waypoint(struct schedule_store *store,
                                              const char *device_id,
                                              uint32_t position)
{
    if (!store || !valid_id(device_id) || position < 1) return SCHEDULE_INVALID;
    struct device_schedule *sched = find_schedule_mut(store, device_id);
    if (!sched) return SCHEDULE_NOT_FOUND;

    for (size_t i = 0; i < sched->count; ++i) {
        if (sched->waypoints[i].position == position) {
            for (size_t j = i + 1; j < sched->count; ++j) {
                sched->waypoints[j - 1] = sched->waypoints[j];
            }
            sched->count -= 1;
            return SCHEDULE_OK;
        }
    }
    return SCHEDULE_NOT_FOUND;
}

size_t schedule_list_waypoints(const struct schedule_store *store,
                               const char *device_id,
                               struct schedule_waypoint *out, size_t max_out)
{
    const struct device_schedule *sched = find_schedule_const(store, device_id);
    if (!sched) return 0;
    if (out && max_out > 0) {
        size_t n = sched->count < max_out ? sched->count : max_out;
        memcpy(out, sched->waypoints, n * sizeof(*out));
    }
    return sched->count;
}

void schedule_clear_device(struct schedule_store *store, const char *device_id)
{
    struct device_schedule *sched = find_schedule_mut(store, device_id);
    if (!sched) return;
    memset(sched, 0, sizeof(*sched));
}

enum schedule_result schedule_load_demo_route(struct schedule_store *store,
                                              const char *device_id)
{
    if (!store || !valid_id(device_id)) return SCHEDULE_INVALID;
    schedule_clear_device(store, device_id);
    static const struct schedule_waypoint demo[] = {
        {1, 21.028511, 105.854165},
        {2, 21.030120, 105.856400},
        {3, 21.031850, 105.853900},
        {4, 21.029400, 105.851800},
    };
    for (size_t i = 0; i < sizeof(demo) / sizeof(demo[0]); ++i) {
        enum schedule_result rc = schedule_add_waypoint(
            store, device_id, demo[i].position, demo[i].latitude, demo[i].longitude);
        if (rc != SCHEDULE_OK) return rc;
    }
    return SCHEDULE_OK;
}
