#include "../../src/server/account_tcp.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static enum proto_status dispatch(struct account_tcp *service, int fd, int64_t now,
                                  const char *opcode, const char *body, size_t length)
{
    struct proto_header header = {.request_id = 1};
    memcpy(header.opcode, opcode, sizeof(header.opcode));
    return account_tcp_dispatch(service, fd, now, &header, (const uint8_t *)body, length);
}

int main(void)
{
    struct account_tcp service;
    assert(account_tcp_open(&service, ":memory:") == 0);
    session_store_init(&service.sessions, 10);
    const char credentials[] = "pilot_1\0password123";
    const char extra_field[] = "pilot_1\0password123\0extra";
    const char invalid_password[] = "pilot_2\0short";
    const char password_change[] = "password123\0replacement";
    const char changed_credentials[] = "pilot_1\0replacement";

    assert(dispatch(&service, 3, 0, PROTO_OP_REGISTER, credentials, 1) == PROTO_ERR_INVALID);
    assert(dispatch(&service, 3, 0, PROTO_OP_REGISTER, extra_field, sizeof(extra_field)) == PROTO_ERR_INVALID);
    assert(dispatch(&service, 3, 0, PROTO_OP_REGISTER, invalid_password, sizeof(invalid_password)) == PROTO_ERR_INVALID);
    assert(dispatch(&service, 3, 0, PROTO_OP_REGISTER, credentials, sizeof(credentials)) == PROTO_OK);
    assert(dispatch(&service, 3, 0, PROTO_OP_LOGIN, credentials, sizeof(credentials)) == PROTO_OK);
    assert(dispatch(&service, 4, 1, PROTO_OP_PASSWD, password_change, sizeof(password_change)) == PROTO_ERR_UNAUTHORIZED);
    assert(dispatch(&service, 3, 10, PROTO_OP_PASSWD, password_change, sizeof(password_change)) == PROTO_ERR_UNAUTHORIZED);
    assert(dispatch(&service, 3, 11, PROTO_OP_LOGIN, credentials, sizeof(credentials)) == PROTO_OK);
    assert(dispatch(&service, 3, 12, PROTO_OP_PASSWD, password_change, sizeof(password_change)) == PROTO_OK);
    assert(dispatch(&service, 3, 13, PROTO_OP_LOGOUT, "x", 1) == PROTO_ERR_INVALID);
    assert(dispatch(&service, 3, 14, PROTO_OP_LOGOUT, NULL, 0) == PROTO_OK);
    assert(dispatch(&service, 3, 14, PROTO_OP_LOGOUT, NULL, 0) == PROTO_ERR_UNAUTHORIZED);
    assert(dispatch(&service, 3, 15, PROTO_OP_LOGIN, credentials, sizeof(credentials)) == PROTO_ERR_UNAUTHORIZED);
    assert(dispatch(&service, 3, 15, PROTO_OP_LOGIN, changed_credentials, sizeof(changed_credentials)) == PROTO_OK);

    assert(sqlite3_close(service.db) == SQLITE_OK);
    puts("PASS: account dispatch, input validation, session isolation and expiry");
    return 0;
}
