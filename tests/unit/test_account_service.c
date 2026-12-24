#include "../../src/server/accounts.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    sqlite3 *db = NULL;
    assert(sqlite3_open(":memory:", &db) == SQLITE_OK);
    assert(sqlite3_exec(db, "CREATE TABLE accounts(id INTEGER PRIMARY KEY, username TEXT NOT NULL UNIQUE, password_hash TEXT NOT NULL)", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_exec(db, "CREATE TABLE devices(id TEXT PRIMARY KEY, owner_id INTEGER NOT NULL REFERENCES accounts(id))", NULL, NULL, NULL) == SQLITE_OK);
    assert(account_register(db, "pilot_1", "password123") == ACCOUNT_OK);
    assert(account_register(db, "pilot_1", "another123") == ACCOUNT_DUPLICATE);
    assert(account_register(db, "a!", "password123") == ACCOUNT_INVALID);
    assert(account_register(db, "pilot_2", "short") == ACCOUNT_INVALID);
    assert(account_register(db, "other", "password456") == ACCOUNT_OK);
    assert(sqlite3_exec(db, "INSERT INTO devices VALUES ('SIM-01', 1)", NULL, NULL, NULL) == SQLITE_OK);
    struct account_session session = {0};
    assert(session_check_owner(db, &session, "SIM-01") == ACCOUNT_DENIED);
    assert(session_change_password(db, &session, "password123", "newpassword") == ACCOUNT_DENIED);
    assert(session_login(db, &session, "pilot_1", "wrongpass") == ACCOUNT_DENIED);
    assert(session.account_id == 0);
    assert(session_login(db, &session, "other", "password456") == ACCOUNT_OK);
    assert(session_check_owner(db, &session, "SIM-01") == ACCOUNT_DENIED);
    session_logout(&session);
    assert(session_login(db, &session, "pilot_1", "password123") == ACCOUNT_OK);
    assert(session_check_owner(db, &session, "SIM-01") == ACCOUNT_OK);
    assert(session_check_owner(db, &session, "unknown") == ACCOUNT_DENIED);
    sqlite3_stmt *stmt = NULL;
    assert(sqlite3_prepare_v2(db, "SELECT password_hash FROM accounts WHERE username='pilot_1'", -1, &stmt, NULL) == SQLITE_OK);
    assert(sqlite3_step(stmt) == SQLITE_ROW);
    assert(strcmp((const char *)sqlite3_column_text(stmt, 0), "password123") != 0);
    sqlite3_finalize(stmt);
    assert(account_change_password(db, "pilot_1", "incorrect", "newpassword") == ACCOUNT_DENIED);
    assert(account_change_password(db, "pilot_1", "password123", "short") == ACCOUNT_INVALID);
    assert(session_change_password(db, &session, "password123", "newpassword") == ACCOUNT_OK);
    assert(account_change_password(db, "pilot_1", "password123", "otherpass") == ACCOUNT_DENIED);
    assert(account_change_password(db, "pilot_1", "newpassword", "otherpass") == ACCOUNT_OK);
    session_logout(&session);
    assert(session_change_password(db, &session, "otherpass", "newpassword") == ACCOUNT_DENIED);
    assert(sqlite3_close(db) == SQLITE_OK);
    puts("PASS: registration and password change");
    return 0;
}
