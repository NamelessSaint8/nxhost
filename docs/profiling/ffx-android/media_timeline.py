"""Align the X-2 concert's media teardown with the guest frame trace."""

import argparse
import csv
import json
from pathlib import Path
import re
import statistics


def capture(directory):
    rows = {}
    with (directory / "frames.tsv").open() as source:
        for line in source:
            pieces = line.rstrip().split("\t")
            if len(pieces) == 3 and pieces[0].isdigit():
                frame, key, value = pieces
                rows.setdefault(int(frame), {})[key] = float(value)
    with (directory / "present.tsv").open() as source:
        submit_ms = {int(r["ticket"]): 1000 * float(r["time_s"])
                     for r in csv.DictReader(source, delimiter="\t")}
    lines = (directory / "run.log").read_text().splitlines()
    movie = next(i for i, line in enumerate(lines) if "destroyed: 6639 packets in" in line)
    # Use the host frame with the first long interval after the last concert
    # packet. Constrain the startup alignment to nearby normal movie frames.
    first_long = next(line for line in lines[movie:] if "[longframe] frame" in line)
    anchor = int(re.search(r"frame (\d+)", first_long)[1])
    calibration = [submit_ms[f + 1] - rows[f]["@call_ms"]
                   for f in range(anchor - 180, anchor - 40)
                   if f + 1 in submit_ms and "@call_ms" in rows.get(f, {})]
    origin_ms = statistics.median(calibration)
    base = origin_ms + rows[anchor-1]["@call_ms"]
    spans = []
    for line in lines:
        m = re.search(r"op=(\S+) object=\S+ id=(\d+) tid=(\d+) begin_ns=(\d+) end_ns=(\d+)", line)
        if not m or "[media-timing]" not in line:
            continue
        name, i, tid, begin, end = m.groups()
        begin_ms, end_ms = int(begin) / 1e6, int(end) / 1e6
        if base - 1000 <= end_ms <= base + 4000:
            spans.append(dict(op=name, id=int(i), tid=int(tid),
                              start_ns=int(begin), end_ns=int(end),
                              begin_ms=round(begin_ms - base, 3),
                              end_ms=round(end_ms - base, 3),
                              elapsed_ms=round(end_ms - begin_ms, 3)))
    frames = []
    for f in range(anchor - 2, anchor + 30):
        entry = rows[f]
        attributes = ("@frame_ms", "@cpu_ms", "@proc_cpu_ms", "@sub_cpu_ms", "@gpu_ms", "@pso_new")
        frames.append(dict(frame=f, present_call_ms=round(origin_ms + entry["@call_ms"] - base, 3),
                           **{a.lstrip("@"): entry.get(a) for a in attributes}))
    reads = []
    for line in lines:
        if "[fs-slow]" not in line:
            continue
        m = re.search(r"begin_ns=(\d+) end_ns=(\d+) duration_ms=(\S+) tid=(\d+)", line)
        begin, end = (int(value) / 1e6 for value in m.groups()[:2])
        if end >= base - 80 and begin <= base + 2500:
            reads.append(dict(begin_ms=round(begin - base, 3), end_ms=round(end - base, 3),
                              duration_ms=float(m[3]), tid=int(m[4]), detail=line.split(" entry=", 1)[-1]))
    return dict(anchor_frame=anchor, approximate_start_mono_ms=base,
                alignment="matched ticket f+1 to NVN frame f, calibrated by median submit overhead",
                calibration_ms_spread=round(max(calibration) - min(calibration), 3),
                media=sorted(spans, key=lambda x: x["begin_ms"]), frame_calls=frames,
                slow_reads=sorted(reads, key=lambda x: x["begin_ms"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path, help="directory with frames.tsv, present.tsv and run.log")
    args = parser.parse_args()
    try:
        print(json.dumps(capture(args.capture), indent=2))
    except (OSError, StopIteration, KeyError, statistics.StatisticsError) as error:
        parser.error(str(error) or "capture is missing the concert or the surrounding measurements")
