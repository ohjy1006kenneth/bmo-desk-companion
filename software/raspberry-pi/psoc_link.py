"""
psoc_link.py -- thin client for the PSoC6 pi_* CLI command surface.

Wire: Pi USB-A -> USB -> kit micro-USB (KitProg3 USB-UART bridge) ->
      PSoC6 SCB5 on P5_0/P5_1. 115200-8-N-1.

Protocol (one line per command/response):
    request:  `<command> [args...]\n`
    response: `OK\n`  |  `OK k=v [k=v ...]\n`  |  `ERR <reason>\n`

The PSoC6 console UART also carries unrelated log lines (banner, `-> ` prompt,
ANSI-colored `[Info   ]` / `[WARNING]` lines emitted by other tasks). This
client reads line-by-line and keeps only lines that start with `OK` or `ERR`;
everything else is dropped.
"""

from __future__ import annotations

import sys
import time
from dataclasses import dataclass
from pprint import pprint
from typing import Dict, Optional

import serial


class PsocError(RuntimeError):
    """PSoC returned `ERR <reason>`."""


@dataclass
class ImuReading:
    ax: int
    ay: int
    az: int
    gx: int
    gy: int
    gz: int


class PsocLink:
    def __init__(self, port: str = "/dev/ttyACM0", baud: int = 115200,
                 timeout: float = 1.0):
        self.ser = serial.Serial(port, baudrate=baud, timeout=timeout)
        self._default_timeout = timeout
        # Flush anything the firmware already sent (banner, partial prompt).
        time.sleep(0.1)
        self.ser.reset_input_buffer()
        # Poke a newline so the CLI redraws its prompt fresh.
        self.ser.write(b"\n")
        self.ser.flush()
        time.sleep(0.1)
        self.ser.reset_input_buffer()

    def close(self) -> None:
        try:
            self.ser.close()
        except Exception:
            pass

    def __enter__(self) -> "PsocLink":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    # ---- protocol core --------------------------------------------------

    def _send_cmd(self, cmd: str, timeout: Optional[float] = None) -> Dict[str, str]:
        """Send `cmd\\n`, return the parsed OK response as a dict.
        Raises PsocError on ERR, TimeoutError on deadline."""
        deadline = time.monotonic() + (timeout if timeout is not None else self._default_timeout)
        self.ser.reset_input_buffer()
        self.ser.write(cmd.encode("ascii") + b"\n")
        self.ser.flush()

        while time.monotonic() < deadline:
            text = self._read_text_line(deadline)
            if text is None:
                continue
            if text.startswith("ERR"):
                reason = text[4:].strip() if len(text) > 3 else "unknown"
                raise PsocError(reason)
            if text.startswith("OK"):
                return _parse_fields(text[2:].strip())
            # drop: banner, `-> ` prompt, log lines, EV streams, empty lines
            continue

        raise TimeoutError(f"no OK/ERR within timeout for: {cmd!r}")

    def _read_text_line(self, deadline: float) -> Optional[str]:
        remaining = max(0.0, deadline - time.monotonic())
        self.ser.timeout = remaining
        line = self.ser.readline()
        if not line:
            return None
        text = line.decode("ascii", errors="replace").strip()
        if "\x1b[" in text:
            text = _strip_ansi(text)
        return text

    def read_text_line(self, timeout: Optional[float] = None) -> Optional[str]:
        deadline = time.monotonic() + (timeout if timeout is not None else self._default_timeout)
        return self._read_text_line(deadline)

    def send_raw(self, cmd: str, idle_timeout: float = 0.25,
                 overall_timeout: float = 2.0) -> list[str]:
        """Send a raw CLI line and return all text lines until the link goes idle."""
        self.ser.reset_input_buffer()
        self.ser.write(cmd.encode("ascii") + b"\n")
        self.ser.flush()

        lines: list[str] = []
        deadline = time.monotonic() + overall_timeout
        quiet_deadline = time.monotonic() + idle_timeout

        while time.monotonic() < deadline:
            timeout = min(max(0.0, quiet_deadline - time.monotonic()),
                          max(0.0, deadline - time.monotonic()))
            if timeout == 0.0 and lines:
                break

            text = self.read_text_line(timeout=timeout)
            if text is None:
                if lines and time.monotonic() >= quiet_deadline:
                    break
                continue

            lines.append(text)
            quiet_deadline = time.monotonic() + idle_timeout

        return lines

    # ---- public commands -----------------------------------------------

    def ping(self) -> bool:
        r = self._send_cmd("pi_ping")
        return r.get("_flag") == "pong"

    def id(self) -> Dict[str, str]:
        return self._send_cmd("pi_id")

    def all(self) -> Dict[str, str]:
        return self._send_cmd("pi_all")

    def imu_on(self) -> None:
        self._send_cmd("pi_imu_on")

    def imu_off(self) -> None:
        self._send_cmd("pi_imu_off")

    def imu(self) -> ImuReading:
        r = self._send_cmd("pi_imu")
        return ImuReading(
            ax=int(r["ax"]), ay=int(r["ay"]), az=int(r["az"]),
            gx=int(r["gx"]), gy=int(r["gy"]), gz=int(r["gz"]),
        )

    def encoder(self) -> Dict[str, str]:
        return self._send_cmd("pi_enc")

    def encoder_reset(self) -> None:
        self._send_cmd("pi_enc_reset")

    def rfid(self) -> Optional[str]:
        """Returns UID string (e.g. 'AA:BB:CC:DD') or None if no card."""
        r = self._send_cmd("pi_rfid", timeout=2.0)
        if r.get("_flag") == "none":
            return None
        return r.get("uid")

    def thermal(self) -> Dict[str, str]:
        return self._send_cmd("pi_thermal")

    def thermal_human(self) -> bool:
        r = self._send_cmd("pi_thermal_human")
        return r.get("human") == "1"

    def thermal_sample(self, enabled: bool) -> None:
        self._send_cmd(f"pi_thermal_sample {1 if enabled else 0}")

    def servo(self, position: int) -> None:
        if position not in (0, 1):
            raise ValueError("servo position must be 0 or 1 (v1 stub)")
        self._send_cmd(f"pi_servo {position}")

    def stream_all_start(self, period_ms: Optional[int] = None) -> Dict[str, str]:
        if period_ms is None:
            return self._send_cmd("pi_stream_all start")
        if period_ms <= 0:
            raise ValueError("period_ms must be > 0")
        return self._send_cmd(f"pi_stream_all {period_ms}")

    def stream_all_stop(self) -> Dict[str, str]:
        return self._send_cmd("pi_stream_all stop")

    def read_all_event(self, timeout: Optional[float] = None) -> Dict[str, str]:
        deadline = time.monotonic() + (timeout if timeout is not None else self._default_timeout)

        while time.monotonic() < deadline:
            text = self._read_text_line(deadline)
            if text is None:
                continue
            if text.startswith("ERR"):
                reason = text[4:].strip() if len(text) > 3 else "unknown"
                raise PsocError(reason)
            if text.startswith("EV all"):
                return _parse_fields(text[len("EV all"):].strip())

        raise TimeoutError("no EV all packet within timeout")


# ---- helpers -----------------------------------------------------------

_ANSI_RE = None


def _strip_ansi(s: str) -> str:
    global _ANSI_RE
    if _ANSI_RE is None:
        import re
        _ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
    return _ANSI_RE.sub("", s)


def _parse_fields(body: str) -> Dict[str, str]:
    """Parse `k=v ... [bareflag]` into a dict.
    Bare-flag tokens (no '=') are stored under key '_flag'."""
    result: Dict[str, str] = {}
    for tok in body.split():
        if "=" in tok:
            k, _, v = tok.partition("=")
            result[k] = v
        else:
            result["_flag"] = tok
    return result


def _print_repl_help() -> None:
    print("Local commands:")
    print("  :help                 show this help")
    print("  :quit                 exit")
    print("  :once                 run ping/id/all once")
    print("  :monitor [seconds]    print incoming lines until Ctrl-C or timeout")
    print("Board commands:")
    print("  help")
    print("  pi_ping")
    print("  pi_id")
    print("  pi_all")
    print("  pi_stream_all start")
    print("  pi_stream_all stop")


def _run_once(link: PsocLink, port: str) -> int:
    print(f"port={port}")
    print(f"ping={link.ping()}")
    print(f"id={link.id()}")
    print(f"all={link.all()}")
    return 0


def _monitor(link: PsocLink, seconds: Optional[float]) -> None:
    deadline = None if seconds is None else time.monotonic() + seconds

    try:
        while True:
            if deadline is not None and time.monotonic() >= deadline:
                break

            text = link.read_text_line(timeout=0.5)
            if text is not None:
                print(text)
    except KeyboardInterrupt:
        print("^C")


def _run_repl(link: PsocLink, port: str) -> int:
    print(f"interactive port={port}")
    print("Type :help for local commands. Type board commands directly.")

    while True:
        try:
            line = input("psoc> ").strip()
        except EOFError:
            print()
            return 0
        except KeyboardInterrupt:
            print()
            return 0

        if not line:
            continue

        if line in (":quit", ":exit"):
            return 0

        if line == ":help":
            _print_repl_help()
            continue

        if line == ":once":
            pprint({"ping": link.ping(), "id": link.id(), "all": link.all()})
            continue

        if line.startswith(":monitor"):
            parts = line.split()
            seconds = float(parts[1]) if len(parts) > 1 else None
            _monitor(link, seconds)
            continue

        # `pi_stream_all start` / `pi_stream_all <N>`: arm the stream and
        # print packets live until Ctrl-C, then stop the stream cleanly.
        if line.startswith("pi_stream_all "):
            parts = line.split()
            arg = parts[1] if len(parts) > 1 else ""
            is_start = (arg == "start") or (arg.isdigit() and int(arg) > 0)
            if is_start:
                try:
                    ack = link.send_raw(line, overall_timeout=1.0)
                    for item in ack:
                        print(item)
                    print("(streaming -- Ctrl-C to stop)")
                    try:
                        _monitor(link, None)
                    finally:
                        try:
                            link.stream_all_stop()
                            print("(stream stopped)")
                        except Exception as e:
                            print(f"(stop failed: {type(e).__name__}: {e})")
                except Exception as e:
                    print(f"{type(e).__name__}: {e}")
                continue

        try:
            lines = link.send_raw(line)
            if not lines:
                print("(no response)")
                continue
            for item in lines:
                print(item)
        except Exception as e:
            print(f"{type(e).__name__}: {e}")


def _main(argv: list[str]) -> int:
    mode = "repl"
    port = "/dev/ttyACM0"

    for arg in argv[1:]:
        if arg == "--once":
            mode = "once"
        else:
            port = arg

    with PsocLink(port=port) as link:
        if mode == "once":
            return _run_once(link, port)
        return _run_repl(link, port)


if __name__ == "__main__":
    sys.exit(_main(sys.argv))
