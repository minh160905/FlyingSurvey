#include "accounts.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>

enum { SALT_BYTES = 16, HASH_BYTES = 32, ITERATIONS = 600000 };

static int valid_username(const char *name)
{
    if (!name) return 0;
    size_t n = strlen(name);
    if (n < 3 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) return 0;
    }
    return 1;
}

static int valid_password(const char *password)
{
    if (!password) return 0;
    size_t n = strlen(password);
    return n >= 8 && n <= 128;
}

static int derive(const char *password, const unsigned char *salt, unsigned char *hash)
{
    return PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_BYTES,
                             ITERATIONS, EVP_sha256(), HASH_BYTES, hash) == 1;
}

static int hash_password(const char *password, char output[128])
{
    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    if (RAND_bytes(salt, sizeof(salt)) != 1 || !derive(password, salt, hash)) return 0;
    int pos = snprintf(output, 128, "pbkdf2_sha256$600000$");
    for (size_t i = 0; i < sizeof(salt); i++) pos += snprintf(output + pos, 128 - (size_t)pos, "%02x", salt[i]);
    output[pos++] = '$';
    for (size_t i = 0; i < sizeof(hash); i++) pos += snprintf(output + pos, 128 - (size_t)pos, "%02x", hash[i]);
    OPENSSL_cleanse(hash, sizeof(hash));
    return 1;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int verify_password(const char *password, const char *stored)
{
    const char *prefix = "pbkdf2_sha256$600000$";
    size_t prefix_len = strlen(prefix);
    if (strlen(stored) != prefix_len + SALT_BYTES * 2 + 1 + HASH_BYTES * 2 ||
        strncmp(stored, prefix, prefix_len) != 0 || stored[prefix_len + SALT_BYTES * 2] != '$') return 0;
    unsigned char salt[SALT_BYTES], expected[HASH_BYTES], actual[HASH_BYTES];
    const char *salt_text = stored + prefix_len;
    const char *hash_text = salt_text + SALT_BYTES * 2 + 1;
    for (size_t i = 0; i < SALT_BYTES + HASH_BYTES; i++) {
        const char *part = i < SALT_BYTES ? salt_text + 2 * i : hash_text + 2 * (i - SALT_BYTES);
        int high = hex_digit(part[0]), low = hex_digit(part[1]);
        if (high < 0 || low < 0) return 0;
        if (i < SALT_BYTES) salt[i] = (unsigned char)(high * 16 + low);
        else expected[i - SALT_BYTES] = (unsigned char)(high * 16 + low);
    }
    int ok = derive(password, salt, actual) && CRYPTO_memcmp(actual, expected, HASH_BYTES) == 0;
    OPENSSL_cleanse(actual, sizeof(actual));
    return ok;
}

enum account_result account_register(sqlite3 *db, const char *username, const char *password)
{
    if (!valid_username(username) || !valid_password(password)) return ACCOUNT_INVALID;
    char hash[128];
    if (!hash_password(password, hash)) return ACCOUNT_ERROR;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO accounts(username,password_hash) VALUES(?1,?2)", -1, &stmt, NULL) != SQLITE_OK) return ACCOUNT_ERROR;
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, hash, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    int extended = sqlite3_extended_errcode(db);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return ACCOUNT_OK;
    if (extended == SQLITE_CONSTRAINT_UNIQUE) return ACCOUNT_DUPLICATE;
    return ACCOUNT_ERROR;
}

enum account_result account_change_password(sqlite3 *db, const char *username,
                                            const char *current, const char *replacement)
{
    if (!valid_username(username) || !valid_password(current) || !valid_password(replacement)) return ACCOUNT_INVALID;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT password_hash FROM accounts WHERE username=?1", -1, &stmt, NULL) != SQLITE_OK) return ACCOUNT_ERROR;
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE ? ACCOUNT_DENIED : ACCOUNT_ERROR;
    }
    const unsigned char *value = sqlite3_column_text(stmt, 0);
    char old_hash[128];
    if (!value || strlen((const char *)value) >= sizeof(old_hash)) {
        sqlite3_finalize(stmt);
        return ACCOUNT_ERROR;
    }
    strcpy(old_hash, (const char *)value);
    sqlite3_finalize(stmt);
    if (!verify_password(current, old_hash)) return ACCOUNT_DENIED;
    char new_hash[128];
    if (!hash_password(replacement, new_hash)) return ACCOUNT_ERROR;
    if (sqlite3_prepare_v2(db, "UPDATE accounts SET password_hash=?1 WHERE username=?2 AND password_hash=?3", -1, &stmt, NULL) != SQLITE_OK) return ACCOUNT_ERROR;
    sqlite3_bind_text(stmt, 1, new_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, old_hash, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    int changed = sqlite3_changes(db);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return ACCOUNT_ERROR;
    return changed == 1 ? ACCOUNT_OK : ACCOUNT_DENIED;
}

void session_logout(struct account_session *session)
{
    OPENSSL_cleanse(session, sizeof(*session));
}

enum account_result session_login(sqlite3 *db, struct account_session *session,
                                  const char *username, const char *password)
{
    if (!valid_username(username) || !valid_password(password)) return ACCOUNT_DENIED;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id,password_hash FROM accounts WHERE username=?1", -1, &stmt, NULL) != SQLITE_OK)
        return ACCOUNT_ERROR;
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE ? ACCOUNT_DENIED : ACCOUNT_ERROR;
    }
    const unsigned char *hash = sqlite3_column_text(stmt, 1);
    int matches = hash && verify_password(password, (const char *)hash);
    sqlite3_int64 id = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    if (!matches || id <= 0) return ACCOUNT_DENIED;
    session->account_id = id;
    strcpy(session->username, username);
    return ACCOUNT_OK;
}

enum account_result session_check_owner(sqlite3 *db, const struct account_session *session,
                                        const char *device_id)
{
    if (!session->account_id || !device_id || !*device_id) return ACCOUNT_DENIED;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM devices WHERE id=?1 AND owner_id=?2", -1, &stmt, NULL) != SQLITE_OK)
        return ACCOUNT_ERROR;
    sqlite3_bind_text(stmt, 1, device_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, session->account_id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_ROW) return ACCOUNT_OK;
    return rc == SQLITE_DONE ? ACCOUNT_DENIED : ACCOUNT_ERROR;
}

enum account_result session_change_password(sqlite3 *db, const struct account_session *session,
                                            const char *current, const char *replacement)
{
    if (!session->account_id) return ACCOUNT_DENIED;
    return account_change_password(db, session->username, current, replacement);
}
