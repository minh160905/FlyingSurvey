"""End-to-end integration test for devices, schedules, simulator control, and persistence."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from time import monotonic, sleep

from integration_auth import connected, running, server_address, wait_for_line

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from src.client.protocol import (
    OP_DEV_ADD,
    OP_DEV_CONTROL,
    OP_DEV_DELETE,
    OP_DEV_GET,
    OP_DEV_LIST,
    OP_DEV_POWER,
    OP_DEV_UPDATE,
    OP_LOGIN,
    OP_REGISTER,
    OP_REPORT_HISTORY,
    OP_REPORT_LATEST,
    OP_REPORT_ROWS,
    OP_RESPONSE,
    OP_WP_ADD,
    OP_WP_DELETE,
    OP_WP_LIST,
    OP_WP_UPDATE,
    ProtoStatus,
    Waypoint,
    decode_report_rows,
    decode_response_body,
    encode_account_fields,
    encode_control_command,
    encode_device_fields,
    encode_device_id,
    encode_power_command,
    encode_report_history,
    encode_waypoint,
    parse_device_list,
    parse_waypoint_list,
)


def send_expect_resp(client, expected_status, opcode, body=b""):
    req_id = client.request(opcode, body)
    while True:
        result = client.results.get(timeout=12)
        if result.request_id != req_id:
            continue
        assert not result.error, result
        assert result.payload[:4] == OP_RESPONSE, result
        resp = decode_response_body(result.payload[4:])
        assert resp.status == expected_status, (opcode, resp, expected_status)
        return resp


def send_expect_rows(client, opcode, body):
    req_id = client.request(opcode, body)
    while True:
        result = client.results.get(timeout=12)
        if result.request_id != req_id:
            continue
        assert not result.error, result
        assert result.payload[:4] == OP_REPORT_ROWS, result
        return decode_report_rows(result.payload[4:])


def wait_for_online(client, device_id, timeout=10.0):
    deadline = monotonic() + timeout
    while monotonic() < deadline:
        resp = send_expect_resp(client, ProtoStatus.OK, OP_DEV_GET, encode_device_id(device_id))
        if "|ONLINE|" in resp.detail:
            return
        sleep(0.2)
    raise TimeoutError(f"Device {device_id} did not come ONLINE within {timeout}s")


def wait_for_report(client, device_id, predicate, timeout=12.0):
    deadline = monotonic() + timeout
    while monotonic() < deadline:
        _, rows = send_expect_rows(client, OP_REPORT_LATEST, encode_device_id(device_id))
        if rows and rows[0].device_id == device_id and predicate(rows[0]):
            return rows[0]
        sleep(0.2)
    raise TimeoutError(f"Expected simulator state was not reported for {device_id}")


def exercise(server_binary, simulator_binary):
    with TemporaryDirectory() as directory:
        db = Path(directory) / "survey.db"
        with server_address(server_binary, db) as address:
            with connected(address) as owner, connected(address) as stranger:
                # 1. Register and login two users.
                send_expect_resp(owner, ProtoStatus.OK, OP_REGISTER, encode_account_fields("pilot_1", "password_123"))
                send_expect_resp(owner, ProtoStatus.OK, OP_LOGIN, encode_account_fields("pilot_1", "password_123"))
                send_expect_resp(stranger, ProtoStatus.OK, OP_REGISTER, encode_account_fields("pilot_2", "password_123"))
                send_expect_resp(stranger, ProtoStatus.UNAUTHORIZED, OP_REPORT_LATEST, encode_device_id("SIM-01"))
                send_expect_resp(stranger, ProtoStatus.OK, OP_LOGIN, encode_account_fields("pilot_2", "password_123"))

                # 2. Device CRUD + access control.
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_ADD, encode_device_fields("SIM-01", "Hanoi Drone"))
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_ADD, encode_device_fields("SIM-TMP", "Temp Drone"))
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_UPDATE, encode_device_fields("SIM-01", "Hanoi Drone v2"))
                send_expect_resp(stranger, ProtoStatus.FORBIDDEN, OP_DEV_GET, encode_device_id("SIM-01"))
                send_expect_resp(stranger, ProtoStatus.FORBIDDEN, OP_DEV_POWER, encode_power_command("SIM-01", True))
                send_expect_resp(stranger, ProtoStatus.FORBIDDEN, OP_REPORT_HISTORY, encode_report_history("SIM-01"))
                _, before_flight = send_expect_rows(owner, OP_REPORT_LATEST, encode_device_id("SIM-01"))
                assert before_flight == []

                listed = send_expect_resp(owner, ProtoStatus.OK, OP_DEV_LIST)
                devices = parse_device_list(listed.detail)
                assert any(d[0] == "SIM-01" and d[1] == "Hanoi Drone v2" for d in devices), devices

                # 3. Flight schedule CRUD.
                send_expect_resp(owner, ProtoStatus.OK, OP_WP_ADD, encode_waypoint(Waypoint("SIM-01", 2, 21.0310, 105.8565)))
                send_expect_resp(owner, ProtoStatus.OK, OP_WP_ADD, encode_waypoint(Waypoint("SIM-01", 1, 21.0285, 105.8542)))
                send_expect_resp(owner, ProtoStatus.OK, OP_WP_ADD, encode_waypoint(Waypoint("SIM-01", 3, 21.0330, 105.8520)))
                send_expect_resp(owner, ProtoStatus.OK, OP_WP_UPDATE, encode_waypoint(Waypoint("SIM-01", 2, 21.0315, 105.8570)))
                send_expect_resp(owner, ProtoStatus.OK, OP_WP_DELETE, encode_waypoint(Waypoint("SIM-01", 3, 0.0, 0.0)))

                wp_resp = send_expect_resp(owner, ProtoStatus.OK, OP_WP_LIST, encode_device_id("SIM-01"))
                wps = parse_waypoint_list("SIM-01", wp_resp.detail)
                assert [w.position for w in wps] == [1, 2], wps

                # Offline power command must fail with OFFLINE.
                send_expect_resp(owner, ProtoStatus.OFFLINE, OP_DEV_POWER, encode_power_command("SIM-01", True))

                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_DELETE, encode_device_id("SIM-TMP"))

        # Launch the simulator after restart so it can only fly the restored route.
        with server_address(server_binary, db) as address, connected(address) as owner:
            send_expect_resp(owner, ProtoStatus.OK, OP_LOGIN, encode_account_fields("pilot_1", "password_123"))
            listed = send_expect_resp(owner, ProtoStatus.OK, OP_DEV_LIST)
            ids = [d[0] for d in parse_device_list(listed.detail)]
            assert ids == ["SIM-01"], ids

            wp_resp = send_expect_resp(owner, ProtoStatus.OK, OP_WP_LIST, encode_device_id("SIM-01"))
            restored = parse_waypoint_list("SIM-01", wp_resp.detail)
            assert restored == wps, restored

            with running(simulator_binary, address[1], "--device-id", "SIM-01") as sim:
                wait_for_line(sim, f"Connected to {address[0]}:{address[1]}".encode())
                wait_for_online(owner, "SIM-01")
                wait_for_report(owner, "SIM-01", lambda report: report.operating_state == "OFF")
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_CONTROL, encode_control_command("SIM-01", 18.0, 5.0))
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_POWER, encode_power_command("SIM-01", True))
                wait_for_report(owner, "SIM-01", lambda report: report.operating_state == "FLYING"
                                and report.speed_m_s == 18.0 and report.altitude_m == 5.0)
                send_expect_resp(owner, ProtoStatus.OK, OP_DEV_POWER, encode_power_command("SIM-01", False))
                wait_for_report(owner, "SIM-01", lambda report: report.operating_state == "OFF")

        with server_address(server_binary, db) as address, connected(address) as owner:
            send_expect_resp(owner, ProtoStatus.OK, OP_LOGIN, encode_account_fields("pilot_1", "password_123"))
            _, persisted_reports = send_expect_rows(owner, OP_REPORT_HISTORY, encode_report_history("SIM-01", 0))
            assert all(r.device_id == "SIM-01" for r in persisted_reports)
            assert any(r.operating_state == "FLYING" for r in persisted_reports)
            assert persisted_reports[0].operating_state == "OFF"

    print("PASS: E2E device CRUD, waypoints, simulator control, telemetry, and SQLite persistence")


if __name__ == "__main__":
    exercise(*sys.argv[1:])
