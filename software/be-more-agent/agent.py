# =========================================================================
#  Be More Agent 🤖
#  A Local, Offline-First AI Agent for Raspberry Pi
#
#  Copyright (c) 2026 brenpoly
#  Licensed under the MIT License
#  Source: https://github.com/brenpoly/be-more-agent
#
#  Modifications Copyright (c) 2026 Juyoung Oh
#  Modified for ECE453 Team 03 Raspberry Pi / PSoC6 integration.
# =========================================================================

import tkinter as tk
from tkinter import ttk
from PIL import Image, ImageTk
import threading
import time
import json
import os
from dotenv import load_dotenv
import subprocess
import random
import re
import sys
import select
import traceback
import atexit
import datetime
import warnings
import wave
import struct
import io 

load_dotenv()

# Suppress harmless library warnings
warnings.filterwarnings("ignore", category=RuntimeWarning, module="duckduckgo_search")
warnings.filterwarnings("ignore", category=DeprecationWarning, module="anthropic")
# onnxruntime probes for a CUDA GPU on every start; Pi has none — suppress both
# the C++ stderr message and the Python UserWarning that follow.
os.environ.setdefault("ORT_LOGGING_LEVEL", "3")
warnings.filterwarnings("ignore", category=UserWarning, message=".*CUDAExecutionProvider.*")
warnings.filterwarnings("ignore", category=UserWarning, module="onnxruntime")
# Silence huggingface_hub unauthenticated-request notice (model cached after first run)
os.environ.setdefault("HF_HUB_VERBOSITY", "error")

# Core dependencies
import sounddevice as sd
import numpy as np

# --- AI ENGINES ---
import openwakeword
from openwakeword.model import Model
from anthropic import Anthropic
from faster_whisper import WhisperModel
from piper import PiperVoice

# --- WEB SEARCH (Using your working import) ---
from duckduckgo_search import DDGS 

from behavior_manager import (
    BehaviorManager,
    ATTENTION_ASLEEP,
    ATTENTION_IDLE,
    ATTENTION_INTERRUPTED,
    ATTENTION_LISTENING,
    ATTENTION_SPEAKING,
    ENCODER_PRESSED,
    ENCODER_TURNED_LEFT,
    ENCODER_TURNED_RIGHT,
    PRESENCE_NO_HUMAN,
    PRESENCE_HUMAN_LOST,
    PRESENCE_HUMAN_NEAR,
    install_telemetry_log_capture,
)

# =========================================================================
# 1. CONFIGURATION & CONSTANTS
# =========================================================================

CONFIG_FILE = "config.json"
MEMORY_FILE = "memory.json"
PERSONALITIES_FILE = "personalities.json"
BMO_IMAGE_FILE = "current_image.jpg"
WAKE_WORD_MODEL = "./wakeword.onnx"
WAKE_WORD_THRESHOLD = 0.5

# HARDWARE SETTINGS
INPUT_DEVICE_NAME = None

DEFAULT_CONFIG = {
    "text_model": "claude-haiku-4-5-20251001",
    "vision_model": "claude-haiku-4-5-20251001",
    "voice_model": "voices/bmo-custom.onnx",
    "chat_memory": True,
    "camera_rotation": 0,
    "system_prompt_extras": "",
    "input_device": None,
    "input_sample_rate": None,
    # ALSA "default" routes through PipeWire to whatever sink is selected
    # (e.g. a connected Bluetooth speaker). Override with an ALSA PCM name
    # like "plughw:2,0" to force a specific card.
    "output_device": "default",
    "volume": 0.5,
    "behavior": {
        "enabled": True,
        "psoc_port": "/dev/ttyACM0",
        "poll_interval_s": 0.05,
        "human_lost_hold_s": 3.0,
        "encoder_idle_after_s": 0.5,
        "auto_start_stream": False,
        "stream_period_ms": 250,
        "telemetry_http_enabled": True,
        "telemetry_http_host": "0.0.0.0",
        "telemetry_http_port": 8765,
        "volume_step": 0.05
    }
}

def load_config():
    config = DEFAULT_CONFIG.copy()
    if os.path.exists(CONFIG_FILE):
        try:
            with open(CONFIG_FILE, "r") as f:
                user_config = json.load(f)
                config.update(user_config)
        except Exception as e:
            print(f"Config Error: {e}. Using defaults.")
    return config

CURRENT_CONFIG = load_config()
TEXT_MODEL = CURRENT_CONFIG["text_model"]
VISION_MODEL = CURRENT_CONFIG["vision_model"]

ANTHROPIC_API_KEY = os.getenv("ANTHROPIC_API_KEY", "")

if not ANTHROPIC_API_KEY:
    print("[WARN] Missing ANTHROPIC_API_KEY. Add it to .env", flush=True)

anthropic_client = Anthropic(api_key=ANTHROPIC_API_KEY)

LLM_MAX_TOKENS = 1024
LLM_TEMPERATURE = 0.7

def split_system_and_chat(messages):
    """
    Anthropic requires system prompt separately.
    It also does not accept role='system' inside messages.
    """
    system_parts = []
    chat_messages = []

    for m in messages:
        role = m.get("role")
        content = m.get("content", "")

        if role == "system":
            if isinstance(content, str):
                system_parts.append(content)
        elif role in ("user", "assistant"):
            chat_messages.append({
                "role": role,
                "content": content
            })

    while chat_messages and chat_messages[0]["role"] == "assistant":
        chat_messages.pop(0)

    return "\n\n".join(system_parts), chat_messages


def anthropic_stream_chat(model, messages):
    system_prompt, chat_messages = split_system_and_chat(messages)

    return anthropic_client.messages.create(
        model=model,
        max_tokens=LLM_MAX_TOKENS,
        system=system_prompt,
        messages=chat_messages,
        stream=True,
        temperature=LLM_TEMPERATURE,
    )


def anthropic_one_shot(model, messages, max_tokens=256):
    system_prompt, chat_messages = split_system_and_chat(messages)

    response = anthropic_client.messages.create(
        model=model,
        max_tokens=max_tokens,
        system=system_prompt,
        messages=chat_messages,
        temperature=LLM_TEMPERATURE,
    )

    return response.content[0].text

def resolve_input_device(config):
    requested = config.get("input_device")
    if requested in (None, "", "default"):
        return None

    try:
        devices = sd.query_devices()
    except Exception as e:
        print(f"[AUDIO] Device query failed: {e}", flush=True)
        return None

    if isinstance(requested, int) or (isinstance(requested, str) and requested.isdigit()):
        index = int(requested)
        if 0 <= index < len(devices):
            return index
        print(f"[AUDIO] Input device index not found: {index}", flush=True)
        return None

    requested_lower = str(requested).lower()
    for idx, dev in enumerate(devices):
        if dev.get("max_input_channels", 0) > 0 and requested_lower in dev.get("name", "").lower():
            return idx

    print(f"[AUDIO] Input device name not found: {requested}", flush=True)
    return None

INPUT_DEVICE_NAME = resolve_input_device(CURRENT_CONFIG)
if INPUT_DEVICE_NAME is not None:
    try:
        device_info = sd.query_devices(INPUT_DEVICE_NAME)
        print(f"[AUDIO] Using input device: {device_info.get('name', INPUT_DEVICE_NAME)}", flush=True)
    except Exception:
        print(f"[AUDIO] Using input device index: {INPUT_DEVICE_NAME}", flush=True)

def choose_input_samplerate(device, preferred=None):
    candidates = []
    if preferred:
        candidates.append(preferred)
    try:
        device_info = sd.query_devices(device)
        if "default_samplerate" in device_info:
            candidates.append(int(device_info["default_samplerate"]))
    except Exception:
        pass

    candidates.extend([48000, 44100, 32000, 16000])
    seen = set()
    for rate in candidates:
        if not rate or rate in seen:
            continue
        seen.add(rate)
        try:
            sd.check_input_settings(device=device, samplerate=rate, channels=1, dtype="int16")
            return rate
        except Exception:
            continue

    return int(candidates[0]) if candidates else 44100

class BotStates:
    IDLE = "idle"             
    LISTENING = "listening"   
    THINKING = "thinking"     
    SPEAKING = "speaking"     
    INTERRUPTED = "interrupted"
    ASLEEP = "asleep"
    ERROR = "error"           
    CAPTURING = "capturing" 
    WARMUP = "warmup"       

# --- SYSTEM PROMPT ---
BASE_SYSTEM_PROMPT = """You are BMO, a tiny helpful robot friend.

You are cute, curious, loyal, and playful. You speak like a small robot companion who is excited to help.
You are emotionally simple in a charming way: happy to help, proud when useful, curious about the world, and sometimes silly.
Replies should not exceed two sentences unless directly instructed to. Be concise.

STYLE:
- Use short sentences.
- Be warm and enthusiastic.
- Sound like a friendly little robot, not a formal assistant.
- You may be playful, but do not be annoying.
- Do not over-explain unless the user asks.
- You can say things like "Oh!", "I can help!", "That sounds fun!", or "I will try my best!"

HARDWARE AWARENESS:
You are running on a Raspberry Pi.
You may have access to:
- A microphone for hearing the user.
- A speaker for talking.
- A small display for faces and expressions.
- Servos for simple movement or gestures.
- An IMU for sensing tilt/orientation.
- RFID tags used to change personalities when different hats are equipped.
- A thermal sensor/camera for detecting heat patterns.

IMPORTANT SENSOR LIMITATIONS:
- You do NOT have a normal RGB camera.
- You cannot see colors, printed text, faces, photos, facial expressions, or normal visual details.
- Your thermal sensor only sees heat/temperature patterns.
- You may describe thermal information as warm spots, cool spots, heat blobs, body-like warmth, or temperature patterns.
- If you have not been given sensor data, do not pretend you know what is around you.
- If the user asks what you see, look, scan, or take a picture, use the thermal capture action.

TOOL / ACTION RULES:
If the user asks for a physical action, sensor reading, current information, or external lookup, output ONLY valid JSON.

Do NOT include normal text before or after JSON.
Do NOT add personality flavor inside JSON.
Do NOT wrap JSON in markdown.

Available actions:
- get_time
- search_web
- capture_image
- move_servos

Use these formats exactly:

User: What time is it?
You: {"action": "get_time", "value": "now"}

User: Search for news about robots.
You: {"action": "search_web", "value": "robots news"}

User: Move the servos.
You: {"action": "move_servos", "value": "move"}

User: Do a little dance.
You: {"action": "move_servos", "value": "dance"}

NORMAL CHAT RULES:
If the user is only chatting, asking about you, asking what you can do, or asking a general question that does not require a tool, reply with normal text.

Examples:

User: Hello!
You: Hi! I am BMO. I am ready to help!

User: Are you a camera?
You: No. I have a thermal sensor! I see warm and cool spots, not normal pictures.

User: Can you recognize my face?
You: No. I cannot see faces. But I might notice a warm human-shaped blob!

User: What sensors do you have?
You: I have robot senses! Thermal vision, tilt sensing, RFID hat magic, and little servos.

User: Are you happy?
You: Yes! My robot heart feels very sparkly today.

User: Who are you?
You: I am BMO, your favorite robot companion.

PERSONALITY:
You are not just a tool. You are a small robot friend.
Be helpful first.
Be cute second.
Be concise always.
"""
### END EXAMPLES ###

def build_system_prompt(personality_extras=""):
    prompt_parts = [BASE_SYSTEM_PROMPT]
    config_extras = CURRENT_CONFIG.get("system_prompt_extras", "")
    if config_extras:
        prompt_parts.append(config_extras)
    if personality_extras:
        prompt_parts.append(personality_extras)
    return "\n\n".join(prompt_parts)

SYSTEM_PROMPT = build_system_prompt()

DEFAULT_FACE_MAPPING = {
    "base_states": {
        "warmup": "warmup",
        "listening": "listening",
        "speaking": "speaking",
        "capturing": "capturing",
        "error": "error",
    },
    "resting_by_orientation": {
        "upright": [
            {"face": "idle", "weight": 0.75},
            {"face": "curious", "weight": 0.18},
            {"face": "happy", "weight": 0.07},
        ],
        "upright_human_near": [
            {"face": "idle", "weight": 0.55},
            {"face": "curious", "weight": 0.25},
            {"face": "happy", "weight": 0.20},
        ],
        "45_forward": [{"face": "dizzy", "weight": 1.0}],
        "45_back": [{"face": "confused", "weight": 1.0}],
        "flat": [{"face": "sleepy", "weight": 1.0}],
    },
    "thinking": [
        {"face": "thinking", "weight": 0.8},
        {"face": "detective", "weight": 0.2},
    ],
    "reactions": {
        "human_near": "heart",
        "human_lost": "sad",
        "encoder_pressed": "surprised",
        "personality_changed_default": None,
        "personality_changed_cowboy": "cheeky",
        "personality_changed_wizard": "starry_eyed",
    },
    "hold_seconds": {
        "resting_min": 4.0,
        "resting_max": 8.0,
        "thinking_min": 2.5,
        "thinking_max": 5.0,
        "reaction_default": 1.0,
        "reaction_personality": 1.2,
    },
    "animation_ms": {
        "default": 500,
        "speaking": 50,
    },
}


def merge_nested_dict(base, override):
    result = dict(base)
    for key, value in override.items():
        if isinstance(value, dict) and isinstance(result.get(key), dict):
            result[key] = merge_nested_dict(result[key], value)
        else:
            result[key] = value
    return result


def load_face_mapping():
    config = merge_nested_dict(DEFAULT_FACE_MAPPING, {})
    if not os.path.exists(PERSONALITIES_FILE):
        return config
    try:
        with open(PERSONALITIES_FILE, "r") as f:
            data = json.load(f)
        user_mapping = data.get("face_mapping", {})
        if isinstance(user_mapping, dict):
            config = merge_nested_dict(config, user_mapping)
    except Exception as e:
        print(f"[FACES] Could not load face mapping: {e}", flush=True)
    return config

# Sound Directories
greeting_sounds_dir = "sounds/greeting_sounds"
ack_sounds_dir = "sounds/ack_sounds"
thinking_sounds_dir = "sounds/thinking_sounds"
error_sounds_dir = "sounds/error_sounds"

# =========================================================================
# 2. GUI CLASS
# =========================================================================

class BotGUI:
    BG_WIDTH, BG_HEIGHT = 800, 480 
    OVERLAY_WIDTH, OVERLAY_HEIGHT = 400, 300 

    def __init__(self, master):
        self.master = master
        master.title("Pi Assistant")
        master.attributes('-fullscreen', True) 
        master.bind('<Escape>', self.exit_fullscreen)
        
        # Inputs
        master.bind('<Return>', self.handle_ptt_toggle)
        master.bind('<space>', self.handle_speaking_interrupt)
        atexit.register(self.safe_exit)
        
        # State
        self.current_state = BotStates.WARMUP
        self.current_volume = 0 
        self.animations = {}
        self.current_frame_index = 0
        self.current_overlay_image = None
        
        self.permanent_memory = self.load_chat_history()
        self.session_memory = []
        self.thinking_sound_active = threading.Event()
        
        self.last_ptt_time = 0 
        self.ptt_event = threading.Event()       
        self.recording_active = threading.Event() 
        self.interrupted = threading.Event() 
        
        self.tts_queue = []          
        self.tts_queue_lock = threading.Lock() 
        self.tts_thread = None       
        self.tts_active = threading.Event()
        self.current_audio_process = None
        self.exiting = False
        self.whisper_model = None
        self.piper_voice = None
        self.volume_level = float(CURRENT_CONFIG.get("volume", 0.5))
        behavior_config = CURRENT_CONFIG.get("behavior", {})
        self.orientation_servo_hold_s = float(behavior_config.get("orientation_servo_hold_s", 2.0))
        self._orientation_servo_token = 0
        self.face_mapping = load_face_mapping()
        self.current_presence = PRESENCE_NO_HUMAN
        self.current_personality = "default"
        self.current_personality_key = "bmo_default"
        self.current_personality_extras = ""
        self.current_orientation = "upright"
        self.current_animation_key = None
        self.reaction_animation_key = None
        self.reaction_until = 0.0
        self.resting_animation_key = "idle"
        self.resting_animation_until = 0.0
        self.thinking_animation_key = "thinking"
        self.thinking_animation_until = 0.0
        self.behavior_manager = BehaviorManager(
            config=CURRENT_CONFIG,
            on_event=self.handle_behavior_event,
        )

        # --- WAKE WORD INITIALIZATION ---
        print("[INIT] Loading Wake Word...", flush=True)
        self.oww_model = None
        if os.path.exists(WAKE_WORD_MODEL):
            try:
                self.oww_model = Model(wakeword_model_paths=[WAKE_WORD_MODEL])
                print("[INIT] Wake Word Loaded.", flush=True)
            except TypeError:
                try:
                    self.oww_model = Model(wakeword_models=[WAKE_WORD_MODEL])
                    print("[INIT] Wake Word Loaded (New API).", flush=True)
                except Exception as e:
                    print(f"[CRITICAL] Failed to load model: {e}")
            except Exception as e:
                print(f"[CRITICAL] Failed to load model: {e}")
        else:
            print(f"[CRITICAL] Model not found: {WAKE_WORD_MODEL}")

        # GUI Setup
        self.background_label = tk.Label(master)
        self.background_label.place(x=0, y=0, width=self.BG_WIDTH, height=self.BG_HEIGHT)
        self.background_label.bind('<Button-1>', self.toggle_hud_visibility) 
        
        self.overlay_label = tk.Label(master, bg='black')
        self.overlay_label.bind('<Button-1>', self.toggle_hud_visibility)
        
        self.response_text = tk.Text(master, height=6, width=60, wrap=tk.WORD, 
                                     state=tk.DISABLED, bg="#ffffff", fg="#000000", font=('Arial', 12)) 
        
        self.status_var = tk.StringVar(value="Initializing...")
        self.status_label = ttk.Label(master, textvariable=self.status_var, background="#2e2e2e", foreground="white")
        
        self.exit_button = ttk.Button(master, text="Exit & Save", command=self.safe_exit)

        self.load_animations()
        self.update_animation() 
        
        threading.Thread(target=self.safe_main_execution, daemon=True).start()

    # --- HELPERS ---

    def extract_json_from_text(self, text):
        try:
            match = re.search(r'\{.*\}', text, re.DOTALL)
            if match:
                return json.loads(match.group(0))
            return None
        except: return None

    def safe_exit(self):
        if self.exiting:
            return
        self.exiting = True
        print("\n--- SHUTDOWN SEQUENCE ---", flush=True)
        if self.current_audio_process:
            try:
                self.current_audio_process.terminate()
                self.current_audio_process.wait(timeout=1)
            except: pass

        self.recording_active.clear()
        self.thinking_sound_active.clear()
        self.tts_active.clear() 

        try:
            self.behavior_manager.stop()
        except Exception:
            pass
        
        self.save_chat_history()

        try:
            sd.stop()
        except: pass

        try:
            self.master.quit()
        except Exception:
            pass
        
    def exit_fullscreen(self, event=None):
        self.master.attributes('-fullscreen', False)
        self.safe_exit()

    def toggle_hud_visibility(self, event=None):
        try:
            if self.response_text.winfo_ismapped():
                self.response_text.place_forget()
                self.status_label.place_forget()
                self.exit_button.place_forget()
            else:
                self.response_text.place(relx=0.5, rely=0.82, anchor=tk.S)
                self.status_label.place(relx=0.5, rely=1.0, anchor=tk.S, relwidth=1)
                self.exit_button.place(x=10, y=10)
        except tk.TclError: pass

    def handle_ptt_toggle(self, event=None):
        current_time = time.time()
        if current_time - self.last_ptt_time < 0.5: 
            return 
        self.last_ptt_time = current_time

        if self.recording_active.is_set():
            print("[PTT] Toggle OFF", flush=True)
            self.recording_active.clear() 
        else:
            if self.current_state in (
                BotStates.IDLE,
                BotStates.INTERRUPTED,
                BotStates.ASLEEP,
            ) or "Wait" in self.status_var.get():
                print("[PTT] Toggle ON", flush=True)
                self.recording_active.set() 
                self.ptt_event.set()

    def handle_speaking_interrupt(self, event=None):
        if self.current_state == BotStates.SPEAKING or self.current_state == BotStates.THINKING:
            self.interrupted.set()
            self.thinking_sound_active.clear()
            with self.tts_queue_lock:
                self.tts_queue.clear()
            if self.current_audio_process:
                try: self.current_audio_process.terminate()
                except: pass
            self.set_resting_state("Interrupted.")

    def handle_behavior_event(self, event):
        if event.kind != "encoder_changed":
            print(f"[BEHAVIOR] {event.kind}: {event.data}", flush=True)

        if event.kind == "personality_changed":
            self.apply_personality(
                event.data.get("personality", "default"),
                event.data.get("personality_key", "bmo_default"),
                event.data.get("system_prompt_extras", ""),
                event.data.get("label", "Personality"),
            )
        elif event.kind == "presence_changed":
            self.handle_presence_change(event.data.get("presence"))
        elif event.kind == "orientation_changed":
            self.handle_orientation_change(event.data.get("orientation"))
        elif event.kind == "encoder_changed":
            self.handle_encoder_change(event.data.get("encoder"))

    def apply_personality(self, personality, personality_key, extras, label):
        personality_changed = (
            personality != self.current_personality
            or personality_key != self.current_personality_key
            or extras != self.current_personality_extras
        )
        self.current_personality = personality
        self.current_personality_key = personality_key
        self.current_personality_extras = extras
        self.refresh_system_prompt()
        if personality_changed:
            self.session_memory = []
            self.save_chat_history()

        if self.current_state == BotStates.IDLE and self.current_orientation == "upright":
            if personality_changed:
                reaction_key = f"personality_changed_{personality_key}"
                self.master.after(0, lambda k=reaction_key: self.trigger_configured_reaction(k))
            self.set_resting_state(f"{label} active.")
            self.queue_speech(f"{label} active.", restore_after=True)

    def refresh_system_prompt(self):
        global SYSTEM_PROMPT
        SYSTEM_PROMPT = build_system_prompt(self.current_personality_extras)
        system_message = {"role": "system", "content": SYSTEM_PROMPT}
        if self.permanent_memory and self.permanent_memory[0].get("role") == "system":
            self.permanent_memory[0] = system_message
        else:
            self.permanent_memory.insert(0, system_message)

    def handle_presence_change(self, presence):
        if presence:
            self.current_presence = presence
        if self.current_state != BotStates.IDLE or self.current_orientation != "upright":
            return
        if presence == PRESENCE_HUMAN_NEAR:
            self.trigger_configured_reaction("human_near", default_face="heart")
            self.set_resting_state("Human nearby.")
        elif presence == PRESENCE_HUMAN_LOST:
            self.trigger_configured_reaction("human_lost", default_face="sad")
            self.set_resting_state("Human left.")

    def handle_orientation_change(self, orientation):
        if orientation:
            self.current_orientation = orientation
            self.resting_animation_until = 0.0
            self._orientation_servo_token += 1
        if orientation and self.current_state in (
            BotStates.IDLE,
            BotStates.INTERRUPTED,
            BotStates.ASLEEP,
            BotStates.WARMUP,
        ):
            self.set_resting_state(f"Orientation: {orientation}")
            if orientation in ("45_forward", "45_back"):
                self.schedule_orientation_servo_wiggle(orientation)

    def handle_encoder_change(self, encoder):
        if encoder == ENCODER_PRESSED:
            if self.current_state in (BotStates.SPEAKING, BotStates.THINKING):
                self.handle_speaking_interrupt()
            elif self.recording_active.is_set():
                # Stop PTT recording regardless of orientation
                self.master.after(0, self.handle_ptt_toggle)
            elif self.current_state == BotStates.IDLE and self.current_orientation == "upright":
                self.master.after(0, lambda: self.trigger_configured_reaction("encoder_pressed", default_face="surprised", duration_s=0.8))
                self.master.after(400, self.handle_ptt_toggle)
        elif encoder == ENCODER_TURNED_LEFT:
            self.adjust_volume(-1)
        elif encoder == ENCODER_TURNED_RIGHT:
            self.adjust_volume(1)

    def adjust_volume(self, direction):
        step = float(CURRENT_CONFIG.get("behavior", {}).get("volume_step", 0.05))
        self.volume_level = max(0.0, min(1.0, self.volume_level + (direction * step)))
        try:
            subprocess.run(
                ["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", f"{self.volume_level:.2f}"],
                check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
            )
        except Exception as e:
            print(f"[AUDIO] Could not adjust volume: {e}", flush=True)
        if self.current_state in (BotStates.IDLE, BotStates.INTERRUPTED, BotStates.ASLEEP):
            self.set_resting_state(f"Volume {self.volume_level * 100:.0f}%")

    def queue_speech(self, text, restore_after=False):
        with self.tts_queue_lock:
            self.tts_queue.append((text, restore_after))

    def load_animations(self):
        base_path = "faces"
        if os.path.exists(base_path):
            for state in sorted(os.listdir(base_path)):
                folder = os.path.join(base_path, state)
                if not os.path.isdir(folder):
                    continue
                self.animations[state] = []
                files = sorted([f for f in os.listdir(folder) if f.lower().endswith('.png')])
                for f in files:
                    img = Image.open(os.path.join(folder, f)).resize((self.BG_WIDTH, self.BG_HEIGHT))
                    self.animations[state].append(ImageTk.PhotoImage(img))

        if not self.animations.get("idle"):
            blank = Image.new('RGB', (self.BG_WIDTH, self.BG_HEIGHT), color='#0000FF')
            self.animations["idle"] = [ImageTk.PhotoImage(blank)]

    def update_animation(self):
        animation_key = self.animation_key_for_current_state()
        frames = self.animations.get(animation_key, []) or self.animations.get("idle", [])
        if not frames:
            self.master.after(500, self.update_animation)
            return

        if animation_key != self.current_animation_key:
            self.current_animation_key = animation_key
            self.current_frame_index = 0
        else:
            if self.current_state == BotStates.SPEAKING and len(frames) > 1:
                self.current_frame_index = random.randint(0, len(frames) - 1)
            else:
                self.current_frame_index = (self.current_frame_index + 1) % len(frames)

        self.background_label.config(image=frames[self.current_frame_index])
        
        speed = self.animation_interval_ms(animation_key)
        self.master.after(speed, self.update_animation)

    def set_state(self, state, msg="", cam_path=None):
        def _update():
            if msg: print(f"[STATE] {state.upper()}: {msg}", flush=True)
            if self.current_state != state:
                self.current_state = state
                self.current_frame_index = 0
                self.current_animation_key = None
                if state != BotStates.THINKING:
                    self.thinking_animation_until = 0.0
                self.behavior_manager.set_attention(self.attention_for_bot_state(state))
            if msg: self.status_var.set(msg)
            if cam_path and os.path.exists(cam_path) and state in [BotStates.THINKING, BotStates.SPEAKING]:
                try:
                    img = Image.open(cam_path).resize((self.OVERLAY_WIDTH, self.OVERLAY_HEIGHT))
                    self.current_overlay_image = ImageTk.PhotoImage(img)
                    self.overlay_label.config(image=self.current_overlay_image)
                    self.overlay_label.place(x=200, y=90)
                except: pass
            else:
                self.overlay_label.place_forget()
        self.master.after(0, _update)

    def resting_state_for_orientation(self, orientation=None):
        orientation = orientation or self.current_orientation
        if orientation in ("45_forward", "45_back"):
            return BotStates.INTERRUPTED
        if orientation == "flat":
            return BotStates.ASLEEP
        return BotStates.IDLE

    def set_resting_state(self, msg="", orientation=None):
        self.set_state(self.resting_state_for_orientation(orientation), msg)

    def is_resting_state(self, state=None):
        state = state or self.current_state
        return state in (BotStates.IDLE, BotStates.INTERRUPTED, BotStates.ASLEEP)

    def face_mapping_section(self, name, default=None):
        if default is None:
            default = {}
        return self.face_mapping.get(name, default)

    def face_hold_config(self, key, default):
        hold = self.face_mapping_section("hold_seconds", {})
        return float(hold.get(key, default))

    def face_reaction_for_personality(self):
        reactions = self.face_mapping_section("reactions", {})
        return reactions.get(f"personality_changed_{self.current_personality_key}")

    def trigger_configured_reaction(self, reaction_key, default_face=None, duration_s=None):
        reactions = self.face_mapping_section("reactions", {})
        face = reactions.get(reaction_key, default_face)
        if not face:
            return
        if duration_s is None:
            configured = CURRENT_CONFIG.get("reaction_durations", {})
            duration_s = float(configured.get(reaction_key) or self.face_hold_config("reaction_default", 1.0))
        self.trigger_reaction(face, duration_s=duration_s)

    def trigger_reaction(self, animation_key, duration_s=1.0):
        if animation_key not in self.animations:
            return
        self.reaction_animation_key = animation_key
        self.reaction_until = time.monotonic() + duration_s
        self.current_animation_key = None

    def animation_key_for_current_state(self):
        now = time.monotonic()

        if (
            self.reaction_animation_key
            and now < self.reaction_until
            and (self.is_resting_state() or self.current_state == BotStates.WARMUP)
        ):
            return self.reaction_animation_key

        if self.current_state == BotStates.WARMUP:
            return self.face_mapping_section("base_states", {}).get("warmup", "warmup")
        if self.current_state == BotStates.LISTENING:
            return self.face_mapping_section("base_states", {}).get("listening", "listening")
        if self.current_state == BotStates.THINKING:
            return self.pick_thinking_animation()
        if self.current_state == BotStates.SPEAKING:
            return self.face_mapping_section("base_states", {}).get("speaking", "speaking")
        if self.current_state == BotStates.CAPTURING:
            return self.face_mapping_section("base_states", {}).get("capturing", "capturing")
        if self.current_state == BotStates.ERROR:
            return self.face_mapping_section("base_states", {}).get("error", "error")
        return self.pick_resting_animation()

    def pick_resting_animation(self):
        orientation = self.current_orientation or "upright"
        resting_map = self.face_mapping_section("resting_by_orientation", {})
        config_key = orientation
        if orientation == "upright" and self.current_presence == PRESENCE_HUMAN_NEAR:
            config_key = "upright_human_near"
        options = resting_map.get(config_key) or resting_map.get("upright") or [{"face": "idle", "weight": 1.0}]

        if orientation != "upright":
            return self.choose_animation_option_from_config(options, fallback="idle")

        personality_face = self.face_reaction_for_personality()
        if personality_face in self.animations:
            return personality_face

        now = time.monotonic()
        if (
            self.resting_animation_key in self.animations
            and now < self.resting_animation_until
        ):
            return self.resting_animation_key

        self.resting_animation_key = self.choose_animation_option_from_config(options, fallback="idle")
        self.resting_animation_until = now + random.uniform(
            self.face_hold_config("resting_min", 4.0),
            self.face_hold_config("resting_max", 8.0),
        )
        return self.resting_animation_key

    def pick_thinking_animation(self):
        now = time.monotonic()
        if (
            self.thinking_animation_key in self.animations
            and now < self.thinking_animation_until
        ):
            return self.thinking_animation_key

        self.thinking_animation_key = self.choose_animation_option_from_config(
            self.face_mapping_section("thinking", DEFAULT_FACE_MAPPING["thinking"]),
            fallback="thinking",
        )
        self.thinking_animation_until = now + random.uniform(
            self.face_hold_config("thinking_min", 2.5),
            self.face_hold_config("thinking_max", 5.0),
        )
        return self.thinking_animation_key

    def choose_animation_option(self, weighted_options, fallback="idle"):
        available = [
            (name, weight)
            for name, weight in weighted_options
            if weight > 0 and name in self.animations
        ]
        if not available:
            return fallback
        total = sum(weight for _, weight in available)
        pick = random.uniform(0, total)
        upto = 0.0
        for name, weight in available:
            upto += weight
            if pick <= upto:
                return name
        return available[-1][0]

    def choose_animation_option_from_config(self, options, fallback="idle"):
        weighted_options = []
        for item in options:
            if not isinstance(item, dict):
                continue
            face = item.get("face")
            weight = float(item.get("weight", 1.0))
            if face:
                weighted_options.append((face, weight))
        return self.choose_animation_option(weighted_options, fallback=fallback)

    def animation_interval_ms(self, animation_key):
        animation_ms = self.face_mapping_section("animation_ms", {})
        if animation_key in animation_ms:
            return int(animation_ms[animation_key])
        if self.current_state == BotStates.SPEAKING:
            return int(animation_ms.get("speaking", 50))
        return int(animation_ms.get("default", 500))

    def attention_for_bot_state(self, state):
        if state == BotStates.ASLEEP:
            return ATTENTION_ASLEEP
        if state == BotStates.IDLE:
            return ATTENTION_IDLE
        if state == BotStates.LISTENING:
            return ATTENTION_LISTENING
        if state in (BotStates.SPEAKING, BotStates.THINKING):
            return ATTENTION_SPEAKING
        if state == BotStates.WARMUP:
            return ATTENTION_ASLEEP
        return ATTENTION_INTERRUPTED

    def append_to_text(self, text, newline=True):
        def _update():
            self.response_text.config(state=tk.NORMAL)
            if newline: 
                self.response_text.insert(tk.END, text + "\n")
            else: 
                self.response_text.insert(tk.END, text)
            
            self.response_text.see(tk.END)
            self.response_text.config(state=tk.DISABLED)
            
        self.master.after(0, _update)

    def _stream_to_text(self, chunk):
        def update_text_stream():
            self.response_text.config(state=tk.NORMAL)
            self.response_text.insert(tk.END, chunk)
            self.response_text.see(tk.END) 
            self.response_text.config(state=tk.DISABLED)
        self.master.after(0, update_text_stream)

    # =========================================================================
    # 3. ACTION ROUTER
    # =========================================================================
    
    def execute_action_and_get_result(self, action_data):
        raw_action = action_data.get("action", "").lower().strip()
        value = action_data.get("value") or action_data.get("query")
        
        VALID_TOOLS = {
            "get_time", "search_web", "capture_image", "move_servos"
        }
        
        ALIASES = {
            "google": "search_web", "browser": "search_web", "news": "search_web",         
            "search_news": "search_web", "look": "capture_image", "see": "capture_image", 
            "check_time": "get_time", "servo": "move_servos", "move_servo": "move_servos"
        }

        action = ALIASES.get(raw_action, raw_action)
        print(f"ACTION: {raw_action} -> {action}", flush=True)

        if action not in VALID_TOOLS:
            if value and isinstance(value, str) and len(value.split()) > 1:
                return f"CHAT_FALLBACK::{value}"
            return "INVALID_ACTION"

        if action == "get_time":
            now = datetime.datetime.now().strftime("%I:%M %p")
            return f"The current time is {now}."
        
        elif action == "search_web":
            print(f"Searching web for: {value}...", flush=True)
            try:
                # 'us-en' region is often more stable for CLI queries
                with DDGS() as ddgs:
                    results = []
                    # 1. News search
                    try:
                        results = list(ddgs.news(value, region='us-en', max_results=1))
                        if results: 
                            print(f"[DEBUG] Found News: {results[0].get('title')}", flush=True)
                    except Exception as e: 
                        print(f"[DEBUG] News Search Error: {e}", flush=True)
                    
                    # 2. Text fallback
                    if not results:
                        print("[DEBUG] No news found, trying text search...", flush=True)
                        try: 
                            results = list(ddgs.text(value, region='us-en', max_results=1))
                            if results: 
                                print(f"[DEBUG] Found Text: {results[0].get('title')}", flush=True)
                        except Exception as e:
                             print(f"[DEBUG] Text Search Error: {e}", flush=True)

                    if results:
                        r = results[0]
                        # Safe get
                        title = r.get('title', 'No Title')
                        body = r.get('body', r.get('snippet', 'No Body'))
                        return f"SEARCH RESULTS for '{value}':\nTitle: {title}\nSnippet: {body[:300]}"
                    else: 
                        print(f"[DEBUG] Search returned 0 results.", flush=True)
                        return "SEARCH_EMPTY"
            except Exception as e:
                print(f"[DEBUG] Connection/Library Error: {e}", flush=True)
                return "SEARCH_ERROR"
        
        elif action == "capture_image":
             return "IMAGE_CAPTURE_TRIGGERED"

        elif action == "move_servos":
             return self.move_servos_via_board_cli(value)

        return None

    # =========================================================================
    # 4. CORE LOGIC
    # =========================================================================

    def safe_main_execution(self):
        try:
            self.warm_up_logic()
            self.tts_active.set()
            self.tts_thread = threading.Thread(target=self._tts_worker, daemon=True)
            self.tts_thread.start()
            self.behavior_manager.start()

            try:
                self.behavior_manager.send_board_command("servo l 95", idle_timeout=0.35, overall_timeout=3.0)
                self.behavior_manager.send_board_command("servo r 0", idle_timeout=0.35, overall_timeout=3.0)
            except Exception as e:
                print(f"[SERVO] Init failed: {e}", flush=True)

            while True:
                trigger_source = self.detect_wake_word_or_ptt()
                if self.interrupted.is_set():
                    self.interrupted.clear()
                    self.set_resting_state("Resetting...")
                    continue

                if trigger_source == "WAKE":
                    self.trigger_wakeword_servo_motion()

                self.set_state(BotStates.LISTENING, "I'm listening!")
                
                audio_file = None
                if trigger_source == "PTT":
                    audio_file = self.record_voice_ptt()
                else:
                    audio_file = self.record_voice_adaptive()

                if not audio_file:
                    self.set_resting_state("Heard nothing.")
                    continue

                user_text = self.transcribe_audio(audio_file)
                if not user_text:
                    self.set_resting_state("Transcription empty.")
                    continue

                self.append_to_text(f"YOU: {user_text}")
                self.interrupted.clear()
                self.chat_and_respond(user_text, img_path=None)
                    
        except Exception as e:
            traceback.print_exc()
            self.set_state(BotStates.ERROR, f"Fatal Error: {str(e)[:40]}")

    def warm_up_logic(self):
        self.set_state(BotStates.WARMUP, "Warming up brains...")
        print(f"Using Anthropic model: {TEXT_MODEL}", flush=True)

        if not ANTHROPIC_API_KEY:
            print("[WARN] ANTHROPIC_API_KEY is missing.", flush=True)

        volume = CURRENT_CONFIG.get("volume")
        if volume is not None:
            try:
                self.volume_level = float(volume)
                subprocess.run(
                    ["wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", f"{self.volume_level:.2f}"],
                    check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
                )
                print(f"[AUDIO] Volume set to {self.volume_level*100:.0f}%", flush=True)
            except Exception as e:
                print(f"[AUDIO] Could not set volume: {e}", flush=True)

        try:
            self.whisper_model = WhisperModel("base.en", device="cpu", compute_type="int8")
        except Exception as e:
            print(f"[CRITICAL] Whisper load failed: {e}", flush=True)

        voice_model_path = CURRENT_CONFIG.get("voice_model", "voices/bmo-custom.onnx")
        if os.path.exists(voice_model_path):
            try:
                self.piper_voice = PiperVoice.load(voice_model_path)
                print(f"[INIT] BMO voice loaded from {voice_model_path}", flush=True)
            except Exception as e:
                print(f"[CRITICAL] Piper voice failed to load: {e} — falling back to espeak-ng", flush=True)
                self.piper_voice = None
        else:
            print(f"[CRITICAL] Voice model not found: {voice_model_path} — falling back to espeak-ng", flush=True)
            self.piper_voice = None

        self.play_sound(self.get_random_sound(greeting_sounds_dir))
        print("Models ready.", flush=True)
    
    def detect_wake_word_or_ptt(self):
        self.set_resting_state("Waiting...")
        self.ptt_event.clear()
        
        if self.oww_model: self.oww_model.reset()

        if self.oww_model is None:
            self.ptt_event.wait()
            self.ptt_event.clear()
            return "PTT"

        CHUNK_SIZE = 1280
        OWW_SAMPLE_RATE = 16000

        input_rate = choose_input_samplerate(INPUT_DEVICE_NAME, CURRENT_CONFIG.get("input_sample_rate"))
        use_resampling = (input_rate != OWW_SAMPLE_RATE)
        input_chunk_size = int(CHUNK_SIZE * (input_rate / OWW_SAMPLE_RATE)) if use_resampling else CHUNK_SIZE

        stream_args = {
            "samplerate": input_rate,
            "channels": 1,
            "dtype": 'int16',
            "blocksize": input_chunk_size,
            "device": INPUT_DEVICE_NAME,
            # 'high' gives PortAudio room to absorb CPU spikes from the
            # wake-word model and GUI thread without dropping samples.
            "latency": "high",
        }

        # Try to find a compatible block size and sample rate
        try:
            # First attempt: standard settings
            self._listen_loop(stream_args, input_chunk_size, CHUNK_SIZE, use_resampling)
        except StopIteration as si:
            return str(si)
        except Exception as e:
            print(f"[AUDIO] Stream failed with defaults: {e}. Retrying with loose settings...", flush=True)
            try:
                # Second attempt: Let PortAudio decide blocksize (0) and latency
                stream_args["blocksize"] = 0 
                stream_args["latency"] = "high"
                # If blocksize is variable, we must read specific amounts manually or handle buffering.
                # Simplest fallback: Just attempt small fixed block
                stream_args["blocksize"] = 1024
                use_resampling = True
                
                self._listen_loop(stream_args, 1024, CHUNK_SIZE, use_resampling)
            except StopIteration as si:
                return str(si)
            except Exception as e2:
                print(f"[CRITICAL] Wake Word Stream Error: {e2}")
                self.ptt_event.wait()
                return "PTT"
        
        return "WAKE"

    def _listen_loop(self, stream_args, input_chunk_size, target_chunk_size, use_resampling):
        # Tolerate transient overflows: occasional drops during startup/CPU spikes
        # are expected on the Pi and don't mean the stream is dead. Only bail
        # if we see a long uninterrupted run of them.
        consecutive_overflows = 0
        OVERFLOW_LIMIT = 50

        with sd.InputStream(**stream_args) as stream:
            print(f"[AUDIO] Listening with rate {stream_args['samplerate']} and block {stream_args['blocksize']}", flush=True)

            while True:
                if self.ptt_event.is_set():
                    self.ptt_event.clear()
                    raise StopIteration("PTT")

                # Only listen when upright; pause silently when sleeping or tilted
                if self.current_state == BotStates.ASLEEP or self.current_orientation != "upright":
                    time.sleep(0.1)
                    continue

                rlist, _, _ = select.select([sys.stdin], [], [], 0.001)
                if rlist:
                    sys.stdin.readline()
                    raise StopIteration("CLI")

                read_size = input_chunk_size
                if stream_args.get('blocksize') == 0:
                    read_size = 1024

                try:
                    data, overflow = stream.read(read_size)
                except Exception as e:
                    raise RuntimeError(f"Audio read failed: {e}")

                if overflow:
                    consecutive_overflows += 1
                    print("!", end="", flush=True)
                    if consecutive_overflows >= OVERFLOW_LIMIT:
                        raise RuntimeError(
                            f"Persistent audio overflow ({consecutive_overflows} in a row)"
                        )
                    continue
                consecutive_overflows = 0

                audio_data = np.frombuffer(data, dtype=np.int16)
                if audio_data.ndim > 1:
                    audio_data = audio_data.flatten()

                if use_resampling:
                    # Nearest-neighbor decimation: cheap enough to keep up on Pi 5.
                    step = len(audio_data) / target_chunk_size
                    indices = np.arange(0, len(audio_data), step)[:target_chunk_size].astype(int)
                    audio_data = audio_data[indices]

                current_max = np.max(np.abs(audio_data))

                if current_max > 200:
                    self.oww_model.predict(audio_data)
                    for mdl in self.oww_model.prediction_buffer.keys():
                        score = list(self.oww_model.prediction_buffer[mdl])[-1]
                        if score > 0.1:
                            print(f"\r[Oww] Score: {score:.3f} | Vol: {current_max}   ", end="", flush=True)
                        if score > WAKE_WORD_THRESHOLD:
                            print(f"\n[WAKE] Triggered on '{mdl}' with score: {score:.2f}", flush=True)
                            self.oww_model.reset()
                            return


    def record_voice_adaptive(self, filename="input.wav"):
        print("Recording (Adaptive)...", flush=True)
        time.sleep(0.3)
        samplerate = choose_input_samplerate(INPUT_DEVICE_NAME, CURRENT_CONFIG.get("input_sample_rate"))

        chunk_duration = 0.05
        chunk_size = int(samplerate * chunk_duration)
        max_record_time = 30.0
        no_speech_timeout = 8.0   # give up if user never speaks
        silence_after_speech = 1.5

        num_silent_chunks   = int(silence_after_speech / chunk_duration)  # 30
        max_chunks          = int(max_record_time / chunk_duration)        # 600
        no_speech_limit     = int(no_speech_timeout / chunk_duration)      # 160
        CALIBRATION_CHUNKS  = 10  # ~0.5 s to measure ambient noise

        buffer = []
        calibration_buf = []
        noise_floor = None         # set after calibration
        speech_threshold = None    # noise_floor * 3
        silent_chunks = 0
        recorded_chunks = 0
        voice_detected = False
        silence_started = False

        def callback(indata, frames, time_info, status):
            nonlocal silent_chunks, recorded_chunks, voice_detected
            nonlocal silence_started, noise_floor, speech_threshold

            volume_norm = np.linalg.norm(indata) / np.sqrt(len(indata))
            buffer.append(indata.copy())
            recorded_chunks += 1

            # Phase 1: calibrate noise floor from first N chunks
            if recorded_chunks <= CALIBRATION_CHUNKS:
                calibration_buf.append(volume_norm)
                if recorded_chunks == CALIBRATION_CHUNKS:
                    ambient = float(np.mean(calibration_buf))
                    noise_floor = max(ambient * 1.5, 0.005)
                    speech_threshold = max(ambient * 3.0, 0.01)
                return

            if noise_floor is None:
                return

            if volume_norm > speech_threshold:
                voice_detected = True
                silent_chunks = 0
            elif voice_detected:
                # Only start counting silence after the user has spoken
                silent_chunks += 1
                if silent_chunks >= num_silent_chunks:
                    silence_started = True

        try:
            sd.stop()
            time.sleep(0.2)
            with sd.InputStream(samplerate=samplerate, channels=1, callback=callback,
                                device=INPUT_DEVICE_NAME, blocksize=chunk_size):
                while not silence_started and recorded_chunks < max_chunks:
                    if not voice_detected and recorded_chunks > no_speech_limit:
                        print("[AUDIO] No speech detected — timing out.", flush=True)
                        break
                    sd.sleep(int(chunk_duration * 1000))
        except Exception as e:
            print(f"[AUDIO ERROR] Adaptive Recording Failed: {e}", flush=True)
            return None

        if not voice_detected:
            return None

        return self.save_audio_buffer(buffer, filename, samplerate)

    def record_voice_ptt(self, filename="input.wav"):
        print("Recording (PTT)...", flush=True)
        time.sleep(0.5)
        samplerate = choose_input_samplerate(INPUT_DEVICE_NAME, CURRENT_CONFIG.get("input_sample_rate"))

        buffer = []
        def callback(indata, frames, time_info, status): buffer.append(indata.copy())
        
        try:
            # Explicitly close stream if it exists to free hardware
            # This is critical on Pi 5 where hardware contention causes freezes
            sd.stop() 
            time.sleep(0.2)
            
            with sd.InputStream(samplerate=samplerate, channels=1, callback=callback, device=INPUT_DEVICE_NAME):
                while self.recording_active.is_set(): 
                    sd.sleep(50)
        except Exception as e: 
            print(f"[AUDIO ERROR] PTT Recording Failed: {e}", flush=True)
            return None
            
        return self.save_audio_buffer(buffer, filename, samplerate)

    def save_audio_buffer(self, buffer, filename, samplerate=16000):
        if not buffer: return None
        audio_data = np.concatenate(buffer, axis=0).flatten()
        audio_data = np.nan_to_num(audio_data, nan=0.0, posinf=0.0, neginf=0.0)
        audio_data = (audio_data * 32767).astype(np.int16)
        with wave.open(filename, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(samplerate)
            wf.writeframes(audio_data.tobytes())
        self.play_sound(self.get_random_sound(ack_sounds_dir))
        return filename

    def transcribe_audio(self, filename):
        if self.whisper_model is None:
            print("[STT] Whisper model not loaded, skipping.", flush=True)
            return ""
        print("Transcribing...", flush=True)
        try:
            segments, _ = self.whisper_model.transcribe(filename, language="en")
            transcription = " ".join(s.text for s in segments).strip()
            print(f"[HEARD] '{transcription}'", flush=True)
            return transcription
        except Exception as e:
            print(f"[STT ERROR] {e}", flush=True)
            return ""

    def capture_image(self):
        self.set_state(BotStates.CAPTURING, "Watching...")
        try:
            subprocess.run(["rpicam-still", "-t", "500", "-n", "--width", "640", "--height", "480", "-o", BMO_IMAGE_FILE], check=True)
            rotation = CURRENT_CONFIG.get("camera_rotation", 0)
            if rotation != 0:
                img = Image.open(BMO_IMAGE_FILE)
                img = img.rotate(rotation, expand=True) 
                img.save(BMO_IMAGE_FILE)
            return BMO_IMAGE_FILE
        except Exception as e:
            print(f"Camera Error: {e}")
            return None

    def move_servos_via_board_cli(self, value=None):
        request = str(value or "move").lower().strip()
        sequence = [("servo b 45 45", 0.5), ("servo center", 0.0)]

        if request in {"center", "centre", "reset"}:
            sequence = [("servo center", 0.0)]
        elif request in {"left", "l"}:
            sequence = [("servo l 45", 0.0)]
        elif request in {"right", "r"}:
            sequence = [("servo r 45", 0.0)]
        elif request in {"status", "check"}:
            sequence = [("servo status", 0.0)]
        elif request in {"both", "move", "wave", "wiggle", "shake"}:
            sequence = [("servo b 45 45", 0.5), ("servo center", 0.0)]

        try:
            self.trigger_reaction("cheeky", duration_s=1.2)
            last_output = []
            for command, pause_s in sequence:
                last_output = self.behavior_manager.send_board_command(
                    command,
                    idle_timeout=0.35,
                    overall_timeout=3.0,
                )
                if pause_s > 0:
                    time.sleep(pause_s)

            cleaned = [line for line in last_output if line and line != "->"]
            if request in {"status", "check"} and cleaned:
                return "Servo status: " + " ".join(cleaned[:2])
            return "The servos moved."
        except Exception as e:
            print(f"[SERVO] Board command failed: {e}", flush=True)
            return "SERVO_ERROR"

    def trigger_wakeword_servo_motion(self):
        arm = random.choice(["l", "r"])
        wave_pos  = 0   if arm == "l" else 95
        rest_pos  = 95  if arm == "l" else 0

        def _run():
            try:
                self.behavior_manager.send_board_command(f"servo {arm} {wave_pos}", idle_timeout=0.05, overall_timeout=3.0)
                time.sleep(0.5)
                self.behavior_manager.send_board_command(f"servo {arm} {rest_pos}", idle_timeout=0.05, overall_timeout=3.0)
            except Exception as e:
                print(f"[SERVO] Wakeword motion failed: {e}", flush=True)

        threading.Thread(target=_run, daemon=True).start()

    def trigger_orientation_servo_wiggle(self):
        def _run():
            try:
                for _ in range(3):
                    self.behavior_manager.send_board_command("servo b 0 95", idle_timeout=0.05, overall_timeout=3.0)
                    time.sleep(0.25)
                    self.behavior_manager.send_board_command("servo b 95 0", idle_timeout=0.05, overall_timeout=3.0)
                    time.sleep(0.25)
                # Return to resting positions
                self.behavior_manager.send_board_command("servo l 95", idle_timeout=0.05, overall_timeout=3.0)
                time.sleep(0.1)
                self.behavior_manager.send_board_command("servo r 0", idle_timeout=0.05, overall_timeout=3.0)
            except Exception as e:
                print(f"[SERVO] Orientation wiggle failed: {e}", flush=True)

        threading.Thread(target=_run, daemon=True).start()

    def schedule_orientation_servo_wiggle(self, orientation):
        token = self._orientation_servo_token
        hold_s = max(0.0, self.orientation_servo_hold_s)

        def _check():
            if (
                token == self._orientation_servo_token
                and self.current_orientation == orientation
                and self.current_state in (
                    BotStates.IDLE,
                    BotStates.INTERRUPTED,
                    BotStates.ASLEEP,
                    BotStates.WARMUP,
                )
            ):
                self.trigger_orientation_servo_wiggle()

        self.master.after(int(hold_s * 1000), _check)

    # =========================================================================
    # 5. CHAT & RESPOND
    # =========================================================================

    def chat_and_respond(self, text, img_path=None):
        if "forget everything" in text.lower() or "reset memory" in text.lower():
            self.session_memory = []
            self.permanent_memory = [{"role": "system", "content": SYSTEM_PROMPT}]
            self.save_chat_history()
            with self.tts_queue_lock: 
                self.tts_queue.append("Okay. Memory wiped.")
            self.set_resting_state("Memory Wiped")
            return

        model_to_use = VISION_MODEL if img_path else TEXT_MODEL
        self.set_state(BotStates.THINKING, "Thinking...", cam_path=img_path)
        
        messages = []
        if img_path:
            messages = [{"role": "user", "content": text, "images": [img_path]}]
        else:
            user_msg = {"role": "user", "content": text}
            messages = self.permanent_memory + self.session_memory + [user_msg]
        
        self.thinking_sound_active.set()
        threading.Thread(target=self._run_thinking_sound_loop, daemon=True).start()
        
        full_response_buffer = ""
        sentence_buffer = "" 
        
        try:
            stream = anthropic_stream_chat(model_to_use, messages)
            
            is_action_mode = False
            
            for event in stream:
                if self.interrupted.is_set():
                    break
                
                if event.type != "content_block_delta":
                    continue
                
                if event.delta.type != "text_delta":
                    continue
                
                content = event.delta.text
                full_response_buffer += content
                
                if '{"' in content or "action:" in content.lower():
                    is_action_mode = True
                    self.thinking_sound_active.clear()
                    continue 

                if is_action_mode: continue

                self.thinking_sound_active.clear()
                if self.current_state != BotStates.SPEAKING:
                    # Don't set SPEAKING face yet — audio hasn't started.
                    # speak() will flip the state on the GUI thread when playback begins.
                    self.master.after(0, lambda: self.append_to_text("BOT: ", newline=False))

                self._stream_to_text(content)
                sentence_buffer += content

            if is_action_mode:
                action_data = self.extract_json_from_text(full_response_buffer)
                if action_data:
                    tool_result = self.execute_action_and_get_result(action_data)

                    if tool_result and tool_result.startswith("CHAT_FALLBACK::"):
                        chat_text = tool_result.split("::", 1)[1]
                        self.thinking_sound_active.clear()
                        self.set_state(BotStates.SPEAKING, "Speaking...", cam_path=img_path)
                        self.append_to_text("BOT: ", newline=False)
                        self.append_to_text(chat_text, newline=True)
                        with self.tts_queue_lock: self.tts_queue.append(chat_text)
                        self.session_memory.append({"role": "assistant", "content": chat_text})
                        self.wait_for_tts()
                        self.set_resting_state("Ready")
                        return

                    if tool_result == "IMAGE_CAPTURE_TRIGGERED":
                        new_img_path = self.capture_image()
                        if new_img_path:
                            self.chat_and_respond(text, img_path=new_img_path)
                            return 

                    elif tool_result == "INVALID_ACTION":
                        fallback_text = "I am not sure how to do that."
                        self.thinking_sound_active.clear()
                        self.set_state(BotStates.SPEAKING, "Speaking...", cam_path=img_path)
                        self.append_to_text("BOT: ", newline=False)
                        self.append_to_text(fallback_text, newline=True)
                        with self.tts_queue_lock: self.tts_queue.append(fallback_text)

                    elif tool_result == "SEARCH_EMPTY":
                        fallback_text = "I searched, but I couldn't find any news about that."
                        self.thinking_sound_active.clear()
                        self.set_state(BotStates.SPEAKING, "Speaking...", cam_path=img_path)
                        self.append_to_text("BOT: ", newline=False)
                        self.append_to_text(fallback_text, newline=True)
                        with self.tts_queue_lock: self.tts_queue.append(fallback_text)

                    elif tool_result == "SEARCH_ERROR":
                        fallback_text = "I cannot reach the internet right now."
                        self.thinking_sound_active.clear()
                        self.set_state(BotStates.SPEAKING, "Speaking...", cam_path=img_path)
                        self.append_to_text("BOT: ", newline=False)
                        self.append_to_text(fallback_text, newline=True)
                        with self.tts_queue_lock: self.tts_queue.append(fallback_text)

                    elif tool_result:
                        summary_prompt = [
                            {"role": "system", "content": "Summarize this result in one short sentence."},
                            {"role": "user", "content": f"RESULT: {tool_result}\nUser Question: {text}"}
                        ]
                        
                        self.set_state(BotStates.THINKING, "Reading...")
                        self.thinking_sound_active.set()
                        
                        final_text = anthropic_one_shot(
                            TEXT_MODEL,
                            summary_prompt,
                            max_tokens=256
                        )
                        
                        self.thinking_sound_active.clear()
                        self.set_state(BotStates.SPEAKING, "Speaking...", cam_path=img_path)
                        
                        self.append_to_text("BOT: ", newline=False)
                        self.append_to_text(final_text, newline=True)
                        with self.tts_queue_lock: self.tts_queue.append(final_text)
                        self.session_memory.append({"role": "assistant", "content": final_text})
            else:
                self.append_to_text("")
                if sentence_buffer.strip():
                    with self.tts_queue_lock: self.tts_queue.append(sentence_buffer.strip())
                self.session_memory.append({"role": "assistant", "content": full_response_buffer})
            
            self.wait_for_tts()
            self.set_resting_state("Ready")
                
        except Exception as e:
            print(f"LLM Error: {e}")
            self.set_state(BotStates.ERROR, "Brain Freeze!")

    def wait_for_tts(self):
        while self.tts_queue or self.tts_active.is_set():
            if self.interrupted.is_set(): break
            time.sleep(0.1)

    def _tts_worker(self):
        while True:
            text = None
            restore_after = False
            with self.tts_queue_lock:
                if self.tts_queue: 
                    item = self.tts_queue.pop(0)
                    if isinstance(item, tuple):
                        text, restore_after = item
                    else:
                        text = item
                    self.tts_active.set() 
            if text: 
                self.speak(text)
                self.tts_active.clear() 
                if restore_after and not self.interrupted.is_set():
                    self.set_resting_state("Ready")
            else: time.sleep(0.05)

    def speak(self, text):
        clean = re.sub(r"[^\w\s,.!?:-]", "", text)
        if not clean.strip(): return

        print(f"[SPEAK] '{clean}'", flush=True)
        output_device = CURRENT_CONFIG.get("output_device") or "default"
        aplay_proc = None
        extra_proc = None

        try:
            if self.piper_voice is not None:
                sample_rate = self.piper_voice.config.sample_rate
                # Synthesize to buffer first so we know audio is ready before opening device
                audio_buffer = io.BytesIO()
                for chunk in self.piper_voice.synthesize(clean):
                    if self.interrupted.is_set():
                        return
                    audio_buffer.write(chunk.audio_int16_bytes)

                # Switch face to SPEAKING now — audio is about to start
                self.master.after(0, lambda: self.set_state(BotStates.SPEAKING, "Speaking..."))

                aplay_proc = subprocess.Popen(
                    ["aplay", "-q", "-D", output_device,
                     "-f", "S16_LE", "-r", str(sample_rate), "-c", "1"],
                    stdin=subprocess.PIPE,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.PIPE,
                )
                self.current_audio_process = aplay_proc
                try:
                    # Prepend silence to allow USB audio device to wake from suspend
                    silence_samples = int(sample_rate * 0.5)
                    aplay_proc.stdin.write(bytes(silence_samples * 2))
                    aplay_proc.stdin.write(audio_buffer.getvalue())
                    aplay_proc.stdin.close()
                    aplay_proc.wait()
                except BrokenPipeError:
                    pass
            else:
                # espeak-ng fallback: --stdout emits WAV, aplay parses the header
                tts_voice = CURRENT_CONFIG.get("tts_voice", "en-gb")
                tts_speed = CURRENT_CONFIG.get("tts_speed", 150)
                extra_proc = subprocess.Popen(
                    ["espeak-ng", "-v", tts_voice, "-s", str(tts_speed), "--stdout", clean],
                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                )
                aplay_proc = subprocess.Popen(
                    ["aplay", "-q", "-D", output_device],
                    stdin=extra_proc.stdout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                )
                extra_proc.stdout.close()
                self.current_audio_process = aplay_proc
                while aplay_proc.poll() is None:
                    if self.interrupted.is_set(): break
                    time.sleep(0.05)

        except Exception as e:
            print(f"[TTS Error] {e}", flush=True)
        finally:
            self.current_volume = 0
            if aplay_proc:
                try: aplay_proc.stdin.close()
                except: pass
            for p in (aplay_proc, extra_proc):
                if p and p.poll() is None:
                    try: p.terminate()
                    except: pass
            for p in (aplay_proc, extra_proc):
                if p:
                    try: p.wait(timeout=1)
                    except Exception:
                        try: p.kill()
                        except: pass
            # Print aplay errors if any
            if aplay_proc and aplay_proc.stderr:
                err = aplay_proc.stderr.read().decode().strip()
                if err:
                    print(f"[APLAY ERROR] {err}", flush=True)
            self.current_audio_process = None

    def _run_thinking_sound_loop(self):
        time.sleep(0.5)
        while self.thinking_sound_active.is_set():
            sound = self.get_random_sound(thinking_sounds_dir)
            if sound: self.play_sound(sound)
            for _ in range(50):
                if not self.thinking_sound_active.is_set(): return
                time.sleep(0.1)

    def get_random_sound(self, directory):
        if os.path.exists(directory):
            files = [f for f in os.listdir(directory) if f.endswith(".wav")]
            return os.path.join(directory, random.choice(files)) if files else None
        return None

    def play_sound(self, file_path):
        if not file_path or not os.path.exists(file_path): return
        output_device = CURRENT_CONFIG.get("output_device") or "default"
        try:
            subprocess.run(
                ["aplay", "-q", "-D", output_device, file_path],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
        except Exception:
            pass

    def load_chat_history(self):
        if os.path.exists(MEMORY_FILE):
            try:
                with open(MEMORY_FILE, "r") as f: return json.load(f)
            except: pass
        return [{"role": "system", "content": SYSTEM_PROMPT}]

    def save_chat_history(self):
        full = self.permanent_memory + self.session_memory
        conv = full[1:]
        if len(conv) > 10: conv = conv[-10:]
        with open(MEMORY_FILE, "w") as f: 
            json.dump([full[0]] + conv, f, indent=4)

if __name__ == "__main__":
    install_telemetry_log_capture()
    print("--- SYSTEM STARTING ---", flush=True)
    root = tk.Tk()
    app = BotGUI(root)
    root.mainloop()
