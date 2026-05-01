# MAI Control Center

Tkinter desktop app for the PSoC6 MCU. BLE is used for the existing blink/beep control characteristic. Sensor telemetry comes from the firmware's `pi_stream_all` FreeRTOS CLI command over the console UART.

## Setup

Windows:

```bash
py -m pip install bleak pyserial
py software/gui/GUI_Final.py
```

Linux:

```bash
python3 -m pip install bleak pyserial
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

## BLE Connection

The MCU advertises as **MAI**. Leave it disconnected in the operating system Bluetooth settings and let the GUI connect to it. If another app or the OS is already connected, the board may stop advertising and the GUI scanner may not find it.

For a no-GUI smoke test:

```bash
python software/gui/BLE_Scan.py
python software/gui/ble_connect_test.py --name MAI --blink 5 --imu-seconds 10
```

## Sensor Stream

The dashboard reads sensors with:

```text
pi_stream_all start
```

over the PSoC console UART. The firmware continuously emits `EV all ...` packets containing IMU orientation, thermal summary, human flag, encoder state, and RFID state/UID. In the GUI, set the serial port and click **Start Sensor Stream**.

The stream command field defaults to `start`. You can also enter a numeric period such as `250`, which sends `pi_stream_all 250`.

Default ports:

- Linux: `/dev/ttyACM0`
- Windows: `COM3`

You can override them without editing code:

```bash
MAI_SERIAL_PORT=/dev/ttyACM1 python3 software/gui/GUI_Final.py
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
