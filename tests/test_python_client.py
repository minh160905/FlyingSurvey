import socket
import struct
import time
import unittest
from unittest.mock import patch

from src.client.protocol import (
    OP_LOGIN, OP_LOGOUT, OP_PASSWD, OP_REGISTER, OP_REPORT_LATEST,
    OP_REPORT_ROWS, OP_RESPONSE, encode_device_id,
    ProtoStatus, encode_account_fields, encode_response_body,
)
from src.client.transport import TcpClient, encode_frame


def read_exact(sock, length):
    data = bytearray()
    while len(data) < length:
        chunk = sock.recv(length - len(data))
        if not chunk:
            raise EOFError
        data.extend(chunk)
    return bytes(data)


class LoopbackTest(unittest.TestCase):
    def setUp(self):
        self.listener = socket.socket()
        self.addCleanup(self.listener.close)
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen()
        self.listener.settimeout(3)
        self.address = self.listener.getsockname()

    def connect_peer(self):
        peer, _ = self.listener.accept()
        self.addCleanup(peer.close)
        peer.settimeout(3)
        return peer

    def expect_ping(self, peer, request_id):
        self.assertEqual(read_exact(peer, 12), struct.pack("!I4sI", 8, b"PING", request_id))


class TransportTests(LoopbackTest):
    def test_matches_reordered_fragmented_replies(self):
        client = TcpClient(*self.address)
        self.addCleanup(client.close)
        first, second = client.request(b"PING"), client.request(b"PING")
        peer = self.connect_peer()
        self.expect_ping(peer, first)
        self.expect_ping(peer, second)
        replies = b"".join(encode_frame(b"PONG" + struct.pack("!I", i))
                           for i in (second, first))
        peer.sendall(replies[:2])
        time.sleep(0.08)
        peer.sendall(replies[2:])
        for expected in (second, first):
            reply = client.results.get(timeout=3)
            self.assertEqual((reply.request_id, reply.payload, reply.error), (expected, b"PONG", ""))

    def test_late_reply_after_timeout(self):
        client = TcpClient(*self.address, timeout=0.4)
        self.addCleanup(client.close)
        old = client.request(b"PING")
        peer = self.connect_peer()
        self.expect_ping(peer, old)
        result = client.results.get(timeout=3)
        self.assertEqual(result.request_id, old)
        self.assertIn("Hết thời gian", result.error)
        new = client.request(b"PING")
        self.expect_ping(peer, new)
        for request_id in (old, new):
            peer.sendall(encode_frame(b"PONG" + struct.pack("!I", request_id)))
        result = client.results.get(timeout=3)
        self.assertEqual((result.request_id, result.payload), (new, b"PONG"))

    def test_disconnect_fails_all_pending_and_allows_reconnect(self):
        client = TcpClient(*self.address)
        self.addCleanup(client.close)
        ids = [client.request(b"PING") for _ in range(2)]
        peer = self.connect_peer()
        for request_id in ids:
            self.expect_ping(peer, request_id)
        peer.sendall(b"\0\0")
        peer.close()
        replies = [client.results.get(timeout=3) for _ in ids]
        self.assertEqual({r.request_id for r in replies if r.error}, set(ids))
        new = client.request(b"PING")
        peer = self.connect_peer()
        self.expect_ping(peer, new)
        peer.sendall(encode_frame(b"PONG" + struct.pack("!I", new)))
        self.assertEqual(client.results.get(timeout=3).payload, b"PONG")


class WindowTest(LoopbackTest):
    def make_window(self, *, timeout=3.0):
        try:
            import tkinter as tk
        except ImportError:
            self.skipTest("Tkinter unavailable")
        from src.client.login import LoginWindow
        try:
            root = tk.Tk()
        except tk.TclError as exc:
            self.skipTest(str(exc))
        root.withdraw()
        self.addCleanup(root.destroy)
        window = LoginWindow(root, *self.address, timeout=timeout)
        return root, window

    def wait_for(self, root, predicate):
        deadline = time.monotonic() + 4
        while not predicate() and time.monotonic() < deadline:
            root.update()
            time.sleep(0.01)
        self.assertTrue(predicate())

    def reply_to_account(self, peer, root, window, opcode, status, *fields):
        request_id, _, _ = window.pending_account
        tag = struct.pack("!I", request_id)
        body = encode_account_fields(*fields) if fields else b""
        wire = encode_frame(opcode + tag + body)
        self.assertEqual(read_exact(peer, len(wire)), wire)
        peer.sendall(encode_frame(OP_RESPONSE + tag + encode_response_body(status)))
        self.wait_for(root, lambda: window.pending_account is None)

    def test_ping_and_edit_while_server_stops(self):
        root, window = self.make_window()

        def wait_until_done():
            self.wait_for(root, lambda: window.pending_ping is None)
            self.assertTrue(window.ping_button.instate(["!disabled"]))

        window.ping_button.invoke()
        peer = self.connect_peer()
        self.expect_ping(peer, window.pending_ping)
        peer.sendall(encode_frame(b"PONG" + struct.pack("!I", window.pending_ping)))
        wait_until_done()
        self.assertIn("Đã nhận PONG", window.network_status.get())
        window.ping_button.invoke()
        self.expect_ping(peer, window.pending_ping)
        root.after(0, lambda: window.username_entry.insert(0, "pilot"))
        root.update()
        self.assertEqual(window.username.get(), "pilot")
        self.assertIsNotNone(window.pending_ping)
        self.listener.close()
        peer.close()
        wait_until_done()
        self.assertIn("Mất kết nối", window.network_status.get())
        window.password_entry.insert(0, "example")
        window.submit_button.invoke()
        self.assertIn("Đang chờ", window.status.get())
        self.wait_for(root, lambda: window.pending_account is None)
        self.assertIn("Mất kết nối", window.status.get())
        window.ping_button.invoke()
        wait_until_done()
        self.assertIn("Mất kết nối", window.network_status.get())

    def test_registration_login_password_change_logout_and_disconnect(self):
        root, window = self.make_window()
        window.submit_button.invoke()
        self.assertIn("Vui lòng nhập", window.username_error.get())
        window.username.set("pilot_1")
        window.submit_button.invoke()
        self.assertIn("Vui lòng nhập", window.password_error.get())

        window.password.set("initial_password")
        window.register_button.invoke()
        self.assertTrue(window.submit_button.instate(["disabled"]))
        peer = self.connect_peer()

        def reply(opcode, status, *fields):
            self.reply_to_account(peer, root, window, opcode, status, *fields)

        reply(OP_REGISTER, ProtoStatus.OK, "pilot_1", "initial_password")
        self.assertIn("Đăng ký thành công", window.status.get())
        self.assertEqual(window.password.get(), "")

        window.password.set("wrong_password")
        window.submit_button.invoke()
        reply(OP_LOGIN, ProtoStatus.UNAUTHORIZED, "pilot_1", "wrong_password")
        self.assertIn("không đúng", window.status.get())
        self.assertIsNone(window.dashboard)

        window.password.set("initial_password")
        window.submit_button.invoke()
        reply(OP_LOGIN, ProtoStatus.OK, "pilot_1", "initial_password")
        self.assertIs(window.dashboard.client, window.client)

        with patch("src.client.login.simpledialog.askstring",
                   side_effect=["initial_password", "changed_password", "changed_password"]):
            window.change_password()
        reply(OP_PASSWD, ProtoStatus.OK, "initial_password", "changed_password")
        self.assertIn("Đã đổi mật khẩu", window.status.get())

        window.logout()
        reply(OP_LOGOUT, ProtoStatus.OK)
        self.assertIn("Đã đăng xuất", window.status.get())
        self.assertIsNone(window.dashboard)

        window.password.set("changed_password")
        window.submit_button.invoke()
        reply(OP_LOGIN, ProtoStatus.OK, "pilot_1", "changed_password")
        self.assertIsNotNone(window.dashboard)
        peer.close()
        self.wait_for(root, lambda: window.dashboard is None)
        self.assertIn("Vui lòng đăng nhập lại", window.status.get())

    def test_login_timeout_discards_connection_before_retry(self):
        root, window = self.make_window(timeout=0.7)
        credentials = ("pilot_1", "initial_password")
        window.username.set(credentials[0])
        window.password.set(credentials[1])
        previous_client = window.client
        window.submit_button.invoke()
        stale_peer = self.connect_peer()
        request_id, _, _ = window.pending_account
        payload = OP_LOGIN + struct.pack("!I", request_id) + encode_account_fields(*credentials)
        self.assertEqual(read_exact(stale_peer, len(payload) + 4), encode_frame(payload))
        self.wait_for(root, lambda: window.pending_account is None)
        self.assertIn("Hết thời gian", window.status.get())
        self.assertIsNone(window.dashboard)
        self.assertIsNot(window.client, previous_client)

        window.submit_button.invoke()
        peer = self.connect_peer()
        self.reply_to_account(peer, root, window, OP_LOGIN, ProtoStatus.OK, *credentials)
        self.assertIs(window.dashboard.client, window.client)
        self.assertEqual(stale_peer.recv(1), b"")

    def test_unsolicited_telemetry_updates_dashboard(self):
        from src.client.protocol import OP_TELEMETRY, TelemetryReport, encode_telemetry

        root, window = self.make_window(timeout=2.0)
        credentials = ("pilot_2", "initial_password")
        window.username.set(credentials[0])
        window.password.set(credentials[1])
        window.submit_button.invoke()
        peer = self.connect_peer()
        self.reply_to_account(peer, root, window, OP_LOGIN, ProtoStatus.OK, *credentials)
        self.assertIsNotNone(window.dashboard)

        report = TelemetryReport(
            device_id="SIM-01", measured_at=1765500000,
            latitude=21.0285, longitude=105.8542, altitude_m=75.0,
            speed_m_s=12.0, temperature_c=28.0, humidity_pct=64.0,
            air_quality_index=36, operating_state="FLYING",
            battery_pct=92.0, remaining_range_m=4600.0,
        )
        peer.sendall(encode_frame(OP_TELEMETRY + struct.pack("!I", 1) + encode_telemetry(report)))
        self.wait_for(root, lambda: "SIM-01" in window.dashboard.telemetry_summary.get())
        self.assertIn("AQI 36", window.dashboard.telemetry_summary.get())

    def test_duplicate_registration_and_expired_dashboard_session(self):
        root, window = self.make_window()
        credentials = ("pilot_1", "example_password")
        window.username.set(credentials[0])
        window.password.set(credentials[1])
        window.register_button.invoke()
        peer = self.connect_peer()
        self.reply_to_account(peer, root, window, OP_REGISTER, ProtoStatus.CONFLICT, *credentials)
        self.assertIn("đã tồn tại", window.status.get())
        window.submit_button.invoke()
        self.reply_to_account(peer, root, window, OP_LOGIN, ProtoStatus.OK, *credentials)

        with patch("src.client.login.simpledialog.askstring", return_value=None):
            window.change_password()
        self.assertIsNone(window.pending_account)
        with patch("src.client.login.simpledialog.askstring", side_effect=["old", "new", "other"]):
            window.change_password()
        self.assertIn("không khớp", window.status.get())

        dashboard = window.dashboard
        dashboard.fetch_reports(OP_REPORT_LATEST)
        request_id = dashboard.report_requests[OP_REPORT_LATEST]
        wire = encode_frame(OP_REPORT_LATEST + struct.pack("!I", request_id) + encode_device_id("SIM-01"))
        self.assertEqual(read_exact(peer, len(wire)), wire)
        peer.sendall(encode_frame(OP_REPORT_ROWS + struct.pack("!I", request_id) + bytes(8)))
        self.wait_for(root, lambda: request_id not in dashboard.pending_requests)
        self.assertIn("chưa có", dashboard.telemetry_summary.get())

        dashboard.fetch_reports(OP_REPORT_LATEST)
        request_id = dashboard.report_requests[OP_REPORT_LATEST]
        wire = encode_frame(OP_REPORT_LATEST + struct.pack("!I", request_id) + encode_device_id("SIM-01"))
        self.assertEqual(read_exact(peer, len(wire)), wire)
        peer.sendall(encode_frame(OP_RESPONSE + struct.pack("!I", request_id)
                                  + encode_response_body(ProtoStatus.UNAUTHORIZED)))
        self.wait_for(root, lambda: window.dashboard is None)
        self.assertIn("Phiên đã kết thúc", window.status.get())
