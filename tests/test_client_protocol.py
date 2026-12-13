import unittest

from src.client.protocol import (
    ProtoStatus,
    TelemetryReport,
    Waypoint,
    decode_response_body,
    decode_telemetry,
    decode_waypoint,
    encode_control_command,
    encode_device_fields,
    encode_device_id,
    encode_power_command,
    encode_response_body,
    encode_telemetry,
    encode_waypoint,
    parse_device_list,
    parse_waypoint_list,
)


class ClientProtocolTests(unittest.TestCase):
    def test_response_roundtrip(self):
        raw = encode_response_body(ProtoStatus.FORBIDDEN, "Không có quyền điều khiển.")
        decoded = decode_response_body(raw)
        self.assertEqual(decoded.status, ProtoStatus.FORBIDDEN)
        self.assertEqual(decoded.detail, "Không có quyền điều khiển.")

        with self.assertRaises(ValueError):
            decode_response_body(raw[:-1])

    def test_telemetry_roundtrip_matches_c_layout_size(self):
        report = TelemetryReport(
            device_id="SIM-01",
            measured_at=1764500000,
            latitude=21.0285,
            longitude=105.8542,
            altitude_m=85.5,
            speed_m_s=12.0,
            temperature_c=28.25,
            humidity_pct=66.5,
            air_quality_index=44,
            operating_state="FLYING",
            battery_pct=78.5,
            remaining_range_m=3925.0,
        )
        wire = encode_telemetry(report)
        self.assertEqual(len(wire), 96)
        decoded = decode_telemetry(wire)
        self.assertEqual(decoded.device_id, "SIM-01")
        self.assertEqual(decoded.measured_at, 1764500000)
        self.assertAlmostEqual(decoded.latitude, 21.0285, places=4)
        self.assertAlmostEqual(decoded.longitude, 105.8542, places=4)
        self.assertAlmostEqual(decoded.altitude_m, 85.5, places=3)
        self.assertEqual(decoded.air_quality_index, 44)
        self.assertEqual(decoded.operating_state, "FLYING")
        self.assertAlmostEqual(decoded.battery_pct, 78.5, places=3)

    def test_control_power_and_waypoint_validation(self):
        self.assertEqual(len(encode_power_command("SIM-01", True)), 33)
        self.assertEqual(len(encode_control_command("SIM-01", 15.0, 120.0)), 40)

        wp = Waypoint("SIM-01", 2, 21.0301, 105.8564)
        decoded_wp = decode_waypoint(encode_waypoint(wp))
        self.assertEqual(decoded_wp.device_id, "SIM-01")
        self.assertEqual(decoded_wp.position, 2)
        self.assertAlmostEqual(decoded_wp.latitude, 21.0301, places=4)
        self.assertAlmostEqual(decoded_wp.longitude, 105.8564, places=4)

        with self.assertRaises(ValueError):
            encode_control_command("SIM-01", 40.0, 100.0)
        with self.assertRaises(ValueError):
            encode_control_command("SIM-01", 10.0, 600.0)
        with self.assertRaises(ValueError):
            encode_waypoint(Waypoint("SIM-01", 0, 21.0, 105.0))
        with self.assertRaises(ValueError):
            encode_waypoint(Waypoint("SIM-01", 1, 95.0, 105.0))

    def test_device_fields_and_list_parsers(self):
        self.assertEqual(encode_device_fields("SIM-01", "Drone 1"), b"SIM-01\x00Drone 1\x00")
        self.assertEqual(len(encode_device_id("SIM-01")), 32)
        self.assertEqual(
            parse_device_list("SIM-01:Drone 1:ONLINE;SIM-02:Drone 2:OFFLINE"),
            [("SIM-01", "Drone 1", "ONLINE"), ("SIM-02", "Drone 2", "OFFLINE")],
        )
        wps = parse_waypoint_list("SIM-01", "2,21.03,105.85;1,21.02,105.84")
        self.assertEqual([wp.position for wp in wps], [1, 2])
        with self.assertRaises(ValueError):
            encode_device_fields("", "Drone 1")


if __name__ == "__main__":
    unittest.main()
