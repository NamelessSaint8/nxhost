"""Exercise Android's real gamepad and joystick input paths with a uinput test device."""
import json
import os
import subprocess
import sys
import time

adb = [os.environ.get("NX2A_ADB", "adb")]
if serial := os.environ.get("NX2A_DEVICE"):
    adb.extend(("-s", serial))
name = "NX2A test gamepad"
buttons = {"bottom": 304, "right": 305, "left": 307, "top": 308,
           "lb": 310, "rb": 311, "lt": 312, "rt": 313,
           "select": 314, "start": 315, "mode": 316, "ls": 317, "rs": 318}
axes = {"move-x": (0, 32767), "move-y": (1, 32767),
        "look-x": (3, 32767), "look-y": (4, 32767),
        "hat-x": (16, 1), "hat-y": (17, 1)}

process = subprocess.Popen([*adb, "shell", "-T", "uinput", "-"], stdin=subprocess.PIPE, text=True)

def send(command, **fields):
    process.stdin.write(json.dumps({"id": 1, "command": command, **fields}) + "\n")
    process.stdin.flush()

def event(event_type, code, value):
    send("inject", events=[event_type, code, value, 0, 0, 0])

try:
    send("register", name=name, vid=4660, pid=51966, bus="usb",
         configuration=[{"type": "UI_SET_EVBIT", "data": ["EV_KEY", "EV_ABS"]},
                        {"type": "UI_SET_KEYBIT", "data": list(buttons.values())},
                        {"type": "UI_SET_ABSBIT", "data": [code for code, _ in axes.values()]}],
         abs_info=[{"code": code, "info": {"value": 0, "minimum": -limit, "maximum": limit}}
                   for code, limit in axes.values()])
    time.sleep(1.3)
    if sys.argv[1:] == ["probe"]:
        devices = subprocess.check_output([*adb, "shell", "dumpsys input"], text=True)
        for position, line in enumerate(devices.splitlines()):
            if name in line and "Device " in line:
                print("\n".join(devices.splitlines()[position:position + 30]))
                break
        else:
            sys.exit("Android did not register the test gamepad")
    else:
        for action in sys.argv[1:]:
            control, _, duration = action.partition(":")
            milliseconds = int(duration or 110)
            if control == "wait":
                time.sleep(milliseconds / 1000)
                continue
            send("updateTimeBase")
            if control in buttons:
                event_type, code, level = 1, buttons[control], 1
            else:
                axis, direction = control.rsplit("/", 1)
                code, limit = axes[axis]
                event_type, level = 3, int(direction) * limit
            event(event_type, code, level)
            send("delay", duration=milliseconds)
            event(event_type, code, 0)
            time.sleep(milliseconds / 1000 + 0.18)
finally:
    process.stdin.close()
    process.wait(timeout=5)
