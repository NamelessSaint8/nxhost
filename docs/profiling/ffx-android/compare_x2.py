#!/usr/bin/env python3
"""Compare the X-2 concert handoff using actual display timing from two local captures."""
import argparse
import json
import math
import re
from pathlib import Path
import sys

import analyze


def metric(rows, frame, key):
    return rows.get(frame, {}).get(key)


def sequence(rows, frame, signature):
    return all((metric(rows, frame + i, "@mprotect_calls"), metric(rows, frame + i, "@mprotect_pages")) == pair
               for i, pair in enumerate(signature))


def near_sequence(rows, frame, signature):
    # The post-concert cold repeat varied by two protection calls and eight
    # protected pages on the 1,049-page resource. Require every frame to match
    # this fingerprint, with a minimum of four matching small/large/idle bins.
    for i, (calls, pages) in enumerate(signature):
        actual_calls = metric(rows, frame + i, "@mprotect_calls")
        actual_pages = metric(rows, frame + i, "@mprotect_pages")
        if actual_calls is None or actual_pages is None:
            return False
        if pages < 20:
            if actual_calls != calls or abs(actual_pages - pages) > (1 if pages else 0):
                return False
        elif abs(actual_calls - calls) > 2 or abs(actual_pages - pages) > math.ceil(pages * 0.02):
            return False
    return True


def handoff_frame(rows, lines):
    """Identify the boundary by movie identity and guest-buffer activity, independently of stall size."""
    ends = [i for i, line in enumerate(lines) if re.search(r"\[movie\] decoder .*destroyed: 6639 packets in, 6639 frames out;", line)]
    if len(ends) != 1:
        raise ValueError(f"expected one complete 6639-frame X-2 concert, found {len(ends)}")
    end = ends[0]
    checkpoint = re.compile(r"\[nvn\] timing up to frame (\d+):")
    before = [int(m[1]) for line in lines[:end] if (m := checkpoint.search(line))]
    after = [int(m[1]) for line in lines[end + 1:] if (m := checkpoint.search(line))]
    if not before or not after:
        raise ValueError("missing frame checkpoints bracketing concert decoder shutdown")
    lo, hi = before[-1], after[0]
    # The AVC picture buffers generated exactly two protection calls for 1,922 pages
    # in the reference capture. Find the end of this sustained movie pattern in the
    # bounded region, even when a warm run no longer produces a long-frame message.
    pattern = [(2, 1922)] * 8 + [(0, 0)]
    matches = [f for f in range(lo + 1, hi + 1) if sequence(rows, f - 8, pattern)]
    for line in lines[end + 1:]:
        if checkpoint.search(line):
            break
        m = re.search(r"\[longframe\] frame (\d+) .*?whole frame ([\d.]+) ms", line)
        if m:
            f = int(m[1])
            frame_ms = metric(rows, f, "@frame_ms")
            if len(matches) == 1 and 0 <= f - matches[0] <= 2 and frame_ms is not None and abs(frame_ms - float(m[2])) < 0.11:
                return f, f"first logged long frame after decoder destruction, {f - matches[0]} frames after the concert buffer pattern ended"
            break
    if len(matches) == 1:
        return matches[0], "unique end of concert buffer pattern between decoder-shutdown checkpoints"
    raise ValueError(f"ambiguous movie-to-game boundary inside checkpoints {lo}–{hi} ({len(matches)} buffer matches)")


def region(rows, first, last):
    # first and last are *interval-ending* IDs, inclusive. summarize requires both
    # endpoints of each interval inside its half-open NVN frame window.
    window = analyze.Window("scene", "frames", first - 1, last + 1)
    result = analyze.summarize(rows, window, 30, "vk-display")
    expected = last - first + 1
    answer = dict(interval_end_ids=[first, last], expected=expected, complete_intervals=result["intervals"])
    if result["intervals"] != expected:
        return dict(answer, status="incomplete producer interval window")
    samples = result["metrics"]
    displays = [(metric(rows, f, "@presented_ms"), f) for f in range(first, last + 1)]
    displays = [(value, f) for value, f in displays if value is not None and value > 0]
    cpu = [(metric(rows, f, "@sub_cpu_ms"), f) for f in range(first, last + 1)]
    cpu = [(value, f) for value, f in cpu if value is not None and value >= 0]
    highest_cpu = max(cpu, default=(None, None))[1]
    return dict(answer, status="complete", display_samples=result["present_samples"],
                elapsed_production_ms=round(1000 * (result["last_host_time_s"] - result["first_host_time_s"]), 3),
                display_fps=result["timestamped_present_cadence"]["fps"],
                display_p99_ms=samples["present_interval_ms"]["p99"], display_max_ms=samples["present_interval_ms"]["maximum"],
                display_max_frame=max(displays, default=(None, None))[1],
                display_gt50=sum(v > 50 for v, _ in displays), display_gt100=sum(v > 100 for v, _ in displays),
                submit_cpu_max_ms=samples["submit_cpu_ms"]["maximum"], submit_cpu_max_frame=highest_cpu,
                gpu_at_submit_cpu_max_ms=metric(rows, highest_cpu, "@gpu_ms"))


def render_start(rows, handoff):
    # The previous run moves from <2 ms of GPU work in the loading loop to
    # >7 ms for successive rendered 3D frames. Check the separation in each run.
    for f in range(handoff + 5, handoff + 120):
        before = [metric(rows, j, "@gpu_ms") for j in range(f - 4, f)]
        after = [metric(rows, j, "@gpu_ms") for j in range(f, f + 8)]
        if all(x is not None and 0 <= x < 3 for x in before) and all(x is not None and x > 4 for x in after):
            return f
    return None


def capture(directory):
    frames = directory / "frames.tsv"
    log = directory / "run.log"
    rows, malformed = analyze.read_frames(frames)
    handoff, method = handoff_frame(rows, log.read_text(errors="replace").splitlines())
    rendered = render_start(rows, handoff)
    first = min(f for f, row in rows.items() if "@t_s" in row)
    if rendered is None:
        return dict(status="unaligned", reason="no sustained rendered-arena transition after movie", handoff_frame=handoff)
    output = dict(status="aligned", first_timestamped_frame=first, first_present_t_s=rows[first]["@t_s"],
                  decoder_alignment=method, handoff_frame=handoff,
                  rendered_start_frame=rendered, malformed_tsv_lines=malformed, movie_shutdown=region(rows, handoff, handoff),
                  loading_before_3d=region(rows, handoff + 1, rendered - 1),
                  rendered_window_definition="first 1200 complete NVN intervals starting with sustained arena GPU work, excluding the movie shutdown and intervening loading intervals",
                  rendered_1200=region(rows, rendered, rendered + 1199),
                  handoff_through_rendered_1200=region(rows, handoff, rendered + 1199))
    # Exact guest resource activity around the two first-use pipeline stalls in
    # the prior run. An optimized run can match even if no long frame is logged.
    for name, offset, signature in [
        ("arena_first_use", 38, [(6, 1049), (4, 361), (3, 10), (2, 8), (0, 0)]),
        ("arena_second_use", 846, [(1, 85), (1, 11), (5, 99), (0, 0), (0, 0)]),
    ]:
        hits = [f for f in range(rendered, rendered + 1200) if sequence(rows, f, signature)]
        alignment = "exact five-frame guest resource sequence"
        if not hits:
            hits = [f for f in range(rendered, rendered + 1200) if near_sequence(rows, f, signature)]
            alignment = "five-frame resource sequence, within two calls and 2% pages on large allocations, exact small call counts and one page of alignment tolerance"
        if len(hits) == 1 and abs(hits[0] - handoff - offset) <= 60:
            output[name] = dict(alignment=alignment, offset=hits[0] - handoff, **region(rows, hits[0], hits[0]))
        else:
            output[name] = dict(status="unaligned", reason="expected one resource signature near the reference offset",
                                candidate_offsets=[f - handoff for f in hits],
                                reference_offset_from_shutdown=offset)
    # Exploratory cross-check from the two clean runs. Equal guest activity
    # spreads over more frames once the CPU stop disappears. Retain the original
    # five-frame reference result above; this criterion uses no timing statistic.
    bursts = []
    for f in range(rendered, rendered + 1200 - 7):
        if not sequence(rows, f - 2, [(0, 0), (0, 0), (1, 85), (1, 12)]):
            continue
        if not sequence(rows, f + 6, [(0, 0), (0, 0)]):
            continue
        rest = [rows.get(i, {}) for i in range(f + 2, f + 6)]
        if all("@mprotect_calls" in row and "@mprotect_pages" in row for row in rest):
            if sum(row["@mprotect_calls"] for row in rest) == 5 and sum(row["@mprotect_pages"] for row in rest) == 101:
                bursts.append(f)
    if len(bursts) == 1:
        f = bursts[0]
        output["arena_second_resource_burst"] = dict(
            alignment="exploratory unique match from both clean runs: 85, 12, then 101 pages in five calls across four intervals",
            first_interval=region(rows, f, f), **region(rows, f, f + 5))
    else:
        output["arena_second_resource_burst"] = dict(status="unaligned", candidate_offsets=[f - handoff for f in bursts])
    return output


def comparison(before, after):
    changes = {}
    for key in ("movie_shutdown", "loading_before_3d", "rendered_1200", "handoff_through_rendered_1200", "arena_first_use", "arena_second_use", "arena_second_resource_burst"):
        left = before.get(key, {})
        right = after.get(key, {})
        if left.get("status") != "complete" or right.get("status") != "complete":
            changes[key] = dict(status="no comparison", reason="at least one interval window was unavailable or incomplete")
            continue
        changes[key] = {field: round(right[field] - left[field], 3) for field in
                        ("elapsed_production_ms", "display_p99_ms", "display_max_ms", "submit_cpu_max_ms", "display_gt50", "display_gt100")
                        if left.get(field) is not None and right.get(field) is not None}
    return changes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="baseline directory with frames.tsv and run.log")
    parser.add_argument("after", type=Path, help="candidate directory with frames.tsv and run.log")
    args = parser.parse_args()
    result = {}
    for label, path in (("before", args.before), ("after", args.after)):
        try:
            result[label] = capture(path)
        except (OSError, ValueError) as error:
            result[label] = dict(status="unavailable", reason=str(error))
    result["after_minus_before"] = comparison(result["before"], result["after"])
    print(json.dumps(result, indent=2))
    return int(any(run.get("rendered_1200", {}).get("status") != "complete"
                   for run in (result["before"], result["after"])))


if __name__ == "__main__":
    sys.exit(main())
