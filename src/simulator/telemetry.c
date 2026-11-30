#include "telemetry.h"

#include <math.h>
#include <string.h>

#define EARTH_RADIUS_M 6371000.0
#define DEG_TO_RAD (3.14159265358979323846 / 180.0)
#define MAX_SPEED_M_S 30.0
#define MAX_ALTITUDE_M 500.0
#define DEFAULT_MAX_RANGE_M 5000.0
#define LOW_BATTERY_THRESHOLD_PCT 15.0

static const struct sim_waypoint DEMO_ROUTE[] = {
    {21.028511, 105.854165},
    {21.030120, 105.856400},
    {21.031850, 105.853900},
    {21.029400, 105.851800},
};

double sim_haversine_m(double lat1, double lon1, double lat2, double lon2)
{
    double dlat = (lat2 - lat1) * DEG_TO_RAD;
    double dlon = (lon2 - lon1) * DEG_TO_RAD;
    double a = sin(dlat * 0.5) * sin(dlat * 0.5) +
               cos(lat1 * DEG_TO_RAD) * cos(lat2 * DEG_TO_RAD) *
               sin(dlon * 0.5) * sin(dlon * 0.5);
    double c = 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
    return EARTH_RADIUS_M * c;
}

void sim_drone_init(struct sim_drone *drone, const char *device_id)
{
    if (!drone) return;
    memset(drone, 0, sizeof(*drone));
    if (device_id && device_id[0] != '\0') {
        size_t len = strlen(device_id);
        if (len >= PROTO_DEVICE_ID_MAX) len = PROTO_DEVICE_ID_MAX - 1;
        memcpy(drone->device_id, device_id, len);
        drone->device_id[len] = '\0';
    } else {
        memcpy(drone->device_id, "SIM-01", 7);
    }
    drone->state = SIM_STATE_OFF;
    drone->latitude = DEMO_ROUTE[0].latitude;
    drone->longitude = DEMO_ROUTE[0].longitude;
    drone->altitude_m = 0.0;
    drone->target_altitude_m = 60.0;
    drone->speed_m_s = 0.0;
    drone->target_speed_m_s = 10.0;
    drone->battery_pct = 100.0;
    drone->max_range_m = DEFAULT_MAX_RANGE_M;
}

bool sim_drone_set_route(struct sim_drone *drone,
                         const struct sim_waypoint *waypoints, size_t count)
{
    if (!drone || count > SIM_MAX_WAYPOINTS) return false;
    if (count > 0 && !waypoints) return false;
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(waypoints[i].latitude) || !isfinite(waypoints[i].longitude)) return false;
        if (waypoints[i].latitude < -90.0 || waypoints[i].latitude > 90.0) return false;
        if (waypoints[i].longitude < -180.0 || waypoints[i].longitude > 180.0) return false;
    }
    if (count > 0) {
        memcpy(drone->route, waypoints, count * sizeof(*waypoints));
    }
    drone->route_len = count;
    drone->next_waypoint = 0;
    if (drone->state == SIM_STATE_IDLE && count > 0) {
        drone->state = SIM_STATE_FLYING;
    } else if (drone->state == SIM_STATE_FLYING && count == 0) {
        drone->state = SIM_STATE_IDLE;
        drone->speed_m_s = 0.0;
    }
    return true;
}

void sim_drone_load_demo_route(struct sim_drone *drone)
{
    if (!drone) return;
    sim_drone_set_route(drone, DEMO_ROUTE, sizeof(DEMO_ROUTE) / sizeof(DEMO_ROUTE[0]));
}

bool sim_drone_set_power(struct sim_drone *drone, bool power_on)
{
    if (!drone) return false;
    if (!power_on) {
        drone->state = SIM_STATE_OFF;
        drone->speed_m_s = 0.0;
        drone->altitude_m = 0.0;
        return true;
    }
    if (drone->battery_pct <= 1.0) {
        drone->state = SIM_STATE_LOW_BATTERY;
        return false;
    }
    drone->state = drone->route_len > 0 ? SIM_STATE_FLYING : SIM_STATE_IDLE;
    return true;
}

bool sim_drone_set_controls(struct sim_drone *drone, double speed_m_s, double altitude_m)
{
    if (!drone) return false;
    if (!isfinite(speed_m_s) || !isfinite(altitude_m)) return false;
    if (speed_m_s < 0.0 || speed_m_s > MAX_SPEED_M_S) return false;
    if (altitude_m < 0.0 || altitude_m > MAX_ALTITUDE_M) return false;

    drone->target_speed_m_s = speed_m_s;
    drone->target_altitude_m = altitude_m;
    return true;
}

void sim_drone_step(struct sim_drone *drone, double dt_seconds)
{
    if (!drone || !isfinite(dt_seconds) || dt_seconds <= 0.0) return;
    drone->tick_count += 1;

    if (drone->state == SIM_STATE_OFF) {
        drone->speed_m_s = 0.0;
        return;
    }

    /* Smooth altitude adjustment at up to 5 m/s. */
    double max_alt_step = 5.0 * dt_seconds;
    double alt_diff = drone->target_altitude_m - drone->altitude_m;
    if (fabs(alt_diff) <= max_alt_step) {
        drone->altitude_m = drone->target_altitude_m;
    } else {
        drone->altitude_m += (alt_diff > 0.0 ? max_alt_step : -max_alt_step);
    }

    double distance_traveled = 0.0;
    if (drone->state == SIM_STATE_FLYING && drone->route_len > 0 && drone->target_speed_m_s > 0.0) {
        drone->speed_m_s = drone->target_speed_m_s;
        double remaining_step = drone->speed_m_s * dt_seconds;

        size_t visited = 0;
        while (remaining_step > 0.0 && drone->route_len > 0 && visited <= drone->route_len) {
            const struct sim_waypoint *wp = &drone->route[drone->next_waypoint];
            double dist = sim_haversine_m(drone->latitude, drone->longitude,
                                          wp->latitude, wp->longitude);
            if (dist <= 1e-6 || dist <= remaining_step) {
                drone->latitude = wp->latitude;
                drone->longitude = wp->longitude;
                distance_traveled += dist;
                remaining_step -= dist;
                drone->next_waypoint = (drone->next_waypoint + 1) % drone->route_len;
                ++visited;
            } else {
                double frac = remaining_step / dist;
                drone->latitude += (wp->latitude - drone->latitude) * frac;
                drone->longitude += (wp->longitude - drone->longitude) * frac;
                distance_traveled += remaining_step;
                remaining_step = 0.0;
            }
        }
    } else {
        drone->speed_m_s = 0.0;
    }

    /* Drain battery proportionally to distance flown plus idle avionics draw. */
    double drain_pct = (distance_traveled / drone->max_range_m) * 100.0 + 0.02 * dt_seconds;
    drone->battery_pct -= drain_pct;
    if (drone->battery_pct < 0.0) drone->battery_pct = 0.0;

    if (drone->battery_pct <= 0.0) {
        drone->state = SIM_STATE_OFF;
        drone->speed_m_s = 0.0;
        drone->altitude_m = 0.0;
    } else if (drone->battery_pct <= LOW_BATTERY_THRESHOLD_PCT) {
        drone->state = SIM_STATE_LOW_BATTERY;
    }
}

static const char *state_label(enum sim_power_state state)
{
    switch (state) {
    case SIM_STATE_OFF: return "OFF";
    case SIM_STATE_IDLE: return "IDLE";
    case SIM_STATE_FLYING: return "FLYING";
    case SIM_STATE_LOW_BATTERY: return "LOW_BATTERY";
    default: return "OFF";
    }
}

void sim_drone_snapshot(const struct sim_drone *drone, int64_t measured_at,
                        struct proto_telemetry *out)
{
    if (!drone || !out) return;
    memset(out, 0, sizeof(*out));
    memcpy(out->device_id, drone->device_id, PROTO_DEVICE_ID_MAX);
    out->measured_at = measured_at;
    out->latitude = drone->latitude;
    out->longitude = drone->longitude;
    out->altitude_m = drone->altitude_m;
    out->speed_m_s = drone->speed_m_s;

    /* Deterministic environmental readings varying smoothly with altitude and GPS. */
    double phase = sin((double)drone->tick_count * 0.25 + drone->latitude * 100.0);
    out->temperature_c = 29.0 - 0.0065 * drone->altitude_m + 0.8 * phase;
    out->humidity_pct = 64.0 + 4.0 * cos((double)drone->tick_count * 0.2 + drone->longitude * 100.0);
    out->air_quality_index = (int32_t)(48.0 - 0.05 * drone->altitude_m + 6.0 * phase);
    if (out->air_quality_index < 0) out->air_quality_index = 0;

    const char *label = state_label(drone->state);
    memcpy(out->operating_state, label, strlen(label) + 1);
    out->battery_pct = drone->battery_pct;
    out->remaining_range_m = drone->max_range_m * (drone->battery_pct / 100.0);
}
