#include "../../src/simulator/telemetry.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_power_and_controls(void)
{
    struct sim_drone drone;
    sim_drone_init(&drone, "SIM-01");
    assert(strcmp(drone.device_id, "SIM-01") == 0);
    assert(drone.state == SIM_STATE_OFF);

    assert(!sim_drone_set_controls(&drone, -1.0, 50.0));
    assert(!sim_drone_set_controls(&drone, 35.0, 50.0));
    assert(!sim_drone_set_controls(&drone, 10.0, 600.0));
    assert(sim_drone_set_controls(&drone, 15.0, 100.0));

    /* Power on without route -> IDLE. */
    assert(sim_drone_set_power(&drone, true));
    assert(drone.state == SIM_STATE_IDLE);

    /* Loading demo route transitions IDLE -> FLYING. */
    sim_drone_load_demo_route(&drone);
    assert(drone.state == SIM_STATE_FLYING);
    assert(drone.route_len == 4);

    /* Power off resets speed & altitude. */
    assert(sim_drone_set_power(&drone, false));
    assert(drone.state == SIM_STATE_OFF);
    assert(drone.speed_m_s == 0.0);
    assert(drone.altitude_m == 0.0);
}

static void test_flight_progression_and_snapshot(void)
{
    struct sim_drone drone;
    sim_drone_init(&drone, "SIM-02");
    sim_drone_load_demo_route(&drone);
    assert(sim_drone_set_controls(&drone, 20.0, 80.0));
    assert(sim_drone_set_power(&drone, true));

    double start_lat = drone.latitude;
    double start_lon = drone.longitude;
    double start_battery = drone.battery_pct;

    /* Advance 5 seconds: drone should move, climb, and consume battery. */
    sim_drone_step(&drone, 5.0);
    double moved = sim_haversine_m(start_lat, start_lon, drone.latitude, drone.longitude);
    assert(moved > 50.0);
    assert(drone.altitude_m > 0.0 && drone.altitude_m <= 80.0);
    assert(drone.battery_pct < start_battery);

    struct proto_telemetry report;
    sim_drone_snapshot(&drone, 1764501234LL, &report);
    assert(strcmp(report.device_id, "SIM-02") == 0);
    assert(report.measured_at == 1764501234LL);
    assert(strcmp(report.operating_state, "FLYING") == 0);
    assert(report.remaining_range_m > 0.0 && report.remaining_range_m < drone.max_range_m);
    assert(report.temperature_c > 15.0 && report.temperature_c < 40.0);
    assert(report.humidity_pct >= 0.0 && report.humidity_pct <= 100.0);

    /* Telemetry snapshot must be directly encodable by the shared protocol codec. */
    uint8_t wire[PROTO_TELEMETRY_BODY_SIZE];
    assert(proto_encode_telemetry(wire, sizeof(wire), &report) == PROTO_TELEMETRY_BODY_SIZE);
}

int main(void)
{
    test_power_and_controls();
    test_flight_progression_and_snapshot();
    puts("PASS: simulator flight route, controls, battery, and telemetry snapshot");
    return 0;
}
