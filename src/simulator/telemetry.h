#ifndef FLYING_SURVEY_SIM_TELEMETRY_H
#define FLYING_SURVEY_SIM_TELEMETRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/protocol.h"

enum {
    SIM_MAX_WAYPOINTS = 32
};

enum sim_power_state {
    SIM_STATE_OFF = 0,
    SIM_STATE_IDLE = 1,
    SIM_STATE_FLYING = 2,
    SIM_STATE_LOW_BATTERY = 3
};

struct sim_waypoint {
    double latitude;
    double longitude;
};

struct sim_drone {
    char device_id[PROTO_DEVICE_ID_MAX];
    enum sim_power_state state;
    double latitude;
    double longitude;
    double altitude_m;
    double target_altitude_m;
    double speed_m_s;
    double target_speed_m_s;
    double battery_pct;
    double max_range_m;
    struct sim_waypoint route[SIM_MAX_WAYPOINTS];
    size_t route_len;
    size_t next_waypoint;
    uint32_t tick_count;
};

/* Initializes drone at default Hanoi demo starting point with full battery. */
void sim_drone_init(struct sim_drone *drone, const char *device_id);

/* Replaces the drone's flight schedule with a validated list of waypoints. */
bool sim_drone_set_route(struct sim_drone *drone,
                         const struct sim_waypoint *waypoints, size_t count);

/* Loads the fixed sample survey route used for group demos. */
void sim_drone_load_demo_route(struct sim_drone *drone);

/* Remote power on/off command. Turning on enters IDLE (or FLYING if route exists). */
bool sim_drone_set_power(struct sim_drone *drone, bool power_on);

/* Updates target flight speed (0..30 m/s) and altitude (0..500 m). */
bool sim_drone_set_controls(struct sim_drone *drone, double speed_m_s, double altitude_m);

/* Advances position, altitude, battery, and sensors by dt_seconds. */
void sim_drone_step(struct sim_drone *drone, double dt_seconds);

/* Produces a protocol telemetry report for the current drone state. */
void sim_drone_snapshot(const struct sim_drone *drone, int64_t measured_at,
                        struct proto_telemetry *out);

/* Computes great-circle distance in meters between two GPS coordinates. */
double sim_haversine_m(double lat1, double lon1, double lat2, double lon2);

#endif
