import asyncio
import json
import os
import platform
import queue
import re
import threading
import tkinter as tk
from tkinter import ttk
from urllib import request

from bleak import BleakClient, BleakScanner


TARGET_NAME = "MAI"
TARGET_ADDRESS = os.environ.get("MAI_BLE_ADDRESS", "00:A0:50:11:44:55")
TELEMETRY_URL = os.environ.get("MAI_TELEMETRY_URL", "http://localhost:8765/state")

CONTROL_CHAR_UUID = "D2AD3650-13A7-4161-A15A-3397FA5DB18E"
HAT_CHAR_UUID = "A931A53F-2C6E-49DE-9093-2DF3AB535A94"
ROTARY_ENCODER_CHAR_UUID = "089FB2FA-E16E-4618-A2AC-64934945AA7A"
IMU_CHAR_UUID = "AA190215-450E-415E-99DC-E519ECDE3DD1"

BG = "#eef2f7"
PANEL = "#ffffff"
PANEL_DARK = "#121826"
TEXT = "#162033"
MUTED = "#697386"
BLUE = "#2563eb"
GREEN = "#16a34a"
YELLOW = "#f59e0b"
RED = "#dc2626"
CYAN = "#0891b2"

sensor_queue = queue.Queue()
_ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def maximize_window(root):
    if platform.system() == "Windows":
        root.state("zoomed")
        return

    for action in (
        lambda: root.attributes("-zoomed", True),
        lambda: root.state("zoomed"),
    ):
        try:
            action()
            return
        except tk.TclError:
            pass

    root.geometry(f"{root.winfo_screenwidth()}x{root.winfo_screenheight()}+0+0")


class BLEManager:
    def __init__(self):
        self.device_address = None
        self.client = None
        self.on_connect_callback = None
        self.status_text = "Disconnected"
        self.is_connecting = False
        self.notifications_started = False

        self.loop = asyncio.new_event_loop()
        self.loop_ready = threading.Event()
        threading.Thread(target=self._run_loop, daemon=True).start()
        self.loop_ready.wait()

    def _run_loop(self):
        asyncio.set_event_loop(self.loop)
        self.loop_ready.set()
        self.loop.run_forever()

    def run(self, coro):
        return asyncio.run_coroutine_threadsafe(coro, self.loop)

    async def connect(self):
        if self.client and self.client.is_connected:
            self.status_text = "Connected"
            return

        if self.is_connecting:
            return

        self.is_connecting = True
        self.notifications_started = False
        self.status_text = "Scanning..."
        print("Scanning for BLE devices...")

        try:
            device = await BleakScanner.find_device_by_name(TARGET_NAME, timeout=10.0)
            if device is None:
                print(f"{TARGET_NAME} not found in scan")
                if not TARGET_ADDRESS:
                    self.status_text = f"{TARGET_NAME} not found"
                    return

                self.status_text = "Trying known address..."
                print(f"Trying known address {TARGET_ADDRESS}...")
                device = TARGET_ADDRESS

            if hasattr(device, "address"):
                self.device_address = device.address
                print(f"Found {TARGET_NAME} at {device.address}, connecting...")
            else:
                self.device_address = device
                print(f"Connecting to {TARGET_NAME} at {device}...")

            self.status_text = "Connecting..."
            self.client = BleakClient(device, disconnected_callback=self._on_disconnect)
            await self.client.connect()
            self.status_text = "Connected"
            print("Connected to MAI")

            if self.on_connect_callback:
                await self.on_connect_callback()
        except Exception as exc:
            self.status_text = "Connection failed"
            print(f"BLE connection failed: {exc}")
        finally:
            self.is_connecting = False

    def _on_disconnect(self, _client):
        self.status_text = "Disconnected"
        self.notifications_started = False
        print("Disconnected from MAI")

    async def send_control(self, action, value=0):
        if not (self.client and self.client.is_connected):
            print("Not connected")
            return

        if action == "blink":
            payload = bytes([max(0, min(255, int(value)))])
        elif action == "beep":
            payload = bytes([2])
        else:
            print(f"Unsupported control action: {action}")
            return

        await self.client.write_gatt_char(CONTROL_CHAR_UUID, payload)
        print(f"Sent {action}: {list(payload)}")

    async def subscribe(self, name, uuid, callback):
        if not (self.client and self.client.is_connected):
            return False

        try:
            await self.client.start_notify(uuid, callback)
            print(f"{name} notifications enabled")
            return True
        except Exception as exc:
            print(f"{name} notifications unavailable: {exc}")
            return False


ble = BLEManager()


def parse_fields(text):
    result = {}
    for token in text.split():
        if token.startswith("[") and token.endswith("]"):
            continue
        if "=" in token:
            key, value = token.split("=", 1)
            result[key] = value
    return result


class TelemetryHttpManager:
    def __init__(self):
        self.url = TELEMETRY_URL
        self.poll_ms = 250
        self.status_text = "Telemetry idle"
        self.is_running = False
        self.thread = None
        self.stop_event = threading.Event()

    def start(self, url=None, poll_ms=None):
        if self.is_running:
            return

        self.url = url or self.url
        self.poll_ms = poll_ms or self.poll_ms
        self.stop_event.clear()
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()

    def stop(self):
        self.stop_event.set()
        self.status_text = "Stopping telemetry..."

    def _reader(self):
        self.status_text = f"Connecting to {self.url}"
        self.is_running = True
        try:
            while not self.stop_event.is_set():
                try:
                    with request.urlopen(self.url, timeout=2.0) as response:
                        payload = json.loads(response.read().decode("utf-8"))
                    sensor_queue.put(("telemetry", payload))
                    self.status_text = "Telemetry connected"
                except Exception as exc:
                    self.status_text = f"Telemetry error: {exc}"
                    sensor_queue.put(("log", self.status_text))

                self.stop_event.wait(max(0.05, self.poll_ms / 1000.0))
        except Exception as exc:
            self.status_text = f"Telemetry error: {exc}"
            sensor_queue.put(("log", self.status_text))
        finally:
            self.is_running = False
            if self.status_text.startswith("Stopping"):
                self.status_text = "Telemetry idle"


telemetry = TelemetryHttpManager()


class SensorDashboard:
    def __init__(self, root):
        self.root = root
        self.root.title("MAI Control Center")
        maximize_window(self.root)
        self.root.configure(bg=BG)

        self.hats = {
            0: ("None", "No hat detected"),
            1: ("Cowboy", "Cowboy hat"),
            2: ("Wizard", "Wizard hat"),
            3: ("Graduation", "Graduation cap"),
            4: ("Crown", "Crown"),
        }
        self.encoder_events = {
            1: "Left",
            2: "Right",
            3: "Button",
        }

        self.max_points = 120
        self.avg_temp_data = [0.0] * self.max_points
        self.ambient_temp_data = [0.0] * self.max_points

        self._configure_style()

        self._build_layout()
        self._bind_keys()
        self.update_status()
        self.process_sensor_queue()
        self.root.after(100, self.start_sensor_stream)

    def _configure_style(self):
        style = ttk.Style()
        style.theme_use("clam")
        style.configure("TFrame", background=BG)
        style.configure("Panel.TFrame", background=PANEL)
        style.configure("Dark.TFrame", background=PANEL_DARK)
        style.configure(
            "Primary.TButton",
            background=BLUE,
            foreground="#ffffff",
            borderwidth=0,
            focusthickness=0,
            font=("Segoe UI", 11, "bold"),
            padding=(14, 10),
        )
        style.map("Primary.TButton", background=[("active", "#1d4ed8")])
        style.configure(
            "Secondary.TButton",
            background="#dbeafe",
            foreground="#1e3a8a",
            borderwidth=0,
            focusthickness=0,
            font=("Segoe UI", 10, "bold"),
            padding=(12, 9),
        )
        style.map("Secondary.TButton", background=[("active", "#bfdbfe")])

    def _build_layout(self):
        self.root.grid_columnconfigure(0, weight=0)
        self.root.grid_columnconfigure(1, weight=1)
        self.root.grid_rowconfigure(0, weight=1)

        self.sidebar = tk.Frame(self.root, bg=PANEL_DARK, width=300)
        self.sidebar.grid(row=0, column=0, sticky="ns")
        self.sidebar.grid_propagate(False)

        self.content = tk.Frame(self.root, bg=BG)
        self.content.grid(row=0, column=1, sticky="nsew", padx=28, pady=24)
        self.content.grid_columnconfigure(0, weight=1)
        self.content.grid_rowconfigure(2, weight=1)

        self._build_sidebar()
        self._build_header()
        self._build_metric_grid()
        self._build_graph_panel()
        self._build_log_panel()

    def _build_sidebar(self):
        tk.Label(
            self.sidebar,
            text="MAI",
            bg=PANEL_DARK,
            fg="#ffffff",
            font=("Segoe UI", 32, "bold"),
        ).pack(anchor="w", padx=26, pady=(32, 2))

        tk.Label(
            self.sidebar,
            text="PSoC BLE sensor console",
            bg=PANEL_DARK,
            fg="#94a3b8",
            font=("Segoe UI", 11),
        ).pack(anchor="w", padx=28, pady=(0, 26))

        status_card = tk.Frame(self.sidebar, bg="#1f2937")
        status_card.pack(fill="x", padx=22, pady=(0, 24))

        self.status_dot = tk.Canvas(status_card, width=18, height=18, bg="#1f2937", highlightthickness=0)
        self.status_dot.grid(row=0, column=0, padx=(16, 8), pady=16)
        self.dot = self.status_dot.create_oval(4, 4, 14, 14, fill=RED, outline="")

        self.status_label = tk.Label(
            status_card,
            text="Disconnected",
            bg="#1f2937",
            fg="#f8fafc",
            font=("Segoe UI", 12, "bold"),
        )
        self.status_label.grid(row=0, column=1, sticky="w", pady=16)

        ttk.Button(
            self.sidebar,
            text="Connect BLE",
            style="Primary.TButton",
            command=self.connect_ble,
        ).pack(fill="x", padx=22, pady=(0, 18))

        controls = tk.Frame(self.sidebar, bg=PANEL_DARK)
        controls.pack(fill="x", padx=22)
        tk.Label(
            controls,
            text="Telemetry URL",
            bg=PANEL_DARK,
            fg="#cbd5e1",
            font=("Segoe UI", 10, "bold"),
        ).pack(anchor="w")

        self.telemetry_url_entry = tk.Entry(
            controls,
            font=("Consolas", 12),
            relief="flat",
            bg="#f8fafc",
            fg=TEXT,
        )
        self.telemetry_url_entry.insert(0, TELEMETRY_URL)
        self.telemetry_url_entry.pack(fill="x", pady=(6, 8), ipady=7)

        tk.Label(
            controls,
            text="Poll Period (ms)",
            bg=PANEL_DARK,
            fg="#cbd5e1",
            font=("Segoe UI", 10, "bold"),
        ).pack(anchor="w")

        self.period_entry = tk.Entry(
            controls,
            font=("Consolas", 12),
            relief="flat",
            bg="#f8fafc",
            fg=TEXT,
        )
        self.period_entry.insert(0, "250")
        self.period_entry.pack(fill="x", pady=(6, 8), ipady=7)

        ttk.Button(
            controls,
            text="Retry Telemetry",
            style="Secondary.TButton",
            command=self.start_sensor_stream,
        ).pack(fill="x", pady=4)
        ttk.Button(
            controls,
            text="Stop Telemetry",
            style="Secondary.TButton",
            command=self.stop_sensor_stream,
        ).pack(fill="x", pady=(4, 20))

        tk.Label(
            controls,
            text="Blink Count",
            bg=PANEL_DARK,
            fg="#cbd5e1",
            font=("Segoe UI", 10, "bold"),
        ).pack(anchor="w")

        self.blink_entry = tk.Entry(
            controls,
            font=("Segoe UI", 18, "bold"),
            justify="center",
            relief="flat",
            bg="#f8fafc",
            fg=TEXT,
            width=8,
        )
        self.blink_entry.insert(0, "5")
        self.blink_entry.pack(fill="x", pady=(6, 12), ipady=8)

        ttk.Button(controls, text="Blink", style="Secondary.TButton", command=self.blink).pack(fill="x", pady=4)
        ttk.Button(controls, text="Beep", style="Secondary.TButton", command=self.beep).pack(fill="x", pady=4)

        tk.Label(
            controls,
            text="Servo Angle",
            bg=PANEL_DARK,
            fg="#cbd5e1",
            font=("Segoe UI", 10, "bold"),
        ).pack(anchor="w", pady=(24, 4))

        self.servo = tk.Scale(
            controls,
            from_=0,
            to=180,
            orient="horizontal",
            bg=PANEL_DARK,
            fg="#cbd5e1",
            troughcolor="#334155",
            highlightthickness=0,
            activebackground=BLUE,
        )
        self.servo.set(90)
        self.servo.pack(fill="x")

        tk.Label(
            self.sidebar,
            text=f"BLE: {TARGET_NAME}  {TARGET_ADDRESS}\nTelemetry: {TELEMETRY_URL}",
            bg=PANEL_DARK,
            fg="#64748b",
            wraplength=240,
            justify="left",
            font=("Segoe UI", 9),
        ).pack(side="bottom", anchor="w", padx=24, pady=22)

    def _build_header(self):
        header = tk.Frame(self.content, bg=BG)
        header.grid(row=0, column=0, sticky="ew", pady=(0, 18))
        header.grid_columnconfigure(0, weight=1)

        tk.Label(
            header,
            text="Control Center",
            bg=BG,
            fg=TEXT,
            font=("Segoe UI", 28, "bold"),
        ).grid(row=0, column=0, sticky="w")

        self.connection_summary = tk.Label(
            header,
            text="Waiting for BLE and telemetry",
            bg=BG,
            fg=MUTED,
            font=("Segoe UI", 11),
        )
        self.connection_summary.grid(row=1, column=0, sticky="w", pady=(4, 0))

    def _build_metric_grid(self):
        grid = tk.Frame(self.content, bg=BG)
        grid.grid(row=1, column=0, sticky="ew", pady=(0, 18))
        for col in range(3):
            grid.grid_columnconfigure(col, weight=1, uniform="metric")

        self.imu_value = self._metric_card(grid, 0, 0, "IMU", "unknown", "Orientation from Pi telemetry", BLUE)
        self.thermal_value = self._metric_card(grid, 0, 1, "Thermal", "-- C", "Average / ambient", RED)
        self.human_value = self._metric_card(grid, 0, 2, "Human", "--", "Thermal detection flag", GREEN)
        self.encoder_value = self._metric_card(grid, 1, 0, "Encoder", "--", "Position / direction / button", YELLOW)
        self.rfid_value = self._metric_card(grid, 1, 1, "RFID", "none", "UID / card state", CYAN)
        self.stream_value = self._metric_card(grid, 1, 2, "Telemetry", "idle", "HTTP from Raspberry Pi", "#7c3aed")

    def _metric_card(self, parent, row, col, title, value, subtitle, accent):
        card = tk.Frame(parent, bg=PANEL, highlightbackground="#d9e2ef", highlightthickness=1)
        card.grid(
            row=row,
            column=col,
            sticky="nsew",
            padx=(0 if col == 0 else 10, 0),
            pady=(0 if row == 0 else 10, 0),
        )
        card.grid_columnconfigure(0, weight=1)

        tk.Frame(card, bg=accent, height=4).grid(row=0, column=0, sticky="ew")
        tk.Label(card, text=title, bg=PANEL, fg=MUTED, font=("Segoe UI", 10, "bold")).grid(
            row=1, column=0, sticky="w", padx=18, pady=(16, 3)
        )
        value_label = tk.Label(card, text=value, bg=PANEL, fg=TEXT, font=("Segoe UI", 18, "bold"))
        value_label.grid(row=2, column=0, sticky="w", padx=18)
        tk.Label(card, text=subtitle, bg=PANEL, fg="#94a3b8", font=("Segoe UI", 9)).grid(
            row=3, column=0, sticky="w", padx=18, pady=(3, 16)
        )
        return value_label

    def _build_graph_panel(self):
        panel = tk.Frame(self.content, bg=PANEL, highlightbackground="#d9e2ef", highlightthickness=1)
        panel.grid(row=2, column=0, sticky="nsew")
        panel.grid_columnconfigure(0, weight=1)
        panel.grid_rowconfigure(1, weight=1)

        tk.Label(panel, text="Thermal Trace", bg=PANEL, fg=TEXT, font=("Segoe UI", 15, "bold")).grid(
            row=0, column=0, sticky="w", padx=18, pady=(16, 8)
        )

        self.graph = tk.Canvas(panel, bg="#0f172a", highlightthickness=0, height=310)
        self.graph.grid(row=1, column=0, sticky="nsew", padx=18, pady=(0, 18))
        self.graph.bind("<Configure>", lambda _event: self.draw_graph())

    def _build_log_panel(self):
        panel = tk.Frame(self.content, bg=PANEL, highlightbackground="#d9e2ef", highlightthickness=1)
        panel.grid(row=3, column=0, sticky="ew", pady=(18, 0))
        panel.grid_columnconfigure(0, weight=1)

        tk.Label(panel, text="Event Log", bg=PANEL, fg=TEXT, font=("Segoe UI", 13, "bold")).grid(
            row=0, column=0, sticky="w", padx=18, pady=(14, 6)
        )

        self.log = tk.Text(
            panel,
            height=7,
            bg="#f8fafc",
            fg=TEXT,
            relief="flat",
            font=("Consolas", 10),
            wrap="word",
        )
        self.log.grid(row=1, column=0, sticky="ew", padx=18, pady=(0, 16))

    def _bind_keys(self):
        self.root.bind("b", lambda _event: self.blink())
        self.root.bind("<space>", lambda _event: self.beep())
        self.root.bind("c", lambda _event: self.connect_ble())

    def log_msg(self, msg):
        self.log.insert("end", msg + "\n")
        self.log.see("end")

    def connect_ble(self):
        self.log_msg("Connecting to MAI...")
        ble.run(ble.connect())

    def start_sensor_stream(self):
        url = self.telemetry_url_entry.get().strip() or TELEMETRY_URL
        stream_arg = self.period_entry.get().strip().lower() or "start"
        try:
            poll_ms = int(stream_arg)
        except ValueError:
            poll_ms = 250
        poll_ms = max(50, min(5000, poll_ms))

        self.period_entry.delete(0, "end")
        self.period_entry.insert(0, str(poll_ms))

        self.log_msg(f"Polling telemetry from {url} every {poll_ms} ms")
        telemetry.start(url=url, poll_ms=poll_ms)

    def stop_sensor_stream(self):
        self.log_msg("Stopping telemetry")
        telemetry.stop()

    def blink(self):
        try:
            count = int(self.blink_entry.get())
        except ValueError:
            count = 1
            self.blink_entry.delete(0, "end")
            self.blink_entry.insert(0, "1")

        self.log_msg(f"Blink {count}")
        ble.run(ble.send_control("blink", count))

    def beep(self):
        self.log_msg("Beep")
        ble.run(ble.send_control("beep"))

    def process_sensor_queue(self):
        try:
            while not sensor_queue.empty():
                kind, data = sensor_queue.get()
                if kind == "telemetry":
                    self.update_telemetry(data)
                elif kind == "log":
                    self.log_msg(data)
        except Exception as exc:
            print("Sensor queue error:", exc)

        self.root.after(50, self.process_sensor_queue)

    def update_telemetry(self, payload):
        fields = payload.get("raw", {})
        state = payload.get("state", {})
        tick = fields.get("tick_ms", "--")
        imu = fields.get("imu", state.get("orientation", "unknown"))
        avg_c = fields.get("avg_c", "na")
        ambient_c = fields.get("ambient_c", "na")
        human = fields.get("human", "--")
        pos = fields.get("pos", "--")
        count = fields.get("count", "--")
        direction = fields.get("dir", "--")
        button = fields.get("btn", "--")
        rfid_state = fields.get("state", "na")
        uid = fields.get("uid", "none")

        self.imu_value.config(text=imu)
        self.thermal_value.config(text=f"{avg_c} / {ambient_c} C")
        self.human_value.config(text="yes" if human == "1" else "no" if human == "0" else human)
        self.encoder_value.config(text=f"{pos}  {direction}  btn {button}")
        self.rfid_value.config(text=uid if rfid_state == "uid" else rfid_state)
        self.stream_value.config(text=f"tick {tick}" if tick != "--" else telemetry.status_text)

        self._push_temp(avg_c, ambient_c)
        self.draw_graph()

    def _push_temp(self, avg_c, ambient_c):
        def parse_temp(value):
            try:
                return float(value)
            except (TypeError, ValueError):
                return 0.0

        self.avg_temp_data.append(parse_temp(avg_c))
        self.ambient_temp_data.append(parse_temp(ambient_c))
        self.avg_temp_data.pop(0)
        self.ambient_temp_data.pop(0)

    def update_status(self):
        if ble.client and ble.client.is_connected:
            dot_color = GREEN
            label = "Connected"
        elif ble.is_connecting:
            dot_color = YELLOW
            label = ble.status_text
        else:
            dot_color = RED
            label = ble.status_text

        self.status_dot.itemconfig(self.dot, fill=dot_color)
        self.status_label.config(text=label)
        self.connection_summary.config(
            text=f"BLE: {label} ({ble.device_address or 'no device'})  |  Sensors: {telemetry.status_text}"
        )
        self.stream_value.config(text=telemetry.status_text if not telemetry.is_running else self.stream_value.cget("text"))
        self.root.after(500, self.update_status)

    def draw_graph(self):
        self.graph.delete("all")
        width = max(self.graph.winfo_width(), 2)
        height = max(self.graph.winfo_height(), 2)
        for i in range(1, 4):
            y = i * height / 4
            self.graph.create_line(0, y, width, y, fill="#1e293b")

        self.graph.create_text(16, 16, text="avg", fill="#ef4444", anchor="w", font=("Segoe UI", 10, "bold"))
        self.graph.create_text(64, 16, text="ambient", fill="#38bdf8", anchor="w", font=("Segoe UI", 10, "bold"))

        values = self.avg_temp_data + self.ambient_temp_data
        valid_values = [v for v in values if v != 0.0]
        if valid_values:
            min_v = min(valid_values)
            max_v = max(valid_values)
        else:
            min_v = 20.0
            max_v = 40.0
        if max_v - min_v < 1.0:
            max_v += 0.5
            min_v -= 0.5

        def draw_line(values, color):
            step = width / max(1, self.max_points - 1)
            points = []
            for i, value in enumerate(values):
                x = i * step
                normalized = (value - min_v) / (max_v - min_v)
                y = height - 8 - (normalized * (height - 22))
                points.extend((x, y))
            if len(points) >= 4:
                self.graph.create_line(*points, fill=color, width=2, smooth=True)

        draw_line(self.avg_temp_data, "#ef4444")
        draw_line(self.ambient_temp_data, "#38bdf8")


if __name__ == "__main__":
    root = tk.Tk()
    app = SensorDashboard(root)
    root.mainloop()
