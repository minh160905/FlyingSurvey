"""Binary protocol codec matching src/common/protocol.h for the Python client."""

from dataclasses import dataclass
from enum import IntEnum
import math
import struct
from urllib.parse import unquote


OP_PING = b"PING"
OP_PONG = b"PONG"
OP_REGISTER = b"REGI"
OP_LOGIN = b"LOGI"
OP_LOGOUT = b"LOGO"
OP_PASSWD = b"PASS"
OP_DEV_ADD = b"DADD"
OP_DEV_UPDATE = b"DMOD"
OP_DEV_DELETE = b"DDEL"
OP_DEV_LIST = b"DLST"
OP_DEV_GET = b"DGET"
OP_DEV_POWER = b"DPWR"
OP_DEV_CONTROL = b"DCTL"
OP_WP_LIST = b"WGET"
OP_WP_ADD = b"WADD"
OP_WP_UPDATE = b"WMOD"
OP_WP_DELETE = b"WDEL"
OP_TELEMETRY = b"TELE"
OP_REPORT_LATEST = b"RLAT"
OP_REPORT_HISTORY = b"RHIS"
OP_REPORT_ROWS = b"RROW"
OP_RESPONSE = b"RESP"

_RESP_HDR = struct.Struct("!HH")
_TELEMETRY_STRUCT = struct.Struct("!32sqffffffi16sffI")
_CONTROL_STRUCT = struct.Struct("!32sff")
_POWER_STRUCT = struct.Struct("!32sB")
_WAYPOINT_STRUCT = struct.Struct("!32sIff")


class ProtoStatus(IntEnum):
    OK = 0
    INVALID = 1
    UNAUTHORIZED = 2
    FORBIDDEN = 3
    NOT_FOUND = 4
    CONFLICT = 5
    OFFLINE = 6
    TIMEOUT = 7
    INTERNAL = 8


@dataclass(frozen=True)
class ResponseBody:
    status: ProtoStatus
    detail: str


@dataclass(frozen=True)
class TelemetryReport:
    device_id: str
    measured_at: int
    latitude: float
    longitude: float
    altitude_m: float
    speed_m_s: float
    temperature_c: float
    humidity_pct: float
    air_quality_index: int
    operating_state: str
    battery_pct: float
    remaining_range_m: float


@dataclass(frozen=True)
class Waypoint:
    device_id: str
    position: int
    latitude: float
    longitude: float


def _pack_fixed_ascii(text: str, size: int, field_name: str) -> bytes:
    raw = text.strip().encode("utf-8")
    if not raw or len(raw) >= size:
        raise ValueError(f"{field_name} không hợp lệ.")
    return raw.ljust(size, b"\x00")


def _unpack_fixed_ascii(raw: bytes) -> str:
    return raw.split(b"\x00", 1)[0].decode("utf-8")


def encode_response_body(status: ProtoStatus, detail: str = "") -> bytes:
    raw_detail = detail.encode("utf-8")
    if len(raw_detail) > 0xFFFF:
        raise ValueError("Nội dung phản hồi quá dài.")
    return _RESP_HDR.pack(int(status), len(raw_detail)) + raw_detail


def decode_response_body(body: bytes) -> ResponseBody:
    if len(body) < _RESP_HDR.size:
        raise ValueError("Phản hồi quá ngắn.")
    raw_status, detail_len = _RESP_HDR.unpack_from(body)
    if _RESP_HDR.size + detail_len != len(body):
        raise ValueError("Độ dài chi tiết phản hồi không khớp.")
    try:
        status = ProtoStatus(raw_status)
    except ValueError as exc:
        raise ValueError("Mã trạng thái không hợp lệ.") from exc
    detail = body[_RESP_HDR.size:].decode("utf-8")
    return ResponseBody(status=status, detail=detail)


def encode_account_fields(first: str, second: str) -> bytes:
    """Encode the two UTF-8 fields in REGI, LOGI and PASS."""
    if "\x00" in first or "\x00" in second:
        raise ValueError("Thông tin tài khoản chứa ký tự không hợp lệ.")
    return first.encode("utf-8") + b"\x00" + second.encode("utf-8") + b"\x00"


def encode_device_fields(device_id: str, name: str) -> bytes:
    """Encode device_id\\0name\\0 for DADD and DMOD."""
    dev_id = device_id.strip()
    dev_name = name.strip()
    if not dev_id or len(dev_id.encode("utf-8")) >= 32 or "\x00" in dev_id:
        raise ValueError("Mã thiết bị không hợp lệ.")
    if not dev_name or len(dev_name.encode("utf-8")) >= 64 or "\x00" in dev_name:
        raise ValueError("Tên thiết bị không hợp lệ.")
    return dev_id.encode("utf-8") + b"\x00" + dev_name.encode("utf-8") + b"\x00"


def encode_device_id(device_id: str) -> bytes:
    """Encode a fixed 32-byte NUL-padded device_id for DDEL, DGET, and WGET."""
    return _pack_fixed_ascii(device_id, 32, "Mã thiết bị")


def parse_device_list(detail: str) -> list[tuple[str, str, str]]:
    """Parse DLST entries, whose names escape the field and row delimiters."""
    if not detail.strip():
        return []
    result = []
    for item in detail.split(";"):
        parts = item.split(":", 2)
        if len(parts) == 3:
            result.append((parts[0], unquote(parts[1]), parts[2]))
    return result


def parse_waypoint_list(device_id: str, detail: str) -> list[Waypoint]:
    """Parse 'pos,lat,lon;...' detail returned by WGET."""
    if not detail.strip():
        return []
    waypoints = []
    for item in detail.split(";"):
        parts = item.split(",")
        if len(parts) == 3:
            waypoints.append(
                Waypoint(device_id, int(parts[0]), float(parts[1]), float(parts[2]))
            )
    waypoints.sort(key=lambda wp: wp.position)
    return waypoints


def encode_power_command(device_id: str, power_on: bool) -> bytes:
    return _POWER_STRUCT.pack(_pack_fixed_ascii(device_id, 32, "Mã thiết bị"), 1 if power_on else 0)


def encode_control_command(device_id: str, speed_m_s: float, altitude_m: float) -> bytes:
    if not (math.isfinite(speed_m_s) and 0.0 <= speed_m_s <= 30.0):
        raise ValueError("Tốc độ phải nằm trong khoảng 0–30 m/s.")
    if not (math.isfinite(altitude_m) and 0.0 <= altitude_m <= 500.0):
        raise ValueError("Độ cao phải nằm trong khoảng 0–500 m.")
    return _CONTROL_STRUCT.pack(
        _pack_fixed_ascii(device_id, 32, "Mã thiết bị"),
        float(speed_m_s),
        float(altitude_m),
    )


def encode_waypoint(waypoint: Waypoint) -> bytes:
    if waypoint.position < 1:
        raise ValueError("Thứ tự chặng phải >= 1.")
    if not (math.isfinite(waypoint.latitude) and -90.0 <= waypoint.latitude <= 90.0):
        raise ValueError("Vĩ độ phải nằm trong khoảng -90 đến 90.")
    if not (math.isfinite(waypoint.longitude) and -180.0 <= waypoint.longitude <= 180.0):
        raise ValueError("Kinh độ phải nằm trong khoảng -180 đến 180.")
    return _WAYPOINT_STRUCT.pack(
        _pack_fixed_ascii(waypoint.device_id, 32, "Mã thiết bị"),
        waypoint.position,
        float(waypoint.latitude),
        float(waypoint.longitude),
    )


def decode_waypoint(body: bytes) -> Waypoint:
    if len(body) != _WAYPOINT_STRUCT.size:
        raise ValueError("Kích thước bản tin chặng bay không hợp lệ.")
    raw_id, position, lat, lon = _WAYPOINT_STRUCT.unpack(body)
    return Waypoint(_unpack_fixed_ascii(raw_id), position, lat, lon)


def encode_telemetry(report: TelemetryReport) -> bytes:
    if not (-90.0 <= report.latitude <= 90.0 and -180.0 <= report.longitude <= 180.0):
        raise ValueError("Tọa độ GPS không hợp lệ.")
    if not (0.0 <= report.battery_pct <= 100.0):
        raise ValueError("Mức năng lượng phải nằm trong khoảng 0–100%.")
    if report.remaining_range_m < 0.0 or report.speed_m_s < 0.0:
        raise ValueError("Tốc độ và quãng đường còn lại không được âm.")
    return _TELEMETRY_STRUCT.pack(
        _pack_fixed_ascii(report.device_id, 32, "Mã thiết bị"),
        int(report.measured_at),
        float(report.latitude),
        float(report.longitude),
        float(report.altitude_m),
        float(report.speed_m_s),
        float(report.temperature_c),
        float(report.humidity_pct),
        int(report.air_quality_index),
        _pack_fixed_ascii(report.operating_state, 16, "Trạng thái"),
        float(report.battery_pct),
        float(report.remaining_range_m),
        0,
    )


def decode_telemetry(body: bytes) -> TelemetryReport:
    if len(body) != _TELEMETRY_STRUCT.size:
        raise ValueError("Kích thước bản tin báo cáo không hợp lệ.")
    (
        raw_id,
        measured_at,
        latitude,
        longitude,
        altitude_m,
        speed_m_s,
        temperature_c,
        humidity_pct,
        aqi,
        raw_state,
        battery_pct,
        remaining_range_m,
        _reserved,
    ) = _TELEMETRY_STRUCT.unpack(body)
    return TelemetryReport(
        device_id=_unpack_fixed_ascii(raw_id),
        measured_at=measured_at,
        latitude=latitude,
        longitude=longitude,
        altitude_m=altitude_m,
        speed_m_s=speed_m_s,
        temperature_c=temperature_c,
        humidity_pct=humidity_pct,
        air_quality_index=aqi,
        operating_state=_unpack_fixed_ascii(raw_state),
        battery_pct=battery_pct,
        remaining_range_m=remaining_range_m,
    )


def encode_report_history(device_id: str, cursor: int = 0) -> bytes:
    return encode_device_id(device_id) + struct.pack("!Q", cursor)


def decode_report_rows(body: bytes) -> tuple[int, list[TelemetryReport]]:
    cursor_size = 8
    record_size = _TELEMETRY_STRUCT.size
    if len(body) < cursor_size or (len(body) - cursor_size) % record_size:
        raise ValueError("Kích thước trang báo cáo không hợp lệ.")
    cursor = struct.unpack_from("!Q", body)[0]
    return cursor, [
        decode_telemetry(body[offset:offset + record_size])
        for offset in range(cursor_size, len(body), record_size)
    ]
