#define _POSIX_C_SOURCE 200809L
#include "../../src/client/transport.h"
#include "../../src/common/frame.h"
#include "../../src/common/protocol.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static void send_all(int fd, const uint8_t *buf, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        assert(n > 0);
        sent += (size_t)n;
    }
}

static void recv_exact(int fd, uint8_t *buf, size_t len)
{
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        assert(n > 0);
        got += (size_t)n;
    }
}

static int open_listener(uint16_t *out_port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    socklen_t len = sizeof(addr);
    assert(getsockname(fd, (struct sockaddr *)&addr, &len) == 0);
    assert(listen(fd, 4) == 0);
    *out_port = ntohs(addr.sin_port);
    return fd;
}

static void send_sample_tele(int peer)
{
    struct proto_telemetry t = {
        .measured_at = 1765500000,
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 45.0,
        .speed_m_s = 10.0,
        .temperature_c = 27.0,
        .humidity_pct = 60.0,
        .air_quality_index = 32,
        .battery_pct = 90.0,
        .remaining_range_m = 4500.0,
    };
    strcpy(t.device_id, "SIM-01");
    strcpy(t.operating_state, "FLYING");

    uint8_t tbody[PROTO_TELEMETRY_BODY_SIZE];
    assert(proto_encode_telemetry(tbody, sizeof(tbody), &t) == sizeof(tbody));
    uint8_t payload[256], wire[256];
    size_t plen = proto_encode_message(payload, sizeof(payload), PROTO_OP_TELEMETRY, 0, tbody, sizeof(tbody));
    size_t wlen = frame_encode(wire, sizeof(wire), payload, plen);
    send_all(peer, wire, wlen);
}

struct mock_ctx {
    int listener;
};

static void *mock_server_fragmented_and_tele(void *arg)
{
    struct mock_ctx *ctx = arg;
    int peer = accept(ctx->listener, NULL, NULL);
    assert(peer >= 0);

    uint8_t req[12];
    recv_exact(peer, req, sizeof(req));
    struct proto_header hdr;
    assert(proto_decode_message(req + 4, 8, &hdr, NULL, NULL) == 0);
    assert(memcmp(hdr.opcode, PROTO_OP_PING, 4) == 0);

    send_sample_tele(peer);

    /* Stale reply with wrong request_id */
    uint8_t payload[256], wire[256];
    size_t plen = proto_encode_message(payload, sizeof(payload), PROTO_OP_PONG, 9999, NULL, 0);
    size_t wlen = frame_encode(wire, sizeof(wire), payload, plen);
    send_all(peer, wire, wlen);

    /* Matching reply split across two writes */
    plen = proto_encode_message(payload, sizeof(payload), PROTO_OP_PONG, hdr.request_id, NULL, 0);
    wlen = frame_encode(wire, sizeof(wire), payload, plen);
    send_all(peer, wire, 3);
    struct timespec pause_ts = {.tv_nsec = 25000000L};
    nanosleep(&pause_ts, NULL);
    send_all(peer, wire + 3, wlen - 3);

    /* Push another unsolicited TELE after a short delay while client is idle */
    nanosleep(&pause_ts, NULL);
    nanosleep(&pause_ts, NULL);
    send_sample_tele(peer);

    /* Read second PING, then close abruptly to test disconnect + reconnect */
    recv_exact(peer, req, sizeof(req));
    close(peer);

    /* Accept reconnected client, answer third PING, then send invalid short frame */
    peer = accept(ctx->listener, NULL, NULL);
    assert(peer >= 0);
    recv_exact(peer, req, sizeof(req));
    assert(proto_decode_message(req + 4, 8, &hdr, NULL, NULL) == 0);
    plen = proto_encode_message(payload, sizeof(payload), PROTO_OP_PONG, hdr.request_id, NULL, 0);
    wlen = frame_encode(wire, sizeof(wire), payload, plen);
    send_all(peer, wire, wlen);

    /* Read fourth PING and send a malformed 3-byte frame (< PROTO_HEADER_SIZE) */
    recv_exact(peer, req, sizeof(req));
    const uint8_t bad_frame[] = {0, 0, 0, 3, 'B', 'A', 'D'};
    send_all(peer, bad_frame, sizeof(bad_frame));
    close(peer);

    /* Accept one more connection and send invalid wire length (0) */
    peer = accept(ctx->listener, NULL, NULL);
    assert(peer >= 0);
    recv_exact(peer, req, sizeof(req));
    const uint8_t zero_len[] = {0, 0, 0, 0};
    send_all(peer, zero_len, sizeof(zero_len));
    close(peer);
    return NULL;
}

static void on_tele(const struct proto_telemetry *report, void *ctx)
{
    int *seen = ctx;
    if (strcmp(report->device_id, "SIM-01") == 0 && report->air_quality_index == 32) {
        ++(*seen);
    }
}

static void test_transport_flow(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_ctx ctx = {.listener = listener};
    pthread_t th;
    assert(pthread_create(&th, NULL, mock_server_fragmented_and_tele, &ctx) == 0);

    struct client_transport tr;
    client_transport_init(&tr, "127.0.0.1", port, 2000);
    int tele_seen = 0;
    client_transport_set_telemetry_cb(&tr, on_tele, &tele_seen);
    assert(client_transport_fd(&tr) == -1);
    assert(client_transport_poll_unsolicited(&tr, 10) == CLIENT_TR_ERR_DISCONNECTED);

    struct client_reply reply;
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_OK);
    assert(memcmp(reply.opcode, PROTO_OP_PONG, 4) == 0);
    assert(tele_seen >= 1);
    assert(client_transport_is_connected(&tr));
    assert(client_transport_fd(&tr) >= 0);
    /* Connect when already connected is a no-op */
    assert(client_transport_connect(&tr) == CLIENT_TR_OK);

    /* Poll idle unsolicited TELE */
    if (tele_seen < 2) {
        assert(client_transport_poll_unsolicited(&tr, 300) == CLIENT_TR_OK);
    }
    assert(tele_seen == 2);
    /* Poll with nothing available returns OK (timeout absorbed) */
    assert(client_transport_poll_unsolicited(&tr, 10) == CLIENT_TR_OK);

    /* Second request hits server disconnect */
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_DISCONNECTED);
    assert(!client_transport_is_connected(&tr));

    /* Third request auto-reconnects and succeeds */
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_OK);
    assert(memcmp(reply.opcode, PROTO_OP_PONG, 4) == 0);

    /* Fourth request receives malformed payload (< 8 bytes) -> protocol error */
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_PROTOCOL);
    assert(!client_transport_is_connected(&tr));

    /* Fifth request receives zero-length frame header -> protocol error */
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_PROTOCOL);

    client_transport_disconnect(&tr);
    pthread_join(th, NULL);
    close(listener);
}

static void *mock_server_timeout(void *arg)
{
    struct mock_ctx *ctx = arg;
    int peer = accept(ctx->listener, NULL, NULL);
    assert(peer >= 0);
    uint8_t req[12];
    recv_exact(peer, req, sizeof(req));
    struct timespec ts = {.tv_nsec = 350000000L};
    nanosleep(&ts, NULL);
    close(peer);
    return NULL;
}

static void test_transport_timeout_and_errors(void)
{
    uint16_t port = 0;
    int listener = open_listener(&port);
    struct mock_ctx ctx = {.listener = listener};
    pthread_t th;
    assert(pthread_create(&th, NULL, mock_server_timeout, &ctx) == 0);

    struct client_transport tr;
    client_transport_init(&tr, "127.0.0.1", port, 150);
    struct client_reply reply;
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_TIMEOUT);
    client_transport_disconnect(&tr);
    pthread_join(th, NULL);
    close(listener);

    /* Invalid port, refused connection, invalid arguments, oversized body */
    client_transport_init(&tr, NULL, 0, 0);
    assert(client_transport_connect(&tr) == CLIENT_TR_ERR_INVALID);
    assert(client_transport_request(&tr, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_INVALID);
    assert(client_transport_request(NULL, PROTO_OP_PING, NULL, 0, &reply) == CLIENT_TR_ERR_INVALID);

    /* Connect to closed port -> CLIENT_TR_ERR_CONNECT */
    uint16_t closed_port = 0;
    int tmp = open_listener(&closed_port);
    close(tmp);
    client_transport_init(&tr, "127.0.0.1", closed_port, 500);
    assert(client_transport_connect(&tr) == CLIENT_TR_ERR_CONNECT);

    /* Oversized body fails encode */
    client_transport_init(&tr, "127.0.0.1", closed_port, 500);
    static uint8_t huge[FRAME_MAX_PAYLOAD + 16];
    tr.fd = 9999; /* force past connect to hit encode check */
    assert(client_transport_request(&tr, PROTO_OP_PING, huge, sizeof(huge), &reply) == CLIENT_TR_ERR_INVALID);
    tr.fd = -1;

    for (int e = CLIENT_TR_OK; e <= CLIENT_TR_ERR_PROTOCOL + 1; ++e) {
        assert(client_transport_error_vi((enum client_transport_err)e)[0] != '\0');
    }
}

int main(void)
{
    test_transport_flow();
    test_transport_timeout_and_errors();
    puts("PASS: client transport framing, unsolicited TELE, disconnect/reconnect, timeout");
    return 0;
}
