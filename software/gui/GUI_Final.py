import asyncio
import threading
import tkinter as tk
from turtle import setup, title
from bleak import BleakClient
import random
import time
import traceback
import struct
from bleak import BleakScanner
import queue

imu_queue = queue.Queue()

TARGET_NAME = "MAI"
CHAR_UUID = "D2AD3650-13A7-4161-A15A-3397FA5DB18E"
HAT_CHAR_UUID = "A931A53F-2C6E-49DE-9093-2DF3AB535A94"
ROTARY_ENCODER_CHAR_UUID = "089FB2FA-E16E-4618-A2AC-64934945AA7A"
IMU_CHAR_UUID = "AA190215-450E-415E-99DC-E519ECDE3DD1"

# ---------------- BLE ----------------
class BLEManager:
    def __init__(self):

        self.device_address = None
        self.client = None
        self.loop = asyncio.new_event_loop()
        self.on_connect_callback = None

        self.loop = asyncio.new_event_loop()
        self.loop_ready = threading.Event()

        threading.Thread(target=self._run_loop, daemon=True).start()

        self.loop_ready.wait()   # 👈 wait until loop is running
        self.run(self.connect())

    def _run_loop(self):
        asyncio.set_event_loop(self.loop)
        self.loop_ready.set()   # 👈 signal ready
        self.loop.run_forever()

    def run(self, coro):
        """Thread-safe coroutine execution"""
        return asyncio.run_coroutine_threadsafe(coro, self.loop)

    async def connect(self):
        print("🔍 Scanning for BLE devices...")

        devices = await BleakScanner.discover()
        for d in devices:
            if d.name == TARGET_NAME:
                print(f"✅ Found {TARGET_NAME} at {d.address}, connecting...")
                
                self.device_address = d.address
                self.client = BleakClient(self.device_address)  
                await self.client.connect()
                print("🔗 Connected to MAI")

                if self.on_connect_callback:
                    await self.on_connect_callback()

                return
        print(f"❌ {TARGET_NAME} not found")

    async def send(self, cmd, value):
        if not (self.client and self.client.is_connected):
            print("❌ Not connected")
            return

        # 🔥 Only send ONE byte
        if cmd == 1:        # blink
            payload = bytearray([value])

        elif cmd == 3:      # beep
            payload = bytearray([2])   # matches firmware AMP_BEEP

        elif cmd == 2:      # servo (not implemented in firmware yet)
            print("⚠️ Servo not implemented in firmware")
            return

        elif cmd == 4:      # sensor request
            print("⚠️ Sensor not implemented in firmware")
            return

        else:
            print("❌ Unknown command")
            return

        await self.client.write_gatt_char(CHAR_UUID, payload)
        print(f"📤 Sent: {list(payload)}")

    async def start_notify(self, callback):
        if self.client:
            print("➡️ Getting services...")
            await self.client.start_notify(IMU_CHAR_UUID, callback)
    
    async def start_imu_notify(self, callback):
        print("➡️ IMU subscribe starting")

        # ✅ THIS IS ALL YOU NEED
        await self.client.start_notify(IMU_CHAR_UUID, callback)

        print("✅ IMU notify ENABLED")


# Global BLE instance
ble = BLEManager()


# ---------------- GUI ----------------
class AppleDashboard:
    def __init__(self, root):
        self.hats = {
            0: ("None", "🎩"),
            1: ("Witch", "🧙‍♀️"),
            2: ("Graduation", "🎓"),
            3: ("Cowboy", "🤠"),
            4: ("Crown", "👑"),
        }

        self.current_hat = 0

        ble.on_connect_callback = self.start_ble_streams
        
        self.root = root
        self.root.state("zoomed")
        self.root.configure(bg="#f5f5f7")

        # Keyboard shortcuts
        self.root.bind("b", lambda e: self.blink())
        self.root.bind("s", lambda e: self.read_sensor())
        self.root.bind("<space>", lambda e: self.beep())

        # Layout
        self.main = tk.Frame(root, bg="#f5f5f7")
        self.main.pack(fill="both", expand=True, padx=40, pady=30)

        self.left = tk.Frame(self.main, bg="#f5f5f7")
        self.left.pack(side="left", fill="both", expand=True)

        self.right = tk.Frame(self.main, bg="#f5f5f7")
        self.right.pack(side="right", fill="both", expand=True)

        # LEFT SIDE
        title = tk.Label(
            self.left,
            text="MAI Control Center",
            font=("Helvetica", 26, "bold"),
            bg="#f5f5f7",
            fg="#1d1d1f"
        )
        title.pack(anchor="w", pady=(0, 5))

        subtitle = tk.Label(
            self.left,
            text="Smart Interactive Device",
            font=("Helvetica", 12),
            bg="#f5f5f7",
            fg="#6e6e73"
        )
        subtitle.pack(anchor="w", pady=(0, 20))

        self.blink_entry = tk.Entry(self.left, font=("Helvetica", 14), width=8)
        self.blink_entry.insert(0, "5")
        self.blink_entry.pack(anchor="w")

        self.button("💡 Blink", self.blink)
        self.button("🔊 Beep", self.beep)

        self.servo = tk.Scale(self.left, from_=0, to=180,
                              orient="horizontal", length=300,
                              bg="#f5f5f7", highlightthickness=0)
        self.servo.pack(anchor="w", pady=20)

        self.button("🦾 Move Servo", self.move_servo)
        self.button("🌡 Request Sensor", self.read_sensor)

        # RIGHT SIDE
        self.status_dot = tk.Canvas(self.right, width=20, height=20,
                                    bg="#f5f5f7", highlightthickness=0)
        self.status_dot.pack(anchor="ne")

        # ✅ MUST exist before pulse_dot()
        self.dot = self.status_dot.create_oval(5, 5, 15, 15, fill="red")

        self.status_label = tk.Label(self.right, text="Connecting...",
                                    font=("Helvetica", 12),
                                    bg="#f5f5f7")
        self.status_label.pack(anchor="ne")

        self.sensor_label = tk.Label(self.right,
                                    text="Sensor: --",
                                    font=("Helvetica", 22, "bold"),
                                    bg="#f5f5f7")
        self.sensor_label.pack(anchor="ne", pady=30)

        self.log = tk.Text(self.right, height=15, width=40)
        self.log.pack(anchor="ne", pady=10)

        self.hat_label = tk.Label(self.right, text="Hat: None",
                                font=("Helvetica", 18, "bold"),
                                bg="#f5f5f7", fg="#1d1d1f")
        self.hat_label.pack(anchor="ne", pady=10)

        self.hat_icon = tk.Label(self.right, text="🎩",
                                font=("Helvetica", 40),
                                bg="#f5f5f7")
        self.hat_icon.pack(anchor="ne")

        self.current_hat = 0
        self.update_status()
        self.root.after(3000, self.fake_hat_cycle)
        self.pulse_dot()

        self.root.after(50, self.process_imu_queue)

        # IMU Graph
        self.max_points = 100
        self.ax_data = [0] * self.max_points
        self.ay_data = [0] * self.max_points
        self.az_data = [0] * self.max_points

        self.graph = tk.Canvas(self.right, width=500, height=200, bg="black")
        self.graph.pack(anchor="ne", pady=20)

    # ---------------- UI helpers ----------------
    def button(self, text, cmd):
        tk.Button(self.left, text=text, command=cmd,
                  font=("Helvetica", 14),
                  bg="#007aff", fg="white",
                  relief="flat", padx=15, pady=8)\
            .pack(anchor="w", pady=8)

    def log_msg(self, msg):
        self.log.insert("end", msg + "\n")
        self.log.see("end")

    async def start_ble_streams(self):
        print("📡 Subscribing to BLE notifications...")
        await ble.start_imu_notify(self.handle_imu)
        print("IMU subscription confirmed")

    # ---------------- BLE actions ----------------
    def blink(self):
        count = int(self.blink_entry.get())
        self.log_msg(f"Blink {count}")
        ble.run(ble.send(1, count))

    def beep(self):
        self.log_msg("Beep")
        ble.run(ble.send(3, 0))

    def move_servo(self):
        angle = self.servo.get()
        self.log_msg(f"Servo {angle}")
        ble.run(ble.send(2, angle))

    def read_sensor(self):
        self.log_msg("Sensor request")
        ble.run(ble.send(4, 0))

    def handle_imu(self, sender, data):
        imu_queue.put(list(data))

    def process_imu_queue(self):
        try:
            while not imu_queue.empty():
                data = imu_queue.get()

                # adjust based on your firmware format
                if len(data) >= 6:
                    ax = int.from_bytes(data[0:2], 'little', signed=True)
                    ay = int.from_bytes(data[2:4], 'little', signed=True)
                    az = int.from_bytes(data[4:6], 'little', signed=True)

                    # Update label
                    self.sensor_label.config(
                        text=f"IMU\nX:{ax} Y:{ay} Z:{az}"
                    )

                    # Push into graph buffers
                    self.ax_data.append(ax)
                    self.ay_data.append(ay)
                    self.az_data.append(az)

                    self.ax_data.pop(0)
                    self.ay_data.pop(0)
                    self.az_data.pop(0)

                    # Draw graph
                    self.draw_graph()

        except Exception as e:
            print("IMU error:", e)

        self.root.after(50, self.process_imu_queue)
    
    async def start_hat_notifications(self, callback):
        if self.client:
            await self.client.start_notify(HAT_CHAR_UUID, callback)
            print("Subscribed to HAT notifications")

    # def handle_hat_notification(self, sender, data):
    #     hat_id = int(data[0])
    #     self.update_hat(hat_id)

    # def handle_encoder(self, sender, data):
    #     print("🔥 ENCODER PACKET RECEIVED:", list(data), flush=True)
    #     print("📥 RAW ENCODER DATA:", data)
    #     val = data[0]

    #     if val == 1:
    #         self.log_msg("Encoder: LEFT")
    #     elif val == 2:
    #         self.log_msg("Encoder: RIGHT")
    #     elif val == 3:
    #         self.log_msg("Encoder: BUTTON")

    # ---------------- Status updater ----------------
    def update_status(self):
        if ble.client and ble.client.is_connected:
            self.status_dot.itemconfig(self.dot, fill="green")
            self.status_label.config(text="Connected")
        else:
            self.status_dot.itemconfig(self.dot, fill="red")
            self.status_label.config(text="Disconnected")

        self.root.after(1000, self.update_status)

    # ---------------- Fake Hat Cycle (for demo) ----------------
    def fake_hat_cycle(self):
        self.current_hat = (self.current_hat + 1) % 5
        self.update_hat(self.current_hat)

        self.root.after(3000, self.fake_hat_cycle)
    
    # Pulse
    def pulse_dot(self):
        if ble.client and ble.client.is_connected:
            self.status_dot.itemconfig(self.dot, fill="#34c759")  # Apple green
        else:
            self.status_dot.itemconfig(self.dot, fill="#ff3b30")  # Apple red

        self.root.after(800, self.pulse_dot)

    def update_hat(self, hat_id):
        name, icon = self.hats.get(hat_id, ("Unknown", "❓"))

        self.hat_label.config(text=f"Hat: {name}")
        self.hat_icon.config(text=icon)

        self.log_msg(f"Hat → {name}")
    
    def draw_graph(self):
        self.graph.delete("all")

        w = 500
        h = 200

        def draw_line(data, color):
            for i in range(len(data) - 1):
                x1 = i * (w / self.max_points)
                y1 = h/2 - data[i] * 0.02
                x2 = (i + 1) * (w / self.max_points)
                y2 = h/2 - data[i+1] * 0.02

                self.graph.create_line(x1, y1, x2, y2, fill=color, width=2)

        draw_line(self.ax_data, "red")
        draw_line(self.ay_data, "green")
        draw_line(self.az_data, "blue")


# ---------------- MAIN ----------------
if __name__ == "__main__":
    root = tk.Tk()
    app = AppleDashboard(root)
    root.mainloop()