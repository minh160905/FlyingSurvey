#include "account_tcp.h"

#include <schema_sql.h>
#include <stdio.h>
#include <string.h>

int account_tcp_open(struct account_tcp *service, const char *db_path)
{
    session_store_init(&service->sessions, SESSION_DEFAULT_TTL_SEC);
    int result = sqlite3_open(db_path, &service->db);
    if (result == SQLITE_OK) {
        result = sqlite3_exec(service->db, survey_schema_sql, NULL, NULL, NULL);
    }
    if (result == SQLITE_OK) return 0;

    fprintf(stderr, "server: cannot initialize database: %s\n",
            service->db ? sqlite3_errmsg(service->db) : sqlite3_errstr(result));
    sqlite3_close(service->db);
    service->db = NULL;
    return -1;
}

/* REGI, LOGI and PASS carry exactly two NUL-terminated strings.
 * Username/password rules are checked by the account service. */
static bool read_fields(const uint8_t *body, size_t length,
                        const char **first, const char **second)
{
    if (length < 2 || body[length - 1] != '\0') return false;
    const uint8_t *separator = memchr(body, '\0', length - 1);
    if (!separator) return false;
    size_t remaining = length - (size_t)(separator + 1 - body);
    if (memchr(separator + 1, '\0', remaining - 1)) return false;
    *first = (const char *)body;
    *second = (const char *)(separator + 1);
    return true;
}

static enum proto_status account_status(enum account_result result)
{
    switch (result) {
    case ACCOUNT_OK: return PROTO_OK;
    case ACCOUNT_INVALID: return PROTO_ERR_INVALID;
    case ACCOUNT_DUPLICATE: return PROTO_ERR_CONFLICT;
    case ACCOUNT_DENIED: return PROTO_ERR_UNAUTHORIZED;
    case ACCOUNT_ERROR: return PROTO_ERR_INTERNAL;
    }
    return PROTO_ERR_INTERNAL;
}

enum proto_status account_tcp_dispatch(struct account_tcp *service, int fd,
                                       int64_t now, const struct proto_header *header,
                                       const uint8_t *body, size_t body_len)
{
    const char *opcode = header->opcode;
    const char *first;
    const char *second;
    if (memcmp(opcode, PROTO_OP_REGISTER, PROTO_OPCODE_SIZE) == 0) {
        if (!read_fields(body, body_len, &first, &second)) return PROTO_ERR_INVALID;
        return account_status(account_register(service->db, first, second));
    }
    if (memcmp(opcode, PROTO_OP_LOGIN, PROTO_OPCODE_SIZE) == 0) {
        if (!read_fields(body, body_len, &first, &second)) return PROTO_ERR_INVALID;
        struct account_session account = {0};
        enum account_result result = session_login(service->db, &account, first, second);
        if (result != ACCOUNT_OK) return account_status(result);
        return session_create(&service->sessions, fd, account.account_id, account.username, now)
            ? PROTO_OK : PROTO_ERR_INTERNAL;
    }

    const struct session_entry *session = session_lookup(&service->sessions, fd, now);
    if (!session) return PROTO_ERR_UNAUTHORIZED;

    if (memcmp(opcode, PROTO_OP_LOGOUT, PROTO_OPCODE_SIZE) == 0) {
        if (body_len != 0) return PROTO_ERR_INVALID;
        session_revoke(&service->sessions, fd);
        return PROTO_OK;
    }
    if (memcmp(opcode, PROTO_OP_PASSWD, PROTO_OPCODE_SIZE) == 0) {
        if (!read_fields(body, body_len, &first, &second)) return PROTO_ERR_INVALID;
        enum account_result result = account_change_password(service->db, session->username,
                                                              first, second);
        return result == ACCOUNT_DENIED ? PROTO_ERR_FORBIDDEN : account_status(result);
    }
    return PROTO_ERR_INVALID;
}
