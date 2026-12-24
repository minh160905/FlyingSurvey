#define _POSIX_C_SOURCE 200809L
#include "transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int remaining_ms(int64_t deadline_ms)
{
    int64_t diff = deadline_ms - monotonic_ms();
    if (diff <= 0) return 0;
    return diff > 600000 ? 600000 : (int)diff;
}

static bool set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void client_transport_init(struct client_transport *tr,
                           const char *host, uint16_t port, int timeout_ms)
{
    if (!tr) return;
    memset(tr, 0, sizeof(*tr));
    snprintf(tr->host, sizeof(tr->host), "%s", (host && *host) ? host : "127.0.0.1");
    tr->port = port;
    tr->timeout_ms = timeout_ms > 0 ? timeout_ms : 3000;
    tr->fd = -1;
}

void client_transport_set_telemetry_cb(struct client_transport *tr,
                                       client_telemetry_callback cb, void *ctx)
{
    if (!tr) return;
    tr->on_telemetry = cb;
    tr->on_telemetry_ctx = ctx;
}

void client_transport_disconnect(struct client_transport *tr)
{
    if (!tr) return;
    if (tr->fd >= 0) {
        close(tr->fd);
        tr->fd = -1;
    }
    tr->reader.used = 0;
}

bool client_transport_is_connected(const struct client_transport *tr)
{
    return tr && tr->fd >= 0;
}

int client_transport_fd(const struct client_transport *tr)
{
    return tr ? tr->fd : -1;
}

enum client_transport_err client_transport_connect(struct client_transport *tr)
{
    if (!tr || tr->port == 0) return CLIENT_TR_ERR_INVALID;
    if (tr->fd >= 0) return CLIENT_TR_OK;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)tr->port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(tr->host, port_str, &hints, &res) != 0 || !res) {
        return CLIENT_TR_ERR_CONNECT;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0 || !set_nonblocking(fd)) {
        if (fd >= 0) close(fd);
        freeaddrinfo(res);
        return CLIENT_TR_ERR_CONNECT;
    }

    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);

    if (rc < 0) {
        if (errno != EINPROGRESS) {
            close(fd);
            return CLIENT_TR_ERR_CONNECT;
        }
        int64_t deadline = monotonic_ms() + tr->timeout_ms;
        for (;;) {
            int wait = remaining_ms(deadline);
            if (wait <= 0) {
                close(fd);
                return CLIENT_TR_ERR_TIMEOUT;
            }
            struct pollfd pfd = {.fd = fd, .events = POLLOUT};
            int ready = poll(&pfd, 1, wait);
            if (ready < 0) {
                if (errno == EINTR) continue;
                close(fd);
                return CLIENT_TR_ERR_CONNECT;
            }
            if (ready == 0) {
                close(fd);
                return CLIENT_TR_ERR_TIMEOUT;
            }
            int so_err = 0;
            socklen_t err_len = sizeof(so_err);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &err_len) != 0 || so_err != 0) {
                close(fd);
                return CLIENT_TR_ERR_CONNECT;
            }
            break;
        }
    }

    tr->fd = fd;
    tr->reader.used = 0;
    return CLIENT_TR_OK;
}

static enum client_transport_err send_all_deadline(struct client_transport *tr,
                                                   const uint8_t *data, size_t len,
                                                   int64_t deadline_ms)
{
    size_t sent = 0;
    while (sent < len) {
        int wait = remaining_ms(deadline_ms);
        if (wait <= 0) return CLIENT_TR_ERR_TIMEOUT;

        struct pollfd pfd = {.fd = tr->fd, .events = POLLOUT};
        int ready = poll(&pfd, 1, wait);
        if (ready < 0) {
            if (errno == EINTR) continue;
            client_transport_disconnect(tr);
            return CLIENT_TR_ERR_DISCONNECTED;
        }
        if (ready == 0) return CLIENT_TR_ERR_TIMEOUT;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            client_transport_disconnect(tr);
            return CLIENT_TR_ERR_DISCONNECTED;
        }

        ssize_t n = send(tr->fd, data + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            client_transport_disconnect(tr);
            return CLIENT_TR_ERR_DISCONNECTED;
        }
        if (n == 0) {
            client_transport_disconnect(tr);
            return CLIENT_TR_ERR_DISCONNECTED;
        }
        sent += (size_t)n;
    }
    return CLIENT_TR_OK;
}

struct wait_state {
    struct client_transport *tr;
    bool expecting_reply;
    uint32_t expected_id;
    bool matched;
    bool protocol_error;
    struct client_reply *reply;
};

static void on_frame_received(const uint8_t *payload, size_t length, void *context)
{
    struct wait_state *st = context;
    if (st->protocol_error) return;

    struct proto_header hdr;
    const uint8_t *body = NULL;
    size_t body_len = 0;
    if (proto_decode_message(payload, length, &hdr, &body, &body_len) != 0) {
        st->protocol_error = true;
        return;
    }

    if (memcmp(hdr.opcode, PROTO_OP_TELEMETRY, PROTO_OPCODE_SIZE) == 0) {
        struct proto_telemetry report;
        if (proto_decode_telemetry(body, body_len, &report) == 0 && st->tr->on_telemetry) {
            st->tr->on_telemetry(&report, st->tr->on_telemetry_ctx);
        }
        return;
    }

    if (st->expecting_reply && !st->matched && hdr.request_id == st->expected_id && st->reply) {
        st->reply->err = CLIENT_TR_OK;
        memcpy(st->reply->opcode, hdr.opcode, PROTO_OPCODE_SIZE);
        st->reply->request_id = hdr.request_id;
        if (body_len > sizeof(st->reply->body)) {
            st->protocol_error = true;
            return;
        }
        if (body_len > 0) memcpy(st->reply->body, body, body_len);
        st->reply->body_len = body_len;
        st->matched = true;
    }
}

static enum client_transport_err read_once(struct client_transport *tr,
                                           struct wait_state *st,
                                           int wait_ms)
{
    struct pollfd pfd = {.fd = tr->fd, .events = POLLIN};
    int ready = poll(&pfd, 1, wait_ms);
    if (ready < 0) {
        if (errno == EINTR) return CLIENT_TR_OK;
        client_transport_disconnect(tr);
        return CLIENT_TR_ERR_DISCONNECTED;
    }
    if (ready == 0) return CLIENT_TR_ERR_TIMEOUT;
    if (pfd.revents & (POLLERR | POLLNVAL)) {
        client_transport_disconnect(tr);
        return CLIENT_TR_ERR_DISCONNECTED;
    }

    uint8_t chunk[4096];
    ssize_t n = recv(tr->fd, chunk, sizeof(chunk), 0);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return CLIENT_TR_OK;
        client_transport_disconnect(tr);
        return CLIENT_TR_ERR_DISCONNECTED;
    }
    if (n == 0) {
        client_transport_disconnect(tr);
        return CLIENT_TR_ERR_DISCONNECTED;
    }
    if (frame_feed(&tr->reader, chunk, (size_t)n, on_frame_received, st) != 0 ||
        st->protocol_error) {
        client_transport_disconnect(tr);
        return CLIENT_TR_ERR_PROTOCOL;
    }
    return CLIENT_TR_OK;
}

enum client_transport_err client_transport_poll_unsolicited(struct client_transport *tr,
                                                            int timeout_ms)
{
    if (!tr || tr->fd < 0) return CLIENT_TR_ERR_DISCONNECTED;
    struct wait_state st = {
        .tr = tr,
        .expecting_reply = false,
        .expected_id = 0,
        .matched = false,
        .protocol_error = false,
        .reply = NULL,
    };
    enum client_transport_err err = read_once(tr, &st, timeout_ms);
    return err == CLIENT_TR_ERR_TIMEOUT ? CLIENT_TR_OK : err;
}

enum client_transport_err client_transport_request(struct client_transport *tr,
                                                   const char opcode[PROTO_OPCODE_SIZE],
                                                   const uint8_t *body, size_t body_len,
                                                   struct client_reply *reply)
{
    if (!tr || !opcode || !reply) return CLIENT_TR_ERR_INVALID;
    memset(reply, 0, sizeof(*reply));

    if (tr->fd < 0) {
        enum client_transport_err cerr = client_transport_connect(tr);
        if (cerr != CLIENT_TR_OK) {
            reply->err = cerr;
            return cerr;
        }
    }

    uint32_t req_id = ++tr->next_request_id;
    if (req_id == 0) req_id = ++tr->next_request_id;

    uint8_t payload[FRAME_MAX_PAYLOAD];
    size_t payload_len = proto_encode_message(payload, sizeof(payload), opcode,
                                              req_id, body, body_len);
    if (payload_len == 0) {
        reply->err = CLIENT_TR_ERR_INVALID;
        return CLIENT_TR_ERR_INVALID;
    }

    uint8_t wire[FRAME_HEADER_SIZE + FRAME_MAX_PAYLOAD];
    size_t wire_len = frame_encode(wire, sizeof(wire), payload, payload_len);
    if (wire_len == 0) {
        reply->err = CLIENT_TR_ERR_INVALID;
        return CLIENT_TR_ERR_INVALID;
    }

    int64_t deadline = monotonic_ms() + tr->timeout_ms;
    enum client_transport_err serr = send_all_deadline(tr, wire, wire_len, deadline);
    if (serr != CLIENT_TR_OK) {
        reply->err = serr;
        return serr;
    }

    struct wait_state st = {
        .tr = tr,
        .expecting_reply = true,
        .expected_id = req_id,
        .matched = false,
        .protocol_error = false,
        .reply = reply,
    };

    while (!st.matched) {
        int wait = remaining_ms(deadline);
        if (wait <= 0) {
            reply->err = CLIENT_TR_ERR_TIMEOUT;
            return CLIENT_TR_ERR_TIMEOUT;
        }
        enum client_transport_err rerr = read_once(tr, &st, wait);
        if (rerr != CLIENT_TR_OK) {
            reply->err = rerr;
            return rerr;
        }
    }
    return CLIENT_TR_OK;
}

const char *client_transport_error_vi(enum client_transport_err err)
{
    switch (err) {
    case CLIENT_TR_OK: return "Thành công";
    case CLIENT_TR_ERR_INVALID: return "Dữ liệu yêu cầu không hợp lệ";
    case CLIENT_TR_ERR_CONNECT: return "Không thể kết nối tới máy chủ";
    case CLIENT_TR_ERR_DISCONNECTED: return "Mất kết nối tới máy chủ";
    case CLIENT_TR_ERR_TIMEOUT: return "Hết thời gian chờ phản hồi từ máy chủ";
    case CLIENT_TR_ERR_PROTOCOL: return "Phản hồi từ máy chủ không đúng định dạng";
    default: return "Lỗi mạng không xác định";
    }
}
