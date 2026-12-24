#ifndef FLYING_SURVEY_CLIENT_APP_H
#define FLYING_SURVEY_CLIENT_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "codec.h"
#include "transport.h"

struct client_app {
    struct client_transport transport;
    bool logged_in;
    char username[64];
    char selected_device[PROTO_DEVICE_ID_MAX];
    struct client_device_summary devices[CLIENT_MAX_DEVICES];
    size_t device_count;
    struct client_waypoint waypoints[CLIENT_MAX_WAYPOINTS];
    size_t waypoint_count;
    bool has_latest_report;
    struct proto_telemetry latest_report;
    struct proto_telemetry history[PROTO_REPORT_PAGE_SIZE];
    size_t history_count;
    uint64_t report_cursor;
    char last_detail[1024];
    char last_message[256];
};

void client_app_init(struct client_app *app, const char *host, uint16_t port, int timeout_ms);
void client_app_close(struct client_app *app);

/* Connectivity & Account */
bool client_app_ping(struct client_app *app);
bool client_app_register(struct client_app *app, const char *username, const char *password);
bool client_app_login(struct client_app *app, const char *username, const char *password);
bool client_app_logout(struct client_app *app);
bool client_app_change_password(struct client_app *app,
                                const char *current_pw,
                                const char *new_pw,
                                const char *confirm_pw);

/* Device CRUD & Info */
bool client_app_list_devices(struct client_app *app);
bool client_app_add_device(struct client_app *app, const char *device_id, const char *name);
bool client_app_update_device(struct client_app *app, const char *device_id, const char *name);
bool client_app_delete_device(struct client_app *app, const char *device_id);
bool client_app_get_device(struct client_app *app, const char *device_id);

/* Remote Control */
bool client_app_set_power(struct client_app *app, const char *device_id, bool power_on);
bool client_app_set_controls(struct client_app *app, const char *device_id,
                             double speed_m_s, double altitude_m);

/* Flight Schedule & Waypoints */
bool client_app_list_waypoints(struct client_app *app, const char *device_id);
bool client_app_add_waypoint(struct client_app *app, const char *device_id,
                             uint32_t position, double latitude, double longitude);
bool client_app_update_waypoint(struct client_app *app, const char *device_id,
                                uint32_t position, double latitude, double longitude);
bool client_app_delete_waypoint(struct client_app *app, const char *device_id,
                                uint32_t position);

/* Telemetry Reports */
bool client_app_fetch_latest_report(struct client_app *app, const char *device_id);
bool client_app_fetch_report_history(struct client_app *app, const char *device_id,
                                     uint64_t cursor);

/* Formatting helper for displaying a telemetry record. */
void client_app_format_report(const struct proto_telemetry *report, char *out, size_t out_cap);

#endif
