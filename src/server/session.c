#include "session.h"

#include <string.h>

void session_store_init(struct session_store *store, int64_t ttl_seconds)
{
    if (!store) return;
    memset(store, 0, sizeof(*store));
    store->ttl_seconds = ttl_seconds > 0 ? ttl_seconds : SESSION_DEFAULT_TTL_SEC;
}

static struct session_entry *find_by_fd(struct session_store *store, int fd)
{
    for (size_t i = 0; i < SESSION_MAX_ACTIVE; ++i) {
        if (store->entries[i].active && store->entries[i].fd == fd) {
            return &store->entries[i];
        }
    }
    return NULL;
}

bool session_create(struct session_store *store, int fd, int64_t account_id,
                    const char *username, int64_t now_sec)
{
    if (!store || fd < 0 || account_id <= 0 || !username || username[0] == '\0') {
        return false;
    }
    size_t name_len = strlen(username);
    if (name_len >= SESSION_USERNAME_MAX) return false;

    session_prune_expired(store, now_sec);

    struct session_entry *slot = find_by_fd(store, fd);
    if (!slot) {
        for (size_t i = 0; i < SESSION_MAX_ACTIVE; ++i) {
            if (!store->entries[i].active) {
                slot = &store->entries[i];
                break;
            }
        }
    }
    if (!slot) return false;

    slot->active = true;
    slot->fd = fd;
    slot->account_id = account_id;
    memcpy(slot->username, username, name_len + 1);
    slot->created_at = now_sec;
    slot->last_seen_at = now_sec;
    slot->expires_at = now_sec + store->ttl_seconds;
    return true;
}

const struct session_entry *session_lookup(struct session_store *store, int fd,
                                           int64_t now_sec)
{
    if (!store || fd < 0) return NULL;
    struct session_entry *entry = find_by_fd(store, fd);
    if (!entry) return NULL;
    if (now_sec >= entry->expires_at) {
        memset(entry, 0, sizeof(*entry));
        return NULL;
    }
    entry->last_seen_at = now_sec;
    entry->expires_at = now_sec + store->ttl_seconds;
    return entry;
}

bool session_revoke(struct session_store *store, int fd)
{
    if (!store || fd < 0) return false;
    struct session_entry *entry = find_by_fd(store, fd);
    if (!entry) return false;
    memset(entry, 0, sizeof(*entry));
    return true;
}

size_t session_prune_expired(struct session_store *store, int64_t now_sec)
{
    if (!store) return 0;
    size_t removed = 0;
    for (size_t i = 0; i < SESSION_MAX_ACTIVE; ++i) {
        if (store->entries[i].active && now_sec >= store->entries[i].expires_at) {
            memset(&store->entries[i], 0, sizeof(store->entries[i]));
            ++removed;
        }
    }
    return removed;
}

size_t session_active_count(const struct session_store *store)
{
    if (!store) return 0;
    size_t count = 0;
    for (size_t i = 0; i < SESSION_MAX_ACTIVE; ++i) {
        if (store->entries[i].active) ++count;
    }
    return count;
}

bool session_authorize_device(const struct session_entry *session,
                              int64_t device_owner_id,
                              unsigned int granted_perms,
                              unsigned int required_perm)
{
    if (!session || !session->active || required_perm == PERM_NONE) {
        return false;
    }
    if (session->account_id == device_owner_id) {
        return true;
    }
    return (granted_perms & required_perm) == required_perm;
}
