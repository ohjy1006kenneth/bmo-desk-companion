"""Sensor-driven behavior state for the Be More Agent.

This module keeps MCU polling and state derivation out of agent.py.  The agent
owns voice/GUI actions; the behavior manager only reports state changes and
high-level events.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import sys
import threading
import time
from typing import Callable, Optional
from urllib.parse import unquote, urlparse


PI_LINK_DIR = Path(__file__).resolve().parents[1] / "raspberry-pi"
if str(PI_LINK_DIR) not in sys.path:
    sys.path.insert(0, str(PI_LINK_DIR))

try:
    from psoc_link import PsocLink
except Exception:  # pragma: no cover - lets agent.py run without pyserial/MCU.
    PsocLink = None


PRESENCE_NO_HUMAN = "no_human"
PRESENCE_HUMAN_NEAR = "human_near"
PRESENCE_HUMAN_LOST = "human_lost"

ORIENTATIONS = {"upright", "45_forward", "45_back", "flat"}

ENCODER_IDLE = "idle"
ENCODER_TURNED_LEFT = "turned_left"
ENCODER_TURNED_RIGHT = "turned_right"
ENCODER_PRESSED = "pressed"

ATTENTION_ASLEEP = "asleep"
ATTENTION_IDLE = "idle"
ATTENTION_LISTENING = "listening"
ATTENTION_SPEAKING = "speaking"
ATTENTION_INTERRUPTED = "interrupted"

GUI_DIR = Path(__file__).resolve().parents[1] / "gui"
TELEMETRY_DASHBOARD_PATH = GUI_DIR / "telemetry.html"
CHARACTER_IMAGE_PATH = GUI_DIR / "character.png"
FACES_DIR = Path(__file__).resolve().parent / "faces"


class TelemetryLogBuffer:
    def __init__(self, max_lines: int = 300):
        self.max_lines = max_lines
        self._lines: list[str] = []
        self._partial = ""
        self._lock = threading.Lock()

    def append_text(self, text: str) -> None:
        if not text:
            return
        with self._lock:
            for part in str(text).replace("\r", "\n").splitlines(keepends=True):
                if part.endswith("\n"):
                    self._lines.append(self._partial + part.rstrip("\r\n"))
                    self._partial = ""
                else:
                    self._partial += part
            if len(self._lines) > self.max_lines:
                self._lines = self._lines[-self.max_lines :]

    def snapshot(self) -> dict:
        with self._lock:
            lines = self._lines.copy()
            if self._partial:
                lines.append(self._partial)
        return {"ok": True, "lines": lines, "text": "\n".join(lines)}


class _TelemetryStream:
    def __init__(self, wrapped):
        self._wrapped = wrapped

    def write(self, text):
        TELEMETRY_LOG_BUFFER.append_text(text)
        return self._wrapped.write(text)

    def flush(self):
        return self._wrapped.flush()

    def isatty(self):
        return self._wrapped.isatty()

    def fileno(self):
        return self._wrapped.fileno()

    def __getattr__(self, name):
        return getattr(self._wrapped, name)


TELEMETRY_LOG_BUFFER = TelemetryLogBuffer()
_FACE_MANIFEST_CACHE: Optional[dict[str, list[str]]] = None


def install_telemetry_log_capture() -> None:
    if getattr(sys, "_bmo_telemetry_log_capture", False):
        return
    sys.stdout = _TelemetryStream(sys.stdout)
    sys.stderr = _TelemetryStream(sys.stderr)
    sys._bmo_telemetry_log_capture = True


def face_manifest() -> dict[str, list[str]]:
    global _FACE_MANIFEST_CACHE
    if _FACE_MANIFEST_CACHE is not None:
        return _FACE_MANIFEST_CACHE

    manifest: dict[str, list[str]] = {}
    if FACES_DIR.exists():
        for folder in sorted(FACES_DIR.iterdir()):
            if not folder.is_dir():
                continue
            frames = [
                f"/faces/{folder.name}/{image.name}"
                for image in sorted(folder.iterdir())
                if image.suffix.lower() == ".png"
            ]
            if frames:
                manifest[folder.name] = frames
    _FACE_MANIFEST_CACHE = manifest
    return manifest


def face_image_path(path: str) -> Optional[Path]:
    relative = unquote(path.removeprefix("/faces/"))
    candidate = (FACES_DIR / relative).resolve()
    try:
        candidate.relative_to(FACES_DIR.resolve())
    except ValueError:
        return None
    if candidate.is_file() and candidate.suffix.lower() == ".png":
        return candidate
    return None



@dataclass(frozen=True)
class PersonalityInfo:
    key: str
    state: str
    label: str
    system_prompt_extras: str


@dataclass
class BehaviorState:
    presence: str = PRESENCE_NO_HUMAN
    personality: str = "default"
    personality_key: str = "bmo_default"
    orientation: str = "upright"
    encoder: str = ENCODER_IDLE
    attention: str = ATTENTION_ASLEEP
    raw: dict[str, str] = field(default_factory=dict)


@dataclass(frozen=True)
class BehaviorEvent:
    kind: str
    state: BehaviorState
    previous: Optional[BehaviorState]
    data: dict[str, str] = field(default_factory=dict)


class BehaviorManager:
    """Poll MCU sensor snapshots and emit debounced behavior events."""

    def __init__(
        self,
        *,
        config: dict,
        personalities_path: str = "personalities.json",
        on_event: Optional[Callable[[BehaviorEvent], None]] = None,
    ):
        behavior_config = config.get("behavior", {})
        self.enabled = bool(behavior_config.get("enabled", True))
        self.port = behavior_config.get("psoc_port", "/dev/ttyACM0")
        self.poll_interval_s = float(behavior_config.get("poll_interval_s", 0.25))
        self.human_lost_hold_s = float(behavior_config.get("human_lost_hold_s", 3.0))
        self.personality_lost_hold_s = float(behavior_config.get("personality_lost_hold_s", 1.5))
        self.encoder_idle_after_s = float(behavior_config.get("encoder_idle_after_s", 0.5))
        self.encoder_turn_debounce_s = float(behavior_config.get("encoder_turn_debounce_s", 0.12))
        self.auto_start_stream = bool(behavior_config.get("auto_start_stream", False))
        self.stream_period_ms = int(behavior_config.get("stream_period_ms", 250))
        self.telemetry_http_enabled = bool(behavior_config.get("telemetry_http_enabled", True))
        self.telemetry_http_host = behavior_config.get("telemetry_http_host", "0.0.0.0")
        self.telemetry_http_port = int(behavior_config.get("telemetry_http_port", 8765))

        self.on_event = on_event
        self.state = BehaviorState()
        self._stop = threading.Event()
        self._thread: Optional[threading.Thread] = None
        self._link = None
        self._io_lock = threading.Lock()
        self._state_lock = threading.Lock()
        self._telemetry_server: Optional[ThreadingHTTPServer] = None
        self._telemetry_thread: Optional[threading.Thread] = None
        self._last_raw_snapshot: dict[str, str] = {}
        self._last_snapshot_at = 0.0
        self._last_human_seen = 0.0
        self._last_personality_seen = 0.0
        self._last_encoder_event = 0.0
        self._last_encoder_turn_event = 0.0
        self._last_encoder_position: Optional[int] = None
        self._last_encoder_button = False
        self._last_encoder_direction = "stop"
        self._default_personality_key = "bmo_default"
        self._face_mapping = self._load_face_mapping(personalities_path)
        self._personalities, self._rfid_map = self._load_personalities(personalities_path)

    def start(self) -> None:
        if not self.enabled:
            print("[BEHAVIOR] Disabled in config.", flush=True)
            return
        if PsocLink is None:
            print("[BEHAVIOR] PsocLink unavailable. Install pyserial or check psoc_link.py.", flush=True)
            return
        if self._thread and self._thread.is_alive():
            return

        self._start_telemetry_http()
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="BehaviorManager", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._link is not None:
            try:
                with self._io_lock:
                    if self.auto_start_stream:
                        self._link.stream_all_stop()
            except Exception:
                pass
            try:
                with self._io_lock:
                    self._link.close()
            except Exception:
                pass
            self._link = None
        self._stop_telemetry_http()

    def set_attention(self, attention: str) -> None:
        if attention not in {
            ATTENTION_ASLEEP,
            ATTENTION_IDLE,
            ATTENTION_LISTENING,
            ATTENTION_SPEAKING,
            ATTENTION_INTERRUPTED,
        }:
            return
        previous = self._copy_state()
        if self.state.attention == attention:
            return
        self.state.attention = attention
        self._emit("attention_changed", previous, {"attention": attention})

    def send_board_command(
        self,
        command: str,
        *,
        idle_timeout: float = 0.25,
        overall_timeout: float = 2.0,
    ) -> list[str]:
        if not command.strip():
            raise ValueError("command must not be empty")
        if not self.enabled:
            raise RuntimeError("behavior manager disabled")
        if PsocLink is None:
            raise RuntimeError("PsocLink unavailable")

        if self._link is not None:
            with self._io_lock:
                return self._link.send_raw(
                    command,
                    idle_timeout=idle_timeout,
                    overall_timeout=overall_timeout,
                )

        with PsocLink(port=self.port, timeout=1.0) as link:
            return link.send_raw(
                command,
                idle_timeout=idle_timeout,
                overall_timeout=overall_timeout,
            )

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                with PsocLink(port=self.port, timeout=1.0) as link:
                    self._link = link
                    print(f"[BEHAVIOR] Connected to PSoC on {self.port}.", flush=True)
                    if self.auto_start_stream:
                        link.stream_all_start(self.stream_period_ms)
                    self._poll_loop(link)
            except Exception as e:
                print(f"[BEHAVIOR] PSoC link unavailable: {type(e).__name__}: {e}", flush=True)
                self._link = None
                self._stop.wait(2.0)

    def _poll_loop(self, link) -> None:
        while not self._stop.is_set():
            try:
                with self._io_lock:
                    raw = (
                        link.read_all_event(timeout=1.0)
                        if self.auto_start_stream
                        else link.all()
                    )
                self._apply_snapshot(raw)
            except Exception as e:
                print(f"[BEHAVIOR] Sensor read failed: {type(e).__name__}: {e}", flush=True)
                raise

            self._stop.wait(self.poll_interval_s)

    def _apply_snapshot(self, raw: dict[str, str]) -> None:
        previous = self._copy_state()
        changed: list[str] = []
        now = time.monotonic()

        with self._state_lock:
            self.state.raw = raw.copy()
            self._last_raw_snapshot = raw.copy()
            self._last_snapshot_at = time.time()

        presence = self._presence_from_raw(raw, now)
        if presence != self.state.presence:
            self.state.presence = presence
            changed.append("presence")

        orientation = raw.get("imu")
        if orientation in ORIENTATIONS and orientation != self.state.orientation:
            self.state.orientation = orientation
            changed.append("orientation")

        personality = self._personality_from_raw(raw, now)
        if personality and personality.key != self.state.personality_key:
            self.state.personality = personality.state
            self.state.personality_key = personality.key
            changed.append("personality")

        encoder = self._encoder_from_raw(raw, now)
        if encoder in {ENCODER_PRESSED, ENCODER_TURNED_LEFT, ENCODER_TURNED_RIGHT}:
            self.state.encoder = encoder
            changed.append("encoder")
        elif encoder != self.state.encoder:
            self.state.encoder = encoder
            changed.append("encoder")

        for name in changed:
            data = self._event_data(name, raw, personality)
            self._emit(f"{name}_changed", previous, data)

    def _presence_from_raw(self, raw: dict[str, str], now: float) -> str:
        human = raw.get("human") == "1"
        if human:
            self._last_human_seen = now
            return PRESENCE_HUMAN_NEAR

        if self.state.presence == PRESENCE_HUMAN_NEAR:
            return PRESENCE_HUMAN_LOST

        if self.state.presence == PRESENCE_HUMAN_LOST:
            if now - self._last_human_seen < self.human_lost_hold_s:
                return PRESENCE_HUMAN_LOST

        return PRESENCE_NO_HUMAN

    def _personality_from_raw(self, raw: dict[str, str], now: float) -> Optional[PersonalityInfo]:
        uid = raw.get("uid")
        rfid_state = raw.get("state")
        if not uid or uid in ("none", "na"):
            return self._held_or_default_personality(now)

        if rfid_state not in (None, "uid"):
            return self._held_or_default_personality(now)

        personality_key = self._rfid_map.get(self._normalize_uid(uid))
        if not personality_key:
            return None
        self._last_personality_seen = now
        return self._personalities.get(personality_key)

    def _held_or_default_personality(self, now: float) -> Optional[PersonalityInfo]:
        if (
            self.state.personality_key != self._default_personality_key
            and now - self._last_personality_seen < self.personality_lost_hold_s
        ):
            return self._personalities.get(self.state.personality_key)
        return self._personalities.get(self._default_personality_key)

    def _encoder_from_raw(self, raw: dict[str, str], now: float) -> str:
        button_pressed = raw.get("btn") == "1" or raw.get("button") == "1"
        if button_pressed and not self._last_encoder_button:
            self._last_encoder_button = True
            self._last_encoder_event = now
            return ENCODER_PRESSED
        self._last_encoder_button = button_pressed

        pos = self._parse_int(raw.get("pos"))
        if pos is not None:
            if self._last_encoder_position is None:
                self._last_encoder_position = pos
            elif pos != self._last_encoder_position:
                direction = (
                    ENCODER_TURNED_RIGHT
                    if pos > self._last_encoder_position
                    else ENCODER_TURNED_LEFT
                )
                self._last_encoder_position = pos
                self._last_encoder_direction = "cw" if direction == ENCODER_TURNED_RIGHT else "ccw"
                if now - self._last_encoder_turn_event >= self.encoder_turn_debounce_s:
                    self._last_encoder_event = now
                    self._last_encoder_turn_event = now
                    return direction

            if now - self._last_encoder_event < self.encoder_idle_after_s:
                return self.state.encoder
            return ENCODER_IDLE

        direction_raw = (raw.get("dir") or raw.get("direction") or "stop").lower()
        if direction_raw in ("cw", "clockwise", "right"):
            if self._last_encoder_direction != direction_raw:
                self._last_encoder_direction = direction_raw
                if now - self._last_encoder_turn_event >= self.encoder_turn_debounce_s:
                    self._last_encoder_event = now
                    self._last_encoder_turn_event = now
                    return ENCODER_TURNED_RIGHT
        elif direction_raw in ("ccw", "counterclockwise", "left"):
            if self._last_encoder_direction != direction_raw:
                self._last_encoder_direction = direction_raw
                if now - self._last_encoder_turn_event >= self.encoder_turn_debounce_s:
                    self._last_encoder_event = now
                    self._last_encoder_turn_event = now
                    return ENCODER_TURNED_LEFT
        else:
            self._last_encoder_direction = direction_raw

        if now - self._last_encoder_event < self.encoder_idle_after_s:
            return self.state.encoder
        return ENCODER_IDLE

    def _event_data(
        self,
        name: str,
        raw: dict[str, str],
        personality: Optional[PersonalityInfo],
    ) -> dict[str, str]:
        if name == "personality" and personality:
            return {
                "personality": personality.state,
                "personality_key": personality.key,
                "label": personality.label,
                "system_prompt_extras": personality.system_prompt_extras,
            }
        if name == "presence":
            return {"presence": self.state.presence}
        if name == "orientation":
            return {"orientation": self.state.orientation}
        if name == "encoder":
            return {"encoder": self.state.encoder}
        return raw.copy()

    def _emit(self, kind: str, previous: Optional[BehaviorState], data: dict[str, str]) -> None:
        if self.on_event is None:
            return
        try:
            self.on_event(BehaviorEvent(kind=kind, state=self._copy_state(), previous=previous, data=data))
        except Exception as e:
            print(f"[BEHAVIOR] Event handler failed: {type(e).__name__}: {e}", flush=True)

    def _copy_state(self) -> BehaviorState:
        with self._state_lock:
            return BehaviorState(
                presence=self.state.presence,
                personality=self.state.personality,
                personality_key=self.state.personality_key,
                orientation=self.state.orientation,
                encoder=self.state.encoder,
                attention=self.state.attention,
                raw=self.state.raw.copy(),
            )

    def telemetry_snapshot(self) -> dict:
        with self._state_lock:
            return {
                "ok": True,
                "updated_at": self._last_snapshot_at,
                "connected": self._link is not None,
                "state": {
                    "presence": self.state.presence,
                    "personality": self.state.personality,
                    "personality_key": self.state.personality_key,
                    "orientation": self.state.orientation,
                    "encoder": self.state.encoder,
                    "attention": self.state.attention,
                },
                "raw": self._last_raw_snapshot.copy(),
                "face_mapping": self._face_mapping,
            }

    def _start_telemetry_http(self) -> None:
        if not self.telemetry_http_enabled or self._telemetry_server is not None:
            return

        manager = self

        class TelemetryHandler(BaseHTTPRequestHandler):
            def do_GET(self):
                path = urlparse(self.path).path
                if path not in (
                    "/",
                    "/dashboard",
                    "/character.png",
                    "/api/faces",
                    "/state",
                    "/api/state",
                    "/api/logs",
                    "/health",
                ) and not path.startswith("/faces/"):
                    self.send_response(404)
                    self.end_headers()
                    return

                if path.startswith("/faces/"):
                    face_path = face_image_path(path)
                    if face_path is None:
                        self.send_response(404)
                        self.end_headers()
                        return
                    body = face_path.read_bytes()
                    content_type = "image/png"
                elif path == "/character.png":
                    if not CHARACTER_IMAGE_PATH.exists():
                        self.send_response(404)
                        self.end_headers()
                        return
                    body = CHARACTER_IMAGE_PATH.read_bytes()
                    content_type = "image/png"
                elif path in ("/", "/dashboard"):
                    if not TELEMETRY_DASHBOARD_PATH.exists():
                        self.send_response(404)
                        self.end_headers()
                        return
                    body = TELEMETRY_DASHBOARD_PATH.read_bytes()
                    content_type = "text/html; charset=utf-8"
                elif path == "/api/logs":
                    body = json.dumps(TELEMETRY_LOG_BUFFER.snapshot()).encode("utf-8")
                    content_type = "application/json"
                elif path == "/api/faces":
                    body = json.dumps({"ok": True, "faces": face_manifest()}).encode("utf-8")
                    content_type = "application/json"
                else:
                    body = json.dumps(manager.telemetry_snapshot()).encode("utf-8")
                    content_type = "application/json"

                self.send_response(200)
                self.send_header("Content-Type", content_type)
                self.send_header("Access-Control-Allow-Origin", "*")
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, _fmt, *_args):
                return

        try:
            self._telemetry_server = ThreadingHTTPServer(
                (self.telemetry_http_host, self.telemetry_http_port),
                TelemetryHandler,
            )
        except Exception as e:
            print(f"[BEHAVIOR] Telemetry HTTP unavailable: {type(e).__name__}: {e}", flush=True)
            self._telemetry_server = None
            return

        self._telemetry_thread = threading.Thread(
            target=self._telemetry_server.serve_forever,
            name="BehaviorTelemetryHTTP",
            daemon=True,
        )
        self._telemetry_thread.start()
        print(
            f"[BEHAVIOR] Telemetry HTTP on {self.telemetry_http_host}:{self.telemetry_http_port}",
            flush=True,
        )

    def _stop_telemetry_http(self) -> None:
        if self._telemetry_server is None:
            return
        try:
            self._telemetry_server.shutdown()
            self._telemetry_server.server_close()
        except Exception:
            pass
        self._telemetry_server = None
        self._telemetry_thread = None

    def _load_personalities(self, path: str) -> tuple[dict[str, PersonalityInfo], dict[str, str]]:
        default = PersonalityInfo(
            key="bmo_default",
            state="default",
            label="Default",
            system_prompt_extras="",
        )

        if not os.path.exists(path):
            return {default.key: default}, {}

        try:
            with open(path, "r") as f:
                data = json.load(f)
        except Exception as e:
            print(f"[BEHAVIOR] Could not load {path}: {e}", flush=True)
            return {default.key: default}, {}

        self._default_personality_key = data.get("default_personality", "bmo_default")
        personalities: dict[str, PersonalityInfo] = {}
        for key, item in data.get("personalities", {}).items():
            state = "default" if key == self._default_personality_key else key
            personalities[key] = PersonalityInfo(
                key=key,
                state=state,
                label=item.get("label", key),
                system_prompt_extras=item.get("system_prompt_extras", ""),
            )

        if default.key not in personalities:
            personalities[default.key] = default

        rfid_map = {
            self._normalize_uid(uid): personality
            for uid, personality in data.get("rfid_to_personality", {}).items()
            if not uid.startswith("REPLACE_WITH_")
        }
        return personalities, rfid_map

    @staticmethod
    def _load_face_mapping(path: str) -> dict:
        if not os.path.exists(path):
            return {}
        try:
            with open(path, "r") as f:
                data = json.load(f)
        except Exception as e:
            print(f"[BEHAVIOR] Could not load face mapping from {path}: {e}", flush=True)
            return {}
        face_mapping = data.get("face_mapping", {})
        return face_mapping if isinstance(face_mapping, dict) else {}

    @staticmethod
    def _normalize_uid(uid: str) -> str:
        return "".join(ch for ch in uid.upper() if ch in "0123456789ABCDEF")

    @staticmethod
    def _parse_int(value: Optional[str]) -> Optional[int]:
        try:
            return int(value) if value is not None else None
        except ValueError:
            return None
