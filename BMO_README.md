# BMO / MAI Desk Companion

A Raspberry Pi + PSoC 6 embedded companion robot inspired by **BMO** from *Adventure Time*. The project combines a 3D-printed enclosure, custom Altium PCB designs, PSoC 6 sensor/actuator firmware, a Raspberry Pi conversational agent, animated facial expressions, RFID-triggered personalities, thermal presence detection, and a desktop telemetry/control GUI.

> **Project status:** This repository is an academic prototype for ECE 453 Team 03. It contains working subsystems and integration code, but some hardware features may require enabling specific firmware init calls and verifying wiring for the exact board revision being used.

---

## Table of Contents

- [Project Overview](#project-overview)
- [Main Features](#main-features)
- [System Architecture](#system-architecture)
- [Hardware Overview](#hardware-overview)
- [Repository Structure](#repository-structure)
- [Software Components](#software-components)
- [Quick Start](#quick-start)
- [Raspberry Pi Agent Setup](#raspberry-pi-agent-setup)
- [PSoC 6 Firmware Setup](#psoc-6-firmware-setup)
- [Pi-to-PSoC Protocol](#pi-to-psoc-protocol)
- [Telemetry and Laptop GUI](#telemetry-and-laptop-gui)
- [Personality and Face Configuration](#personality-and-face-configuration)
- [3D Printing and Mechanical Files](#3d-printing-and-mechanical-files)
- [PCB Design Files](#pcb-design-files)
- [Testing and Debugging](#testing-and-debugging)
- [Known Limitations](#known-limitations)
- [Future Work](#future-work)
- [Acknowledgements and License Notes](#acknowledgements-and-license-notes)

---

## Project Overview

This project builds a small desktop robot companion that can talk, react to nearby people, change personality when accessories are attached, and use onboard sensors to influence its behavior. The high-level design splits the system into two major compute layers:

1. **Raspberry Pi layer** — runs the AI agent, voice pipeline, animated face display, telemetry server, and high-level behavior logic.
2. **PSoC 6 layer** — handles embedded sensor/actuator tasks, including IMU orientation sensing, thermal sensing, RFID reads, rotary encoder input, servo control, Bluetooth LE, and a UART command interface for the Pi.

The robot is designed to feel more like a character than a normal assistant. The agent uses a BMO-style prompt, short responses, animated expressions, and accessory-based personalities such as cowboy and wizard modes.

---

## Main Features

- **Conversational BMO-style AI agent** running on a Raspberry Pi.
- **Wake word + push-to-talk interaction** using OpenWakeWord and local speech-to-text.
- **Text-to-speech voice output** using Piper TTS voice models.
- **Animated face display** using Tkinter and PNG frame folders.
- **Anthropic LLM integration** for natural language responses.
- **Tool/action routing** for time checks, web search, image/thermal capture flow, and servo movement commands.
- **PSoC 6 firmware** built with ModusToolbox, FreeRTOS, HAL drivers, BLE support, and FreeRTOS CLI commands.
- **Sensor-driven behavior manager** that reads PSoC telemetry and turns low-level sensor readings into high-level events.
- **Thermal presence detection** using MLX90641 frame summaries and human-detected flags.
- **Orientation-aware behavior** using IMU-derived states such as `upright`, `45_forward`, `45_back`, and `flat`.
- **RFID personality switching** using tag UIDs mapped to personalities in `personalities.json`.
- **Rotary encoder input** for button/turn events and volume adjustment.
- **Servo arm control** through PSoC CLI commands.
- **Telemetry dashboard** served from the Raspberry Pi on port `8765`.
- **Laptop GUI** for BLE control and remote telemetry viewing.
- **3D-printable BMO body and accessory files**.
- **Altium PCB projects** for the main board, battery/power hardware, power module, and rotary encoder module.

---

## System Architecture

```text
User
 │
 │  voice / encoder / physical interaction
 ▼
Raspberry Pi 5
 ├─ software/be-more-agent/agent.py
 │   ├─ wake word detection
 │   ├─ speech-to-text
 │   ├─ LLM prompt + response handling
 │   ├─ Piper text-to-speech
 │   ├─ animated face GUI
 │   └─ action router
 │
 ├─ software/be-more-agent/behavior_manager.py
 │   ├─ reads PSoC telemetry through PsocLink
 │   ├─ debounces presence/orientation/encoder/personality events
 │   ├─ serves /dashboard, /state, /api/state, /api/logs, /api/faces
 │   └─ triggers agent reactions
 │
 ├─ software/raspberry-pi/psoc_link.py
 │   └─ stable Python client for PSoC `pi_*` CLI commands
 │
 └─ USB serial connection
     ▼
PSoC 6 CY8CPROTO-063-BLE
 ├─ FreeRTOS tasks
 ├─ BLE GATT service named MAI
 ├─ MLX90641 thermal sensor support
 ├─ IMU orientation support
 ├─ MFRC522 / RC522 RFID support
 ├─ rotary encoder support
 ├─ servo PWM support
 └─ FreeRTOS CLI / Pi command surface
```

The Raspberry Pi owns the character behavior and user experience. The PSoC board owns embedded sensing and actuator interfaces. The two communicate through a simple line-oriented UART protocol over the KitProg3 USB-UART bridge.

---

## Hardware Overview

### Main compute and user interaction

| Part | Purpose |
|---|---|
| Raspberry Pi 5 | Runs the BMO agent, GUI, voice pipeline, telemetry server, and high-level behavior logic. |
| USB microphone | Captures user speech for wake word and speech-to-text. |
| USB or Bluetooth speaker | Plays generated speech and sound effects. |
| HDMI/DSI display | Shows BMO animated faces. |
| PSoC 6 CY8CPROTO-063-BLE | Runs sensor/actuator firmware, BLE, and Pi-facing command interface. |

### Sensors and actuators represented in this repo

| Device / subsystem | Files / support | Notes |
|---|---|---|
| MLX90641 thermal camera | `task_mlx90641_capture.*`, `MLX90641_API.*`, `mlx90641_api_wrap.*` | 12 × 16 thermal frame support, average/ambient temperature, human flag, CLI tools. |
| IMU | `task_imu.*` | Uses I2C address `0x6A`; classifies coarse orientation states. |
| MFRC522 / RC522 RFID | `mfrc522.*`, `rc522.*`, `task_rc522.*` | SPI-based tag UID reads for accessory/personality detection. |
| Rotary encoder | `rotary_encoder.*`, `encoder_cli.*`, `task_encoder_monitor.*` | Position, direction, and push-button state. |
| Servos | `task_servo.*` | Left and right servo PWM support; used for arm gestures. |
| BLE control | `app_bt/*`, `design.cybt`, `software/gui/*` | BLE service advertises as `MAI`; GUI can connect and read/subscribe to characteristics. |

### Pin mappings visible in firmware

| Subsystem | Pins / interface |
|---|---|
| IMU I2C | `P10_0` SCL, `P10_1` SDA in `task_imu.c` |
| Module Site 1 SPI / RFID | MOSI `P9_0`, MISO `P9_1`, SCLK `P9_2`, CS `P9_3`, RST `P9_4` in `mfrc522.h` |
| Servos | Left `P10_3`, right `P10_2` in `task_servo.h` |
| PSoC console UART to Pi | KitProg3 USB-UART bridge; default Pi port `/dev/ttyACM0` |

---

## Repository Structure

```text
.
├── 3D/                         # STL files for the BMO body, arms, legs, faceplate, buttons, hatch, and accessories
├── pcb/                        # Altium projects and PCB design files
│   ├── main/                   # Main MCU/sensor carrier design
│   ├── battery/                # Battery / power board design
│   ├── power/                  # Power module design
│   └── rotary-encoder/         # Rotary encoder module design
├── software/
│   ├── be-more-agent/          # Raspberry Pi BMO AI agent, behavior manager, faces, personalities, TTS config
│   ├── gui/                    # Laptop/desktop Tkinter control center and telemetry dashboard
│   ├── mcu/                    # PSoC 6 ModusToolbox firmware project
│   └── raspberry-pi/           # Python PSoC link client and smoke tests
├── requirements.txt            # Python dependencies for the Pi agent and support tools
├── setup.sh                    # Raspberry Pi setup script for system packages, venv, voices, and wakeword model
└── start_agent.sh              # Launch script for the BMO agent on the Pi
```

---

## Software Components

### 1. Raspberry Pi BMO Agent

Location: `software/be-more-agent/`

Important files:

| File | Purpose |
|---|---|
| `agent.py` | Main BMO application: GUI, wake word, STT, LLM calls, TTS, action routing, and behavior reactions. |
| `behavior_manager.py` | Polls/streams PSoC sensor state, debounces events, serves HTTP telemetry, and sends board commands. |
| `config.json` | Runtime configuration for models, audio devices, Pi/PSoC link, telemetry, and behavior timing. |
| `personalities.json` | Face mapping, personality prompts, and RFID UID-to-personality mapping. |
| `faces/` | PNG animation folders for idle, listening, speaking, heart, sad, wizard-style, cowboy-style, etc. |
| `.env.example` | Template for the Anthropic API key. |

The agent's base personality is designed around short, friendly BMO-style replies. If the LLM needs to perform a physical action or external lookup, the prompt tells it to output JSON only. The current action router recognizes:

```text
get_time
search_web
capture_image
move_servos
```

### 2. PSoC 6 Firmware

Location: `software/mcu/`

Important files:

| File / folder | Purpose |
|---|---|
| `main.c` | Firmware entry point and task initialization. |
| `Makefile` | ModusToolbox build configuration. Target is `APP_CY8CPROTO-063-BLE`; toolchain is `GCC_ARM`. |
| `design.cybt` | Bluetooth LE GATT design. |
| `source/app_hw/` | Hardware drivers and FreeRTOS tasks. |
| `source/app_bt/` | BLE stack event and GATT handlers. |
| `FreeRTOSConfig.h` | RTOS configuration. |

The firmware exposes both human-oriented CLI commands and Pi-facing `pi_*` commands. The Pi-facing commands intentionally produce deterministic `OK ...` or `ERR ...` lines so Python scripts can parse them reliably.

> **Current snapshot note:** In the uploaded version, several hardware task init calls in `software/mcu/main.c` are commented out, including RC522, servo, MLX90641 capture, encoder monitor, and `pi_cli_register_commands()`. Enable the features you need before flashing if you want the full Pi/PSoC integration path.

### 3. Raspberry Pi ↔ PSoC Python Link

Location: `software/raspberry-pi/`

Important files:

| File | Purpose |
|---|---|
| `psoc_link.py` | Thin Python client for the PSoC `pi_*` CLI command surface. |
| `test_link.py` | Basic/full smoke test for the USB-UART link and hardware commands. |

### 4. Laptop GUI and Telemetry Dashboard

Location: `software/gui/`

Important files:

| File | Purpose |
|---|---|
| `GUI_Final.py` | Tkinter desktop GUI for telemetry and optional BLE control. |
| `telemetry.html` | Browser dashboard served by the Pi behavior manager. |
| `BLE_Scan.py` | BLE scan utility. |
| `ble_connect_test.py` | BLE connection and notification smoke test. |
| `character.png` | GUI asset for the dashboard/control center. |

---

## Quick Start

### 1. Extract or clone the repo

```bash
cd ece453-team03-main-main
```

### 2. Configure the Raspberry Pi agent

```bash
cp software/be-more-agent/.env.example software/be-more-agent/.env
nano software/be-more-agent/.env
```

Add your Anthropic key:

```text
ANTHROPIC_API_KEY=your_key_here
```

### 3. Run the Pi setup script

```bash
chmod +x setup.sh start_agent.sh
./setup.sh
```

The setup script installs system packages, creates a Python virtual environment, installs Python dependencies, downloads Piper voice models, and prepares an OpenWakeWord model.

### 4. Flash the PSoC firmware

Open `software/mcu/` in ModusToolbox, or use the command line:

```bash
cd software/mcu
make getlibs
make build
make program
```

Make sure the needed task initialization calls are enabled in `main.c` before flashing.

### 5. Connect the Pi to the PSoC board

Use a USB cable from the Raspberry Pi to the PSoC kit's KitProg3 micro-USB port. The default serial device is:

```text
/dev/ttyACM0
```

### 6. Run a link smoke test

From the repo root, after activating the virtual environment:

```bash
source .venv/bin/activate
cd software/raspberry-pi
python3 test_link.py --basic /dev/ttyACM0
```

For a fuller hardware check:

```bash
python3 test_link.py --full /dev/ttyACM0
```

### 7. Start BMO

From the repo root:

```bash
./start_agent.sh
```

---

## Raspberry Pi Agent Setup

### System dependencies

`setup.sh` installs the main Linux packages needed for audio, Tkinter, model execution, and Python package builds:

```bash
sudo apt update
sudo apt install -y \
    python3-tk python3-dev \
    libasound2-dev portaudio19-dev \
    liblapack-dev libblas-dev \
    espeak-ng \
    cmake build-essential git
```

### Python dependencies

The root `requirements.txt` includes:

```text
sounddevice
numpy
openwakeword
onnxruntime
duckduckgo-search
Pillow
pyserial>=3.5
anthropic
python-dotenv
faster-whisper
piper-tts
bleak
```

### Configuration file

The main runtime config is:

```text
software/be-more-agent/config.json
```

Key fields:

| Field | Meaning |
|---|---|
| `provider` | Current config uses Anthropic. |
| `text_model` | LLM used for normal responses. |
| `vision_model` | LLM/model name for image-style requests. |
| `voice_model` | Piper voice model path, currently `voices/bmo.onnx`. |
| `camera_rotation` | Rotation applied after capture. |
| `input_device` | Optional microphone device override. |
| `input_sample_rate` | Preferred microphone sample rate. |
| `output_device` | Audio output device; `default` routes through the system default sink. |
| `volume` | Starting output volume. |
| `behavior.enabled` | Enables/disables PSoC behavior integration. |
| `behavior.psoc_port` | Serial port for the PSoC board, default `/dev/ttyACM0`. |
| `behavior.auto_start_stream` | Starts `pi_stream_all` automatically if enabled. |
| `behavior.stream_period_ms` | PSoC telemetry stream period. |
| `behavior.telemetry_http_port` | Dashboard/API server port, default `8765`. |
| `reaction_durations` | How long reaction faces are held. |

---

## PSoC 6 Firmware Setup

### Toolchain

The firmware is a ModusToolbox project using:

```text
TARGET=APP_CY8CPROTO-063-BLE
TOOLCHAIN=GCC_ARM
CONFIG=Debug
```

### Build and flash

```bash
cd software/mcu
make getlibs
make build
make program
```

### Important firmware modules

| Module | Description |
|---|---|
| `task_console.*` | FreeRTOS CLI console task. |
| `task_imu.*` | IMU sampling, data-ready checks, accel/gyro reads, orientation classification. |
| `task_mlx90641_capture.*` | Thermal camera sampling, CLI commands, human detection, grid output, stream/debug helpers. |
| `MLX90641_I2C_Driver.*` | PSoC HAL I2C implementation for the Melexis MLX90641 API. |
| `mlx90641_api_wrap.*` | C/C++ wrapper around the Melexis MLX90641 calculations. |
| `mfrc522.*`, `rc522.*`, `task_rc522.*` | RFID register driver, UID reading, and CLI helpers. |
| `rotary_encoder.*`, `encoder_cli.*`, `task_encoder_monitor.*` | Encoder state, CLI, and monitoring. |
| `task_servo.*` | Servo PWM angle control and CLI. |
| `pi_cli.*` | Deterministic Pi-facing command surface. |
| `app_bt/*` | Bluetooth LE stack, bonding, GATT, and utility code. |

---

## Pi-to-PSoC Protocol

The Pi communicates with the PSoC through line-oriented CLI commands over the KitProg3 USB-UART bridge.

### Response format

Each Pi-facing command should produce exactly one machine-readable line:

```text
OK
OK key=value key=value
OK bareflag
ERR reason
```

The Python client ignores human console banners, prompts, ANSI log lines, and unrelated event text unless it is specifically waiting for a streamed event.

### Main `pi_*` commands

| Command | Purpose |
|---|---|
| `pi_ping` | Round-trip link test. Expected flag: `pong`. |
| `pi_id` | Board ID and firmware build stamp. |
| `pi_all` | One-shot combined snapshot of IMU, thermal, encoder, and RFID state. |
| `pi_imu_on` / `pi_imu_off` | Enable or disable IMU sampling. |
| `pi_imu` | One-shot accel/gyro read. |
| `pi_enc` | Rotary encoder position, count, direction, and button state. |
| `pi_enc_reset` | Zero encoder position. |
| `pi_rfid` | One-shot RFID UID scan. |
| `pi_thermal` | Thermal frame summary. |
| `pi_thermal_human` | Human-present flag from thermal logic. |
| `pi_thermal_sample <0\|1>` | Enable or disable thermal sampling. |
| `pi_servo <0\|1>` | Legacy/stub servo GPIO command. |
| `pi_stream_all <start\|stop\|period_ms>` | Stream combined telemetry events as `EV all ...`. |

### Streamed event example

```text
EV all tick_ms=12345 [IMU] imu=upright [THERMAL] avg_c=24.12 ambient_c=23.50 human=1 [ENCODER] pos=2 count=5 dir=cw btn=0 [RFID] state=uid uid=04:97:57:14:6F:61:80 sak=0x08
```

The behavior manager parses this into higher-level states:

| Raw field | High-level behavior |
|---|---|
| `human=1` | `presence=human_near` |
| `human=0` after hold time | `presence=human_lost`, then `no_human` |
| `imu=upright` | Normal resting/interaction state |
| `imu=45_forward` / `45_back` | Tilt reactions and optional servo wiggle |
| `imu=flat` | Sleepy/resting face mapping |
| `uid=<known UID>` | Personality change through `personalities.json` |
| `pos` / `dir` / `btn` | Encoder turn/press events |

---

## Telemetry and Laptop GUI

### Pi-hosted telemetry dashboard

When `behavior.telemetry_http_enabled` is true, the Raspberry Pi serves telemetry on port `8765`.

Useful URLs:

```text
http://<pi-ip>:8765/dashboard
http://<pi-ip>:8765/state
http://<pi-ip>:8765/api/state
http://<pi-ip>:8765/api/logs
http://<pi-ip>:8765/api/faces
```

`/dashboard` shows the browser UI. `/state` and `/api/state` return JSON. `/api/logs` exposes recent Python output captured by the telemetry log buffer.

### Laptop GUI

Run the GUI from the repo root:

```bash
python3 software/gui/GUI_Final.py
```

Set the telemetry URL explicitly if the Pi is remote:

```bash
MAI_TELEMETRY_URL=http://<pi-ip>:8765/state python3 software/gui/GUI_Final.py
```

If using Tailscale, put the Pi's Tailscale IP in the URL. If using SSH tunneling:

```bash
ssh -L 8765:localhost:8765 pi@<pi-ip>
```

Then use:

```text
http://localhost:8765/state
```

### BLE notes

The MCU advertises as:

```text
MAI
```

The GUI uses `bleak` and the following characteristic UUIDs:

| Characteristic | UUID |
|---|---|
| Control / Blink | `D2AD3650-13A7-4161-A15A-3397FA5DB18E` |
| Hat | `A931A53F-2C6E-49DE-9093-2DF3AB535A94` |
| Rotary Encoder | `089FB2FA-E16E-4618-A2AC-64934945AA7A` |
| IMU | `AA190215-450E-415E-99DC-E519ECDE3DD1` |

BLE is optional for the main Pi behavior flow. The current integrated path primarily uses USB serial telemetry from the PSoC to the Raspberry Pi, then HTTP from the Pi to the laptop GUI.

---

## Personality and Face Configuration

Personality data lives in:

```text
software/be-more-agent/personalities.json
```

### Current personalities

| Key | Label | Trigger |
|---|---|---|
| `bmo_default` | Default BMO | Default / no known RFID tag. |
| `cowboy` | Cowboy hat | RFID UID `04:97:57:14:6F:61:80`. |
| `wizard` | Wizard hat | RFID UID `04:A6:68:13:6F:61:80`. |

### Face mapping

The file maps base states, orientation-aware resting states, thinking states, and reactions to face folders. Example folders include:

```text
idle listening speaking thinking warmup capturing error
curious happy heart sad sleepy surprised cheeky starry_eyed dizzy detective
```

The face assets are stored as PNG frame sequences:

```text
software/be-more-agent/faces/<face_name>/<face_name>_NN.png
```

### Adding a new RFID personality

1. Add a new personality entry under `personalities`.
2. Add a UID mapping under `rfid_to_personality`.
3. Optionally add reaction faces under `face_mapping.reactions`.
4. Add any new PNG animation folder under `faces/`.

Example:

```json
"rfid_to_personality": {
  "04:97:57:14:6F:61:80": "cowboy",
  "04:A6:68:13:6F:61:80": "wizard"
}
```

UID normalization removes colons and compares uppercase hex internally, so either colon-separated or plain hex UIDs can be supported as long as the characters match.

---

## 3D Printing and Mechanical Files

Location: `3D/`

Included STL files:

| File | Part |
|---|---|
| `body_bmo.stl` | Main BMO body shell. |
| `faceplate_bmo.stl` | Front face/display plate. |
| `arms_bmo.stl` | Arms. |
| `legs_bmo.stl` | Legs. |
| `dpad_bmo.stl` | D-pad button. |
| `buttonbigcircle_bmo.stl` | Large circle button. |
| `buttoncircle_bmo.stl` | Circle button. |
| `buttontriangle_bmo.stl` | Triangle button. |
| `hatchdoor_bmo.stl` | Rear/side hatch door. |
| `hatchframe_bmo.stl` | Hatch frame. |
| `text_bmo.stl` | BMO text/detailing. |
| `battery_bmo_case_v2.stl` | Battery accessory/case. |
| `heartdiplomo_bmo_case_v2.stl` | Heart/diploma accessory/case. |
| `infinitybox_bmo_case_v2.stl` | Infinity box accessory/case. |
| `medal_bmo_case_v2.stl` | Medal accessory/case. |

Recommended workflow:

1. Print and test-fit the body, faceplate, hatch, arms, and legs first.
2. Mount the display before final faceplate fastening.
3. Route USB/audio/power cables before closing the body.
4. Test servo range mechanically before commanding full travel.
5. Attach RFID tags to accessories if using personality switching.

---

## PCB Design Files

Location: `pcb/`

| Folder | Contents |
|---|---|
| `pcb/main/` | Main Altium project with thermal, IMU, USB bridge, amplifier, MCU, rotary, RFID, connectors, power, servo, buttons, programming/reset, IO, 3D models, BOM, and PCB document. |
| `pcb/battery/` | Battery/power Altium project with 3.3 V, 5 V, and power connector sheets. |
| `pcb/power/` | 40 mm × 25 mm power module project. |
| `pcb/rotary-encoder/` | 40 mm × 25 mm rotary encoder module project. |

Most PCB subfolder READMEs are still template placeholders from the original GitLab/Altium starting point. Use the `.PrjPcb`, `.SchDoc`, `.PcbDoc`, `.BomDoc`, `.OutJob`, and `3D/` files directly in Altium Designer.

---

## Testing and Debugging

### 1. Verify PSoC serial device on the Pi

```bash
ls /dev/ttyACM*
ls /dev/serial/by-id/
dmesg | tail
```

The stable `/dev/serial/by-id/...` symlink is preferred if multiple ACM devices are present.

### 2. Run the PSoC link test

```bash
source .venv/bin/activate
cd software/raspberry-pi
python3 test_link.py --basic /dev/ttyACM0
python3 test_link.py --full /dev/ttyACM0
```

### 3. Use the interactive PSoC REPL

```bash
python3 software/raspberry-pi/psoc_link.py /dev/ttyACM0
```

Inside the REPL:

```text
:help
:once
pi_ping
pi_id
pi_all
pi_stream_all start
```

### 4. Test telemetry in a browser

```text
http://<pi-ip>:8765/dashboard
http://<pi-ip>:8765/state
```

### 5. Test the laptop GUI

```bash
python3 software/gui/GUI_Final.py
```

Or with remote telemetry:

```bash
MAI_TELEMETRY_URL=http://<pi-ip>:8765/state python3 software/gui/GUI_Final.py
```

### 6. Common issues

| Symptom | Things to check |
|---|---|
| `PSoC link unavailable` | Confirm `/dev/ttyACM0`, user is in `dialout`, cable is data-capable, and firmware has CLI enabled. |
| `no OK/ERR within timeout` | Confirm `pi_cli_register_commands()` is enabled in `main.c` and board was flashed. |
| Telemetry dashboard loads but no data updates | Confirm `behavior.enabled`, `psoc_port`, and `auto_start_stream` settings. |
| No microphone input | Set `input_device` or `input_sample_rate` in `config.json`; inspect `sounddevice` device list. |
| No audio output | Confirm PipeWire/ALSA default sink, Bluetooth speaker connection, and `output_device`. |
| RFID personality never changes | Verify RC522 task/init, SPI wiring, UID format in `personalities.json`, and `pi_all` output. |
| Servo does not move | Confirm servo power, ground commonality, PWM pin, `task_servo_init()`, and mechanical range. |
| Thermal human detection stuck false | Confirm MLX90641 I2C wiring, thermal sampling enabled, and valid frames in `pi_thermal`. |

---

## Known Limitations

- **Hardware init state depends on `main.c`.** In the current snapshot, several integration task init calls are commented out. The README describes the intended full system, but the firmware may need those calls re-enabled before all features work together.
- **The agent says it has no normal RGB vision.** The system prompt is written for a thermal-camera-only design. Some `agent.py` code still contains an `rpicam-still` capture path inherited from the base project, so align this with the actual sensor setup before demos.
- **Servo command paths are mixed.** `task_servo.*` supports angle-style commands such as `servo l <deg>`, `servo r <deg>`, `servo b <left> <right>`, and `servo center`, while `pi_servo <0|1>` is described in code as a legacy/stub GPIO command. The agent's high-level servo movement currently sends human CLI commands through `send_board_command()`.
- **PCB subfolder READMEs are placeholders.** The root README now documents the folders, but the Altium subprojects may benefit from dedicated board-specific READMEs.
- **No root license file is currently specified.** `software/be-more-agent/LICENSE` exists for that component, and Infineon/Cypress license text exists under the MCU project. Add a root license if the whole repo will be published.
- **Model/API behavior requires network and keys.** The current `config.json` uses Anthropic models, so the Pi needs an API key and network access for LLM responses. Some local/offline language-model language remains from the upstream Be More Agent project.

---

## Future Work

- Reconcile `main.c` with the desired full demo configuration and document the expected enabled tasks.
- Add a wiring diagram for the exact final PSoC/PCB revision.
- Add photos of the assembled robot, PCB, and internal wiring.
- Add a demo video link or GIF near the top of the README.
- Add board-specific READMEs for `pcb/main`, `pcb/battery`, `pcb/power`, and `pcb/rotary-encoder`.
- Replace or clarify the inherited RGB camera capture code if the final system uses only the MLX90641 thermal sensor.
- Add automatic startup instructions using the included `be-more-agent.desktop` file or a systemd service.
- Add a calibration section for thermal human detection thresholds and servo angle limits.
- Add a final bill of materials with part numbers, power requirements, and wiring notes.
- Add screenshots of the telemetry dashboard and GUI.

---

## Acknowledgements and License Notes

- The BMO character is from *Adventure Time*. This is a fan-inspired academic prototype and is not affiliated with Cartoon Network, Warner Bros., or the original rights holders.
- `software/be-more-agent/` is based on the Be More Agent project and includes an MIT license file in that folder.
- The PSoC 6 firmware project includes Infineon/Cypress generated files and license text under `software/mcu/`.
- Altium project files, STL models, and team-specific integration code should be licensed explicitly before public release if the repository is shared outside the course/team context.

---

## Suggested Demo Script

1. Power on BMO and show the warmup face.
2. Say the wake word or press the encoder to begin listening.
3. Ask a normal conversational question and show a short spoken response.
4. Tilt BMO forward/backward and show the orientation-based face reaction.
5. Place a human hand/body near the thermal sensor and show the presence reaction.
6. Attach the cowboy or wizard RFID accessory and show the personality change.
7. Turn the rotary encoder to adjust volume.
8. Ask BMO to move or wave and show servo motion.
9. Open the telemetry dashboard to show live sensor state.
10. Conclude with the system architecture: Pi for intelligence/voice/UI, PSoC for real-time embedded sensing and control.
