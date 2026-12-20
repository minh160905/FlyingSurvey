"""Đăng ký, đăng nhập và quản lý phiên của Flying Survey."""

import argparse
from queue import Empty
import tkinter as tk
from tkinter import simpledialog, ttk

if __package__:
    from .dashboard import DashboardWindow
    from .protocol import (
        OP_LOGIN, OP_LOGOUT, OP_PASSWD, OP_REGISTER, OP_RESPONSE,
        ProtoStatus, decode_response_body, encode_account_fields,
    )
    from .transport import TcpClient
else:
    from dashboard import DashboardWindow
    from protocol import (
        OP_LOGIN, OP_LOGOUT, OP_PASSWD, OP_REGISTER, OP_RESPONSE,
        ProtoStatus, decode_response_body, encode_account_fields,
    )
    from transport import TcpClient


ACCOUNT_ERRORS = {
    ProtoStatus.INVALID: "Tên đăng nhập cần 3–32 ký tự chữ, số hoặc dấu gạch dưới. "
                         "Mật khẩu cần 8–128 byte.",
    ProtoStatus.CONFLICT: "Tên đăng nhập đã tồn tại.",
    ProtoStatus.FORBIDDEN: "Mật khẩu hiện tại không đúng.",
    ProtoStatus.INTERNAL: "Máy chủ không thể xử lý yêu cầu tài khoản.",
}


class LoginWindow(ttk.Frame):
    def __init__(self, master, host="127.0.0.1", port=9000, *, timeout=3.0):
        super().__init__(master, padding=24)
        self.grid(sticky="nsew")
        self.columnconfigure(0, weight=1)
        self.rowconfigure(0, weight=1)

        self.username = tk.StringVar(master=master)
        self.password = tk.StringVar(master=master)
        self.username_error = tk.StringVar(master=master)
        self.password_error = tk.StringVar(master=master)
        self.status = tk.StringVar(master=master)
        self.form = ttk.Frame(self)
        self.form.grid(row=0, column=0, sticky="nsew")
        self.form.columnconfigure(0, weight=1)

        ttk.Label(self.form, text="Tên đăng nhập").grid(sticky="w")
        self.username_entry = ttk.Entry(self.form, textvariable=self.username)
        self.username_entry.grid(sticky="ew", pady=(4, 0))
        ttk.Label(self.form, textvariable=self.username_error, foreground="#b42318").grid(
            sticky="w", pady=(2, 10)
        )

        ttk.Label(self.form, text="Mật khẩu").grid(sticky="w")
        self.password_entry = ttk.Entry(self.form, textvariable=self.password, show="*")
        self.password_entry.grid(sticky="ew", pady=(4, 0))
        ttk.Label(self.form, textvariable=self.password_error, foreground="#b42318").grid(
            sticky="w", pady=(2, 10)
        )

        self.submit_button = ttk.Button(
            self.form, text="Đăng nhập", command=self.submit_login
        )
        self.submit_button.grid(sticky="ew")
        self.register_button = ttk.Button(self.form, text="Đăng ký", command=self.submit_registration)
        self.register_button.grid(sticky="ew", pady=(4, 12))
        ttk.Label(self.form, textvariable=self.status, wraplength=360).grid(sticky="w")

        self.connection = (host, port, timeout)
        self.client = TcpClient(host, port, timeout)
        self.pending_account = None
        self.session_panel = None
        self.dashboard = None
        self.session_buttons = ()
        self.pending_ping = None
        self.network_status = tk.StringVar(master=master)
        self.ping_button = ttk.Button(self.form, text="Gửi PING", command=self.send_ping)
        self.ping_button.grid(sticky="ew", pady=(12, 4))
        ttk.Label(self.form, textvariable=self.network_status, wraplength=360).grid(sticky="w")
        self.poll_timer = self.after(50, self.read_results)
        self.bind("<Destroy>", self.close_client)

        self.username_entry.bind("<Return>", self.submit_login)
        self.password_entry.bind("<Return>", self.submit_login)
        self.username_entry.focus_set()

    def send_ping(self):
        self.pending_ping = self.client.request(b"PING")
        self.ping_button.state(["disabled"])
        self.network_status.set(f"Đang chờ PONG cho yêu cầu {self.pending_ping}…")

    def read_results(self):
        while True:
            try:
                result = self.client.results.get_nowait()
            except Empty:
                break
            if self.pending_account and result.request_id == self.pending_account[0]:
                self.finish_account_request(result)
            elif result.request_id is None:
                if result.payload[:4] == b"TELE" and self.dashboard is not None:
                    self.dashboard.handle_result(result)
                elif self.pending_ping is None:
                    self.network_status.set(result.error)
            elif result.request_id == self.pending_ping:
                if result.error:
                    self.network_status.set(result.error)
                elif result.payload == b"PONG":
                    self.network_status.set(f"Đã nhận PONG cho yêu cầu {result.request_id}.")
                else:
                    self.network_status.set("Server trả về phản hồi khác PONG.")
                self.pending_ping = None
                self.ping_button.state(["!disabled"])
            elif self.dashboard is not None and not result.disconnected:
                self.show_dashboard_result(result)
            if result.disconnected and self.session_panel is not None:
                self.show_login()
                self.status.set("Mất kết nối. Vui lòng đăng nhập lại.")
        self.poll_timer = self.after(50, self.read_results)

    def close_client(self, event):
        self.after_cancel(self.poll_timer)
        self.client.close()

    def submit_login(self, event=None):
        self.submit_credentials(OP_LOGIN)

    def submit_registration(self):
        self.submit_credentials(OP_REGISTER)

    def submit_credentials(self, opcode):
        if self.pending_account or not self.validate_fields():
            return
        username = self.username.get().strip()
        self.send_account_fields(opcode, username, self.password.get(), username)

    def send_account_fields(self, opcode, first, second, username=""):
        try:
            body = encode_account_fields(first, second)
            self.send_account_request(opcode, body, username)
        except ValueError as exc:
            self.status.set(str(exc))

    def send_account_request(self, opcode, body=b"", username=""):
        if self.pending_account:
            return
        request_id = self.client.request(opcode, body)
        self.pending_account = (request_id, opcode, username)
        self.set_account_busy(True)
        self.status.set("Đang chờ máy chủ phản hồi…")

    def set_account_busy(self, busy):
        state = "disabled" if busy else "!disabled"
        for button in (self.submit_button, self.register_button, *self.session_buttons):
            button.state([state])

    @staticmethod
    def account_response(payload):
        if payload[:4] != OP_RESPONSE:
            raise ValueError("Phản hồi tài khoản không hợp lệ.")
        return decode_response_body(payload[4:])

    def finish_account_request(self, result):
        _, opcode, username = self.pending_account
        self.pending_account = None
        self.set_account_busy(False)

        try:
            response = None if result.error else self.account_response(result.payload)
        except ValueError:
            response = None
        if response is None:
            if opcode in (OP_LOGIN, OP_LOGOUT) and not result.disconnected:
                # The server may have accepted a request whose reply never arrived.
                self.client.close()
                self.client = TcpClient(*self.connection)
                self.pending_ping = None
                self.ping_button.state(["!disabled"])
                self.network_status.set("")
            if opcode == OP_LOGOUT:
                self.show_login()
            self.status.set(result.error or "Phản hồi tài khoản không hợp lệ.")
            return

        if response.status == ProtoStatus.UNAUTHORIZED:
            if opcode in (OP_LOGOUT, OP_PASSWD):
                self.show_login()
                self.status.set("Phiên đã kết thúc. Vui lòng đăng nhập lại.")
            else:
                self.status.set("Tên đăng nhập hoặc mật khẩu không đúng.")
            return
        if response.status != ProtoStatus.OK:
            self.status.set(ACCOUNT_ERRORS.get(response.status, "Yêu cầu tài khoản thất bại."))
            return

        if opcode == OP_LOGIN:
            self.password.set("")
            self.show_dashboard(username)
            self.status.set("Đăng nhập thành công.")
        elif opcode == OP_REGISTER:
            self.password.set("")
            self.password_entry.focus_set()
            self.status.set("Đăng ký thành công. Vui lòng đăng nhập.")
        elif opcode == OP_LOGOUT:
            self.show_login()
            self.status.set("Đã đăng xuất.")
        elif opcode == OP_PASSWD:
            self.status.set("Đã đổi mật khẩu.")

    def show_dashboard(self, username):
        self.form.grid_remove()
        self.session_panel = ttk.Frame(self)
        self.session_panel.grid(row=0, column=0, sticky="nsew")
        self.session_panel.columnconfigure(0, weight=1)
        bar = ttk.Frame(self.session_panel)
        bar.grid(row=0, column=0, sticky="ew")
        ttk.Label(bar, text=f"Tài khoản: {username}").pack(side="left")
        password_button = ttk.Button(bar, text="Đổi mật khẩu", command=self.change_password)
        password_button.pack(side="right")
        logout_button = ttk.Button(bar, text="Đăng xuất", command=self.logout)
        logout_button.pack(side="right", padx=(0, 8))
        self.session_buttons = (password_button, logout_button)
        ttk.Label(self.session_panel, textvariable=self.status).grid(row=1, column=0, sticky="w")
        self.dashboard = DashboardWindow(self.session_panel, client=self.client)
        self.dashboard.grid(row=2, column=0, sticky="nsew")

    def show_login(self):
        if self.session_panel is not None:
            self.session_panel.destroy()
            self.session_panel = self.dashboard = None
            self.session_buttons = ()
        self.password.set("")
        self.form.grid()
        self.password_entry.focus_set()

    def show_dashboard_result(self, result):
        try:
            response = None if result.error else self.account_response(result.payload)
        except ValueError:
            response = None
        if response is not None and response.status == ProtoStatus.UNAUTHORIZED:
            self.show_login()
            self.status.set("Phiên đã kết thúc. Vui lòng đăng nhập lại.")
        elif not self.dashboard.handle_result(result):
            self.dashboard.status.set("Phản hồi không hợp lệ.")

    def logout(self):
        self.send_account_request(OP_LOGOUT)

    def change_password(self):
        passwords = []
        for prompt in ("Mật khẩu hiện tại", "Mật khẩu mới", "Nhập lại mật khẩu mới"):
            value = simpledialog.askstring("Đổi mật khẩu", prompt, parent=self, show="*")
            if value is None:
                return
            passwords.append(value)
        if self.session_panel is None:
            return
        current, new, confirmation = passwords
        if new != confirmation:
            self.status.set("Mật khẩu mới và ô xác nhận không khớp.")
            return
        self.send_account_fields(OP_PASSWD, current, new)

    def validate_fields(self, event=None):
        username_missing = not self.username.get().strip()
        password_missing = not self.password.get().strip()
        self.username_error.set("Vui lòng nhập tên đăng nhập." if username_missing else "")
        self.password_error.set("Vui lòng nhập mật khẩu." if password_missing else "")
        self.status.set("")

        if username_missing:
            self.username_entry.focus_set()
            return False
        if password_missing:
            self.password_entry.focus_set()
            return False

        return True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9000)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port phải nằm trong khoảng 1–65535")
    root = tk.Tk()
    root.title("Flying Survey")
    root.minsize(380, 320)
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    LoginWindow(root, args.host, args.port)
    root.mainloop()


if __name__ == "__main__":
    main()
