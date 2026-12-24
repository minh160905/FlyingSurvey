#include "../../src/server/router.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_command_routing_and_failures(void)
{
    struct command_router router;
    command_router_init(&router, 2000);

    uint32_t f1 = command_router_track(&router, 4, 101, 20, "SIM-01", PROTO_OP_DEV_POWER, 1000);
    uint32_t f2 = command_router_track(&router, 4, 102, 20, "SIM-01", PROTO_OP_DEV_CONTROL, 1500);
    uint32_t f3 = command_router_track(&router, 5, 201, 21, "SIM-02", PROTO_OP_DEV_POWER, 1600);
    assert(f1 != 0 && f2 != 0 && f3 != 0);
    assert(command_router_pending_count(&router) == 3);

    /* Resolve ACK from wrong device_fd must fail; matching device_fd succeeds. */
    struct pending_command resolved;
    assert(!command_router_resolve(&router, 21, f1, &resolved));
    assert(command_router_resolve(&router, 20, f1, &resolved));
    assert(resolved.client_fd == 4 && resolved.client_request_id == 101);
    assert(memcmp(resolved.opcode, PROTO_OP_DEV_POWER, PROTO_OPCODE_SIZE) == 0);

    /* Timeout expires f2 at 3500ms while f3 (deadline 3600ms) remains pending. */
    struct pending_command timed_out[4];
    assert(command_router_expire(&router, 3500, timed_out, 4) == 1);
    assert(timed_out[0].forward_id == f2 && timed_out[0].client_request_id == 102);
    assert(command_router_pending_count(&router) == 1);

    /* Device disconnect fails remaining commands on fd 21. */
    struct pending_command offline[4];
    assert(command_router_fail_device(&router, 21, offline, 4) == 1);
    assert(offline[0].forward_id == f3 && offline[0].client_fd == 5);
    assert(command_router_pending_count(&router) == 0);

    /* Client disconnect cleans up its pending requests. */
    assert(command_router_track(&router, 9, 301, 20, "SIM-01", PROTO_OP_WP_ADD, 4000) != 0);
    assert(command_router_drop_client(&router, 9) == 1);
    assert(command_router_pending_count(&router) == 0);
}

static void test_report_history_ring_buffer(void)
{
    struct report_history history;
    report_history_init(&history);

    struct proto_telemetry r = {
        .device_id = "SIM-01",
        .measured_at = 1000,
        .latitude = 21.0285,
        .longitude = 105.8542,
        .altitude_m = 60.0,
        .speed_m_s = 10.0,
        .temperature_c = 28.0,
        .humidity_pct = 65.0,
        .air_quality_index = 40,
        .operating_state = "FLYING",
        .battery_pct = 95.0,
        .remaining_range_m = 4750.0
    };

    for (int i = 0; i < 5; ++i) {
        r.measured_at = 1000 + i * 10;
        r.air_quality_index = 40 + i;
        assert(report_history_append(&history, &r));
    }

    struct proto_telemetry other = r;
    strcpy(other.device_id, "SIM-02");
    other.measured_at = 1025;
    assert(report_history_append(&history, &other));

    struct proto_telemetry latest;
    assert(report_history_latest(&history, "SIM-01", &latest));
    assert(latest.measured_at == 1040 && latest.air_quality_index == 44);
    assert(!report_history_latest(&history, "SIM-99", &latest));

    struct proto_telemetry queried[3];
    assert(report_history_query(&history, "SIM-01", queried, 3) == 5);
    assert(queried[0].measured_at == 1040);
    assert(queried[1].measured_at == 1030);
    assert(queried[2].measured_at == 1020);
}

int main(void)
{
    test_command_routing_and_failures();
    test_report_history_ring_buffer();
    puts("PASS: server command router, timeouts, offline handling, and report history");
    return 0;
}
