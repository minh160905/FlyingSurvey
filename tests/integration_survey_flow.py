"""Verify control, route restore, and reports through the actual TCP executables."""

from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from time import monotonic, sleep

from integration_auth import connected, expect, server_address
from smoke_ping import running, wait_for_line

from src.client.protocol import (
    OP_DEV_ADD, OP_DEV_CONTROL, OP_DEV_POWER, OP_LOGIN, OP_REGISTER,
    OP_REPORT_HISTORY, OP_REPORT_LATEST, OP_REPORT_ROWS, OP_RESPONSE,
    OP_WP_ADD, OP_WP_LIST, ProtoStatus, Waypoint, decode_report_rows,
    decode_response_body, encode_control_command, encode_device_fields, encode_device_id,
    encode_power_command, encode_report_history, encode_waypoint, parse_waypoint_list,
)


DEVICE = "SIM-01"
OWNER = ("survey_owner", "owner_password")
OTHER = ("other_pilot", "other_password")


def request(client, opcode, body, response_opcode):
    request_id = client.request(opcode, body)
    result = client.results.get(timeout=12)
    assert result.request_id == request_id and not result.error, result
    assert result.payload[:4] == response_opcode, result
    return result.payload[4:]


def expect_status(client, opcode, body, status=ProtoStatus.OK):
    response = decode_response_body(request(client, opcode, body, OP_RESPONSE))
    assert response.status == status, (opcode, response, status)
    return response.detail


def report_rows(client, opcode, body):
    _, reports = decode_report_rows(request(client, opcode, body, OP_REPORT_ROWS))
    assert all(report.device_id == DEVICE for report in reports)
    return reports


def await_report(client, predicate):
    deadline = monotonic() + 12
    while monotonic() < deadline:
        reports = report_rows(client, OP_REPORT_LATEST, encode_device_id(DEVICE))
        if reports and predicate(reports[0]):
            return reports[0]
        sleep(0.1)
    raise AssertionError("Simulator did not report the expected state")


def exercise(server, simulator):
    id_body = encode_device_id(DEVICE)
    with TemporaryDirectory() as directory:
        db = Path(directory) / "survey.db"
        with server_address(server, db) as address, connected(address) as owner, connected(address) as other:
            expect(owner, ProtoStatus.OK, OP_REGISTER, *OWNER)
            expect(owner, ProtoStatus.OK, OP_LOGIN, *OWNER)
            expect(other, ProtoStatus.OK, OP_REGISTER, *OTHER)
            expect_status(other, OP_REPORT_LATEST, id_body, ProtoStatus.UNAUTHORIZED)
            expect(other, ProtoStatus.OK, OP_LOGIN, *OTHER)
            expect_status(owner, OP_DEV_ADD, encode_device_fields(DEVICE, "Survey drone"))
            assert report_rows(owner, OP_REPORT_LATEST, id_body) == []
            expect_status(other, OP_REPORT_HISTORY, encode_report_history(DEVICE), ProtoStatus.FORBIDDEN)
            for position, latitude in ((2, 22.0), (1, 21.0)):
                expect_status(owner, OP_WP_ADD, encode_waypoint(Waypoint(DEVICE, position, latitude, 105.0)))
            expect_status(owner, OP_DEV_POWER, encode_power_command(DEVICE, True), ProtoStatus.OFFLINE)

        # The simulator joins after a restart, so it can only fly a route restored from disk.
        with server_address(server, db) as address, connected(address) as owner:
            expect(owner, ProtoStatus.OK, OP_LOGIN, *OWNER)
            route = parse_waypoint_list(DEVICE, expect_status(owner, OP_WP_LIST, id_body))
            assert [(point.position, point.latitude) for point in route] == [(1, 21.0), (2, 22.0)]
            with running(simulator, address[1], "--device-id", DEVICE) as device:
                wait_for_line(device, f"Connected to {address[0]}:{address[1]}".encode())
                await_report(owner, lambda report: report.operating_state == "OFF")
                expect_status(owner, OP_DEV_CONTROL, encode_control_command(DEVICE, 12.0, 5.0))
                expect_status(owner, OP_DEV_POWER, encode_power_command(DEVICE, True))
                await_report(owner, lambda report: report.operating_state == "FLYING"
                             and report.speed_m_s == 12.0 and report.altitude_m == 5.0)
                expect_status(owner, OP_DEV_POWER, encode_power_command(DEVICE, False))
                await_report(owner, lambda report: report.operating_state == "OFF")

        with server_address(server, db) as address, connected(address) as owner:
            expect(owner, ProtoStatus.OK, OP_LOGIN, *OWNER)
            reports = report_rows(owner, OP_REPORT_HISTORY, encode_report_history(DEVICE))
            assert any(report.operating_state == "FLYING" for report in reports)
            assert reports[0].operating_state == "OFF"
    print("PASS: TCP route restore, simulator control, report persistence, and access control")


if __name__ == "__main__":
    exercise(*sys.argv[1:])
