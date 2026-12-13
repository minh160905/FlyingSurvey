#ifndef FLYING_SURVEY_SIM_AGENT_H
#define FLYING_SURVEY_SIM_AGENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../common/frame.h"
#include "../common/protocol.h"
#include "telemetry.h"

struct sim_agent {
    struct sim_drone drone;
    double report_interval_s;
    double elapsed_since_report_s;
    uint32_t next_report_seq;
};

/* Initializes a drone simulator agent with a device ID and reporting period. */
void sim_agent_init(struct sim_agent *agent, const char *device_id,
                    double report_interval_s);

/* Handles an incoming protocol payload (DPWR, DCTL, WADD, WDEL, PING) from the server.
 * Writes a framed RESP/PONG reply into reply_frame_out; returns encoded frame bytes. */
size_t sim_agent_handle_payload(struct sim_agent *agent,
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *reply_frame_out, size_t reply_capacity);

/* Steps drone physics by dt_seconds. When report_interval_s elapses, writes a framed
 * TELE message into frame_out and returns encoded byte count; otherwise returns 0. */
size_t sim_agent_tick(struct sim_agent *agent, double dt_seconds, int64_t now_unix_sec,
                      uint8_t *frame_out, size_t frame_capacity);

#endif
