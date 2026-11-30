#ifndef SURVEY_ACCOUNTS_H
#define SURVEY_ACCOUNTS_H

#include <sqlite3.h>

enum account_result {
    ACCOUNT_OK, ACCOUNT_INVALID, ACCOUNT_DUPLICATE, ACCOUNT_DENIED, ACCOUNT_ERROR
};

enum account_result account_register(sqlite3 *db, const char *username, const char *password);
enum account_result account_change_password(sqlite3 *db, const char *username,
                                            const char *current, const char *replacement);

#endif
