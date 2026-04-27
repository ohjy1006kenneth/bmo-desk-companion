# Raspberry Pi <-> PSoC6 link

Python client for the `pi_*` CLI commands registered by [pi_cli.c](../source/app_hw/pi_cli.c) on the PSoC6 firmware.

## Wiring

```
  Raspberry Pi USB-A  ────── USB cable ──────  micro-USB on the PSoC6 kit
                                                (KitProg3 USB-UART bridge)
                                                   │
                                                   └─ internal → SCB5 on P5_0 / P5_1
                                                                (the firmware's console UART)
```

No GPIO wiring needed. The same cable also powers the board.

## One-time Pi setup

```
sudo usermod -a -G dialout "$USER"   # log out / back in after this
python3 -m pip install -r requirements.txt
```

## Finding the port

After plugging in the board:

```
ls /dev/ttyACM*
ls /dev/serial/by-id/        # stable symlinks, preferred
```

Expect something like `/dev/ttyACM0` and a `/dev/serial/by-id/usb-Cypress_*` symlink. If nothing appears, run `dmesg | tail` right after plugging in.

## Running the smoke test

```
python3 test_link.py                 # default port /dev/ttyACM0
python3 test_link.py /dev/ttyACM1    # specific port
python3 test_link.py /dev/serial/by-id/usb-Cypress_KitProg3_...
```

The test sends `pi_ping` ten times, fetches `pi_id`, exercises IMU/thermal/encoder/servo, and (optionally) waits up to 3 seconds for an RFID tap. Exit code is 0 on success.

## Using `PsocLink` from your own scripts

```python
from psoc_link import PsocLink

with PsocLink() as link:
    print(link.id())            # {'board': 'stepper-integration', 'fw': '...'}
    link.imu_on()
    print(link.imu())           # ImuReading(ax=..., ay=..., az=..., gx=..., gy=..., gz=...)
    uid = link.rfid()           # str UID, or None if no card
    print(link.thermal())       # {'valid': '1', 'avg_c': '...', ...}
```

## Protocol (if you want to talk to the board from another language)

Every `pi_*` command produces exactly one line:

- success: `OK\r\n` or `OK k=v [k=v ...]\r\n`
- failure: `ERR <reason>\r\n`

The UART is shared with the firmware's human-oriented log stream. Read line-by-line and keep only lines that start with `OK`/`ERR`; drop everything else.

Full command list: see [../source/app_hw/pi_cli.c](../source/app_hw/pi_cli.c).

## Known v1 limitations

- **Servo** is on/off only — `task_servo` currently runs a 2-second GPIO toggle loop, so the servo task will overwrite a Pi-driven level on its next tick. Proper angle control needs a `servo_set_position()` helper in the servo driver; `pi_servo <angle>` becomes a one-line handler change after that.
- **Encoder** may report zeroed state: `rotary_encoder_init()` is commented out of `main.c` on the `new-integration` branch. `pi_enc` still returns `OK` with whatever the driver's static state holds; restore the init call to get real readings.
- **No streaming telemetry** in v1. Everything is polled. A future `pi_sub <name> <period_ms>` can emit `EV <name> k=v...` lines — the parser already drops non-OK/ERR lines, so adding an event stream is additive.
