"""Exercise account and session commands against the built TCP server."""

from contextlib import contextmanager
import os
from pathlib import Path
from select import select
import socket
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import monotonic

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from src.client.protocol import (
    OP_LOGIN, OP_LOGOUT, OP_PASSWD, OP_REGISTER, OP_RESPONSE,
    ProtoStatus, decode_response_body, encode_account_fields,
)
from src.client.transport import TcpClient


@contextmanager
def running(binary, port, *options):
    with subprocess.Popen(
        [binary, "--host", "127.0.0.1", "--port", str(port), *options],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    ) as process:
        try:
            yield process
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def wait_for_line(process, expected):
    deadline = monotonic() + 10
    output = bytearray()
    while expected not in output.splitlines():
        remaining = deadline - monotonic()
        if remaining <= 0 or not select([process.stdout], [], [], remaining)[0]:
            raise TimeoutError(f"Waiting for {expected!r}, got {bytes(output)!r}")
        chunk = os.read(process.stdout.fileno(), 4096)
        if not chunk:
            raise RuntimeError(f"Process exited before {expected!r}: {bytes(output)!r}")
        output.extend(chunk)


@contextmanager
def server_address(binary, db):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        address = probe.getsockname()
    with running(binary, address[1], "--db", str(db)) as server:
        wait_for_line(server, f"Listening on {address[0]}:{address[1]}".encode())
        yield address


@contextmanager
def connected(address):
    client = TcpClient(*address, timeout=10)
    try:
        yield client
    finally:
        client.close()


def expect(client, expected, opcode, *fields):
    body = encode_account_fields(*fields) if fields else b""
    request_id = client.request(opcode, body)
    result = client.results.get(timeout=12)
    assert result.request_id == request_id and not result.error, result
    assert result.payload[:4] == OP_RESPONSE, result
    response = decode_response_body(result.payload[4:])
    assert response.status == expected, (opcode, response, expected)


def exercise(binary):
    name, original, changed = "survey_pilot", "original_password", "updated_password"
    with TemporaryDirectory() as directory:
        db = Path(directory) / "survey.db"
        with server_address(binary, db) as address:
            with connected(address) as client, connected(address) as stranger:
                expect(client, ProtoStatus.OK, OP_REGISTER, name, original)
                expect(client, ProtoStatus.CONFLICT, OP_REGISTER, name, original)
                expect(client, ProtoStatus.UNAUTHORIZED, OP_LOGIN, name, "wrong_password")
                expect(client, ProtoStatus.OK, OP_LOGIN, name, original)
                expect(stranger, ProtoStatus.UNAUTHORIZED, OP_PASSWD, original, changed)
                expect(client, ProtoStatus.FORBIDDEN, OP_PASSWD, "wrong_password", changed)
                expect(client, ProtoStatus.OK, OP_PASSWD, original, changed)
                expect(client, ProtoStatus.OK, OP_LOGOUT)
                expect(client, ProtoStatus.UNAUTHORIZED, OP_PASSWD, changed, original)
                expect(client, ProtoStatus.OK, OP_LOGIN, name, changed)
            with connected(address) as new_connection:
                expect(new_connection, ProtoStatus.UNAUTHORIZED, OP_LOGOUT)
        with server_address(binary, db) as address, connected(address) as client:
            expect(client, ProtoStatus.UNAUTHORIZED, OP_LOGIN, name, original)
            expect(client, ProtoStatus.OK, OP_LOGIN, name, changed)
    print("PASS: TCP registration, login, password change, logout, isolation and restart")


if __name__ == "__main__":
    exercise(sys.argv[1])
