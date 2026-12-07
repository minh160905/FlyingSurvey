#include "router.h"

#include <string.h>

void command_router_init(struct command_router *router, int64_t timeout_ms)
{
    if (!router) return;
    memset(router, 0, sizeof(*router));
    router->next_forward_id = 1;
    router->timeout_ms = timeout_ms > 0 ? timeout_ms : ROUTER_DEFAULT_CMD_TIMEOUT_MS;
}

uint32_t command_router_track(struct command_router *router,
                              int client_fd, uint32_t client_request_id,
                              int device_fd, const char *device_id,
                              const char opcode[PROTO_OPCODE_SIZE],
                              int64_t now_ms)
{
    if (!router || client_fd < 0 || device_fd < 0 || !device_id || !device_id[0] || !opcode) {
        return 0;
    }
    size_t id_len = strlen(device_id);
    if (id_len >= PROTO_DEVICE_ID_MAX) return 0;

    struct pending_command *slot = NULL;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        if (!router->items[i].active) {
            slot = &router->items[i];
            break;
        }
    }
    if (!slot) return 0;

    uint32_t fwd = router->next_forward_id++;
    if (router->next_forward_id == 0) router->next_forward_id = 1;

    memset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->forward_id = fwd;
    slot->client_fd = client_fd;
    slot->client_request_id = client_request_id;
    slot->device_fd = device_fd;
    memcpy(slot->device_id, device_id, id_len + 1);
    memcpy(slot->opcode, opcode, PROTO_OPCODE_SIZE);
    slot->deadline_ms = now_ms + router->timeout_ms;
    return fwd;
}

bool command_router_resolve(struct command_router *router,
                            int device_fd, uint32_t forward_id,
                            struct pending_command *out)
{
    if (!router || device_fd < 0 || forward_id == 0) return false;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        struct pending_command *item = &router->items[i];
        if (item->active && item->device_fd == device_fd && item->forward_id == forward_id) {
            if (out) *out = *item;
            memset(item, 0, sizeof(*item));
            return true;
        }
    }
    return false;
}

size_t command_router_expire(struct command_router *router, int64_t now_ms,
                             struct pending_command *out, size_t max_out)
{
    if (!router) return 0;
    size_t expired = 0;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        struct pending_command *item = &router->items[i];
        if (item->active && item->deadline_ms <= now_ms) {
            if (out && expired < max_out) out[expired] = *item;
            memset(item, 0, sizeof(*item));
            ++expired;
        }
    }
    return expired;
}

size_t command_router_fail_device(struct command_router *router, int device_fd,
                                  struct pending_command *out, size_t max_out)
{
    if (!router || device_fd < 0) return 0;
    size_t failed = 0;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        struct pending_command *item = &router->items[i];
        if (item->active && item->device_fd == device_fd) {
            if (out && failed < max_out) out[failed] = *item;
            memset(item, 0, sizeof(*item));
            ++failed;
        }
    }
    return failed;
}

size_t command_router_drop_client(struct command_router *router, int client_fd)
{
    if (!router || client_fd < 0) return 0;
    size_t dropped = 0;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        if (router->items[i].active && router->items[i].client_fd == client_fd) {
            memset(&router->items[i], 0, sizeof(router->items[i]));
            ++dropped;
        }
    }
    return dropped;
}

size_t command_router_pending_count(const struct command_router *router)
{
    if (!router) return 0;
    size_t count = 0;
    for (size_t i = 0; i < ROUTER_MAX_PENDING; ++i) {
        if (router->items[i].active) ++count;
    }
    return count;
}

void report_history_init(struct report_history *history)
{
    if (!history) return;
    memset(history, 0, sizeof(*history));
}

bool report_history_append(struct report_history *history,
                           const struct proto_telemetry *report)
{
    if (!history || !report || report->device_id[0] == '\0') return false;
    history->items[history->head] = *report;
    history->head = (history->head + 1) % REPORT_HISTORY_CAPACITY;
    if (history->count < REPORT_HISTORY_CAPACITY) {
        history->count += 1;
    }
    return true;
}

bool report_history_latest(const struct report_history *history,
                           const char *device_id,
                           struct proto_telemetry *out)
{
    if (!history || !device_id || !out || history->count == 0) return false;
    for (size_t offset = 0; offset < history->count; ++offset) {
        size_t idx = (history->head + REPORT_HISTORY_CAPACITY - 1 - offset) %
                     REPORT_HISTORY_CAPACITY;
        if (strcmp(history->items[idx].device_id, device_id) == 0) {
            *out = history->items[idx];
            return true;
        }
    }
    return false;
}

size_t report_history_query(const struct report_history *history,
                            const char *device_id,
                            struct proto_telemetry *out, size_t max_out)
{
    if (!history || !device_id || history->count == 0) return 0;
    size_t found = 0;
    for (size_t offset = 0; offset < history->count; ++offset) {
        size_t idx = (history->head + REPORT_HISTORY_CAPACITY - 1 - offset) %
                     REPORT_HISTORY_CAPACITY;
        if (strcmp(history->items[idx].device_id, device_id) == 0) {
            if (out && found < max_out) {
                out[found] = history->items[idx];
            }
            ++found;
        }
    }
    return found;
}
