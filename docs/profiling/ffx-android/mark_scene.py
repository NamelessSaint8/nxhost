"""Record a foreground FFX scene screenshot and the latest NVN frame marker."""

import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import time

PACKAGE = "org.nx2a.ffx"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    parser.add_argument("tag")
    parser.add_argument("--serial", help="ADB device serial (defaults to adb's selection)")
    parser.add_argument("--frames", default=f"{FILES}/ffx-frames.tsv")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,80}", args.tag):
        parser.error("tag must be 1 to 80 letters, digits, dashes or underscores")

    adb = ["adb", "-s", args.serial] if args.serial else ["adb"]

    def read(*command):
        return subprocess.check_output([*adb, *command], timeout=20)

    def active_process():
        pid = read("shell", "pidof", PACKAGE).decode().strip()
        windows = read("shell", "dumpsys", "window").decode(errors="replace")
        focus = next((line.strip() for line in windows.splitlines() if "mCurrentFocus=" in line), "")
        if PACKAGE + "/" not in focus or not pid.isdecimal():
            raise ValueError("expected one foreground FFX process")
        return pid, focus

    shot = args.capture / "shots" / f"{args.tag}.png"
    marks = args.capture / "markers.jsonl"
    try:
        if marks.is_file() and any(json.loads(line)["tag"] == args.tag for line in marks.read_text().splitlines()):
            raise ValueError("tag already appears in markers.jsonl")
        pid, focus = active_process()
        rows = read("shell", f"tail -100 {shlex.quote(args.frames)}").decode()
        frames = [int(fields[0]) for line in rows.splitlines()
                  if len(fields := line.split()) == 3 and fields[0].isdecimal() and fields[1] == "@t_s"]
        if not frames:
            raise ValueError("no timestamped frames found")
        wall_s = time.time()
        png = read("exec-out", "screencap", "-p")
        if not png.startswith(b"\x89PNG\r\n\x1a\n") or active_process()[0] != pid:
            raise ValueError("screenshot did not capture the marked process")
        shot.parent.mkdir(exist_ok=True, parents=True)
        with shot.open("xb") as output:
            output.write(png)
        entry = dict(tag=args.tag, wall_s=wall_s, frame=max(frames), pid=pid, focus=focus)
        with marks.open("a") as output:
            print(json.dumps(entry), file=output)
        print(json.dumps(entry))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
