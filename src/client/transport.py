"""Framed TCP transport. Only the network thread owns the socket."""

from dataclasses import dataclass
from itertools import count
from queue import Empty, Queue
from select import select
import socket
import struct
from threading import Event, Thread
from time import monotonic


MAX_PAYLOAD = 16 * 1024
UINT32 = struct.Struct("!I")
RESPONSE_TIMEOUT = "Hết thời gian chờ phản hồi."


def encode_frame(payload):
    if not 1 <= len(payload) <= MAX_PAYLOAD:
        raise ValueError("Độ dài khung không hợp lệ.")
    return UINT32.pack(len(payload)) + payload


def take_frames(buffer):
    while len(buffer) >= UINT32.size:
        length, = UINT32.unpack_from(buffer)
        if not 1 <= length <= MAX_PAYLOAD:
            raise ValueError("Độ dài khung không hợp lệ.")
        end = UINT32.size + length
        if len(buffer) < end:
            return
        payload = bytes(buffer[UINT32.size:end])
        del buffer[:end]
        yield payload


@dataclass(frozen=True)
class Result:
    request_id: int | None
    payload: bytes = b""
    error: str = ""
    disconnected: bool = False


class TcpClient:
    def __init__(self, host, port, timeout=3.0):
        self.address = (host, port)
        self.timeout = timeout
        self.results = Queue()
        self._requests = Queue()
        self._ids = count(1)
        self._closed = Event()
        self._thread = Thread(target=self._run, name="survey-tcp", daemon=True)
        self._thread.start()

    def request(self, opcode, body=b""):
        if self._closed.is_set():
            raise RuntimeError("Client đã đóng.")
        if len(opcode) != 4:
            raise ValueError("Mã lệnh phải dài 4 byte.")
        request_id = next(self._ids)
        frame = encode_frame(opcode + UINT32.pack(request_id) + body)
        self._requests.put((request_id, frame, monotonic() + self.timeout))
        return request_id

    def close(self):
        self._closed.set()
        self._requests.put(None)

    def _deliver(self, payload, pending):
        if len(payload) < 8:
            raise ValueError("Phản hồi thiếu mã yêu cầu.")
        if payload[:4] == b"TELE":
            self.results.put(Result(None, payload[:4] + payload[8:]))
            return
        request_id, = UINT32.unpack_from(payload, 4)
        deadline = pending.pop(request_id, None)
        if deadline is None:
            return  # A late or duplicate response cannot complete another request.
        if monotonic() >= deadline:
            result = Result(request_id, error=RESPONSE_TIMEOUT)
        else:
            result = Result(request_id, payload[:4] + payload[8:])
        self.results.put(result)

    def _run(self):
        sock = None
        buffer = bytearray()
        pending = {}
        try:
            while not self._closed.is_set():
                try:
                    job = self._requests.get(block=sock is None)
                except Empty:
                    job = None
                if self._closed.is_set():
                    break
                try:
                    if job is not None:
                        request_id, frame, deadline = job
                        pending[request_id] = deadline
                        remaining = deadline - monotonic()
                        if remaining > 0:
                            if sock is None:
                                sock = socket.create_connection(self.address, remaining)
                            remaining = deadline - monotonic()
                            if remaining > 0 and not self._closed.is_set():
                                sock.settimeout(remaining)
                                sock.sendall(frame)

                    now = monotonic()
                    for request_id, deadline in list(pending.items()):
                        if deadline <= now:
                            del pending[request_id]
                            self.results.put(Result(request_id, error=RESPONSE_TIMEOUT))
                    if sock is None:
                        continue
                    delay = 0.05 if self._requests.empty() else 0
                    if not select([sock], [], [], delay)[0]:
                        continue
                    chunk = sock.recv(4096)
                    if not chunk:
                        raise ConnectionError("Server đã đóng kết nối.")
                    buffer.extend(chunk)
                    for payload in take_frames(buffer):
                        self._deliver(payload, pending)
                except (OSError, ValueError) as exc:
                    reason = f"Mất kết nối: {exc}"
                    if isinstance(exc, TimeoutError):
                        reason = "Hết thời gian chờ kết nối hoặc gửi."
                    for request_id in pending or (None,):
                        self.results.put(Result(request_id, error=reason, disconnected=True))
                    pending.clear()
                    buffer.clear()
                    if sock is not None:
                        sock.close()
                        sock = None
        finally:
            if sock is not None:
                sock.close()
