#!/bin/bash
set -euo pipefail

GREEN='\033[0;32m'
YELLOW='\033[1;33m'
RED='\033[0;31m'
NC='\033[0m'

echo -e "${GREEN}BMO Agent Setup${NC}"

# 1. System dependencies
echo -e "${YELLOW}[1/4] Installing system packages...${NC}"
sudo apt update
sudo apt install -y \
    python3-tk python3-dev \
    libasound2-dev portaudio19-dev \
    liblapack-dev libblas-dev \
    espeak-ng \
    cmake build-essential git

# 2. Create required directories
echo -e "${YELLOW}[2/4] Creating directories...${NC}"
mkdir -p software/be-more-agent/voices
mkdir -p software/be-more-agent/sounds/greeting_sounds
mkdir -p software/be-more-agent/sounds/thinking_sounds
mkdir -p software/be-more-agent/sounds/ack_sounds
mkdir -p software/be-more-agent/sounds/error_sounds
mkdir -p software/be-more-agent/faces/idle
mkdir -p software/be-more-agent/faces/listening
mkdir -p software/be-more-agent/faces/thinking
mkdir -p software/be-more-agent/faces/speaking
mkdir -p software/be-more-agent/faces/error
mkdir -p software/be-more-agent/faces/warmup

# 3. Python virtual environment and packages
echo -e "${YELLOW}[3/4] Setting up Python environment...${NC}"
if [ ! -d ".venv" ]; then
    python3 -m venv .venv
fi
source .venv/bin/activate
pip install --upgrade pip
pip install --force-reinstall --no-cache-dir sounddevice
pip install -r requirements.txt

# 4. Download voice and wake word models
echo -e "${YELLOW}[4/4] Downloading models...${NC}"

# Download both Amy and BMO voices
echo "Downloading voice models..."

AMY_MODEL="software/be-more-agent/voices/en_US-amy-medium.onnx"
if [ ! -f "$AMY_MODEL" ]; then
    echo "  Downloading Amy voice..."
    curl -L -o "$AMY_MODEL" \
        "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx"
    curl -L -o "${AMY_MODEL}.json" \
        "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/amy/medium/en_US-amy-medium.onnx.json"
else
    echo "  Amy voice already present."
fi

BMO_MODEL="software/be-more-agent/voices/bmo.onnx"
if [ ! -f "$BMO_MODEL" ]; then
    echo "  Downloading BMO voice..."
    curl -L -o "$BMO_MODEL" \
        "https://github.com/brenpoly/be-more-agent/releases/download/v1.0-voice/bmo.onnx"
    curl -L -o "${BMO_MODEL}.json" \
        "https://github.com/brenpoly/be-more-agent/releases/download/v1.0-voice/bmo.onnx.json"
else
    echo "  BMO voice already present."
fi

WAKE_WORD="software/be-more-agent/wakeword.onnx"
if [ ! -f "$WAKE_WORD" ]; then
    echo "Copying wake word model from installed openwakeword package..."
    OWW_MODEL=$(python3 -c "import openwakeword, os; print(os.path.join(os.path.dirname(openwakeword.__file__), 'resources/models/hey_jarvis_v0.1.onnx'))")
    cp "$OWW_MODEL" "$WAKE_WORD"
    echo "Wake word model ready."
else
    echo "Wake word model already present."
fi

echo -e "${GREEN}Setup complete! Run ./start_agent.sh to start.${NC}"
