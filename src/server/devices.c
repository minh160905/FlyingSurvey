#include "devices.h"

#include <math.h>
#include <string.h>

static bool valid_device_id(const char *id)
{
    if (!id) return false;
    size_t len = strlen(id);
    if (len < 2 || len >= PROTO_DEVICE_ID_MAX) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)id[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

static bool valid_device_name(const char *name)
{
    if (!name) return false;
    size_t len = strlen(name);
    return len >= 1 && len < DEVICE_NAME_MAX;
}

static struct device_record *find_mut(struct device_registry *reg, const char *device_id)
{
    if (!reg || !device_id) return NULL;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (reg->items[i].active && strcmp(reg->items[i].id, device_id) == 0) {
            return &reg->items[i];
        }
    }
    return NULL;
}

static const struct device_record *find_const(const struct device_registry *reg,
                                              const char *device_id)
{
    if (!reg || !device_id) return NULL;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (reg->items[i].active && strcmp(reg->items[i].id, device_id) == 0) {
            return &reg->items[i];
        }
    }
    return NULL;
}

void device_registry_init(struct device_registry *reg)
{
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        reg->items[i].fd = -1;
    }
}

enum device_result device_add(struct device_registry *reg, int64_t owner_id,
                              const char *device_id, const char *name)
{
    if (!reg || owner_id <= 0 || !valid_device_id(device_id) || !valid_device_name(name)) {
        return DEVICE_INVALID;
    }
    if (find_mut(reg, device_id) != NULL) return DEVICE_DUPLICATE;

    struct device_record *slot = NULL;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (!reg->items[i].active) {
            slot = &reg->items[i];
            break;
        }
    }
    if (!slot) return DEVICE_FULL;

    memset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->owner_id = owner_id;
    slot->fd = -1;
    memcpy(slot->id, device_id, strlen(device_id) + 1);
    memcpy(slot->name, name, strlen(name) + 1);
    slot->target_speed_m_s = 10.0;
    slot->target_altitude_m = 60.0;
    return DEVICE_OK;
}

enum device_result device_update(struct device_registry *reg, int64_t actor_id,
                                 const char *device_id, const char *new_name)
{
    if (!reg || actor_id <= 0 || !valid_device_id(device_id) || !valid_device_name(new_name)) {
        return DEVICE_INVALID;
    }
    struct device_record *dev = find_mut(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    if (dev->owner_id != actor_id) return DEVICE_FORBIDDEN;
    memcpy(dev->name, new_name, strlen(new_name) + 1);
    return DEVICE_OK;
}

enum device_result device_delete(struct device_registry *reg, int64_t actor_id,
                                 const char *device_id)
{
    if (!reg || actor_id <= 0 || !valid_device_id(device_id)) return DEVICE_INVALID;
    struct device_record *dev = find_mut(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    if (dev->owner_id != actor_id) return DEVICE_FORBIDDEN;
    memset(dev, 0, sizeof(*dev));
    dev->fd = -1;
    return DEVICE_OK;
}

enum device_result device_get(const struct device_registry *reg, int64_t actor_id,
                              const char *device_id, struct device_record *out)
{
    if (!reg || actor_id <= 0 || !valid_device_id(device_id) || !out) return DEVICE_INVALID;
    const struct device_record *dev = find_const(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    if (dev->owner_id != actor_id) return DEVICE_FORBIDDEN;
    *out = *dev;
    return DEVICE_OK;
}

size_t device_list_for_owner(const struct device_registry *reg, int64_t owner_id,
                             struct device_record *out, size_t max_out)
{
    if (!reg || owner_id <= 0) return 0;
    size_t count = 0;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (reg->items[i].active && reg->items[i].owner_id == owner_id) {
            if (out && count < max_out) out[count] = reg->items[i];
            ++count;
        }
    }
    return count;
}

enum device_result device_attach_fd(struct device_registry *reg,
                                    const char *device_id, int fd)
{
    if (!reg || !valid_device_id(device_id) || fd < 0) return DEVICE_INVALID;
    struct device_record *dev = find_mut(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    const struct device_record *bound = device_find_by_fd(reg, fd);
    if ((bound && bound != dev) || (dev->online && dev->fd != fd)) return DEVICE_FORBIDDEN;
    dev->fd = fd;
    dev->online = true;
    return DEVICE_OK;
}

bool device_detach_fd(struct device_registry *reg, int fd,
                      char *out_device_id, size_t id_cap)
{
    if (!reg || fd < 0) return false;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (reg->items[i].active && reg->items[i].online && reg->items[i].fd == fd) {
            if (out_device_id && id_cap > 0) {
                size_t len = strlen(reg->items[i].id);
                if (len >= id_cap) len = id_cap - 1;
                memcpy(out_device_id, reg->items[i].id, len);
                out_device_id[len] = '\0';
            }
            reg->items[i].online = false;
            reg->items[i].fd = -1;
            return true;
        }
    }
    return false;
}

const struct device_record *device_find_by_fd(const struct device_registry *reg, int fd)
{
    if (!reg || fd < 0) return NULL;
    for (size_t i = 0; i < DEVICE_MAX_COUNT; ++i) {
        if (reg->items[i].active && reg->items[i].online && reg->items[i].fd == fd) {
            return &reg->items[i];
        }
    }
    return NULL;
}

enum device_result device_set_power(struct device_registry *reg, int64_t actor_id,
                                    const char *device_id, bool power_on)
{
    if (!reg || actor_id <= 0 || !valid_device_id(device_id)) return DEVICE_INVALID;
    struct device_record *dev = find_mut(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    if (dev->owner_id != actor_id) return DEVICE_FORBIDDEN;
    if (!dev->online) return DEVICE_OFFLINE;
    dev->power_on = power_on;
    return DEVICE_OK;
}

enum device_result device_set_controls(struct device_registry *reg, int64_t actor_id,
                                       const char *device_id, double speed_m_s,
                                       double altitude_m)
{
    if (!reg || actor_id <= 0 || !valid_device_id(device_id)) return DEVICE_INVALID;
    if (!isfinite(speed_m_s) || speed_m_s < 0.0 || speed_m_s > 30.0) return DEVICE_INVALID;
    if (!isfinite(altitude_m) || altitude_m < 0.0 || altitude_m > 500.0) return DEVICE_INVALID;

    struct device_record *dev = find_mut(reg, device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    if (dev->owner_id != actor_id) return DEVICE_FORBIDDEN;
    if (!dev->online) return DEVICE_OFFLINE;
    dev->target_speed_m_s = speed_m_s;
    dev->target_altitude_m = altitude_m;
    return DEVICE_OK;
}

enum device_result device_record_telemetry(struct device_registry *reg,
                                           const struct proto_telemetry *report)
{
    if (!reg || !report || !valid_device_id(report->device_id)) return DEVICE_INVALID;
    struct device_record *dev = find_mut(reg, report->device_id);
    if (!dev) return DEVICE_NOT_FOUND;
    dev->last_telemetry = *report;
    dev->has_telemetry = true;
    return DEVICE_OK;
}
