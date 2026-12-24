#include "../../src/server/session.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_lifecycle_and_expiry(void)
{
    struct session_store store;
    session_store_init(&store, 60);

    assert(session_active_count(&store) == 0);
    assert(!session_create(&store, -1, 1, "alice", 1000));
    assert(!session_create(&store, 5, 0, "alice", 1000));
    assert(!session_create(&store, 5, 1, "", 1000));

    assert(session_create(&store, 5, 10, "alice", 1000));
    assert(session_active_count(&store) == 1);

    /* Lookup refreshes sliding TTL (1030 + 60 = 1090). */
    const struct session_entry *s = session_lookup(&store, 5, 1030);
    assert(s != NULL);
    assert(s->account_id == 10);
    assert(strcmp(s->username, "alice") == 0);
    assert(s->expires_at == 1090);

    /* Still valid at 1089, expired at 1090. */
    assert(session_lookup(&store, 5, 1089) != NULL);
    assert(session_lookup(&store, 5, 1150) == NULL);
    assert(session_active_count(&store) == 0);
}

static void test_revoke_and_prune(void)
{
    struct session_store store;
    session_store_init(&store, 30);

    assert(session_create(&store, 10, 1, "pilot_a", 100));
    assert(session_create(&store, 11, 2, "pilot_b", 110));
    assert(session_active_count(&store) == 2);

    assert(session_revoke(&store, 10));
    assert(!session_revoke(&store, 10));
    assert(session_active_count(&store) == 1);

    assert(session_prune_expired(&store, 139) == 0);
    assert(session_prune_expired(&store, 140) == 1);
    assert(session_active_count(&store) == 0);
}

static void test_device_access_control(void)
{
    struct session_store store;
    session_store_init(&store, 60);

    assert(session_create(&store, 7, 101, "owner", 500));
    assert(session_create(&store, 8, 202, "operator", 500));

    const struct session_entry *owner = session_lookup(&store, 7, 500);
    const struct session_entry *op = session_lookup(&store, 8, 500);
    assert(owner && op);

    /* Owner has full access even with granted_perms == PERM_NONE. */
    assert(session_authorize_device(owner, 101, PERM_NONE, PERM_ALL));

    /* Non-owner is denied unless explicitly granted the required permission. */
    assert(!session_authorize_device(op, 101, PERM_NONE, PERM_VIEW));
    assert(session_authorize_device(op, 101, PERM_VIEW | PERM_CONTROL, PERM_CONTROL));
    assert(!session_authorize_device(op, 101, PERM_VIEW | PERM_CONTROL, PERM_MANAGE));
    assert(!session_authorize_device(NULL, 101, PERM_ALL, PERM_VIEW));
}

int main(void)
{
    test_lifecycle_and_expiry();
    test_revoke_and_prune();
    test_device_access_control();
    puts("PASS: session lifecycle, expiry, and device access control");
    return 0;
}
