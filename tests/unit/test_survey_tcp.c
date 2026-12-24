#include "../../src/server/survey_tcp.h"
#include "../../src/server/account_tcp.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put_u32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v >> 24);
    dst[1] = (uint8_t)(v >> 16);
    dst[2] = (uint8_t)(v >> 8);
    dst[3] = (uint8_t)v;
}

static void put_f32(uint8_t *dst, float v)
{
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    put_u32(dst, bits);
}

static size_t pack_two_strings(uint8_t *buf, const char *a, const char *b)
{
    size_t la = strlen(a) + 1;
    size_t lb = strlen(b) + 1;
    memcpy(buf, a, la);
    memcpy(buf + la, b, lb);
    return la + lb;
}

static void pack_fixed_id(uint8_t out[PROTO_DEVICE_ID_MAX], const char *id)
{
    memset(out, 0, PROTO_DEVICE_ID_MAX);
    memcpy(out, id, strlen(id));
}

int main(void)
{
    struct session_store sessions;
    session_store_init(&sessions, 600);
    assert(session_create(&sessions, 10, 1, "pilot_a", 100));
    assert(session_create(&sessions, 11, 2, "pilot_b", 100));

    struct survey_tcp svc;
    survey_tcp_init(&svc, &sessions, 2000);
    struct account_tcp accounts;
    assert(account_tcp_open(&accounts, ":memory:") == 0);
    svc.db = accounts.db;
    assert(sqlite3_exec(svc.db,
        "INSERT INTO accounts(id,username,password_hash) VALUES(1,'pilot_a','x'),(2,'pilot_b','x')",
        NULL, NULL, NULL) == SQLITE_OK);
    assert(survey_tcp_is_survey_opcode(PROTO_OP_DEV_ADD));
    assert(!survey_tcp_is_survey_opcode(PROTO_OP_LOGIN));

    /* Unauthenticated client is rejected. */
    uint8_t body[128];
    size_t len = pack_two_strings(body, "SIM-01", "Drone A");
    struct proto_header hdr = {.opcode = {'D', 'A', 'D', 'D'}, .request_id = 1};
    assert(survey_tcp_dispatch(&svc, 99, 100000, &hdr, body, len).status == PROTO_ERR_UNAUTHORIZED);

    /* Owner adds, updates, lists, and gets device. */
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, body, len).status == PROTO_OK);
    memcpy(hdr.opcode, PROTO_OP_DEV_UPDATE, 4);
    len = pack_two_strings(body, "SIM-01", "Drone Alpha");
    assert(survey_tcp_dispatch(&svc, 11, 100000, &hdr, body, len).status == PROTO_ERR_FORBIDDEN);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, body, len).status == PROTO_OK);

    memcpy(hdr.opcode, PROTO_OP_DEV_LIST, 4);
    struct survey_dispatch_result listed = survey_tcp_dispatch(&svc, 10, 100000, &hdr, NULL, 0);
    assert(listed.status == PROTO_OK);
    assert(strstr(listed.detail, "SIM-01:Drone Alpha:OFFLINE") != NULL);

    /* Waypoint add, list, update, delete. */
    uint8_t wp_body[PROTO_DEVICE_ID_MAX + 12];
    pack_fixed_id(wp_body, "SIM-01");
    put_u32(wp_body + 32, 2);
    put_f32(wp_body + 36, 21.0285f);
    put_f32(wp_body + 40, 105.8542f);
    memcpy(hdr.opcode, PROTO_OP_WP_ADD, 4);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_OK);
    assert(survey_tcp_dispatch(&svc, 11, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_ERR_FORBIDDEN);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_ERR_CONFLICT);
    put_u32(wp_body + 32, 1);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_OK);

    uint8_t id_body[PROTO_DEVICE_ID_MAX];
    pack_fixed_id(id_body, "SIM-01");
    memcpy(hdr.opcode, PROTO_OP_WP_LIST, 4);
    struct survey_dispatch_result wlist = survey_tcp_dispatch(&svc, 10, 100000, &hdr, id_body, sizeof(id_body));
    assert(wlist.status == PROTO_OK);
    assert(strncmp(wlist.detail, "1,", 2) == 0 && strstr(wlist.detail, ";2,") != NULL);
    assert(survey_tcp_dispatch(&svc, 11, 100000, &hdr, id_body, sizeof(id_body)).status == PROTO_ERR_FORBIDDEN);

    memcpy(hdr.opcode, PROTO_OP_WP_UPDATE, 4);
    put_f32(wp_body + 36, 22.0f);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_OK);
    assert(sqlite3_exec(svc.db, "CREATE TRIGGER fail_waypoint_insert BEFORE INSERT ON waypoints "
                        "BEGIN SELECT RAISE(ABORT,'test write failure'); END", NULL, NULL, NULL) == SQLITE_OK);
    put_f32(wp_body + 36, 23.0f);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_ERR_INTERNAL);
    assert(sqlite3_exec(svc.db, "DROP TRIGGER fail_waypoint_insert", NULL, NULL, NULL) == SQLITE_OK);
    struct schedule_waypoint saved[2];
    assert(schedule_list_waypoints(&svc.schedules, "SIM-01", saved, 2) == 2);
    assert(saved[0].latitude == 22.0);
    schedule_store_init(&svc.schedules);
    assert(survey_db_load_waypoints(svc.db, &svc.schedules));
    assert(schedule_list_waypoints(&svc.schedules, "SIM-01", saved, 2) == 2);
    assert(saved[0].position == 1 && saved[0].latitude == 22.0 && saved[1].position == 2);
    memcpy(hdr.opcode, PROTO_OP_WP_DELETE, 4);
    put_u32(wp_body + 32, 2);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, wp_body, sizeof(wp_body)).status == PROTO_OK);

    /* Power command fails while offline, then succeeds after device sends TELE on fd 25. */
    uint8_t pwr_body[PROTO_DEVICE_ID_MAX + 1];
    pack_fixed_id(pwr_body, "SIM-01");
    pwr_body[32] = 1;
    memcpy(hdr.opcode, PROTO_OP_DEV_POWER, 4);
    hdr.request_id = 77;
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, pwr_body, sizeof(pwr_body)).status == PROTO_ERR_OFFLINE);

    struct proto_telemetry tele = {
        .device_id = "SIM-01", .measured_at = 1765500000LL,
        .latitude = 21.0285, .longitude = 105.8542, .altitude_m = 50.0,
        .speed_m_s = 10.0, .temperature_c = 27.0, .humidity_pct = 65.0,
        .air_quality_index = 35, .operating_state = "IDLE",
        .battery_pct = 96.0, .remaining_range_m = 4800.0
    };
    uint8_t tele_wire[PROTO_TELEMETRY_BODY_SIZE];
    assert(proto_encode_telemetry(tele_wire, sizeof(tele_wire), &tele) == sizeof(tele_wire));
    memcpy(hdr.opcode, PROTO_OP_TELEMETRY, 4);
    assert(survey_tcp_dispatch(&svc, 10, 100000, &hdr, tele_wire, sizeof(tele_wire)).status == PROTO_ERR_FORBIDDEN);
    struct survey_dispatch_result first = survey_tcp_dispatch(&svc, 25, 100000, &hdr, tele_wire, sizeof(tele_wire));
    assert(first.status == PROTO_OK && first.sync_route);
    assert(survey_tcp_dispatch(&svc, 26, 100000, &hdr, tele_wire, sizeof(tele_wire)).status == PROTO_ERR_FORBIDDEN);
    for (size_t i = 0; i < PROTO_REPORT_PAGE_SIZE; ++i) {
        tele.measured_at++;
        assert(proto_encode_telemetry(tele_wire, sizeof(tele_wire), &tele) == sizeof(tele_wire));
        struct survey_dispatch_result saved_report = survey_tcp_dispatch(&svc, 25, 100000, &hdr, tele_wire, sizeof(tele_wire));
        assert(saved_report.status == PROTO_OK && !saved_report.sync_route);
    }

    memcpy(hdr.opcode, PROTO_OP_REPORT_LATEST, 4);
    assert(survey_tcp_dispatch(&svc, 11, 100000, &hdr, id_body, sizeof(id_body)).status == PROTO_ERR_FORBIDDEN);
    struct survey_dispatch_result latest = survey_tcp_dispatch(&svc, 10, 100000, &hdr, id_body, sizeof(id_body));
    assert(latest.status == PROTO_OK && latest.report_rows_len == PROTO_REPORT_CURSOR_SIZE + PROTO_TELEMETRY_BODY_SIZE);
    struct proto_telemetry decoded;
    assert(proto_decode_telemetry(latest.report_rows + PROTO_REPORT_CURSOR_SIZE,
                                 PROTO_TELEMETRY_BODY_SIZE, &decoded) == 0);
    assert(decoded.measured_at == tele.measured_at);

    uint8_t history_body[PROTO_DEVICE_ID_MAX + PROTO_REPORT_CURSOR_SIZE] = {0};
    pack_fixed_id(history_body, "SIM-01");
    memcpy(hdr.opcode, PROTO_OP_REPORT_HISTORY, 4);
    struct survey_dispatch_result page = survey_tcp_dispatch(&svc, 10, 100000, &hdr, history_body, sizeof(history_body));
    assert(page.status == PROTO_OK && page.report_rows_len == sizeof(page.report_rows));
    memcpy(history_body + PROTO_DEVICE_ID_MAX, page.report_rows, PROTO_REPORT_CURSOR_SIZE);
    page = survey_tcp_dispatch(&svc, 10, 100000, &hdr, history_body, sizeof(history_body));
    assert(page.status == PROTO_OK && page.report_rows_len == PROTO_REPORT_CURSOR_SIZE + PROTO_TELEMETRY_BODY_SIZE);
    const uint8_t empty_cursor[PROTO_REPORT_CURSOR_SIZE] = {0};
    assert(memcmp(page.report_rows, empty_cursor, sizeof(empty_cursor)) == 0);
    assert(proto_decode_telemetry(page.report_rows + PROTO_REPORT_CURSOR_SIZE,
                                 PROTO_TELEMETRY_BODY_SIZE, &decoded) == 0);
    assert(decoded.measured_at == 1765500000LL);

    memcpy(hdr.opcode, PROTO_OP_DEV_POWER, 4);
    hdr.request_id = 78;
    struct survey_dispatch_result pwr = survey_tcp_dispatch(&svc, 10, 101000, &hdr, pwr_body, sizeof(pwr_body));
    assert(pwr.status == PROTO_OK && pwr.has_forward && pwr.forward_fd == 25);

    /* Device disconnect fails pending commands. */
    struct pending_command failed[4];
    assert(survey_tcp_on_disconnect(&svc, 25, failed, 4) == 1);
    assert(failed[0].client_fd == 10 && failed[0].client_request_id == 78);

    assert(sqlite3_close(accounts.db) == SQLITE_OK);
    puts("PASS: survey TCP dispatch for devices, waypoints, control, and telemetry");
    return 0;
}
