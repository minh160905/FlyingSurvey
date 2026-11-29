"""Cửa sổ nhập thông tin đăng nhập cho Flying Survey."""

import argparse
from queue import Empty
import tkinter as tk
from tkinter import ttk

if __package__:
    from .transport import TcpClient
else:
    from transport import TcpClient


class LoginWindow(ttk.Frame):
    def __init__(self, master, host="127.0.0.1", port=9000, *, timeout=3.0):
        super().__init__(master, padding=24)
        self.grid(sticky="nsew")
        self.columnconfigure(0, weight=1)

        self.username = tk.StringVar(master=master)
        self.password = tk.StringVar(master=master)
        self.username_error = tk.StringVar(master=master)
        self.password_error = tk.StringVar(master=master)
        self.status = tk.StringVar(master=master)

        ttk.Label(self, text="Tên đăng nhập").grid(sticky="w")
        self.username_entry = ttk.Entry(self, textvariable=self.username)
        self.username_entry.grid(sticky="ew", pady=(4, 0))
        ttk.Label(self, textvariable=self.username_error, foreground="#b42318").grid(
            sticky="w", pady=(2, 10)
        )

        ttk.Label(self, text="Mật khẩu").grid(sticky="w")
        self.password_entry = ttk.Entry(self, textvariable=self.password, show="*")
        self.password_entry.grid(sticky="ew", pady=(4, 0))
        ttk.Label(self, textvariable=self.password_error, foreground="#b42318").grid(
            sticky="w", pady=(2, 10)
        )

        self.submit_button = ttk.Button(
            self, text="Đăng nhập", command=self.validate_fields
        )
        self.submit_button.grid(sticky="ew", pady=(0, 12))
        ttk.Label(self, textvariable=self.status, wraplength=320).grid(sticky="w")

        self.client = TcpClient(host, port, timeout)
        self.pending_ping = None
        self.network_status = tk.StringVar(master=master)
        self.ping_button = ttk.Button(self, text="Gửi PING", command=self.send_ping)
        self.ping_button.grid(sticky="ew", pady=(12, 4))
        ttk.Label(self, textvariable=self.network_status, wraplength=320).grid(sticky="w")
        self.poll_timer = self.after(50, self.read_results)
        self.bind("<Destroy>", self.close_client)

        master.bind("<Return>", self.validate_fields)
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
            if result.request_id is None:
                if self.pending_ping is None:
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
        self.poll_timer = self.after(50, self.read_results)

    def close_client(self, event):
        self.after_cancel(self.poll_timer)
        self.client.close()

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

        self.status.set("Đã nhập đủ thông tin. Chức năng xác thực với server đang chờ triển khai.")
        return True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9000)
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port phải nằm trong khoảng 1–65535")
    root = tk.Tk()
    root.title("Flying Survey - Đăng nhập")
    root.minsize(380, 320)
    root.columnconfigure(0, weight=1)
    root.rowconfigure(0, weight=1)
    LoginWindow(root, args.host, args.port)
    root.mainloop()


if __name__ == "__main__":
    main()
