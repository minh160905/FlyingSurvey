#include "agent.h"

#include <string.h>

static uint32_t read_u32(const uint8_t *src)
{
    return ((uint32_t)src[0] << 24) | ((uint32_t)src[1] << 16) |
           ((uint32_t)src[2] << 8) | (uint32_t)src[3];
}

static double read_f32(const uint8_t *src)
{
    uint32_t bits = read_u32(src);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return (double)f;
}

static bool matches_device(const struct sim_agent *agent, const uint8_t *body)
{
    char target[PROTO_DEVICE_ID_MAX];
    memcpy(target, body, PROTO_DEVICE_ID_MAX - 1);
    target[PROTO_DEVICE_ID_MAX - 1] = '\0';
    return strcmp(target, agent->drone.device_id) == 0;
}

void sim_agent_init(struct sim_agent *agent, const char *device_id,
                    double report_interval_s)
{
    if (!agent) return;
    memset(agent, 0, sizeof(*agent));
    sim_drone_init(&agent->drone, device_id);
    sim_drone_load_demo_route(&agent->drone);
    agent->report_interval_s = report_interval_s > 0.0 ? report_interval_s : 2.0;
    agent->next_report_seq = 1;
}

size_t sim_agent_handle_payload(struct sim_agent *agent,
                                const uint8_t *payload, size_t payload_len,
                                uint8_t *reply_frame_out, size_t reply_capacity)
{
    if (!agent || !payload || !reply_frame_out) return 0;

    if ((payload_len == PROTO_OPCODE_SIZE || payload_len == PROTO_HEADER_SIZE) &&
        memcmp(payload, PROTO_OP_PING, PROTO_OPCODE_SIZE) == 0) {
        uint8_t pong[PROTO_HEADER_SIZE] = {'P', 'O', 'N', 'G', 0, 0, 0, 0};
        if (payload_len == PROTO_HEADER_SIZE) {
            memcpy(pong + PROTO_OPCODE_SIZE, payload + PROTO_OPCODE_SIZE, 4);
        }
        return frame_encode(reply_frame_out, reply_capacity, pong, payload_len);
    }

    struct proto_header hdr;
    const uint8_t *body = NULL;
    size_t body_len = 0;
    if (proto_decode_message(payload, payload_len, &hdr, &body, &body_len) != 0) {
        return 0;
    }
    if (memcmp(hdr.opcode, PROTO_OP_RESPONSE, PROTO_OPCODE_SIZE) == 0 ||
        memcmp(hdr.opcode, PROTO_OP_PONG, PROTO_OPCODE_SIZE) == 0) return 0;

    if (memcmp(hdr.opcode, PROTO_OP_ROUTE_SET, PROTO_OPCODE_SIZE) == 0) {
        if (body_len < PROTO_DEVICE_ID_MAX || !matches_device(agent, body)) return 0;
        size_t coordinates = body_len - PROTO_DEVICE_ID_MAX;
        size_t count = coordinates / 8;
        if (coordinates % 8 != 0 || count > SIM_MAX_WAYPOINTS) return 0;
        struct sim_waypoint route[SIM_MAX_WAYPOINTS];
        for (size_t i = 0; i < count; ++i) {
            const uint8_t *point = body + PROTO_DEVICE_ID_MAX + 8 * i;
            route[i] = (struct sim_waypoint){
                .latitude = read_f32(point), .longitude = read_f32(point + 4)
            };
        }
        sim_drone_set_route(&agent->drone, route, count);
        return 0;
    }

    enum proto_status status = PROTO_ERR_INVALID;
    const char *detail = "";

    if (memcmp(hdr.opcode, PROTO_OP_DEV_POWER, PROTO_OPCODE_SIZE) == 0) {
        if (body_len == PROTO_DEVICE_ID_MAX + 1 && matches_device(agent, body)) {
            bool on = body[PROTO_DEVICE_ID_MAX] != 0;
            if (sim_drone_set_power(&agent->drone, on)) {
                status = PROTO_OK;
                detail = on ? "POWER_ON" : "POWER_OFF";
            } else {
                status = PROTO_ERR_INVALID;
                detail = "LOW_BATTERY";
            }
        } else {
            status = PROTO_ERR_NOT_FOUND;
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_DEV_CONTROL, PROTO_OPCODE_SIZE) == 0) {
        if (body_len == PROTO_DEVICE_ID_MAX + 8 && matches_device(agent, body)) {
            double speed = read_f32(body + PROTO_DEVICE_ID_MAX);
            double alt = read_f32(body + PROTO_DEVICE_ID_MAX + 4);
            if (sim_drone_set_controls(&agent->drone, speed, alt)) {
                status = PROTO_OK;
                detail = "CONTROLS_UPDATED";
            } else {
                status = PROTO_ERR_INVALID;
                detail = "OUT_OF_RANGE";
            }
        } else {
            status = PROTO_ERR_NOT_FOUND;
        }
    } else if (memcmp(hdr.opcode, PROTO_OP_WP_ADD, PROTO_OPCODE_SIZE) == 0) {
        if (body_len == PROTO_DEVICE_ID_MAX + 12 && matches_device(agent, body)) {
            uint32_t pos = read_u32(body + PROTO_DEVICE_ID_MAX);
            double lat = read_f32(body + PROTO_DEVICE_ID_MAX + 4);
            double lon = read_f32(body + PROTO_DEVICE_ID_MAX + 8);
            if (pos >= 1 && pos <= SIM_MAX_WAYPOINTS) {
                struct sim_waypoint copy[SIM_MAX_WAYPOINTS];
                size_t count = agent->drone.route_len;
                memcpy(copy, agent->drone.route, count * sizeof(*copy));
                size_t idx = (size_t)(pos - 1);
                if (idx < count) {
                    copy[idx] = (struct sim_waypoint){.latitude = lat, .longitude = lon};
                } else if (count < SIM_MAX_WAYPOINTS) {
                    copy[count++] = (struct sim_waypoint){.latitude = lat, .longitude = lon};
                }
                if (sim_drone_set_route(&agent->drone, copy, count)) {
                    status = PROTO_OK;
                    detail = "WAYPOINT_SAVED";
                }
            }
        } else {
            status = PROTO_ERR_NOT_FOUND;
        }
    }

    uint8_t resp_msg[PROTO_HEADER_SIZE + 64];
    size_t resp_len = proto_encode_response(resp_msg, sizeof(resp_msg),
                                            hdr.request_id, status, detail);
    if (resp_len == 0) return 0;
    return frame_encode(reply_frame_out, reply_capacity, resp_msg, resp_len);
}

size_t sim_agent_tick(struct sim_agent *agent, double dt_seconds, int64_t now_unix_sec,
                      uint8_t *frame_out, size_t frame_capacity)
{
    if (!agent || !frame_out || dt_seconds <= 0.0) return 0;
    sim_drone_step(&agent->drone, dt_seconds);
    agent->elapsed_since_report_s += dt_seconds;
    if (agent->elapsed_since_report_s + 1e-9 < agent->report_interval_s) {
        return 0;
    }
    agent->elapsed_since_report_s = 0.0;

    struct proto_telemetry report;
    sim_drone_snapshot(&agent->drone, now_unix_sec, &report);

    uint8_t body[PROTO_TELEMETRY_BODY_SIZE];
    if (proto_encode_telemetry(body, sizeof(body), &report) != sizeof(body)) {
        return 0;
    }
    uint8_t msg[PROTO_HEADER_SIZE + PROTO_TELEMETRY_BODY_SIZE];
    uint32_t seq = agent->next_report_seq++;
    if (agent->next_report_seq == 0) agent->next_report_seq = 1;
    size_t msg_len = proto_encode_message(msg, sizeof(msg), PROTO_OP_TELEMETRY,
                                          seq, body, sizeof(body));
    if (msg_len == 0) return 0;
    return frame_encode(frame_out, frame_capacity, msg, msg_len);
}
