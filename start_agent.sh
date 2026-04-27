#!/bin/bash
set -euo pipefail
export DISPLAY=:0

# Ensure ALSA "default" can reach PipeWire (and thus the Bluetooth speaker)
# when launched from a non-interactive shell (autostart, ssh, etc).
: "${XDG_RUNTIME_DIR:=/run/user/$(id -u)}"
export XDG_RUNTIME_DIR

# Suppress onnxruntime GPU-probe noise (Pi has no discrete GPU)
export ORT_LOGGING_LEVEL=3

source .venv/bin/activate

BASE_DIR="$(cd "$(dirname "$0")" && pwd)"
APP_DIR="$BASE_DIR/software/be-more-agent"

cd "$APP_DIR" || {
    echo "Could not enter $APP_DIR"
    exit 1
}

# Filter onnxruntime's GPU-probe noise from stderr (Pi has no discrete GPU).
exec python agent.py 2> >(grep -v "DiscoverDevicesForPlatform\|device_discovery" >&2)
