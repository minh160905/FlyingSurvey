#include "../../src/common/protocol.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_message_roundtrip(void)
{
    uint8_t buf[64];
    const uint8_t body[] = "SIM-01";
    size_t len = proto_encode_message(buf, sizeof(buf), PROTO_OP_DEV_GET, 42u,
                                      body, sizeof(body) - 1);
    assert(len == PROTO_HEADER_SIZE + 6);

    struct proto_header hdr;
    const uint8_t *out_body = NULL;
    size_t out_len = 0;
    assert(proto_decode_message(buf, len, &hdr, &out_body, &out_len) == 0);
    assert(memcmp(hdr.opcode, PROTO_OP_DEV_GET, PROTO_OPCODE_SIZE) == 0);
    assert(hdr.request_id == 42u);
    assert(out_len == 6);
    assert(memcmp(out_body, "SIM-01", 6) == 0);

    assert(proto_decode_message(buf, PROTO_HEADER_SIZE - 1, &hdr, NULL, NULL) == -1);
    assert(proto_encode_message(buf, 4, PROTO_OP_PING, 1u, NULL, 0) == 0);
}

static void test_response_roundtrip(void)
{
    uint8_t buf[128];
    size_t len = proto_encode_response(buf, sizeof(buf), 99u,
                                       PROTO_ERR_FORBIDDEN, "Access denied");
    assert(len > PROTO_HEADER_SIZE);

    struct proto_header hdr;
    const uint8_t *body = NULL;
    size_t body_len = 0;
    assert(proto_decode_message(buf, len, &hdr, &body, &body_len) == 0);
    assert(memcmp(hdr.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0);
    assert(hdr.request_id == 99u);

    enum proto_status status = PROTO_OK;
    char detail[64];
    assert(proto_decode_response(body, body_len, &status, detail, sizeof(detail)) == 0);
    assert(status == PROTO_ERR_FORBIDDEN);
    assert(strcmp(detail, "Access denied") == 0);
    assert(strcmp(proto_status_name(status), "FORBIDDEN") == 0);

    assert(proto_decode_response(body, body_len - 1, &status, detail, sizeof(detail)) == -1);
}

static void test_telemetry_roundtrip(void)
{
    struct proto_telemetry in = {
        .device_id = "SIM-01",
        .measured_at = 1764500000LL,
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 120.5,
        .speed_m_s = 12.25,
        .temperature_c = 28.5,
        .humidity_pct = 65.0,
        .air_quality_index = 42,
        .operating_state = "FLYING",
        .battery_pct = 84.5,
        .remaining_range_m = 3200.0
    };
    uint8_t wire[PROTO_TELEMETRY_BODY_SIZE];
    assert(proto_encode_telemetry(wire, sizeof(wire), &in) == PROTO_TELEMETRY_BODY_SIZE);

    struct proto_telemetry out;
    assert(proto_decode_telemetry(wire, sizeof(wire), &out) == 0);
    assert(strcmp(out.device_id, "SIM-01") == 0);
    assert(out.measured_at == 1764500000LL);
    assert(fabs(out.latitude - 21.0285) < 1e-4);
    assert(fabs(out.longitude - 105.8542) < 1e-4);
    assert(fabs(out.altitude_m - 120.5) < 1e-3);
    assert(fabs(out.speed_m_s - 12.25) < 1e-3);
    assert(fabs(out.temperature_c - 28.5) < 1e-3);
    assert(fabs(out.humidity_pct - 65.0) < 1e-3);
    assert(out.air_quality_index == 42);
    assert(strcmp(out.operating_state, "FLYING") == 0);
    assert(fabs(out.battery_pct - 84.5) < 1e-3);
    assert(fabs(out.remaining_range_m - 3200.0) < 1e-2);

    /* Reject out-of-range latitude and battery. */
    struct proto_telemetry bad = in;
    bad.latitude = 95.0;
    assert(proto_encode_telemetry(wire, sizeof(wire), &bad) == 0);
    bad = in;
    bad.battery_pct = 120.0;
    assert(proto_encode_telemetry(wire, sizeof(wire), &bad) == 0);
}

int main(void)
{
    test_message_roundtrip();
    test_response_roundtrip();
    test_telemetry_roundtrip();
    puts("PASS: protocol header, response, and telemetry codec");
    return 0;
}
