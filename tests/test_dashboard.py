import tkinter as tk
import unittest
from dataclasses import replace
import struct

from src.client.dashboard import DashboardWindow
from src.client.protocol import (
    OP_DEV_ADD,
    OP_DEV_CONTROL,
    OP_DEV_DELETE,
    OP_DEV_GET,
    OP_DEV_LIST,
    OP_DEV_POWER,
    OP_DEV_UPDATE,
    OP_RESPONSE,
    OP_REPORT_HISTORY,
    OP_REPORT_LATEST,
    OP_REPORT_ROWS,
    OP_TELEMETRY,
    OP_WP_ADD,
    OP_WP_DELETE,
    OP_WP_LIST,
    OP_WP_UPDATE,
    ProtoStatus,
    TelemetryReport,
    encode_report_history,
    encode_response_body,
    encode_telemetry,
)
from src.client.transport import Result


class FakeTcpClient:
    def __init__(self):
        self.sent = []
        self.closed = False

    def request(self, opcode, body=b""):
        req_id = len(self.sent) + 1
        self.sent.append((req_id, opcode, body))
        return req_id

    def close(self):
        self.closed = True


class DashboardTests(unittest.TestCase):
    def setUp(self):
        try:
            self.root = tk.Tk()
            self.root.withdraw()
        except tk.TclError as exc:
            self.skipTest(f"Tkinter display unavailable: {exc}")
        self.client = FakeTcpClient()
        self.win = DashboardWindow(self.root, client=self.client)

    def tearDown(self):
        self.root.destroy()

    def test_device_and_waypoint_management(self):
        self.win.device_id.set("SIM-02")
        self.win.device_name.set("Drone Survey 2")
        self.assertTrue(self.win.add_device())
        self.assertEqual(self.client.sent[-1][1], OP_DEV_ADD)
        self.assertNotIn("SIM-02", self.win.devices)
        self.win.handle_result(Result(self.client.sent[-1][0], OP_RESPONSE + encode_response_body(ProtoStatus.OK)))
        self.assertEqual(self.client.sent[-1][1], OP_DEV_LIST)
        self.win.handle_result(Result(
            self.client.sent[-1][0],
            OP_RESPONSE + encode_response_body(ProtoStatus.OK, "SIM-02:Drone Survey 2:OFFLINE"),
        ))
        self.assertIn("SIM-02", self.win.devices)

        self.win.device_name.set("Drone Survey 2B")
        self.assertIsNotNone(self.win.update_device())
        self.assertEqual(self.client.sent[-1][1], OP_DEV_UPDATE)

        self.win.wp_pos_text.set("2")
        self.win.wp_lat_text.set("21.031")
        self.win.wp_lon_text.set("105.855")
        self.assertIsNotNone(self.win.save_waypoint())
        self.assertEqual(self.client.sent[-1][1], OP_WP_ADD)
        self.assertEqual(len(self.win.waypoints["SIM-02"]), 1)

        # Saving same position again emits OP_WP_UPDATE.
        self.win.wp_lat_text.set("21.032")
        self.assertIsNotNone(self.win.save_waypoint())
        self.assertEqual(self.client.sent[-1][1], OP_WP_UPDATE)

        self.assertIsNotNone(self.win.delete_waypoint())
        self.assertEqual(self.client.sent[-1][1], OP_WP_DELETE)
        self.assertEqual(len(self.win.waypoints["SIM-02"]), 0)

        self.assertTrue(self.win.remove_device())
        self.assertEqual(self.client.sent[-1][1], OP_DEV_DELETE)
        self.assertIn("SIM-02", self.win.devices)
        self.win.handle_result(Result(self.client.sent[-1][0], OP_RESPONSE + encode_response_body(ProtoStatus.OK)))
        self.assertEqual(self.client.sent[-1][1], OP_DEV_LIST)
        self.win.handle_result(Result(self.client.sent[-1][0], OP_RESPONSE + encode_response_body(ProtoStatus.OK)))
        self.assertNotIn("SIM-02", self.win.devices)

    def test_fetch_and_handle_server_results(self):
        req_list = self.win.fetch_devices()
        self.assertEqual(self.client.sent[-1][1], OP_DEV_LIST)
        self.assertTrue(
            self.win.handle_result(
                Result(
                    req_list,
                    OP_RESPONSE
                    + encode_response_body(ProtoStatus.OK, "SIM-01:Drone 1:ONLINE;SIM-03:Drone 3:OFFLINE"),
                )
            )
        )
        self.assertEqual(self.win.devices, ["SIM-01", "SIM-03"])

        req_wp = self.win.fetch_waypoints()
        self.assertEqual(self.client.sent[-1][1], OP_WP_LIST)
        self.assertTrue(
            self.win.handle_result(
                Result(
                    req_wp,
                    OP_RESPONSE + encode_response_body(ProtoStatus.OK, "1,21.0285,105.8542;2,21.0301,105.8564"),
                )
            )
        )
        self.assertEqual(len(self.win.waypoints["SIM-01"]), 2)

        req_get = self.win.fetch_device_info()
        self.assertEqual(self.client.sent[-1][1], OP_DEV_GET)
        self.assertTrue(
            self.win.handle_result(
                Result(req_get, OP_RESPONSE + encode_response_body(ProtoStatus.OFFLINE))
            )
        )
        self.assertIn("ngoại tuyến", self.win.status.get())

    def test_power_controls_and_telemetry_display(self):
        self.win.device_id.set("SIM-01")
        self.assertIsNotNone(self.win.send_power(True))
        self.assertEqual(self.client.sent[-1][1], OP_DEV_POWER)

        self.win.speed_text.set("15.5")
        self.win.altitude_text.set("120.0")
        self.assertIsNotNone(self.win.send_controls())
        self.assertEqual(self.client.sent[-1][1], OP_DEV_CONTROL)

        # Out-of-range speed must be rejected before sending.
        self.win.speed_text.set("99.0")
        self.assertIsNone(self.win.send_controls())

        report = TelemetryReport(
            device_id="SIM-01",
            measured_at=1764500000,
            latitude=21.0285,
            longitude=105.8542,
            altitude_m=120.0,
            speed_m_s=15.5,
            temperature_c=28.5,
            humidity_pct=65.0,
            air_quality_index=40,
            operating_state="FLYING",
            battery_pct=88.0,
            remaining_range_m=4400.0,
        )
        self.assertTrue(self.win.handle_result(Result(None, OP_TELEMETRY + encode_telemetry(report))))
        summary = self.win.telemetry_summary.get()
        self.assertIn("SIM-01", summary)
        self.assertIn("FLYING", summary)
        self.assertIn("AQI 40", summary)

    def test_history_pagination_latest_and_stale_replies(self):
        report = TelemetryReport("SIM-01", 1764500000, 21.0, 105.0, 70.0, 12.0,
                                 29.0, 65.0, 40, "FLYING", 90.0, 4400.0)
        self.win.fetch_reports(OP_REPORT_LATEST)
        latest = self.client.sent[-1][0]
        self.win.handle_result(Result(latest, OP_REPORT_ROWS + bytes(8)))
        self.assertIn("chưa có", self.win.telemetry_summary.get())
        self.win.fetch_reports(OP_REPORT_LATEST)
        self.win.handle_result(Result(self.client.sent[-1][0],
                                      OP_REPORT_ROWS + bytes(8) + encode_telemetry(report)))
        self.assertIn("FLYING", self.win.telemetry_summary.get())

        self.win.fetch_reports(OP_REPORT_HISTORY)
        first = self.client.sent[-1][0]
        self.win.handle_result(Result(
            first, OP_REPORT_ROWS + struct.pack("!Q", 42) + encode_telemetry(report),
        ))
        self.assertEqual(self.win.report_table.get_children(), ("0",))
        self.assertIn("AQI 40", self.win.history_detail.get())
        self.win.older_reports.invoke()
        self.assertEqual(self.client.sent[-1][1:], (OP_REPORT_HISTORY, encode_report_history("SIM-01", 42)))
        self.win.handle_result(Result(self.client.sent[-1][0], OP_REPORT_ROWS + bytes(8)))
        self.assertEqual(self.win.report_table.get_children(), ())
        self.assertTrue(self.win.older_reports.instate(["disabled"]))

        self.win.fetch_reports(OP_REPORT_HISTORY)
        stale = self.client.sent[-1][0]
        self.win.device_id.set("SIM-02")
        self.win.handle_result(Result(stale, OP_REPORT_ROWS + bytes(8) + encode_telemetry(report)))
        self.assertEqual(self.win.history_rows, [])
        self.win.fetch_reports(OP_REPORT_HISTORY)
        current = self.client.sent[-1][0]
        self.win.handle_result(Result(current, OP_REPORT_ROWS + bytes(8) + encode_telemetry(report)))
        self.assertIn("không khớp", self.win.status.get())
        self.win.fetch_reports(OP_REPORT_HISTORY)
        self.win.handle_result(Result(
            self.client.sent[-1][0],
            OP_REPORT_ROWS + bytes(8) + encode_telemetry(replace(report, device_id="SIM-02")),
        ))
        self.assertEqual(self.win.history_rows[0].device_id, "SIM-02")

    def test_invalid_input_and_failed_responses(self):
        self.win.device_id.set("")
        self.assertFalse(self.win.add_device())
        self.assertIsNone(self.win.update_device())
        self.assertFalse(self.win.remove_device())
        self.assertIsNone(self.win.fetch_device_info())
        self.assertIsNone(self.win.send_power(False))
        self.assertIsNone(self.win.fetch_waypoints())
        self.win.fetch_reports(OP_REPORT_HISTORY)
        self.assertEqual(self.client.sent, [])

        self.win.device_id.set("SIM-01")
        self.win.device_name.set("x" * 64)
        self.assertFalse(self.win.add_device())
        self.win.wp_pos_text.set("invalid")
        self.assertIsNone(self.win.save_waypoint())
        self.assertIsNone(self.win.delete_waypoint())
        self.assertFalse(self.win.handle_result(Result(99, b"")))
        self.assertTrue(self.win.handle_result(Result(None, OP_TELEMETRY)))
        self.assertIn("không hợp lệ", self.win.status.get())

        req = self.win.fetch_device_info()
        self.win.handle_result(Result(req, OP_RESPONSE))
        self.assertIn("Phản hồi không hợp lệ", self.win.status.get())
        req = self.win.fetch_device_info()
        self.win.handle_result(Result(req, error="Hết thời gian chờ"))
        self.assertNotIn(req, self.win.pending_requests)
        self.assertIn("Hết thời gian", self.win.status.get())
        self.win.fetch_reports(OP_REPORT_LATEST)
        self.win.handle_result(Result(
            self.client.sent[-1][0], OP_RESPONSE + encode_response_body(ProtoStatus.FORBIDDEN),
        ))
        self.assertIn("Không có quyền", self.win.status.get())


if __name__ == "__main__":
    unittest.main()
