# MAI Control Center (BLE GUI)

Tkinter desktop app that connects to the PSoC6 MCU over BLE and exposes blink, beep, servo, and live IMU telemetry.

## Setup

```bash
pip install bleak
```

`tkinter` ships with the standard Python distribution (on Linux: `sudo apt install python3-tk` if missing).

## Files

- `GUI_Final.py` — main GUI application
- `BLE_Scan.py` — quick BLE device scanner (prints names + MAC addresses)
- `ble_connect_test.py` — connect-and-list-services smoke test (no GUI)
- `character.png` — UI asset

## Pairing

The MCU advertises as **MAI**. On first run, hit "Scan" / "Connect" in the GUI, or run `python BLE_Scan.py` to find the device's MAC and update the connection target if needed.

## GATT layout (matches MCU `design.cybt`)

Service UUID: `2F81C7B6-7447-46C2-A4C7-1EA55F2E2838`

| Characteristic   | UUID                                       | Properties                |
|------------------|--------------------------------------------|---------------------------|
| Notify           | `29EA623D-9F45-44AF-AD86-3A28C75EEDBD`     | Notify, Indicate          |
| Blink            | `D2AD3650-13A7-4161-A15A-3397FA5DB18E`     | Read, Write, Write-NR     |
| Hat              | `A931A53F-2C6E-49DE-9093-2DF3AB535A94`     | Read, Notify              |
| RotaryEncoder    | `089FB2FA-E16E-4618-A2AC-64934945AA7A`     | Read, Notify              |
| IMU              | `AA190215-450E-415E-99DC-E519ECDE3DD1`     | Read, Notify              |
