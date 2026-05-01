# MAI Control Center

Tkinter desktop app for the PSoC6 MCU. The Raspberry Pi owns the PSoC serial link and exposes the latest sensor state over HTTP; the laptop GUI polls that HTTP endpoint over Tailscale. BLE is optional and only used for the older blink/beep control characteristic when the laptop is close enough to the PSoC.

## Setup

Windows:

```bash
py -m pip install bleak
py software/gui/GUI_Final.py
```

Linux:

```bash
python3 -m pip install bleak
python3 software/gui/GUI_Final.py
```

`tkinter` ships with the standard Windows Python installer. On Linux, install it with your system package manager if Python cannot import it:

```bash
sudo apt install python3-tk        # Ubuntu/Debian
sudo dnf install python3-tkinter   # Fedora
```

## Files

- `GUI_Final.py` — main GUI application
- `BLE_Scan.py` — quick BLE device scanner (prints names + MAC addresses)
- `ble_connect_test.py` — connect-and-list-services smoke test (no GUI)
- `character.png` — UI asset
- `telemetry.html` — browser dashboard served by `software/be-more-agent/behavior_manager.py`

## BLE Connection

The MCU advertises as **MAI**. Leave it disconnected in the operating system Bluetooth settings and let the GUI connect to it. If another app or the OS is already connected, the board may stop advertising and the GUI scanner may not find it.

For a no-GUI smoke test:

```bash
python software/gui/BLE_Scan.py
python software/gui/ble_connect_test.py --name MAI --blink 5 --imu-seconds 10
```

## Remote Sensor Telemetry

When `./start_agent.sh` runs on the Raspberry Pi, the agent's behavior manager reads the PSoC using:

```text
pi_stream_all start
```

over the PSoC console UART. The Pi then serves the latest parsed state at:

```text
http://<raspberry-pi-tailscale-ip>:8765/state
```

In the laptop GUI, set the telemetry URL to that address. The GUI starts polling automatically when it opens; use **Retry Telemetry** only if the Pi was not ready yet or you changed the URL.

If you prefer `localhost:<port>` on the laptop, create an SSH tunnel:

```bash
ssh -L 8765:localhost:8765 pi@<raspberry-pi-tailscale-ip>
```

Then use this URL in the GUI:

```text
http://localhost:8765/state
```

The HTTP endpoint is configured in `software/be-more-agent/config.json`:

```json
"telemetry_http_enabled": true,
"telemetry_http_host": "0.0.0.0",
"telemetry_http_port": 8765
```

You can also set the GUI default URL without editing code:

```bash
MAI_TELEMETRY_URL=http://<raspberry-pi-tailscale-ip>:8765/state python3 software/gui/GUI_Final.py
```

## GATT layout (matches MCU `design.cybt`)

Service UUID: `2F81C7B6-7447-46C2-A4C7-1EA55F2E2838`

| Characteristic   | UUID                                       | Properties                |
|------------------|--------------------------------------------|---------------------------|
| Notify           | `29EA623D-9F45-44AF-AD86-3A28C75EEDBD`     | Notify, Indicate          |
| Blink            | `D2AD3650-13A7-4161-A15A-3397FA5DB18E`     | Read, Write, Write-NR     |
| Hat              | `A931A53F-2C6E-49DE-9093-2DF3AB535A94`     | Read, Notify              |
| RotaryEncoder    | `089FB2FA-E16E-4618-A2AC-64934945AA7A`     | Read, Notify              |
| IMU              | `AA190215-450E-415E-99DC-E519ECDE3DD1`     | Read, Notify              |
