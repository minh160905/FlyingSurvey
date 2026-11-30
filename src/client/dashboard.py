"""Bảng điều khiển thiết bị bay, lịch bay và báo cáo môi trường cho Flying Survey."""

import argparse
import tkinter as tk
from tkinter import ttk

if __package__:
    from .protocol import (
        OP_DEV_CONTROL,
        OP_DEV_POWER,
        OP_WP_ADD,
        OP_WP_DELETE,
        TelemetryReport,
        Waypoint,
        encode_control_command,
        encode_power_command,
        encode_waypoint,
    )
    from .transport import TcpClient
else:
    from protocol import (
        OP_DEV_CONTROL,
        OP_DEV_POWER,
        OP_WP_ADD,
        OP_WP_DELETE,
        TelemetryReport,
        Waypoint,
        encode_control_command,
        encode_power_command,
        encode_waypoint,
    )
    from transport import TcpClient


class DashboardWindow(ttk.Frame):
    def __init__(self, master, client=None, host="127.0.0.1", port=9000, *, timeout=3.0):
        super().__init__(master, padding=16)
        self.grid(sticky="nsew")
        self.columnconfigure(0, weight=1)
        self.columnconfigure(1, weight=1)

        self._owns_client = client is None
        self.client = client if client is not None else TcpClient(host, port, timeout)

        self.device_id = tk.StringVar(master=master, value="SIM-01")
        self.speed_text = tk.StringVar(master=master, value="10.0")
        self.altitude_text = tk.StringVar(master=master, value="60.0")
        self.wp_pos_text = tk.StringVar(master=master, value="1")
        self.wp_lat_text = tk.StringVar(master=master, value="21.0285")
        self.wp_lon_text = tk.StringVar(master=master, value="105.8542")
        self.status = tk.StringVar(master=master, value="Sẵn sàng điều khiển thiết bị.")
        self.telemetry_summary = tk.StringVar(master=master, value="Chưa có dữ liệu báo cáo.")

        self.devices: list[str] = ["SIM-01"]
        self.waypoints: dict[str, list[Waypoint]] = {"SIM-01": []}

        self._build_device_panel()
        self._build_waypoint_panel()
        self._build_telemetry_panel()

        if self._owns_client:
            self.bind("<Destroy>", self._on_destroy)

    def _build_device_panel(self):
        frame = ttk.LabelFrame(self, text="Thiết bị & Điều khiển", padding=10)
        frame.grid(row=0, column=0, sticky="nsew", padx=(0, 8), pady=(0, 8))
        frame.columnconfigure(1, weight=1)

        ttk.Label(frame, text="Mã thiết bị").grid(row=0, column=0, sticky="w")
        ttk.Entry(frame, textvariable=self.device_id).grid(row=0, column=1, sticky="ew", padx=(6, 0))

        btn_row = ttk.Frame(frame)
        btn_row.grid(row=1, column=0, columnspan=2, sticky="ew", pady=(8, 8))
        ttk.Button(btn_row, text="Thêm thiết bị", command=self.add_device).pack(side="left", padx=(0, 4))
        ttk.Button(btn_row, text="Xóa thiết bị", command=self.remove_device).pack(side="left")

        ttk.Label(frame, text="Tốc độ (m/s)").grid(row=2, column=0, sticky="w")
        ttk.Entry(frame, textvariable=self.speed_text).grid(row=2, column=1, sticky="ew", padx=(6, 0))

        ttk.Label(frame, text="Độ cao (m)").grid(row=3, column=0, sticky="w", pady=(6, 0))
        ttk.Entry(frame, textvariable=self.altitude_text).grid(
            row=3, column=1, sticky="ew", padx=(6, 0), pady=(6, 0)
        )

        ctrl_row = ttk.Frame(frame)
        ctrl_row.grid(row=4, column=0, columnspan=2, sticky="ew", pady=(10, 0))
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
        ttk.Button(wp_row, text="Xóa chặng", command=self.delete_waypoint).pack(side="left")

    def _build_telemetry_panel(self):
        frame = ttk.LabelFrame(self, text="Báo cáo môi trường & Trạng thái", padding=10)
        frame.grid(row=1, column=0, columnspan=2, sticky="ew")
        ttk.Label(frame, textvariable=self.telemetry_summary, wraplength=540).grid(sticky="w")
        ttk.Label(frame, textvariable=self.status, foreground="#1d4ed8", wraplength=540).grid(
            sticky="w", pady=(6, 0)
        )

    def add_device(self):
        dev_id = self.device_id.get().strip()
        if not dev_id:
            self.status.set("Vui lòng nhập mã thiết bị.")
            return False
        if dev_id in self.devices:
            self.status.set(f"Thiết bị {dev_id} đã tồn tại.")
            return False
        self.devices.append(dev_id)
        self.waypoints.setdefault(dev_id, [])
        self.status.set(f"Đã thêm thiết bị {dev_id}.")
        return True

    def remove_device(self):
        dev_id = self.device_id.get().strip()
        if dev_id not in self.devices:
            self.status.set(f"Không tìm thấy thiết bị {dev_id}.")
            return False
        self.devices.remove(dev_id)
        self.waypoints.pop(dev_id, None)
        self.status.set(f"Đã xóa thiết bị {dev_id}.")
        return True

    def send_power(self, power_on: bool):
        dev_id = self.device_id.get().strip()
        try:
            body = encode_power_command(dev_id, power_on)
        except ValueError as exc:
            self.status.set(str(exc))
            return None
        req_id = self.client.request(OP_DEV_POWER, body)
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
        req_id = self.client.request(OP_DEV_CONTROL, body)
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
        route = [item for item in route if item.position != wp.position]
        route.append(wp)
        route.sort(key=lambda item: item.position)
        self.waypoints[dev_id] = route
        req_id = self.client.request(OP_WP_ADD, body)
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
        req_id = self.client.request(OP_WP_DELETE, body)
        self.status.set(f"Đã gửi yêu cầu xóa chặng #{pos} của {dev_id} (yêu cầu #{req_id}).")
        return req_id

    def update_telemetry(self, report: TelemetryReport):
        self.telemetry_summary.set(
            f"[{report.device_id} · {report.operating_state}] "
            f"GPS ({report.latitude:.4f}, {report.longitude:.4f}) | "
            f"Cao {report.altitude_m:.1f}m · Tốc độ {report.speed_m_s:.1f}m/s | "
            f"Nhiệt độ {report.temperature_c:.1f}°C · Độ ẩm {report.humidity_pct:.0f}% · "
            f"AQI {report.air_quality_index} | "
            f"Pin {report.battery_pct:.1f}% (còn {report.remaining_range_m:.0f}m)"
        )

    def _on_destroy(self, event):
        if event.widget is self:
            self.client.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9000)
    args = parser.parse_args()
    root = tk.Tk()
    root.title("Flying Survey - Bảng điều khiển thiết bị")
    root.minsize(600, 360)
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    DashboardWindow(root, host=args.host, port=args.port)
    root.mainloop()


if __name__ == "__main__":
    main()
