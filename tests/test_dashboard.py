import tkinter as tk
import unittest

from src.client.dashboard import DashboardWindow
from src.client.protocol import (
    OP_DEV_CONTROL,
    OP_DEV_POWER,
    OP_WP_ADD,
    OP_WP_DELETE,
    TelemetryReport,
)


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
        self.assertTrue(self.win.add_device())
        self.assertIn("SIM-02", self.win.devices)
        self.assertFalse(self.win.add_device())

        self.win.wp_pos_text.set("2")
        self.win.wp_lat_text.set("21.031")
        self.win.wp_lon_text.set("105.855")
        self.assertIsNotNone(self.win.save_waypoint())
        self.assertEqual(self.client.sent[-1][1], OP_WP_ADD)
        self.assertEqual(len(self.win.waypoints["SIM-02"]), 1)

        self.assertIsNotNone(self.win.delete_waypoint())
        self.assertEqual(self.client.sent[-1][1], OP_WP_DELETE)
        self.assertEqual(len(self.win.waypoints["SIM-02"]), 0)

        self.assertTrue(self.win.remove_device())
        self.assertNotIn("SIM-02", self.win.devices)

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

        self.win.update_telemetry(
            TelemetryReport(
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
        )
        summary = self.win.telemetry_summary.get()
        self.assertIn("SIM-01", summary)
        self.assertIn("FLYING", summary)
        self.assertIn("AQI 40", summary)


if __name__ == "__main__":
    unittest.main()
