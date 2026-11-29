import socket
import struct
import time
import unittest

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
    def test_ping_and_edit_while_server_stops(self):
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
        window = LoginWindow(root, *self.address)

        def wait_until_done():
            deadline = time.monotonic() + 4
            while window.pending_ping is not None and time.monotonic() < deadline:
                root.update()
                time.sleep(0.01)
            self.assertIsNone(window.pending_ping)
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
        self.assertIn("Đã nhập đủ", window.status.get())
        window.ping_button.invoke()
        wait_until_done()
        self.assertIn("Mất kết nối", window.network_status.get())
