#!/usr/bin/env python3
"""Compare the first Sinscale battle using screenshot boundaries and a one-shot real-draw marker."""
import argparse
import json
from pathlib import Path
import re
import struct

import analyze
from compare_x2 import region


PAIRS = ("f54cf8a2de32fcba/ec85cfb63d73357c", "796a2f0f5c81b1e5/8364c22ee24111da")
PIXEL = PAIRS[0].split("/")[1]
PIPE = re.compile(r"\[vk\] pipeline end result=(-?\d+) ms=([.\d]+) shaders=(\w+/\w+)/(\w+)")
PRESENT = re.compile(r"\[vk\] replay up to present (\d+):.*presents shown (\d+), no image (\d+), never drawn (\d+)")


def frame_metrics(rows, frame):
    r = rows[frame]
    return {key: r.get("@" + suffix) for key, suffix in (
        ("production_ms", "frame_ms"), ("display_ms", "presented_ms"), ("submit_cpu_ms", "sub_cpu_ms"),
        ("submit_wall_ms", "sub_wall_ms"), ("guest_gpu_span_ms", "gpu_ms"))}


def bounds(directory, start, end):
    entries = [json.loads(s) for s in (directory / "markers.jsonl").read_text().splitlines() if s.strip()]
    marks = []
    for label in (start, end):
        matches = [m for m in entries if m["tag"] == label]
        if len(matches) != 1 or not any((directory / "shots" / (label + ext)).is_file()
                                        for ext in (".png", ".jpg")):
            raise ValueError(f"need exactly one screenshot and marker for {label}")
        marks.append(matches[0])
    a, b = marks
    if (not a["pid"] or a["pid"] != b["pid"] or a["wall_s"] >= b["wall_s"] or
            any("org.nx2a.ffx" not in m["focus"] or not isinstance(m["frame"], int) for m in marks)):
        raise ValueError("scene markers do not bound one live FFX process")
    return a["frame"], b["frame"]


def pipeline_events(lines):
    events = []
    seed_phase = False
    checkpoint = 0
    for i, line in enumerate(lines):
        if "prewarm: queued " in line:
            seed_phase = True
        if "profile pipelines ready in" in line:
            seed_phase = False
        m = re.search(r"\[nvn\] timing up to frame (\d+):", line)
        if m:
            checkpoint = int(m[1])
        m = PIPE.search(line)
        if m and (m[3] in PAIRS or m[3].endswith("/" + PIXEL)):
            events.append(dict(line=i + 1, shaders=m[3], third_stage=m[4], result=int(m[1]),
                               compile_ms=float(m[2]), preceding_nvn_checkpoint=checkpoint, seed_phase=seed_phase))
    return events


def startup_cache(lines):
    def first(pattern):
        return next(m for line in lines if (m := re.search(pattern, line)))
    driver = first(r"pipeline cache (\d+) bytes; creation feedback").group(1)
    shipped = next((m for line in lines if (m := re.search(
        r"prewarm: queued (\d+) profile pipelines first, (\d+) unique total with (\d+) learned", line))), None)
    if shipped:
        seed, total, learned = map(int, shipped.groups())
    else:
        report = first(r"prewarm: (\d+) (?:recorded pipelines on|pipelines recorded)")
        learned = int(report.group(1))
        seed, total = 0, learned
    return dict(application_driver_cache_bytes=int(driver), learned_recipes=learned,
                shipped_recipes=seed, unique_prepared_queue=total)


def unique_reference_recipe(path):
    data = path.read_bytes()
    if len(data) < 8:
        raise ValueError("truncated reference full-state recipe file")
    magic, size = struct.unpack_from("<4sI", data)
    if magic != b"PPE3" or size != 1016 or (len(data) - 8) % size:
        raise ValueError("incompatible reference full-state recipe file")
    matches = [struct.unpack_from("<3Q", data, off) for off in range(8, len(data), size)
               if struct.unpack_from("<Q", data, off + 8)[0] == int(PIXEL, 16)]
    return matches == [tuple(int(s, 16) for s in PAIRS[0].split("/")) + (0,)]


def matched_draw(lines, events, lo, hi, env, reference_recipe):
    if env.get("DM_VK_UBO_LOG") != PIXEL + "#1" or env.get("DM_NVN_ASYNC", "0") != "0":
        return None, "needs a one-shot fragment c0 probe and synchronous queue replay"
    marker = re.compile(r"\[vk\] ubo: present (\d+) pass \d+ stage 1 c0 .* hash [0-9a-f]+:")
    hits = [(i, int(m[1])) for i, line in enumerate(lines) if (m := marker.search(line))]
    emitted = [e for e in events if e["shaders"].endswith("/" + PIXEL) and e["result"] == 0]
    if (not unique_reference_recipe(reference_recipe) or len(emitted) != 1 or not emitted[0]["seed_phase"] or
            emitted[0]["shaders"] != PAIRS[0] or env.get("DM_VK_PIPE_TIMING") != "1"):
        return None, "could not establish exactly one pipeline using the probed fragment shader in both runs"
    if len(hits) != 1 or not lo <= hits[0][1] <= hi:
        return None, f"expected exactly one c0 read inside the marked battle, found {hits}"
    index, frame = hits[0]
    # g_tex_frame is the number shown before the draw. NVN's current frame ID
    # is also zero-based. Show they still agree at a checkpoint *after* the draw:
    # Vulkan's Nth enqueue must precede NVN's Nth completed present; the Vulkan
    # log prints its cumulative shown count before incrementing it for N.
    for i in range(index + 1, len(lines)):
        m = PRESENT.search(lines[i])
        if not m:
            continue
        total, shown, missing, undrawn = map(int, m.groups())
        nvn = f"[nvn] timing up to frame {total}:"
        if (total > frame and shown == total - 1 and not (missing or undrawn) and
                any(nvn in line for line in lines[i + 1:i + 100])):
            return frame, f"first c0 bind for unique fragment {PIXEL}, verified against Vulkan/NVN checkpoint {total}"
        break
    return None, "the Vulkan and NVN counts could not establish a common frame ID"


def baseline_attack(lines, events, lo, hi):
    matches = []
    for index, line in enumerate(lines):
        long_frame = re.search(r"\[longframe\] frame (\d+) ", line)
        if not long_frame or not lo <= int(long_frame[1]) <= hi:
            continue
        preceding = [event["shaders"] for event in events
                     if index - 1 <= event["line"] <= index
                     and event["result"] == 0 and not event["seed_phase"]]
        if preceding == list(PAIRS):
            matches.append(int(long_frame[1]))
    if len(matches) != 1:
        return None, f"expected one long frame after the two successful pipeline creations, found {matches}"
    return matches[0], "two successful pipeline creations immediately preceding the logged long frame"


def capture(directory, start, end, reference_recipe=None):
    lo, hi = bounds(directory, start, end)
    if not 0 <= lo < hi:
        raise ValueError("scene markers must use increasing, nonnegative frame IDs")
    rows, malformed = analyze.read_frames(directory / "frames.tsv")
    lines = (directory / "run.log").read_text(errors="replace").splitlines()
    events = pipeline_events(lines)
    result = dict(screenshot_bounds=[start, end], inclusive_frame_bounds=[lo, hi], malformed_lines=malformed,
                  startup=startup_cache(lines),
                  command_menu_to_last_sinscale=region(rows, lo + 1, hi), pipeline_events=events)
    if result["command_menu_to_last_sinscale"].get("status") != "complete":
        raise ValueError("the trace does not contain every interval between the screenshots")
    if reference_recipe is None:
        frame, method = baseline_attack(lines, events, lo, hi)
    else:
        env = dict(line.split("=", 1) for line in (directory / "env.txt").read_text().splitlines()
                   if line and not line.startswith("#") and "=" in line)
        frame, method = matched_draw(lines, events, lo, hi, env, reference_recipe)
        result["seed_queue"] = [line for line in lines if "prewarm: queued " in line]
        result["seed_status"] = [line for line in lines if "profile pipelines ready" in line]
        result["driver_cache_at_start"] = [line for line in lines if "[vk]" in line and "creation feedback yes" in line]
    result["attack_first_use"] = dict(frame=frame, method=method, **(frame_metrics(rows, frame) if frame is not None else {}))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="baseline capture with learned vk_pipelines.bin")
    parser.add_argument("after", type=Path, help="candidate capture with env.txt")
    parser.add_argument("--before-start", default="ffx-battle-command")
    parser.add_argument("--before-end", default="ffx-battle-sinscales")
    parser.add_argument("--after-start", default="opt-ffx-command")
    parser.add_argument("--after-end", default="opt-ffx-last-sinscale")
    args = parser.parse_args()
    try:
        before = capture(args.before, args.before_start, args.before_end)
        after = capture(args.after, args.after_start, args.after_end, args.before / "vk_pipelines.bin")
    except (OSError, ValueError, StopIteration, KeyError) as error:
        parser.error(str(error) or "missing expected startup or frame markers")
    old, new = before["command_menu_to_last_sinscale"], after["command_menu_to_last_sinscale"]
    delta = {key: round(new[key] - old[key], 3) for key in (
        "display_fps", "display_p99_ms", "display_max_ms", "display_gt50", "display_gt100", "submit_cpu_max_ms")
        if new[key] is not None and old[key] is not None}
    result = dict(before=before, after=after, after_minus_before=dict(marked_encounter=delta))
    old, new = before["attack_first_use"], after["attack_first_use"]
    matched = old["frame"] is not None and new["frame"] is not None
    if matched:
        result["after_minus_before"]["matched_attack"] = {
            key: round(new[key] - old[key], 3) for key in (
                "production_ms", "display_ms", "submit_cpu_ms", "submit_wall_ms", "guest_gpu_span_ms")
            if new[key] is not None and old[key] is not None}
    print(json.dumps(result, indent=2))
    return int(not matched)


if __name__ == "__main__":
    raise SystemExit(main())
