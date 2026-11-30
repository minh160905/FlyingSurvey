#ifndef FLYING_SURVEY_SESSION_H
#define FLYING_SURVEY_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    SESSION_MAX_ACTIVE = 64,
    SESSION_USERNAME_MAX = 33,
    SESSION_DEFAULT_TTL_SEC = 1800
};

enum device_permission {
    PERM_NONE = 0,
    PERM_VIEW = 1 << 0,
    PERM_CONTROL = 1 << 1,
    PERM_EDIT_ROUTE = 1 << 2,
    PERM_MANAGE = 1 << 3,
    PERM_ALL = PERM_VIEW | PERM_CONTROL | PERM_EDIT_ROUTE | PERM_MANAGE
};

struct session_entry {
    bool active;
    int fd;
    int64_t account_id;
    char username[SESSION_USERNAME_MAX];
    int64_t created_at;
    int64_t last_seen_at;
    int64_t expires_at;
};

struct session_store {
    struct session_entry entries[SESSION_MAX_ACTIVE];
    int64_t ttl_seconds;
};

/* Initializes store with default or custom TTL (seconds). */
void session_store_init(struct session_store *store, int64_t ttl_seconds);

/* Creates or replaces the active session bound to a client socket fd. */
bool session_create(struct session_store *store, int fd, int64_t account_id,
                    const char *username, int64_t now_sec);

/* Looks up a non-expired session by fd and refreshes its sliding expiration. */
const struct session_entry *session_lookup(struct session_store *store, int fd,
                                           int64_t now_sec);

/* Removes the session for a socket (on logout or disconnect). */
bool session_revoke(struct session_store *store, int fd);

/* Removes all expired sessions at or before now_sec; returns count removed. */
size_t session_prune_expired(struct session_store *store, int64_t now_sec);

/* Returns number of currently active (non-pruned) sessions. */
size_t session_active_count(const struct session_store *store);

/* Checks if the session may perform required_perm on a device owned by owner_id.
 * Owners always hold PERM_ALL; non-owners need all bits in granted_perms. */
bool session_authorize_device(const struct session_entry *session,
                              int64_t device_owner_id,
                              unsigned int granted_perms,
                              unsigned int required_perm);

#endif
