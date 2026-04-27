#!/usr/bin/env python3
"""Test TTS (speaking) without using Claude API."""

import subprocess
import os
import sys
import json
from piper import PiperVoice

os.chdir(os.path.dirname(__file__))

# Load config to get voice model
with open("config.json") as f:
    config = json.load(f)
    voice_model_path = config.get("voice_model", "voices/en_US-amy-medium.onnx")

print(f"[TEST] Loading voice model: {voice_model_path}")
try:
    voice = PiperVoice.load(voice_model_path)
    print(f"[OK] Voice loaded. Sample rate: {voice.config.sample_rate} Hz")
except Exception as e:
    print(f"[FAIL] Could not load voice: {e}")
    sys.exit(1)

output_device = "default"
test_phrases = [
    "Hello! I am BMO.",
    "I am happy to meet you!",
    "What would you like to do?",
]

for phrase in test_phrases:
    print(f"\n[SPEAK] '{phrase}'")
    try:
        rate = voice.config.sample_rate
        # Buffer entire audio first to avoid underruns
        audio_buffer = b""
        for chunk in voice.synthesize(phrase):
            audio_buffer += chunk.audio_int16_bytes

        aplay = subprocess.Popen(
            ["aplay", "-q", "-D", output_device, "-f", "S16_LE", "-r", str(rate), "-c", "1"],
            stdin=subprocess.PIPE,
            stderr=subprocess.PIPE,
            stdout=subprocess.DEVNULL,
        )

        aplay.stdin.write(audio_buffer)
        aplay.stdin.close()
        rc = aplay.wait()

        if rc == 0:
            print(f"[OK] Played successfully")
        else:
            err = aplay.stderr.read().decode().strip() if aplay.stderr else ""
            print(f"[ERROR] aplay returned {rc}: {err}")
    except Exception as e:
        print(f"[ERROR] {e}")

print("\n[TEST] Done!")
