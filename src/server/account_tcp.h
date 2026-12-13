#ifndef FLYING_SURVEY_ACCOUNT_TCP_H
#define FLYING_SURVEY_ACCOUNT_TCP_H

#include "../common/protocol.h"
#include "accounts.h"
#include "session.h"

struct account_tcp {
    sqlite3 *db;
    struct session_store sessions;
};

int account_tcp_open(struct account_tcp *service, const char *db_path);
enum proto_status account_tcp_dispatch(struct account_tcp *service, int fd,
                                      int64_t now, const struct proto_header *header,
                                      const uint8_t *body, size_t body_len);

#endif
