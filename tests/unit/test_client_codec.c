#include "../../src/client/codec.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_account_and_device_fields(void)
{
    uint8_t buf[128];
    size_t n = client_encode_account_fields(buf, sizeof(buf), "pilot_1", "secret123");
    assert(n == strlen("pilot_1") + 1 + strlen("secret123") + 1);
    assert(strcmp((const char *)buf, "pilot_1") == 0);
    assert(strcmp((const char *)(buf + strlen("pilot_1") + 1), "secret123") == 0);
    assert(client_encode_account_fields(buf, 4, "pilot_1", "secret123") == 0);

    n = client_encode_device_fields(buf, sizeof(buf), "  SIM-01  ", "  Hanoi Drone  ");
    assert(n == strlen("SIM-01") + 1 + strlen("Hanoi Drone") + 1);
    assert(strcmp((const char *)buf, "SIM-01") == 0);
    assert(strcmp((const char *)(buf + strlen("SIM-01") + 1), "Hanoi Drone") == 0);
    assert(client_encode_device_fields(buf, sizeof(buf), "   ", "Name") == 0);
    assert(client_encode_device_fields(buf, sizeof(buf), "SIM-01", "   ") == 0);

    n = client_encode_device_id(buf, sizeof(buf), " SIM-01 ");
    assert(n == PROTO_DEVICE_ID_MAX);
    assert(strcmp((const char *)buf, "SIM-01") == 0);
    assert(buf[31] == '\0');
    assert(client_encode_device_id(buf, sizeof(buf), "") == 0);
}

static void test_commands_and_waypoints(void)
{
    uint8_t buf[64];
    assert(client_encode_power_command(buf, sizeof(buf), "SIM-01", true) == CLIENT_POWER_BODY_SIZE);
    assert(buf[PROTO_DEVICE_ID_MAX] == 1);
    assert(client_encode_power_command(buf, sizeof(buf), "SIM-01", false) == CLIENT_POWER_BODY_SIZE);
    assert(buf[PROTO_DEVICE_ID_MAX] == 0);

    assert(client_encode_control_command(buf, sizeof(buf), "SIM-01", 12.5, 60.0) == CLIENT_CONTROL_BODY_SIZE);
    assert(client_encode_control_command(buf, sizeof(buf), "SIM-01", -1.0, 60.0) == 0);
    assert(client_encode_control_command(buf, sizeof(buf), "SIM-01", 31.0, 60.0) == 0);
    assert(client_encode_control_command(buf, sizeof(buf), "SIM-01", 10.0, 501.0) == 0);

    struct client_waypoint wp = {.position = 2, .latitude = 21.0285, .longitude = 105.8542};
    strcpy(wp.device_id, "SIM-01");
    assert(client_encode_waypoint(buf, sizeof(buf), &wp) == CLIENT_WAYPOINT_BODY_SIZE);
    struct client_waypoint decoded;
    assert(client_decode_waypoint(buf, CLIENT_WAYPOINT_BODY_SIZE, &decoded) == 0);
    assert(strcmp(decoded.device_id, "SIM-01") == 0);
    assert(decoded.position == 2);
    assert(fabs(decoded.latitude - 21.0285) < 1e-4);
    assert(fabs(decoded.longitude - 105.8542) < 1e-4);

    wp.position = 0;
    assert(client_encode_waypoint(buf, sizeof(buf), &wp) == 0);
    wp.position = 1;
    wp.latitude = 95.0;
    assert(client_encode_waypoint(buf, sizeof(buf), &wp) == 0);
    wp.latitude = 21.0;
    wp.longitude = 190.0;
    assert(client_encode_waypoint(buf, sizeof(buf), &wp) == 0);
    assert(client_decode_waypoint(buf, 10, &decoded) == -1);
}

static void test_parsers_and_report_rows(void)
{
    struct client_device_summary devs[4];
    size_t count = 0;
    assert(client_parse_device_list("SIM-01:Drone%3AA%3B1:ONLINE;SIM-02:Backup:OFFLINE",
                                    devs, 4, &count) == 0);
    assert(count == 2);
    assert(strcmp(devs[0].id, "SIM-01") == 0);
    assert(strcmp(devs[0].name, "Drone:A;1") == 0);
    assert(strcmp(devs[0].state, "ONLINE") == 0);
    assert(strcmp(devs[1].id, "SIM-02") == 0);
    assert(strcmp(devs[1].state, "OFFLINE") == 0);
    assert(client_parse_device_list("   ", devs, 4, &count) == 0 && count == 0);

    struct client_waypoint wps[4];
    assert(client_parse_waypoint_list("SIM-01", "2,21.031,105.856;1,21.0285,105.8542",
                                      wps, 4, &count) == 0);
    assert(count == 2);
    assert(wps[0].position == 1 && wps[1].position == 2);
    assert(client_parse_waypoint_list("SIM-01", "bad,data", wps, 4, &count) == -1);
    assert(client_parse_waypoint_list("SIM-01", "0,21.0,105.0", wps, 4, &count) == -1);

    uint8_t hist_req[CLIENT_REPORT_HISTORY_BODY_SIZE];
    assert(client_encode_report_history(hist_req, sizeof(hist_req), "SIM-01", 42) == CLIENT_REPORT_HISTORY_BODY_SIZE);
    assert(hist_req[CLIENT_REPORT_HISTORY_BODY_SIZE - 1] == 42);

    struct proto_telemetry t = {
        .measured_at = 1765500000,
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 50.0,
        .speed_m_s = 12.0,
        .temperature_c = 28.5,
        .humidity_pct = 65.0,
        .air_quality_index = 42,
        .battery_pct = 88.5,
        .remaining_range_m = 4200.0,
    };
    strcpy(t.device_id, "SIM-01");
    strcpy(t.operating_state, "FLYING");

    uint8_t rrow[PROTO_REPORT_CURSOR_SIZE + PROTO_TELEMETRY_BODY_SIZE] = {0};
    rrow[7] = 99;
    assert(proto_encode_telemetry(rrow + PROTO_REPORT_CURSOR_SIZE,
                                  PROTO_TELEMETRY_BODY_SIZE, &t) == PROTO_TELEMETRY_BODY_SIZE);
    uint64_t next_cursor = 0;
    struct proto_telemetry out_rows[2];
    assert(client_decode_report_rows(rrow, sizeof(rrow), &next_cursor, out_rows, 2, &count) == 0);
    assert(next_cursor == 99 && count == 1);
    assert(strcmp(out_rows[0].device_id, "SIM-01") == 0);
    assert(out_rows[0].air_quality_index == 42);
    assert(client_decode_report_rows(rrow, 3, &next_cursor, out_rows, 2, &count) == -1);
    assert(client_decode_report_rows(rrow, 10, &next_cursor, out_rows, 2, &count) == -1);

    for (int s = PROTO_OK; s <= PROTO_ERR_INTERNAL; ++s) {
        assert(client_status_message_vi((enum proto_status)s)[0] != '\0');
    }
}

int main(void)
{
    test_account_and_device_fields();
    test_commands_and_waypoints();
    test_parsers_and_report_rows();
    puts("PASS: client codec encoders, decoders, and parsers");
    return 0;
}
