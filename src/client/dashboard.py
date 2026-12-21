"""Bảng điều khiển thiết bị bay, lịch bay và báo cáo môi trường cho Flying Survey."""

import argparse
from datetime import datetime, timezone
import tkinter as tk
from tkinter import ttk

if __package__:
    from .protocol import (
        OP_DEV_ADD,
        OP_DEV_CONTROL,
        OP_DEV_DELETE,
        OP_DEV_GET,
        OP_DEV_LIST,
        OP_DEV_POWER,
        OP_DEV_UPDATE,
        OP_RESPONSE,
        OP_REPORT_HISTORY,
        OP_REPORT_LATEST,
        OP_REPORT_ROWS,
        OP_TELEMETRY,
        OP_WP_ADD,
        OP_WP_DELETE,
        OP_WP_LIST,
        OP_WP_UPDATE,
        ProtoStatus,
        TelemetryReport,
        Waypoint,
        decode_response_body,
        decode_report_rows,
        decode_telemetry,
        encode_control_command,
        encode_device_fields,
        encode_device_id,
        encode_power_command,
        encode_report_history,
        encode_waypoint,
        parse_device_list,
        parse_waypoint_list,
    )
    from .transport import TcpClient
else:
    from protocol import (
        OP_DEV_ADD,
        OP_DEV_CONTROL,
        OP_DEV_DELETE,
        OP_DEV_GET,
        OP_DEV_LIST,
        OP_DEV_POWER,
        OP_DEV_UPDATE,
        OP_RESPONSE,
        OP_REPORT_HISTORY,
        OP_REPORT_LATEST,
        OP_REPORT_ROWS,
        OP_TELEMETRY,
        OP_WP_ADD,
        OP_WP_DELETE,
        OP_WP_LIST,
        OP_WP_UPDATE,
        ProtoStatus,
        TelemetryReport,
        Waypoint,
        decode_response_body,
        decode_report_rows,
        decode_telemetry,
        encode_control_command,
        encode_device_fields,
        encode_device_id,
        encode_power_command,
        encode_report_history,
        encode_waypoint,
        parse_device_list,
        parse_waypoint_list,
    )
    from transport import TcpClient


STATUS_MESSAGES = {
    ProtoStatus.OK: "Thành công",
    ProtoStatus.INVALID: "Dữ liệu không hợp lệ",
    ProtoStatus.UNAUTHORIZED: "Phiên đăng nhập không hợp lệ",
    ProtoStatus.FORBIDDEN: "Không có quyền thao tác thiết bị này",
    ProtoStatus.NOT_FOUND: "Không tìm thấy thiết bị hoặc chặng bay",
    ProtoStatus.CONFLICT: "Mã thiết bị hoặc thứ tự chặng đã tồn tại",
    ProtoStatus.OFFLINE: "Thiết bị đang ngoại tuyến",
    ProtoStatus.TIMEOUT: "Hết thời gian chờ thiết bị xác nhận",
    ProtoStatus.INTERNAL: "Lỗi máy chủ nội bộ",
}


class DashboardWindow(ttk.Frame):
    def __init__(self, master, client=None, host="127.0.0.1", port=9000, *, timeout=3.0):
        super().__init__(master, padding=16)
        self.grid(sticky="nsew")
        self.columnconfigure(0, weight=1)
        self.columnconfigure(1, weight=1)

        self._owns_client = client is None
        self.client = client if client is not None else TcpClient(host, port, timeout)

        self.device_id = tk.StringVar(master=master, value="SIM-01")
        self.device_name = tk.StringVar(master=master, value="Thiết bị khảo sát 01")
        self.speed_text = tk.StringVar(master=master, value="10.0")
        self.altitude_text = tk.StringVar(master=master, value="60.0")
        self.wp_pos_text = tk.StringVar(master=master, value="1")
        self.wp_lat_text = tk.StringVar(master=master, value="21.0285")
        self.wp_lon_text = tk.StringVar(master=master, value="105.8542")
        self.status = tk.StringVar(master=master, value="Sẵn sàng điều khiển thiết bị.")
        self.telemetry_summary = tk.StringVar(master=master, value="Chưa có dữ liệu báo cáo.")
        self.history_detail = tk.StringVar(master=master)
        self.report_cursor = 0
        self.report_requests: dict[bytes, int] = {}
        self.history_rows: list[TelemetryReport] = []

        self.devices: list[str] = []
        self.waypoints: dict[str, list[Waypoint]] = {"SIM-01": []}
        self.waypoint_request: int | None = None
        self.pending_requests: dict[int, tuple[bytes, str]] = {}

        self._build_device_panel()
        self._build_waypoint_panel()
        self._build_telemetry_panel()

        self.device_trace = self.device_id.trace_add("write", self.on_device_changed)
        self.bind("<Destroy>", self._on_destroy)

    def _build_device_panel(self):
        frame = ttk.LabelFrame(self, text="Thiết bị & Điều khiển", padding=10)
        frame.grid(row=0, column=0, sticky="nsew", padx=(0, 8), pady=(0, 8))
        frame.columnconfigure(1, weight=1)

        ttk.Label(frame, text="Mã thiết bị").grid(row=0, column=0, sticky="w")
        self.device_picker = ttk.Combobox(frame, textvariable=self.device_id)
        self.device_picker.grid(row=0, column=1, sticky="ew", padx=(6, 0))

        ttk.Label(frame, text="Tên thiết bị").grid(row=1, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.device_name).grid(
            row=1, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        btn_row = ttk.Frame(frame)
        btn_row.grid(row=2, column=0, columnspan=2, sticky="ew", pady=(8, 4))
        ttk.Button(btn_row, text="Thêm", command=self.add_device).pack(side="left", padx=(0, 4))
        ttk.Button(btn_row, text="Sửa tên", command=self.update_device).pack(side="left", padx=(0, 4))
        ttk.Button(btn_row, text="Xóa", command=self.remove_device).pack(side="left", padx=(0, 4))
        ttk.Button(btn_row, text="Danh sách", command=self.fetch_devices).pack(side="left", padx=(0, 4))
        ttk.Button(btn_row, text="Chi tiết", command=self.fetch_device_info).pack(side="left")

        ttk.Label(frame, text="Tốc độ (m/s)").grid(row=3, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.speed_text).grid(
            row=3, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        ttk.Label(frame, text="Độ cao (m)").grid(row=4, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.altitude_text).grid(
            row=4, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        ctrl_row = ttk.Frame(frame)
        ctrl_row.grid(row=5, column=0, columnspan=2, sticky="ew", pady=(10, 0))
        ttk.Button(ctrl_row, text="Bật thiết bị", command=lambda: self.send_power(True)).pack(
            side="left", padx=(0, 4)
        )
        ttk.Button(ctrl_row, text="Tắt thiết bị", command=lambda: self.send_power(False)).pack(
            side="left", padx=(0, 4)
        )
        ttk.Button(ctrl_row, text="Áp dụng thông số", command=self.send_controls).pack(side="left")

    def _build_waypoint_panel(self):
        frame = ttk.LabelFrame(self, text="Lịch bay & Chặng bay", padding=10)
        frame.grid(row=0, column=1, sticky="nsew", pady=(0, 8))
        frame.columnconfigure(1, weight=1)

        ttk.Label(frame, text="Thứ tự chặng").grid(row=0, column=0, sticky="w")
        ttk.Entry(frame, textvariable=self.wp_pos_text).grid(row=0, column=1, sticky="ew", padx=(6, 0))

        ttk.Label(frame, text="Vĩ độ (Lat)").grid(row=1, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.wp_lat_text).grid(
            row=1, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        ttk.Label(frame, text="Kinh độ (Lon)").grid(row=2, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.wp_lon_text).grid(
            row=2, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        wp_row = ttk.Frame(frame)
        wp_row.grid(row=3, column=0, columnspan=2, sticky="ew", pady=(10, 0))
        ttk.Button(wp_row, text="Thêm/Sửa chặng", command=self.save_waypoint).pack(
            side="left", padx=(0, 4)
        )
        ttk.Button(wp_row, text="Xóa chặng", command=self.delete_waypoint).pack(
            side="left", padx=(0, 4)
        )
        ttk.Button(wp_row, text="Tải lịch bay", command=self.fetch_waypoints).pack(side="left")

        columns = ("position", "latitude", "longitude")
        self.waypoint_table = ttk.Treeview(frame, columns=columns, show="headings", height=4)
        for column, heading, width in zip(columns, ("Thứ tự", "Vĩ độ", "Kinh độ"), (65, 90, 90)):
            self.waypoint_table.heading(column, text=heading)
            self.waypoint_table.column(column, width=width, anchor="e", stretch=column != "position")
        self.waypoint_table.grid(row=4, column=0, columnspan=2, sticky="nsew", pady=(8, 0))
        scrollbar = ttk.Scrollbar(frame, orient="vertical", command=self.waypoint_table.yview)
        scrollbar.grid(row=4, column=2, sticky="ns", pady=(8, 0))
        self.waypoint_table.configure(yscrollcommand=scrollbar.set)
        frame.rowconfigure(4, weight=1)

    def show_waypoints(self, waypoints):
        for row in self.waypoint_table.get_children():
            self.waypoint_table.delete(row)
        for waypoint in waypoints:
            self.waypoint_table.insert("", "end", values=(
                waypoint.position, f"{waypoint.latitude:.5f}", f"{waypoint.longitude:.5f}",
            ))

    def on_device_changed(self, *_):
        self.waypoint_request = None
        self.show_waypoints([])
        self.clear_reports()

    def _build_telemetry_panel(self):
        frame = ttk.LabelFrame(self, text="Báo cáo môi trường & Trạng thái", padding=10)
        frame.grid(row=1, column=0, columnspan=2, sticky="ew")
        frame.columnconfigure(0, weight=1)
        controls = ttk.Frame(frame)
        controls.grid(row=0, column=0, sticky="w")
        ttk.Button(controls, text="Báo cáo mới nhất",
                   command=lambda: self.fetch_reports(OP_REPORT_LATEST)).pack(side="left")
        ttk.Button(controls, text="Lịch sử",
                   command=lambda: self.fetch_reports(OP_REPORT_HISTORY)).pack(side="left", padx=6)
        self.older_reports = ttk.Button(
            controls, text="Trang cũ hơn", state="disabled",
            command=lambda: self.fetch_reports(OP_REPORT_HISTORY, self.report_cursor),
        )
        self.older_reports.pack(side="left")
        ttk.Label(frame, textvariable=self.telemetry_summary, wraplength=540).grid(row=1, column=0, sticky="w")
        columns = ("time", "temperature", "humidity", "aqi", "state")
        self.report_table = ttk.Treeview(frame, columns=columns, show="headings", height=4)
        for column, label, width in zip(
            columns, ("Thời điểm (UTC)", "Nhiệt độ", "Độ ẩm", "AQI", "Trạng thái"),
            (165, 80, 80, 55, 100),
        ):
            self.report_table.heading(column, text=label)
            self.report_table.column(column, width=width)
        self.report_table.grid(row=2, column=0, sticky="ew", pady=(6, 0))
        scrollbar = ttk.Scrollbar(frame, orient="vertical", command=self.report_table.yview)
        scrollbar.grid(row=2, column=1, sticky="ns", pady=(6, 0))
        self.report_table.configure(yscrollcommand=scrollbar.set)
        self.report_table.bind("<<TreeviewSelect>>", self.show_history_detail)
        ttk.Label(frame, textvariable=self.history_detail, wraplength=540).grid(row=3, column=0, sticky="w")
        ttk.Label(frame, textvariable=self.status, foreground="#1d4ed8", wraplength=540).grid(
            row=4, column=0, sticky="w", pady=(6, 0))

    def clear_reports(self, *_):
        self.report_requests.clear()
        self.report_cursor = 0
        self.older_reports.state(["disabled"])
        self.telemetry_summary.set("Chưa có dữ liệu báo cáo.")
        self.show_history([])

    def fetch_reports(self, opcode, cursor=0):
        dev_id = self.device_id.get().strip()
        try:
            body = (encode_device_id(dev_id) if opcode == OP_REPORT_LATEST
                    else encode_report_history(dev_id, cursor))
        except ValueError as exc:
            self.status.set(str(exc))
            return
        self.report_requests[opcode] = self._send(opcode, body, dev_id)
        self.status.set(f"Đang tải báo cáo của {dev_id}…")

    @staticmethod
    def report_time(report):
        try:
            return datetime.fromtimestamp(report.measured_at, timezone.utc).strftime("%Y-%m-%d %H:%M:%S")
        except (OverflowError, OSError, ValueError):
            return str(report.measured_at)

    def show_history(self, reports):
        self.history_rows = reports
        for row in self.report_table.get_children():
            self.report_table.delete(row)
        for index, report in enumerate(reports):
            self.report_table.insert("", "end", iid=str(index), values=(
                self.report_time(report), f"{report.temperature_c:.1f} °C",
                f"{report.humidity_pct:.0f}%", report.air_quality_index, report.operating_state,
            ))
        self.history_detail.set("")
        if reports:
            self.report_table.selection_set("0")
            self.show_history_detail()

    def show_history_detail(self, _event=None):
        selection = self.report_table.selection()
        self.history_detail.set(self.format_report(self.history_rows[int(selection[0])]) if selection else "")

    def handle_report_rows(self, opcode, dev_id, body):
        cursor, reports = decode_report_rows(body)
        if any(report.device_id != dev_id for report in reports):
            raise ValueError("Báo cáo không khớp với thiết bị được chọn.")
        if opcode == OP_REPORT_LATEST:
            if reports:
                self.update_telemetry(reports[0])
            else:
                self.telemetry_summary.set("Thiết bị chưa có báo cáo.")
        else:
            self.show_history(reports)
            self.report_cursor = cursor
            self.older_reports.state(["!disabled" if cursor else "disabled"])
        self.status.set(f"Đã tải {len(reports)} báo cáo." if reports else "Thiết bị chưa có báo cáo.")

    def _send(self, opcode: bytes, body: bytes, dev_id: str) -> int:
        req_id = self.client.request(opcode, body)
        self.pending_requests[req_id] = (opcode, dev_id)
        return req_id

    def add_device(self):
        dev_id = self.device_id.get().strip()
        name = self.device_name.get().strip() or dev_id
        if not dev_id:
            self.status.set("Vui lòng nhập mã thiết bị.")
            return False
        try:
            body = encode_device_fields(dev_id, name)
        except ValueError as exc:
            self.status.set(str(exc))
            return False
        req_id = self._send(OP_DEV_ADD, body, dev_id)
        self.status.set(f"Đã gửi yêu cầu thêm thiết bị {dev_id} (#{req_id}).")
        return True

    def update_device(self):
        dev_id = self.device_id.get().strip()
        name = self.device_name.get().strip()
        try:
            body = encode_device_fields(dev_id, name)
        except ValueError as exc:
            self.status.set(str(exc))
            return None
        req_id = self._send(OP_DEV_UPDATE, body, dev_id)
        self.status.set(f"Đã gửi yêu cầu cập nhật thiết bị {dev_id} (#{req_id}).")
        return req_id

    def remove_device(self):
        dev_id = self.device_id.get().strip()
        try:
            body = encode_device_id(dev_id)
        except ValueError as exc:
            self.status.set(str(exc))
            return False
        req_id = self._send(OP_DEV_DELETE, body, dev_id)
        self.status.set(f"Đã gửi yêu cầu xóa thiết bị {dev_id} (#{req_id}).")
        return True

    def fetch_devices(self):
        req_id = self._send(OP_DEV_LIST, b"", "")
        self.status.set(f"Đang tải danh sách thiết bị (#{req_id})…")
        return req_id

    def fetch_device_info(self):
        dev_id = self.device_id.get().strip()
        try:
            body = encode_device_id(dev_id)
        except ValueError as exc:
            self.status.set(str(exc))
            return None
        req_id = self._send(OP_DEV_GET, body, dev_id)
        self.status.set(f"Đang lấy thông tin thiết bị {dev_id} (#{req_id})…")
        return req_id

    def send_power(self, power_on: bool):
        dev_id = self.device_id.get().strip()
        try:
            body = encode_power_command(dev_id, power_on)
        except ValueError as exc:
            self.status.set(str(exc))
            return None
        req_id = self._send(OP_DEV_POWER, body, dev_id)
        action = "BẬT" if power_on else "TẮT"
        self.status.set(f"Đã gửi lệnh {action} tới {dev_id} (yêu cầu #{req_id}).")
        return req_id

    def send_controls(self):
        dev_id = self.device_id.get().strip()
        try:
            speed = float(self.speed_text.get().strip())
            altitude = float(self.altitude_text.get().strip())
            body = encode_control_command(dev_id, speed, altitude)
        except ValueError as exc:
            self.status.set(f"Thông số điều khiển không hợp lệ: {exc}")
            return None
        req_id = self._send(OP_DEV_CONTROL, body, dev_id)
        self.status.set(
            f"Đã gửi thiết lập {speed:.1f} m/s, {altitude:.1f} m tới {dev_id} (yêu cầu #{req_id})."
        )
        return req_id

    def save_waypoint(self):
        dev_id = self.device_id.get().strip()
        try:
            wp = Waypoint(
                device_id=dev_id,
                position=int(self.wp_pos_text.get().strip()),
                latitude=float(self.wp_lat_text.get().strip()),
                longitude=float(self.wp_lon_text.get().strip()),
            )
            body = encode_waypoint(wp)
        except ValueError as exc:
            self.status.set(f"Chặng bay không hợp lệ: {exc}")
            return None
        route = self.waypoints.setdefault(dev_id, [])
        exists = any(item.position == wp.position for item in route)
        route = [item for item in route if item.position != wp.position]
        route.append(wp)
        route.sort(key=lambda item: item.position)
        self.waypoints[dev_id] = route
        opcode = OP_WP_UPDATE if exists else OP_WP_ADD
        req_id = self._send(opcode, body, dev_id)
        self.status.set(f"Đã lưu chặng #{wp.position} cho {dev_id} (yêu cầu #{req_id}).")
        return req_id

    def delete_waypoint(self):
        dev_id = self.device_id.get().strip()
        try:
            pos = int(self.wp_pos_text.get().strip())
            body = encode_waypoint(Waypoint(dev_id, pos, 0.0, 0.0))
        except ValueError as exc:
            self.status.set(f"Không thể xóa chặng: {exc}")
            return None
        route = self.waypoints.get(dev_id, [])
        self.waypoints[dev_id] = [item for item in route if item.position != pos]
        req_id = self._send(OP_WP_DELETE, body, dev_id)
        self.status.set(f"Đã gửi yêu cầu xóa chặng #{pos} của {dev_id} (yêu cầu #{req_id}).")
        return req_id

    def fetch_waypoints(self):
        dev_id = self.device_id.get().strip()
        try:
            body = encode_device_id(dev_id)
        except ValueError as exc:
            self.status.set(str(exc))
            return None
        req_id = self._send(OP_WP_LIST, body, dev_id)
        self.waypoint_request = req_id
        self.status.set(f"Đang tải lịch bay của {dev_id} (#{req_id})…")
        return req_id

    def handle_result(self, result):
        """Process a Result from TcpClient for dashboard requests or telemetry frames."""
        if result.error:
            pending = self.pending_requests.pop(result.request_id, None)
            if pending and pending[0] == OP_WP_LIST and result.request_id != self.waypoint_request:
                return True
            self.status.set(result.error)
            return True
        if len(result.payload) < 4:
            return False
        opcode = result.payload[:4]
        body = result.payload[4:]
        if opcode == OP_TELEMETRY:
            try:
                self.update_telemetry(decode_telemetry(body))
            except ValueError as exc:
                self.status.set(f"Báo cáo không hợp lệ: {exc}")
            return True
        if opcode not in (OP_RESPONSE, OP_REPORT_ROWS) or result.request_id not in self.pending_requests:
            return False

        req_op, dev_id = self.pending_requests.pop(result.request_id)
        if req_op == OP_WP_LIST and result.request_id != self.waypoint_request:
            return True
        if req_op in (OP_REPORT_LATEST, OP_REPORT_HISTORY):
            if self.report_requests.get(req_op) != result.request_id:
                return True
            if opcode == OP_REPORT_ROWS:
                try:
                    self.handle_report_rows(req_op, dev_id, body)
                except ValueError as exc:
                    self.status.set(str(exc))
                return True
        if opcode != OP_RESPONSE:
            return False
        try:
            resp = decode_response_body(body)
        except ValueError as exc:
            self.status.set(f"Phản hồi không hợp lệ: {exc}")
            return True

        if resp.status != ProtoStatus.OK:
            msg = STATUS_MESSAGES.get(resp.status, "Lỗi không xác định")
            self.status.set(f"{msg}." if not resp.detail else f"{msg}: {resp.detail}")
            return True

        if req_op == OP_DEV_LIST:
            parsed = parse_device_list(resp.detail)
            self.devices = [item[0] for item in parsed]
            self.device_picker.configure(values=self.devices)
            self.status.set(f"Đã tải {len(parsed)} thiết bị.")
        elif req_op in (OP_DEV_ADD, OP_DEV_UPDATE, OP_DEV_DELETE):
            if req_op == OP_DEV_DELETE:
                self.waypoints.pop(dev_id, None)
                if dev_id == self.device_id.get().strip():
                    self.on_device_changed()
            self.fetch_devices()
        elif req_op == OP_WP_LIST:
            try:
                wps = parse_waypoint_list(dev_id, resp.detail)
            except ValueError as exc:
                self.status.set(f"Lịch bay không hợp lệ: {exc}")
                return True
            self.waypoints[dev_id] = wps
            self.show_waypoints(wps)
            self.status.set(f"Đã tải {len(wps)} chặng bay của {dev_id}."
                            if wps else f"Thiết bị {dev_id} chưa có chặng bay.")
        elif req_op in (OP_WP_ADD, OP_WP_UPDATE, OP_WP_DELETE) and dev_id == self.device_id.get().strip():
            self.fetch_waypoints()
        elif req_op == OP_DEV_GET and resp.detail:
            self.status.set(f"Thông tin thiết bị: {resp.detail}")
        else:
            self.status.set(f"Thành công{': ' + resp.detail if resp.detail else '.'}")
        return True

    def update_telemetry(self, report: TelemetryReport):
        self.telemetry_summary.set(self.format_report(report))

    def format_report(self, report: TelemetryReport):
        return (
            f"{self.report_time(report)} UTC · "
            f"[{report.device_id} · {report.operating_state}] "
            f"GPS ({report.latitude:.4f}, {report.longitude:.4f}) | "
            f"Cao {report.altitude_m:.1f}m · Tốc độ {report.speed_m_s:.1f}m/s | "
            f"Nhiệt độ {report.temperature_c:.1f}°C · Độ ẩm {report.humidity_pct:.0f}% · "
            f"AQI {report.air_quality_index} | "
            f"Pin {report.battery_pct:.1f}% (còn {report.remaining_range_m:.0f}m)"
        )

    def _on_destroy(self, event):
        if event.widget is self:
            self.device_id.trace_remove("write", self.device_trace)
            if self._owns_client:
                self.client.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9000)
    args = parser.parse_args()
    root = tk.Tk()
    root.title("Flying Survey - Bảng điều khiển thiết bị")
    root.minsize(640, 380)
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    DashboardWindow(root, host=args.host, port=args.port)
    root.mainloop()


if __name__ == "__main__":
    main()
