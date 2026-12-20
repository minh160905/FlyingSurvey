import tkinter as tk
import unittest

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
    OP_TELEMETRY,
    OP_WP_ADD,
    OP_WP_DELETE,
    OP_WP_LIST,
    OP_WP_UPDATE,
    ProtoStatus,
    TelemetryReport,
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


if __name__ == "__main__":
    unittest.main()
