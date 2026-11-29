"""Measure FFX Overpass presentation, legacy ticks and fixed touchscreen movement."""

import argparse
import json
from math import ceil, hypot
import re
import statistics
import struct
import subprocess
import time

from mark_scene import FILES, PACKAGE

GAME = f"{PACKAGE}/android.app.NativeActivity"
INVALID_TIMESTAMP = (1 << 63) - 1


def sample_display(shell, seconds):
    layers = shell("dumpsys SurfaceFlinger --list")
    matches = re.findall(r"(?:^|\{)(" + re.escape(GAME) + r"#\d+)(?=[ \r\n}]|$)", layers, re.M)
    if len(matches) != 1:
        raise ValueError("expected one SurfaceFlinger game layer")
    layer = matches[0]

    def read_ring():
        rows = shell(f"dumpsys SurfaceFlinger --latency '{layer}'").splitlines()
        refresh_ns = int(rows[0])
        stamps = {int(fields[1]) for row in rows[1:] if len(fields := row.split()) == 3}
        return refresh_ns, {ns for ns in stamps if 0 < ns < INVALID_TIMESTAMP}

    refresh_ns, old_stamps = read_ring()
    if refresh_ns <= 0 or not old_stamps:
        raise ValueError("game layer has no completed presentation timestamps")
    last = max(old_stamps)
    presented = set()
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        time.sleep(0.45)
        current_refresh, stamps = read_ring()
        if current_refresh != refresh_ns:
            raise ValueError("panel refresh changed during the sample")
        presented.update(ns for ns in stamps if ns > last)
    times = sorted(presented)
    if len(times) < 2:
        raise ValueError("fewer than two completed presentations during the sample")
    intervals = sorted((b - a) / 1e6 for a, b in zip(times, times[1:]))
    return dict(panel_hz=round(1e9 / refresh_ns, 3), frames=len(times),
                elapsed_s=(times[-1] - times[0]) / 1e9,
                display_fps=(len(times) - 1) * 1e9 / (times[-1] - times[0]),
                p50_ms=statistics.median(intervals), p99_ms=intervals[ceil(len(intervals) * 0.99) - 1],
                max_ms=intervals[-1])


def capture(shell, fps):
    if GAME not in shell("dumpsys window | grep mCurrentFocus"):
        raise ValueError("foreground the game in Zanarkand – Overpass")
    if shell("wm size").splitlines()[-1].split(": ")[-1] not in ("1904x3040", "3040x1904"):
        raise ValueError("fixed touch coordinates require a 3040×1904 landscape display")
    line = shell(f"grep 'NRO nro484 loaded' {FILES}/log.txt | tail -1")
    match = re.search(r"base 0x([a-f0-9]+)", line)
    if not match:
        raise ValueError("current process did not log the FFX module base")
    base = int(match[1], 16)

    def peek(address, words=1):
        needle = f"DM_CTL: peek 0x{address:x}:"
        command = f"grep -F '{needle}' {FILES}/log.txt || true"
        previous = len(shell(command).splitlines())
        shell(f"echo 'peek {address:x} {words}' >> {FILES}/ctl.txt")
        for _ in range(10):
            time.sleep(0.05)
            lines = shell(command).splitlines()
            if len(lines) > previous:
                match = re.search(r"\(([0-9a-f ]+)\)$", lines[-1])
                if match:
                    return [int(word, 16) for word in match[1].split()][:words]
                break
        raise ValueError(f"no fresh readable DM_CTL result at 0x{address:x}")

    def field_status():
        return dict(guest_interval=peek(base + 0x112A0A0)[0],
                    has_field_control=peek(base + 0x1150344)[0],
                    movie_picture=peek(base + 0x39ADBCAC)[0])

    state = field_status()
    if state != dict(guest_interval=2, has_field_control=1, movie_picture=0):
        raise ValueError(f"expected controllable field play with guest interval 2: {state}")
    display = sample_display(shell, 8)
    if abs(display["display_fps"] - fps) > 2:
        raise ValueError(f"displayed {display['display_fps']:.2f} fps, expected {fps} fps")
    low, high = peek(base + 0x39D63930, 2)
    actor = (high << 32) | low
    if not actor:
        raise ValueError("no controlled player actor")

    def position():
        return struct.unpack("<fff", struct.pack("<3I", *peek(actor + 0x20, 3)))

    clock = base + 0x39D64A04
    begin = time.monotonic()
    ticks_before = peek(clock)[0]
    time.sleep(6)
    ticks_after = peek(clock)[0]
    elapsed = time.monotonic() - begin
    movement = []
    for x, y in ((525, 1228), (205, 1438)) * 2:
        start = position()
        shell(f"input touchscreen swipe {x} {y} {x} {y} 500")
        time.sleep(0.35)
        end = position()
        movement.append(dict(touch=[x, y], start=start, end=end,
                             distance=hypot(end[0] - start[0], end[2] - start[2])))
    if field_status() != state:
        raise ValueError("field state changed during measurement")
    return dict(target_fps=fps, display=display, clock_ticks=(ticks_after - ticks_before) & 0xFFFFFFFF,
                clock_wall_s=elapsed, field=state, movement=movement,
                mean_displacement=statistics.mean(row["distance"] for row in movement))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fps", type=int, required=True, choices=(30, 60))
    parser.add_argument("--serial", help="ADB device serial (defaults to adb's selection)")
    args = parser.parse_args()
    adb = ["adb", "-s", args.serial] if args.serial else ["adb"]

    def shell(command):
        return subprocess.check_output([*adb, "shell", command], text=True, timeout=15).strip()

    try:
        print(json.dumps(capture(shell, args.fps), indent=2, allow_nan=False))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
