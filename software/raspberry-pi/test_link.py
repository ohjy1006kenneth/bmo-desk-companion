#!/usr/bin/env python3
"""
End-to-end smoke test for the Pi <-> PSoC6 link.

Usage:
    python3 test_link.py [--basic|--full] [PORT]

Exits 0 on all-pass, non-zero on the first failure. Prints a short progress
log so you can see which step is running.
"""

from __future__ import annotations

import sys
import time

from psoc_link import PsocError, PsocLink


def step(msg: str) -> None:
    print(f"[test] {msg}", flush=True)


def run_basic(link: PsocLink) -> int:
    step("ping x10")
    for i in range(10):
        if not link.ping():
            print(f"FAIL: ping {i} did not return OK pong")
            return 1
    print("  ok")

    step("id")
    info = link.id()
    print(f"  {info}")
    if info.get("board") != "stepper-integration":
        print("FAIL: unexpected board id")
        return 1

    step("basic communication passed")
    return 0


def run_full(link: PsocLink) -> int:
    rc = run_basic(link)
    if rc != 0:
        return rc

    step("imu on -> read -> off")
    link.imu_on()
    time.sleep(0.25)
    try:
        r = link.imu()
        print(f"  {r}")
    except PsocError as e:
        print(f"  IMU not ready yet ({e}) -- retrying once")
        time.sleep(0.5)
        r = link.imu()
        print(f"  {r}")
    link.imu_off()

    step("thermal: enable sampling -> read avg -> human flag")
    link.thermal_sample(True)
    # MLX90641 needs a frame or two at the default rate; be generous.
    t = link.thermal()
    tries = 0
    while t.get("valid") != "1" and tries < 10:
        time.sleep(0.5)
        t = link.thermal()
        tries += 1
    print(f"  {t}")
    if t.get("valid") != "1":
        print("FAIL: no valid thermal frame after 5s")
        return 1
    print(f"  human={link.thermal_human()}")

    step("rfid: tap a card within 3s if you want (optional)")
    for _ in range(6):
        uid = link.rfid()
        if uid is not None:
            print(f"  uid={uid}")
            break
        time.sleep(0.5)
    else:
        print("  (no card seen -- OK for a smoke test)")

    step("encoder: read (may be zero if driver not initialised)")
    print(f"  {link.encoder()}")

    step("servo: on -> off")
    link.servo(1)
    time.sleep(0.3)
    link.servo(0)
    print("  ok")

    step("all steps passed")
    return 0


def main(port: str, mode: str) -> int:
    step(f"opening {port}")
    with PsocLink(port=port) as link:
        if mode == "basic":
            return run_basic(link)
        return run_full(link)


def parse_args(argv: list[str]) -> tuple[str, str]:
    mode = "basic"
    port = "/dev/ttyACM0"

    for arg in argv[1:]:
        if arg == "--basic":
            mode = "basic"
        elif arg == "--full":
            mode = "full"
        else:
            port = arg

    return mode, port


if __name__ == "__main__":
    mode, port = parse_args(sys.argv)
    try:
        rc = main(port, mode)
    except Exception as e:
        print(f"FAIL: {type(e).__name__}: {e}")
        rc = 2
    sys.exit(rc)
