#ifndef SURVEY_ACCOUNTS_H
#define SURVEY_ACCOUNTS_H

#include <sqlite3.h>

enum account_result {
    ACCOUNT_OK, ACCOUNT_INVALID, ACCOUNT_DUPLICATE, ACCOUNT_DENIED, ACCOUNT_ERROR
};

enum account_result account_register(sqlite3 *db, const char *username, const char *password);
enum account_result account_change_password(sqlite3 *db, const char *username,
                                            const char *current, const char *replacement);

struct account_session {
    sqlite3_int64 account_id;
    char username[33];
};

enum account_result session_login(sqlite3 *db, struct account_session *session,
                                  const char *username, const char *password);
void session_logout(struct account_session *session);
enum account_result session_check_owner(sqlite3 *db, const struct account_session *session,
                                        const char *device_id);
enum account_result session_change_password(sqlite3 *db, const struct account_session *session,
                                            const char *current, const char *replacement);

#endif
