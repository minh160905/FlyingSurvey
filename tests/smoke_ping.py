"""Run the built server and simulator on loopback and check framed PING/PONG."""

from contextlib import contextmanager
import os
from select import select
import socket
import struct
import subprocess
import sys
from time import monotonic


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


def smoke(server_binary, simulator_binary):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        address = probe.getsockname()
    port = address[1]
    with running(server_binary, port, "--db", ":memory:") as server:
        wait_for_line(server, f"Listening on 127.0.0.1:{port}".encode())
        with socket.create_connection(address, timeout=5) as client:
            wire = struct.Struct("!I4sI")
            client.sendall(wire.pack(8, b"PING", 1234))
            with client.makefile("rb") as reader:
                reply = reader.read(wire.size)
            if reply != wire.pack(8, b"PONG", 1234):
                raise AssertionError(f"Unexpected reply: {reply!r}")
        with running(simulator_binary, port) as simulator:
            wait_for_line(simulator, b"PONG")
            server.terminate()
            if server.wait(timeout=5) != 0:
                raise RuntimeError("Server did not shut down cleanly")
            # The simulator returns through main on disconnect, flushing its profile.
            if simulator.wait(timeout=5) != 1:
                raise RuntimeError("Unexpected simulator exit after disconnect")
    print("PASS: framed PING/PONG from client and simulator")


if __name__ == "__main__":
    smoke(*sys.argv[1:])
