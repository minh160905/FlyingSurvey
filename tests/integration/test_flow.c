#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t server, simulator;
static struct sockaddr_in address = {.sin_family = AF_INET};
static const char ping[] = "\0\0\0\4PING";
static const char pong[] = "\0\0\0\4PONG";
enum { WIRE_SIZE = sizeof(ping) - 1 };

static void stop_children(void)
{
    if (simulator > 0) kill(simulator, SIGTERM);
    if (server > 0) kill(server, SIGTERM);
}

static void timeout_test(int sig)
{
    (void)sig;
    stop_children();
    _exit(124);
}

static void check(int ok, const char *step)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", step);
        exit(EXIT_FAILURE);
    }
}

static FILE *launch(const char *path, const char *port, pid_t *pid, int is_server)
{
    int output[2];
    check(pipe(output) == 0, "create output pipe");
    *pid = fork();
    check(*pid >= 0, "fork");
    if (*pid == 0) {
        close(output[0]);
        if (dup2(output[1], STDOUT_FILENO) < 0) _exit(126);
        close(output[1]);
        if (is_server) {
            execl(path, path, "--port", port, "--db", ":memory:", (char *)NULL);
        } else {
            execl(path, path, "--port", port, (char *)NULL);
        }
        perror(path);
        _exit(127);
    }
    close(output[1]);
    FILE *stream = fdopen(output[0], "r");
    check(stream != NULL, "open output stream");
    return stream;
}

static void expect_line(FILE *stream, const char *prefix)
{
    char line[128];
    if (!fgets(line, sizeof(line), stream)) {
        if (ferror(stream)) perror("read child output");
        else fprintf(stderr, "Child closed stdout before '%s'\n", prefix);
        exit(EXIT_FAILURE);
    }
    if (strncmp(line, prefix, strlen(prefix)) != 0) {
        fprintf(stderr, "Expected '%s', received '%s'\n", prefix, line);
        exit(EXIT_FAILURE);
    }
}

static int connect_client(void)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    check(fd >= 0 && connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0,
          "connect test client");
    return fd;
}

static void send_bytes(int fd, const char *bytes, size_t left)
{
    while (left) {
        ssize_t n = send(fd, bytes, left, MSG_NOSIGNAL);
        check(n > 0, "send test data");
        bytes += n;
        left -= (size_t)n;
    }
}

static void expect_pong(int fd)
{
    char reply[WIRE_SIZE];
    check(recv(fd, reply, sizeof(reply), MSG_WAITALL) == WIRE_SIZE &&
          memcmp(reply, pong, sizeof(reply)) == 0, "complete framed PONG");
}

int main(int argc, char **argv)
{
    check(argc == 3, "usage: test_flow SERVER SIMULATOR");
    atexit(stop_children);
    signal(SIGALRM, timeout_test);
    alarm(30);

    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int probe = socket(AF_INET, SOCK_STREAM, 0);
    socklen_t size = sizeof(address);
    check(probe >= 0 && bind(probe, (struct sockaddr *)&address, size) == 0 &&
          getsockname(probe, (struct sockaddr *)&address, &size) == 0, "pick port");
    char port[6];
    snprintf(port, sizeof(port), "%u", (unsigned)ntohs(address.sin_port));
    close(probe);

    FILE *server_log = launch(argv[1], port, &server, 1);
    expect_line(server_log, "Listening on ");
    int first = connect_client();
    int second = connect_client();
    FILE *sim_log = launch(argv[2], port, &simulator, 0);
    expect_line(sim_log, "Connected to ");
    expect_line(sim_log, "PONG\n");

    send_bytes(first, ping, WIRE_SIZE);
    expect_pong(first);
    const char tagged_ping[] = "\0\0\0\10PING\1\0\377\21";
    const char tagged_pong[] = "\0\0\0\10PONG\1\0\377\21";
    char tagged_reply[sizeof(tagged_pong) - 1];
    send_bytes(first, tagged_ping, sizeof(tagged_ping) - 1);
    check(recv(first, tagged_reply, sizeof(tagged_reply), MSG_WAITALL) == sizeof(tagged_reply)
          && memcmp(tagged_reply, tagged_pong, sizeof(tagged_reply)) == 0,
          "PONG echoes all four request ID bytes");
    send_bytes(first, ping, 2); /* Leave this reader in the middle of a header. */
    send_bytes(second, ping, WIRE_SIZE);
    expect_pong(second);
    close(first);

    char batch[WIRE_SIZE * 600];
    for (size_t i = 0; i < sizeof(batch); i += WIRE_SIZE)
        memcpy(batch + i, ping, WIRE_SIZE);
    send_bytes(second, batch, sizeof(batch));
    shutdown(second, SHUT_WR);
    for (int i = 0; i < 600; ++i) expect_pong(second);
    char byte;
    check(recv(second, &byte, 1, 0) == 0, "drain responses before closing");
    close(second);
    expect_line(sim_log, "PONG\n");

    /* More than the 64 slots: stale readers or leaked sockets break reuse. */
    for (int i = 0; i < 70; ++i) {
        int fd = connect_client();
        send_bytes(fd, ping, WIRE_SIZE);
        expect_pong(fd);
        close(fd);
    }
    /* Let both programs return through main so instrumented builds flush coverage. */
    int status;
    check(kill(server, SIGTERM) == 0, "stop server");
    check(waitpid(server, &status, 0) == server, "wait for server");
    server = 0;
    check(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_SUCCESS, "clean server shutdown");
    check(waitpid(simulator, &status, 0) == simulator, "wait for simulator after disconnect");
    simulator = 0;
    check(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE, "simulator exits on disconnect");
    fclose(sim_log);
    fclose(server_log);
    puts("PASS: two clients and simulator, disconnect, queued PONGs and slot reuse");
    return 0;
}
