#define _POSIX_C_SOURCE 200809L
#include "../../src/client/codec.h"
#include "../../src/client/transport.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t g_server_pid = 0;

static void cleanup_child(void)
{
    if (g_server_pid > 0) {
        kill(g_server_pid, SIGTERM);
        waitpid(g_server_pid, NULL, 0);
        g_server_pid = 0;
    }
}

static uint16_t pick_free_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    uint16_t port = ntohs(addr.sin_port);
    close(fd);
    return port;
}

static FILE *start_server(const char *binary, uint16_t port, const char *db_path)
{
    int pipefd[2];
    assert(pipe(pipefd) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        char port_str[16];
        snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        execl(binary, binary, "--host", "127.0.0.1", "--port", port_str,
              "--db", db_path, (char *)NULL);
        perror(binary);
        _exit(127);
    }
    close(pipefd[1]);
    g_server_pid = pid;
    FILE *log = fdopen(pipefd[0], "r");
    assert(log != NULL);
    char line[256];
    char expected[64];
    snprintf(expected, sizeof(expected), "Listening on 127.0.0.1:%u", (unsigned)port);
    int found = 0;
    while (fgets(line, sizeof(line), log)) {
        if (strstr(line, expected) != NULL) {
            found = 1;
            break;
        }
    }
    assert(found);
    return log;
}

static void stop_server(FILE *log)
{
    cleanup_child();
    if (log) fclose(log);
}

static void expect_account(struct client_transport *tr, enum proto_status expected,
                           const char opcode[PROTO_OPCODE_SIZE],
                           const char *first, const char *second)
{
    uint8_t body[256];
    size_t body_len = 0;
    if (first && second) {
        body_len = client_encode_account_fields(body, sizeof(body), first, second);
        assert(body_len > 0);
    }
    struct client_reply reply;
    assert(client_transport_request(tr, opcode, body_len ? body : NULL, body_len, &reply) == CLIENT_TR_OK);
    assert(memcmp(reply.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0);
    enum proto_status status = PROTO_ERR_INTERNAL;
    assert(proto_decode_response(reply.body, reply.body_len, &status, NULL, 0) == 0);
    assert(status == expected);
}

int main(int argc, char *argv[])
{
    assert(argc == 2);
    atexit(cleanup_child);
    alarm(30);

    char dir_tmpl[] = "/tmp/flying_auth_XXXXXX";
    assert(mkdtemp(dir_tmpl) != NULL);
    char db_path[256];
    snprintf(db_path, sizeof(db_path), "%s/survey.db", dir_tmpl);

    const char *name = "survey_pilot";
    const char *original = "original_password";
    const char *changed = "updated_password";

    uint16_t port = pick_free_port();
    FILE *log = start_server(argv[1], port, db_path);

    struct client_transport client, stranger;
    client_transport_init(&client, "127.0.0.1", port, 5000);
    client_transport_init(&stranger, "127.0.0.1", port, 5000);

    expect_account(&client, PROTO_OK, PROTO_OP_REGISTER, name, original);
    expect_account(&client, PROTO_ERR_CONFLICT, PROTO_OP_REGISTER, name, original);
    expect_account(&client, PROTO_ERR_UNAUTHORIZED, PROTO_OP_LOGIN, name, "wrong_password");
    expect_account(&client, PROTO_OK, PROTO_OP_LOGIN, name, original);
    expect_account(&stranger, PROTO_ERR_UNAUTHORIZED, PROTO_OP_PASSWD, original, changed);
    expect_account(&client, PROTO_ERR_FORBIDDEN, PROTO_OP_PASSWD, "wrong_password", changed);
    expect_account(&client, PROTO_OK, PROTO_OP_PASSWD, original, changed);
    expect_account(&client, PROTO_OK, PROTO_OP_LOGOUT, NULL, NULL);
    expect_account(&client, PROTO_ERR_UNAUTHORIZED, PROTO_OP_PASSWD, changed, original);
    expect_account(&client, PROTO_OK, PROTO_OP_LOGIN, name, changed);

    client_transport_disconnect(&client);
    client_transport_disconnect(&stranger);

    struct client_transport fresh;
    client_transport_init(&fresh, "127.0.0.1", port, 5000);
    expect_account(&fresh, PROTO_ERR_UNAUTHORIZED, PROTO_OP_LOGOUT, NULL, NULL);
    client_transport_disconnect(&fresh);
    stop_server(log);

    /* Restart server with same DB and verify password change persisted. */
    port = pick_free_port();
    log = start_server(argv[1], port, db_path);
    client_transport_init(&client, "127.0.0.1", port, 5000);
    expect_account(&client, PROTO_ERR_UNAUTHORIZED, PROTO_OP_LOGIN, name, original);
    expect_account(&client, PROTO_OK, PROTO_OP_LOGIN, name, changed);
    client_transport_disconnect(&client);
    stop_server(log);

    unlink(db_path);
    rmdir(dir_tmpl);
    puts("PASS: TCP registration, login, password change, logout, isolation and restart");
    return 0;
}
