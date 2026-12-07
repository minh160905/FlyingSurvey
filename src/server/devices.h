#ifndef FLYING_SURVEY_DEVICES_H
#define FLYING_SURVEY_DEVICES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

enum {
    DEVICE_MAX_COUNT = 64,
    DEVICE_NAME_MAX = 64
};

enum device_result {
    DEVICE_OK = 0,
    DEVICE_INVALID,
    DEVICE_DUPLICATE,
    DEVICE_NOT_FOUND,
    DEVICE_FORBIDDEN,
    DEVICE_OFFLINE,
    DEVICE_FULL
};

struct device_record {
    bool active;
    char id[PROTO_DEVICE_ID_MAX];
    char name[DEVICE_NAME_MAX];
    int64_t owner_id;
    bool online;
    int fd;
    bool power_on;
    double target_speed_m_s;
    double target_altitude_m;
    bool has_telemetry;
    struct proto_telemetry last_telemetry;
};

struct device_registry {
    struct device_record items[DEVICE_MAX_COUNT];
};

void device_registry_init(struct device_registry *reg);

enum device_result device_add(struct device_registry *reg, int64_t owner_id,
                              const char *device_id, const char *name);

enum device_result device_update(struct device_registry *reg, int64_t actor_id,
                                 const char *device_id, const char *new_name);

enum device_result device_delete(struct device_registry *reg, int64_t actor_id,
                                 const char *device_id);

enum device_result device_get(const struct device_registry *reg, int64_t actor_id,
                              const char *device_id, struct device_record *out);

size_t device_list_for_owner(const struct device_registry *reg, int64_t owner_id,
                             struct device_record *out, size_t max_out);

enum device_result device_attach_fd(struct device_registry *reg,
                                    const char *device_id, int fd);

bool device_detach_fd(struct device_registry *reg, int fd,
                      char *out_device_id, size_t id_cap);

const struct device_record *device_find_by_fd(const struct device_registry *reg, int fd);

enum device_result device_set_power(struct device_registry *reg, int64_t actor_id,
                                    const char *device_id, bool power_on);

enum device_result device_set_controls(struct device_registry *reg, int64_t actor_id,
                                       const char *device_id, double speed_m_s,
                                       double altitude_m);

enum device_result device_record_telemetry(struct device_registry *reg,
                                           const struct proto_telemetry *report);

#endif
