#include "../../src/simulator/agent.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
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

struct captured_frame {
    uint8_t payload[256];
    size_t length;
    int count;
};

static void capture(const uint8_t *payload, size_t length, void *ctx)
{
    struct captured_frame *cap = ctx;
    assert(length <= sizeof(cap->payload));
    memcpy(cap->payload, payload, length);
    cap->length = length;
    cap->count += 1;
}

int main(void)
{
    struct sim_agent agent;
    sim_agent_init(&agent, "SIM-01", 2.0);
    assert(agent.drone.state == SIM_STATE_OFF);

    /* 1. Remote power-on command (DPWR) returns framed OK ACK and starts flying. */
    uint8_t pwr_body[PROTO_DEVICE_ID_MAX + 1] = {0};
    memcpy(pwr_body, "SIM-01", 6);
    pwr_body[PROTO_DEVICE_ID_MAX] = 1;
    uint8_t cmd[128], reply_frame[128];
    size_t cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_POWER, 11,
                                          pwr_body, sizeof(pwr_body));
    size_t rlen = sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame));
    assert(rlen > FRAME_HEADER_SIZE);
    assert(agent.drone.state == SIM_STATE_FLYING);

    struct frame_reader reader = {0};
    struct captured_frame cap = {0};
    assert(frame_feed(&reader, reply_frame, rlen, capture, &cap) == 0);
    assert(cap.count == 1);
    struct proto_header hdr;
    const uint8_t *resp_body = NULL;
    size_t resp_len = 0;
    assert(proto_decode_message(cap.payload, cap.length, &hdr, &resp_body, &resp_len) == 0);
    assert(hdr.request_id == 11);
    enum proto_status st = PROTO_ERR_INTERNAL;
    char detail[32];
    assert(proto_decode_response(resp_body, resp_len, &st, detail, sizeof(detail)) == 0);
    assert(st == PROTO_OK && strcmp(detail, "POWER_ON") == 0);

    /* 2. Remote speed/altitude control (DCTL). */
    uint8_t ctrl_body[PROTO_DEVICE_ID_MAX + 8] = {0};
    memcpy(ctrl_body, "SIM-01", 6);
    put_f32(ctrl_body + 32, 16.0f);
    put_f32(ctrl_body + 36, 120.0f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_CONTROL, 12,
                                   ctrl_body, sizeof(ctrl_body));
    rlen = sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame));
    assert(rlen > 0);
    assert(fabs(agent.drone.target_speed_m_s - 16.0) < 1e-4);
    assert(fabs(agent.drone.target_altitude_m - 120.0) < 1e-4);

    /* 3. Periodic telemetry tick emits framed TELE only every 2.0s. */
    uint8_t tele_frame[256];
    assert(sim_agent_tick(&agent, 1.0, 1765500001LL, tele_frame, sizeof(tele_frame)) == 0);
    size_t tlen = sim_agent_tick(&agent, 1.0, 1765500002LL, tele_frame, sizeof(tele_frame));
    assert(tlen == FRAME_HEADER_SIZE + PROTO_HEADER_SIZE + PROTO_TELEMETRY_BODY_SIZE);

    cap = (struct captured_frame){0};
    reader = (struct frame_reader){0};
    assert(frame_feed(&reader, tele_frame, tlen, capture, &cap) == 0);
    assert(proto_decode_message(cap.payload, cap.length, &hdr, &resp_body, &resp_len) == 0);
    assert(memcmp(hdr.opcode, PROTO_OP_TELEMETRY, 4) == 0);
    struct proto_telemetry decoded;
    assert(proto_decode_telemetry(resp_body, resp_len, &decoded) == 0);
    assert(strcmp(decoded.device_id, "SIM-01") == 0);
    assert(strcmp(decoded.operating_state, "FLYING") == 0);

    /* A route snapshot replaces the existing route, including an empty route. */
    uint8_t route[PROTO_DEVICE_ID_MAX + 16] = {0};
    memcpy(route, "SIM-01", 6);
    put_f32(route + PROTO_DEVICE_ID_MAX, 21.0f);
    put_f32(route + PROTO_DEVICE_ID_MAX + 4, 105.0f);
    put_f32(route + PROTO_DEVICE_ID_MAX + 8, 22.0f);
    put_f32(route + PROTO_DEVICE_ID_MAX + 12, 106.0f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_ROUTE_SET, 0, route, sizeof(route));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) == 0);
    assert(agent.drone.route_len == 2);
    assert(agent.drone.route[0].latitude == 21.0 && agent.drone.route[1].latitude == 22.0);

    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_ROUTE_SET, 0, route, sizeof(route) - 1);
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) == 0);
    assert(agent.drone.route_len == 2);
    put_f32(route + PROTO_DEVICE_ID_MAX, 91.0f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_ROUTE_SET, 0, route, sizeof(route));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) == 0);
    assert(agent.drone.route[0].latitude == 21.0);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_ROUTE_SET, 0, route, PROTO_DEVICE_ID_MAX);
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) == 0);
    assert(agent.drone.route_len == 0 && agent.drone.state == SIM_STATE_IDLE);

    /* Replies to telemetry are consumed without generating another reply. */
    cmd_len = proto_encode_response(cmd, sizeof(cmd), 12, PROTO_OK, NULL);
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) == 0);
    put_f32(ctrl_body + PROTO_DEVICE_ID_MAX, 99.0f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_CONTROL, 13, ctrl_body, sizeof(ctrl_body));
    rlen = sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame));
    assert(rlen > FRAME_HEADER_SIZE && agent.drone.target_speed_m_s == 16.0);
    pwr_body[PROTO_DEVICE_ID_MAX] = 0;
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_POWER, 14, pwr_body, sizeof(pwr_body));
    rlen = sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame));
    assert(rlen > FRAME_HEADER_SIZE && agent.drone.state == SIM_STATE_OFF);

    /* 4. PING (4B and 8B), WADD (add + replace + wrong device), DPWR/DCTL NOT_FOUND & LOW_BATTERY */
    assert(sim_agent_handle_payload(&agent, (const uint8_t *)"PING", 4, reply_frame, sizeof(reply_frame)) == 8);
    uint8_t tagged_ping[8] = {'P', 'I', 'N', 'G', 0, 0, 0, 7};
    assert(sim_agent_handle_payload(&agent, tagged_ping, 8, reply_frame, sizeof(reply_frame)) == 12);

    uint8_t wp_body[PROTO_DEVICE_ID_MAX + 12] = {0};
    memcpy(wp_body, "SIM-01", 6);
    put_u32(wp_body + 32, 1);
    put_f32(wp_body + 36, 21.0285f);
    put_f32(wp_body + 40, 105.8542f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_WP_ADD, 15, wp_body, sizeof(wp_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);
    assert(agent.drone.route_len == 1);
    put_f32(wp_body + 36, 21.0300f);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_WP_ADD, 16, wp_body, sizeof(wp_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);
    assert(agent.drone.route_len == 1);
    memcpy(wp_body, "OTHER\0", 6);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_WP_ADD, 17, wp_body, sizeof(wp_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);

    memcpy(pwr_body, "OTHER\0", 6);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_POWER, 18, pwr_body, sizeof(pwr_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);
    memcpy(ctrl_body, "OTHER\0", 6);
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_CONTROL, 19, ctrl_body, sizeof(ctrl_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);

    agent.drone.battery_pct = 0.0;
    memcpy(pwr_body, "SIM-01", 6);
    pwr_body[PROTO_DEVICE_ID_MAX] = 1;
    cmd_len = proto_encode_message(cmd, sizeof(cmd), PROTO_OP_DEV_POWER, 20, pwr_body, sizeof(pwr_body));
    assert(sim_agent_handle_payload(&agent, cmd, cmd_len, reply_frame, sizeof(reply_frame)) > 0);

    puts("PASS: simulator command execution and periodic telemetry framing");
    return 0;
}
