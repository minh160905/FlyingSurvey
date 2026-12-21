"""Measure mixed telemetry writes and report reads against an isolated local server."""

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack, closing
from dataclasses import dataclass, field, replace
import json
from math import ceil, isfinite
from pathlib import Path
import socket
import sqlite3
from statistics import mean
import struct
import sys
from tempfile import TemporaryDirectory
from time import monotonic, sleep, time

from integration_auth import server_address
from src.client.protocol import (
    OP_DEV_ADD, OP_LOGIN, OP_REGISTER, OP_REPORT_HISTORY, OP_REPORT_LATEST,
    OP_REPORT_ROWS, OP_RESPONSE, OP_TELEMETRY, ProtoStatus, TelemetryReport,
    decode_report_rows, decode_response_body, encode_account_fields, encode_device_fields,
    encode_device_id, encode_report_history, encode_telemetry,
)
from src.client.transport import encode_frame


FRAME_LENGTH = struct.Struct("!I")
MESSAGE_HEADER = struct.Struct("!4sI")
MAX_CONNECTIONS = 64
CREDENTIALS = encode_account_fields("load_pilot", "temporary-load-password")


class ServerRejected(Exception):
    """The server returned a valid error response."""


class LoadConnection:
    def __init__(self, address, timeout):
        self.socket = socket.create_connection(address, timeout=timeout)
        self.timeout = timeout
        self.request_id = 0

    def close(self):
        self.socket.close()

    def read_exact(self, length, deadline):
        data = bytearray()
        while len(data) < length:
            remaining = deadline - monotonic()
            if remaining <= 0:
                raise TimeoutError
            self.socket.settimeout(remaining)
            chunk = self.socket.recv(length - len(data))
            if not chunk:
                raise EOFError("Server closed the connection")
            data.extend(chunk)
        return data

    def request(self, opcode, body, expected=OP_RESPONSE):
        self.request_id += 1
        deadline = monotonic() + self.timeout
        self.socket.settimeout(self.timeout)
        self.socket.sendall(encode_frame(MESSAGE_HEADER.pack(opcode, self.request_id) + body))
        while True:
            length, = FRAME_LENGTH.unpack(self.read_exact(FRAME_LENGTH.size, deadline))
            if not MESSAGE_HEADER.size <= length <= 16 * 1024:
                raise ValueError("Invalid frame length")
            frame = self.read_exact(length, deadline)
            kind, request_id = MESSAGE_HEADER.unpack_from(frame)
            payload = bytes(frame[MESSAGE_HEADER.size:])
            if kind == b"WSET" and request_id == 0 and opcode == OP_TELEMETRY:
                continue  # The server sends a route snapshot on device attachment.
            if request_id != self.request_id:
                raise ValueError("Unexpected response ID")
            if kind == OP_RESPONSE:
                status = decode_response_body(payload).status
                if status != ProtoStatus.OK:
                    raise ServerRejected(status.name)
            if kind != expected:
                raise ValueError("Unexpected response opcode")
            return payload


@dataclass
class Measurements:
    successful_ms: list[float] = field(default_factory=list)
    errors: Counter = field(default_factory=Counter)

    def summary(self):
        latencies = sorted(self.successful_ms)
        failed = sum(self.errors.values())
        attempted = len(latencies) + failed
        latency_ms = None
        if latencies:
            latency_ms = {
                "mean": round(mean(latencies), 3),
                **{f"p{p}": round(latencies[ceil(len(latencies) * p / 100) - 1], 3)
                   for p in (50, 95, 99)},
                "max": round(latencies[-1], 3),
            }
        return {
            "attempted": attempted, "succeeded": len(latencies), "failed": failed,
            "error_rate_pct": round(100 * failed / attempted, 3) if attempted else None,
            "errors": dict(self.errors), "successful_latency_ms": latency_ms,
        }


def simulator_operation(device_id):
    sample = TelemetryReport(device_id, 0, 21.0285, 105.8542, 70, 8,
                             29, 64, 52, "FLYING", 82, 1250)

    def send_report(connection, sequence):
        report = replace(sample, measured_at=int(time()), temperature_c=29 + (sequence % 10) / 10)
        connection.request(OP_TELEMETRY, encode_telemetry(report))

    return send_report


def client_operation(device_ids, worker_index):
    def query(connection, sequence):
        dev_id = device_ids[(worker_index + sequence) % len(device_ids)]
        if sequence % 2:
            payload = connection.request(OP_REPORT_HISTORY, encode_report_history(dev_id), OP_REPORT_ROWS)
        else:
            payload = connection.request(OP_REPORT_LATEST, encode_device_id(dev_id), OP_REPORT_ROWS)
        _, reports = decode_report_rows(payload)
        if not reports or any(report.device_id != dev_id for report in reports):
            raise ValueError("Missing or mismatched report rows")

    return query


def run_worker(connect, connection, operation, interval, start_at, stop_at):
    measurements = Measurements()
    next_due = start_at
    sequence = 0
    try:
        while next_due < stop_at:
            sleep(max(0, next_due - monotonic()))
            started = monotonic()
            if started >= stop_at:
                break
            try:
                if connection is None:
                    connection = connect()
                operation(connection, sequence)
                measurements.successful_ms.append((monotonic() - started) * 1000)
            except ServerRejected as exc:
                measurements.errors[f"server:{exc}"] += 1
            except (OSError, EOFError, ValueError) as exc:
                reason = "timeout" if isinstance(exc, TimeoutError) else type(exc).__name__
                measurements.errors[reason] += 1
                if connection is not None:
                    connection.close()
                connection = None
            sequence += 1
            next_due = max(next_due + interval, monotonic())
    finally:
        if connection is not None:
            connection.close()
    return measurements


def collect(futures):
    total = Measurements()
    for future in futures:
        measurements = future.result()
        total.successful_ms.extend(measurements.successful_ms)
        total.errors.update(measurements.errors)
    return total.summary()


def report_count(db):
    with closing(sqlite3.connect(db)) as connection:
        return connection.execute("SELECT COUNT(*) FROM reports").fetchone()[0]


def exercise(args):
    device_ids = [f"LOAD-{index + 1:03d}" for index in range(args.simulators)]
    with TemporaryDirectory() as directory:
        db = Path(directory) / "load.db"
        with server_address(str(args.server.resolve()), db) as address, ExitStack() as stack:
            def connect():
                return LoadConnection(address, args.timeout)

            def connect_client():
                connection = connect()
                try:
                    connection.request(OP_LOGIN, CREDENTIALS)
                except (OSError, EOFError, ValueError, ServerRejected):
                    connection.close()
                    raise
                return connection

            with closing(connect()) as setup:
                setup.request(OP_REGISTER, CREDENTIALS)
                setup.request(OP_LOGIN, CREDENTIALS)
                for dev_id in device_ids:
                    setup.request(OP_DEV_ADD, encode_device_fields(dev_id, dev_id))

            simulators = [stack.enter_context(closing(connect())) for _ in device_ids]
            sim_operations = [simulator_operation(dev_id) for dev_id in device_ids]
            for connection, operation in zip(simulators, sim_operations):
                operation(connection, 0)
            clients = [stack.enter_context(closing(connect_client())) for _ in range(args.clients)]
            baseline = report_count(db)
            if baseline != len(simulators):
                raise RuntimeError("SQLite did not retain every setup report")

            with ThreadPoolExecutor(max_workers=args.simulators + args.clients) as pool:
                start_at = monotonic() + 0.25
                stop_at = start_at + args.duration
                writes = [
                    pool.submit(run_worker, connect, connection, operation,
                                args.report_interval, start_at, stop_at)
                    for connection, operation in zip(simulators, sim_operations)
                ]
                reads = [
                    pool.submit(run_worker, connect_client, connection, client_operation(device_ids, index),
                                args.query_interval, start_at, stop_at)
                    for index, connection in enumerate(clients)
                ]
                telemetry = collect(writes)
                queries = collect(reads)

        stored = report_count(db) - baseline
    return {
        "configuration": {
            "simulators": args.simulators, "clients": args.clients, "duration_s": args.duration,
            "report_interval_s": args.report_interval, "query_interval_s": args.query_interval,
            "timeout_s": args.timeout,
        },
        "telemetry": telemetry, "queries": queries,
        "reports_stored_in_sqlite": stored,
        "sqlite_rows_minus_telemetry_success_responses": stored - telemetry["succeeded"],
    }


def positive_seconds(value):
    seconds = float(value)
    if not isfinite(seconds) or seconds <= 0:
        raise argparse.ArgumentTypeError("expected a finite positive duration")
    return seconds


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--server", type=Path, default=Path("bin/server"))
    parser.add_argument("--simulators", type=int, default=25)
    parser.add_argument("--clients", type=int, default=10)
    parser.add_argument("--duration", type=positive_seconds, default=60)
    parser.add_argument("--report-interval", type=positive_seconds, default=2)
    parser.add_argument("--query-interval", type=positive_seconds, default=0.5)
    parser.add_argument("--timeout", type=positive_seconds, default=3)
    args = parser.parse_args()
    if min(args.simulators, args.clients) < 1 or args.simulators + args.clients > MAX_CONNECTIONS:
        parser.error(f"require at least one simulator and one client, with at most {MAX_CONNECTIONS} total")
    if not args.server.is_file():
        parser.error(f"server binary not found: {args.server}")
    try:
        print(json.dumps(exercise(args), indent=2))
    except (OSError, EOFError, ValueError, RuntimeError, ServerRejected, sqlite3.Error) as exc:
        print(f"Load test could not complete: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
