# BMO Desk Companion

An interactive desk companion inspired by BMO from *Adventure Time*, built as an embedded systems prototype with a Raspberry Pi, a PSoC 6 MCU, custom PCBs, a 3D printed body, animated faces, voice interaction, and sensor-driven personalities.

BMO listens for "Hey BMO", raises its arms, answers through a custom voice pipeline, reacts to nearby people with a thermal camera, changes personality based on RFID hats, reports motion/orientation from an IMU, and exposes live telemetry through a desktop GUI and web dashboard.

> This is a non-commercial academic fan project. It is not affiliated with, endorsed by, or sponsored by Cartoon Network or Warner Bros. Discovery.

## Demo

[![Final demo video](assets/final_demo_thumbnail.png)](https://www.youtube.com/watch?v=zmJXvIlvboI)

[Watch the final demo on YouTube](https://www.youtube.com/watch?v=zmJXvIlvboI)

A local copy is also included at [assets/final_demo.mp4](assets/final_demo.mp4).

## Project Highlights

- Voice interaction with OpenWakeWord, Whisper speech-to-text, an Anthropic language model, and Piper text-to-speech.
- Animated Raspberry Pi display with reactive BMO face states.
- PSoC 6 firmware for IMU orientation, RFID hat detection, thermal human detection, rotary encoder input, servo arm movement, BLE, and serial telemetry.
- Custom PCB set for the main electronics, power distribution, RFID reader, thermal camera, and rotary encoder.
- 3D printed enclosure and accessories in `3D/`.
- Laptop control center and browser dashboard for live sensor visibility.

## Hardware Gallery

### Main PCB

![Main PCB](assets/pcb_main.png)

The main board routes the PSoC 6 connections for the thermal camera, IMU, RFID reader, rotary encoder, speaker/amplifier path, and servo control.

### Supporting PCBs

#### Power PCB

![Power PCB](assets/pcb_power.png)

The power board distributes power to the main PCB and servos, with voltage monitoring for bring-up/debug.

#### RFID PCB

![RFID PCB](assets/pcb_rfid.png)

The RFID board reads accessory tags so the Raspberry Pi can switch BMO's personality.

#### Rotary Encoder PCB

![Rotary Encoder PCB](assets/pcb_mini_re.png)

The rotary encoder board provides a physical volume/control input.

#### Thermal Camera PCB

![Thermal Camera PCB](assets/pcb_mini_thermal.png)

The thermal camera board supports human presence detection without a normal RGB camera.

## Software Preview

![Telemetry GUI](assets/GUI.png)

The desktop GUI can monitor live telemetry from the Raspberry Pi over HTTP and can also connect directly to the PSoC BLE service for close-range debug/control workflows.

## System Architecture

### Hardware Architecture

![Hardware architecture diagram](assets/hardware_architecture.png)

### Software And Telemetry Flow

```mermaid
flowchart TD
    User[User] -->|Hey BMO / speech| Pi[Raspberry Pi 5]

    Pi --> Face[Animated face UI]
    Pi --> Voice[Wake word, STT, LLM, TTS]
    Pi --> Behavior[Behavior manager]
    Pi --> Telemetry[HTTP telemetry server]

    Pi <-->|USB serial telemetry| PSoC[PSoC 6 MCU]

    PSoC --> IMU[IMU orientation]
    PSoC --> Thermal[MLX90641 thermal presence]
    PSoC --> RFID[RC522 RFID hats]
    PSoC --> Encoder[Rotary encoder]
    PSoC --> Servos[Servo arms]
    PSoC --> BLE[BLE debug service]

    PSoC --> PCBs[Custom PCB stack]
    PCBs --> Body[3D printed BMO body]
```

## Behavior Model

| Input | BMO response |
| --- | --- |
| Wake word: "Hey BMO" | Raises arms and starts listening |
| Upright IMU orientation | Awake mode |
| Flat orientation | Sleeping mode |
| Forward/back tilted about 45 degrees | Stressed mode |
| Thermal human detected | Happy/present face state |
| No human detected | Sad/idle face state |
| RFID hat scanned | Switches personality, such as default, cowboy, or wizard/witch-style modes |
| Rotary encoder | Adjusts output volume |

## Repository Layout

```text
.
|-- 3D/                     # STL files for the body, arms, buttons, legs, and accessories
|-- assets/                 # README images and final demo video
|-- pcb/                    # Altium PCB projects for main, power, battery, and mini boards
|-- software/
|   |-- be-more-agent/      # Raspberry Pi voice agent, face UI, and behavior manager
|   |-- gui/                # Laptop GUI, BLE tools, and browser dashboard asset
|   |-- mcu/                # PSoC 6 ModusToolbox firmware
|   `-- raspberry-pi/       # Python client and smoke tests for the PSoC serial protocol
|-- requirements.txt
|-- setup.sh
`-- start_agent.sh
```

## Hardware

Core components:

- Raspberry Pi 5 with microphone, speaker, and display.
- Infineon PSoC 6 development board.
- Custom main PCB, power PCB, RFID PCB, thermal camera PCB, and rotary encoder PCB.
- MLX90641 thermal camera for human presence.
- IMU for sleep/awake/stress orientation states.
- RC522 RFID reader for accessory/personality detection.
- Rotary encoder for volume control.
- Servo motors for arm movement.
- 3D printed BMO enclosure and accessories.

## Quick Start

### Raspberry Pi agent

```bash
./setup.sh
cp software/be-more-agent/.env.example software/be-more-agent/.env
```

Add your Anthropic API key to `software/be-more-agent/.env`, then start the agent:

```bash
./start_agent.sh
```

The behavior manager serves telemetry on port `8765` when enabled in `software/be-more-agent/config.json`.

```text
http://<raspberry-pi-ip>:8765/dashboard
http://<raspberry-pi-ip>:8765/state
http://<raspberry-pi-ip>:8765/api/logs
```

### PSoC 6 firmware

Open `software/mcu/` in ModusToolbox, install dependencies, build, and program the board:

```bash
cd software/mcu
make getlibs
make build
make program
```

Connect the Raspberry Pi to the PSoC 6 KitProg3 USB-UART bridge. The Pi client defaults to `/dev/ttyACM0`.

```bash
python3 software/raspberry-pi/test_link.py --basic /dev/ttyACM0
```

Some firmware tasks are intentionally easy to enable/disable during bring-up. If a sensor is not reporting, check the initialization calls in `software/mcu/main.c` and the relevant driver under `software/mcu/source/app_hw/`.

### Laptop GUI

```bash
python3 -m pip install bleak
MAI_TELEMETRY_URL=http://<raspberry-pi-ip>:8765/state python3 software/gui/GUI_Final.py
```

The GUI polls the Raspberry Pi telemetry endpoint. BLE is optional and is mainly useful for nearby PSoC debug workflows.

## PSoC Serial Protocol

The Raspberry Pi talks to the PSoC over a line-oriented UART protocol. Commands return either:

```text
OK
OK key=value key=value
ERR reason
```

## Status

This repository represents an academic prototype. The repo contains working software, firmware modules, board designs, 3D models, and demo assets, but exact bring-up steps may depend on the hardware revision, serial port name, connected peripherals, and which firmware tasks are enabled in `main.c`.

## Credits

This project builds on two open-source BMO companion projects:

- [brenpoly/be-more-agent](https://github.com/brenpoly/be-more-agent): used as the base Raspberry Pi voice agent project.
- [moorew/be-more-hailo](https://github.com/moorew/be-more-hailo): used as the source/inspiration for the BMO face assets.

## Team

Project by Reema Ibrahim, Lydia Malen, Charlie Harrington, and Kenneth Oh.
