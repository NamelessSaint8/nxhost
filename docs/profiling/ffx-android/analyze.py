#!/usr/bin/env python3
"""Summarize Android DM_NVN_TSV frames and optional Vulkan 600-present reports.

Examples:
  analyze.py frames.tsv --frames opening=1200:2400 --target-fps 30
  analyze.py frames.tsv --seconds battle=90:120 --vk-log log.txt --json
  analyze.py frames.tsv --tags scenes.tsv --tag battle
  analyze.py frames.tsv --markers markers.jsonl --between battle=battle_start:battle_end

Ranges are half-open. The tags TSV has columns tag, start, end (NVN frames).
Choose windows from independently verified scene boundaries. A frame interval
counts only when its two adjacent frame samples both lie inside the window.
"""
import argparse
from collections import Counter
import csv
from dataclasses import dataclass
from itertools import groupby
import json
import math
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'nxnative/scripts'))
from bench import pct  # same nearest-rank convention as the repository's bench.py


@dataclass(frozen=True)
class Window:
    label: str
    unit: str
    start: float
    end: float

    def contains(self, frame, row):
        value = frame if self.unit == 'frames' else row.get('@t_s', math.nan)
        return self.start <= value < self.end


def window(label, unit, lo, hi):
    parse = int if unit == 'frames' else float
    lo, hi = parse(lo), parse(hi)
    if not label or not (math.isfinite(lo) and math.isfinite(hi) and 0 <= lo < hi):
        raise ValueError(f'invalid {unit} range for {label!r}')
    return Window(label, unit, lo, hi)


def requested_windows(args):
    windows = []
    for unit in ('frames', 'seconds'):
        for value in getattr(args, unit):
            label, sep, bounds = value.partition('=')
            if not sep:
                label, bounds = f'{unit} {value}', value
            lo, hi = bounds.split(':')
            windows.append(window(label, unit, lo, hi))
    if args.tags:
        with args.tags.open(encoding='utf-8') as f:
            for fields in csv.reader(f, delimiter='\t'):
                if not fields or fields[0].startswith('#') or fields[:2] == ['tag', 'start']:
                    continue
                label, lo, hi = fields
                windows.append(window(label, 'frames', lo, hi))
    if args.between:
        if not args.markers:
            raise ValueError('--between requires the driver\'s --markers JSONL')
        markers = {}
        with args.markers.open() as f:
            for ln in f:
                if not ln.strip():
                    continue
                marker = json.loads(ln)
                markers.setdefault(marker['tag'], []).append(marker)
        for spec in args.between:
            label, sep, bounds = spec.partition('=')
            if not sep:
                label, bounds = spec, spec
            start, end = bounds.split(':')
            endpoints = []
            for key in (start, end):
                hits = markers.get(key, [])
                if len(hits) != 1:
                    raise ValueError(f'expected one marker named {key!r}, found {len(hits)}')
                m = hits[0]
                if not isinstance(m['frame'], int) or not m.get('pid') or 'org.nx2a.ffx' not in m.get('focus', ''):
                    raise ValueError(f'marker {key!r} has no valid foreground FFX frame')
                endpoints.append(m)
            a, b = endpoints
            if a['pid'] != b['pid'] or b['wall_s'] < a['wall_s']:
                raise ValueError(f'{spec}: markers must describe one chronological process run')
            windows.append(window(label, 'frames', a['frame'], b['frame']))
    names = [w.label for w in windows]
    if len(names) != len(set(names)):
        raise ValueError('window labels must be unique')
    unknown = set(args.tag) - set(names)
    if unknown:
        raise ValueError('unknown window label(s): ' + ', '.join(sorted(unknown)))
    return [w for w in windows if not args.tag or w.label in args.tag]


def read_frames(path):
    rows = {}
    malformed = 0
    latest_time_frame = -1
    with path.open(errors='replace') as f:
        for raw in f:
            fields = raw.rstrip('\r\n').split('\t')
            if not raw.endswith('\n'):
                malformed += 1  # pulled while the app was writing its last line
                continue
            if len(fields) < 2 or not fields[1].startswith('@'):
                continue
            try:
                frame, metric, value = fields
                frame, value = int(frame), float(value)
                if frame < 0 or not math.isfinite(value):
                    raise ValueError
            except ValueError:
                malformed += 1
                continue
            if metric == '@t_s':
                if frame <= latest_time_frame:
                    raise ValueError(f'{path}: repeated/decreasing @t_s frame {frame}; use one run per file')
                latest_time_frame = frame
            rows.setdefault(frame, {})[metric] = value
    return rows, malformed


def describe(values):
    return dict(n=len(values), **{
        f'p{n}': round(pct(values, n), 3) if values else None for n in (50, 95, 99)
    }, maximum=round(max(values), 3) if values else None)


def observed_cadence(frames, rows, source):
    # A shown frame may have a timestamp but no interval because its predecessor
    # was discarded. Join across reported discards, never across unknown IDs.
    previous_id = last_shown = None
    spans = elapsed = 0
    for frame in frames:
        row = rows[frame]
        if previous_id is None or frame != previous_id + 1:
            last_shown = None
        previous_id = frame
        if row.get('@presented_ms') == -1:
            continue
        at = row.get('@pres_at_ms')
        if at is None:
            last_shown = None
            continue
        if last_shown is not None and at > last_shown:
            spans += 1
            elapsed += at - last_shown
        last_shown = at
    return dict(source=source, observed_intervals=spans, observed_duration_ms=round(elapsed, 3),
                fps=round(1000 * spans / elapsed, 3) if elapsed else None)


METRICS = {
    'frame_ms': '@frame_ms', 'present_interval_ms': '@presented_ms',
    'scheduled_interval_ms': '@display_ms', 'gpu_submission_span_ms': '@gpu_ms',
    'present_thread_cpu_ms': '@cpu_ms', 'process_cpu_ms': '@proc_cpu_ms',
    'submit_cpu_ms': '@sub_cpu_ms', 'submit_wall_ms': '@sub_wall_ms',
    'acquire_wait_ms': '@wait_ms', 'present_queue_wait_ms': '@pq_wait_ms',
    'nvn_ms': '@nvn_ms', 'between_present_calls_ms': '@work_ms',
}


def summarize(rows, selected, target_fps, present_source):
    ids = [f for f in sorted(rows) if selected.contains(f, rows[f])]
    times = {f: rows[f]['@t_s'] for f in ids if '@t_s' in rows[f] and rows[f].get('@frame_ms', 0) > 0}
    frames = [f for f in times if f - 1 in times and times[f - 1] < times[f]]
    result = dict(tag=selected.label, units=selected.unit, start=selected.start, end=selected.end,
                  timestamped_frames=len(times), intervals=len(frames), excluded_ids=len(ids) - len(frames))
    if not frames:
        result['status'] = 'no complete adjacent intervals'
        return result
    result.update(first_interval_end_frame=frames[0], last_interval_end_frame=frames[-1],
                  first_host_time_s=times[frames[0] - 1], last_host_time_s=times[frames[-1]])
    result['interval_counts'] = dict(Counter(str(int(rows[f]['@itv'])) for f in frames if '@itv' in rows[f]))
    result['metrics'] = metrics = {}
    for name, key in METRICS.items():
        lower = 0 if key in ('@frame_ms', '@presented_ms', '@display_ms') else -1
        vals = [rows[f][key] for f in frames if rows[f].get(key, -1) >= 0 and rows[f][key] > lower]
        metrics[name] = describe(vals)
    result['production_fps'] = round(1000 * len(frames) / sum(rows[f]['@frame_ms'] for f in frames), 3)
    cpu = [f for f in frames if rows[f].get('@proc_cpu_ms', -1) >= 0]
    result['process_cpu_cores_mean'] = (round(sum(rows[f]['@proc_cpu_ms'] for f in cpu) /
                                            sum(rows[f]['@frame_ms'] for f in cpu), 3) if cpu else None)
    shown = [rows[f]['@presented_ms'] for f in frames if rows[f].get('@presented_ms', 0) > 0]
    discarded = sum(rows[f].get('@presented_ms') == -1 for f in frames)
    result['present_samples'] = dict(positive=len(shown), reported_discarded=discarded,
                                     unknown=len(frames) - len(shown) - discarded)
    result['present_interval_rate_fps'] = round(1000 * len(shown) / sum(shown), 3) if shown else None
    result['timestamped_present_cadence'] = observed_cadence(sorted(times), rows, present_source)
    if target_fps:
        budget = 1000 / target_fps
        result['against_requested_target'] = dict(
            fps=target_fps, budget_ms=round(budget, 3), slow_threshold_ms=round(1.5 * budget, 3),
            frame_intervals_over_threshold=sum(rows[f]['@frame_ms'] > 1.5 * budget for f in frames),
            present_intervals_over_threshold=sum(x > 1.5 * budget for x in shown))
    return result


VULKAN_TOTALS = re.compile(
    r'replay up to present (\d+): draws (\d+), skipped \(no program (\d+), no target (\d+), '
    r'no pipeline (\d+)\), passes (\d+), clears folded \d+, dispatches (\d+) \(skipped (\d+)\), pipelines (\d+)')
VULKAN_TIMES = re.compile(
    r'replay per frame \(last 600\): ([\d.]+) draws, replay ([\d.]+) ms \(descriptor sets ([\d.]+), '
    r'pipeline keys ([\d.]+)\), queue submit ([\d.]+) ms, uniform shadows ([\d.]+) KB; '
    r'GPU timestamp span ([\d.]+) ms .*?texture uploads ([\d.]+) \(([\d.]+) MB, ([\d.]+) ms\)')
COUNTERS = ('draws', 'skip_program', 'skip_target', 'skip_pipeline', 'passes', 'dispatches', 'skip_dispatch', 'pipelines')
PER_FRAME = ('draws', 'replay_ms', 'descriptor_ms', 'pipeline_key_ms', 'queue_submit_ms', 'uniform_shadow_kib',
             'gpu_span_ms', 'texture_uploads', 'upload_mib', 'upload_ms')


def vulkan_periods(path):
    periods, previous, current = [], None, None
    with path.open(errors='replace') as f:
        for line in f:
            if totals := VULKAN_TOTALS.search(line):
                end, *counts = map(int, totals.groups())
                current = dict(first_present=end - 599, last_present=end)
                if end == 600:
                    current['period_totals'] = dict(zip(COUNTERS, counts))
                elif previous and end == previous[0] + 600 and all(a >= b for a, b in zip(counts, previous[1])):
                    current['period_totals'] = dict(zip(COUNTERS, (a - b for a, b in zip(counts, previous[1]))))
                previous = end, counts
                periods.append(current)
            elif current is not None and (timing := VULKAN_TIMES.search(line)):
                current['mean_per_present'] = dict(zip(PER_FRAME, map(float, timing.groups())))
                current = None
    return periods


def presentation_gpu(path, ranges):
    # The timestamp here is CLOCK_MONOTONIC seconds since boot, sampled on
    # submit. NVN @t_s is relative to host start. Compare by explicit Vulkan
    # ticket range, or by consecutive extents, without joining those clocks.
    rows = {}
    dims = ('source_w', 'source_h', 'crop_w', 'crop_h', 'present_w', 'present_h')
    with path.open() as f:
        data = csv.DictReader(f, delimiter='\t')
        required = {'ticket', 'time_s', 'gpu_ms', *dims}
        if not required <= set(data.fieldnames or []):
            raise ValueError(f'{path}: unexpected presentation GPU columns')
        for r in data:
            try:
                ticket, t, ms = int(r['ticket']), float(r['time_s']), float(r['gpu_ms'])
                sizes = tuple(int(r[k]) for k in dims)
            except (TypeError, ValueError):
                continue
            if ticket > 0 and all(n > 0 for n in sizes) and math.isfinite(t) and math.isfinite(ms) and ms >= 0:
                if ticket in rows:
                    raise ValueError(f'{path}: duplicate Vulkan ticket {ticket}; use one run per TSV')
                rows[ticket] = t, ms, sizes
    if not rows:
        return []
    windows = []
    for spec in ranges:
        label, sep, bounds = spec.partition('=')
        if not sep:
            label, bounds = spec, spec
        windows.append(window(label, 'frames', *bounds.split(':')))
    result = []
    for w in windows or [Window('all', 'frames', min(rows), max(rows) + 1)]:
        tickets = (k for k in sorted(rows) if w.start <= k < w.end)
        for sizes, group in groupby(tickets, key=lambda k: rows[k][2]):
            ids = list(group)
            result.append(dict(tag=w.label, first_ticket=ids[0], last_ticket=ids[-1],
                               first_submit_monotonic_s=rows[ids[0]][0], last_submit_monotonic_s=rows[ids[-1]][0],
                               **dict(zip(dims, sizes)), present_command_gpu_ms=describe([rows[k][1] for k in ids])))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('tsv', type=Path)
    parser.add_argument('--frames', action='append', default=[], metavar='[TAG=]FIRST:END')
    parser.add_argument('--seconds', action='append', default=[], metavar='[TAG=]FIRST:END')
    parser.add_argument('--tags', type=Path, help='TSV of tag, start frame, exclusive end frame')
    parser.add_argument('--tag', action='append', default=[], help='select a named window; repeatable')
    parser.add_argument('--markers', type=Path, help='markers.jsonl from mark_scene.py')
    parser.add_argument('--between', action='append', default=[], metavar='[TAG=]START_MARK:END_MARK',
                        help='use marker frame indices in the foreground process; repeatable')
    parser.add_argument('--target-fps', type=float, help='explicit budget for slow-interval counts')
    parser.add_argument('--present-source', choices=('unknown', 'vk-display', 'handoff'), default='unknown',
                        help='label the verified source of @presented_ms for this recording')
    parser.add_argument('--vk-log', type=Path, help='optional Android files/log.txt for Vulkan counters')
    parser.add_argument('--present-tsv', type=Path, help='optional DM_VK_PRESENT_TIMES_OUT swapchain GPU timings')
    parser.add_argument('--tickets', action='append', default=[], metavar='[TAG=]FIRST:END',
                        help='explicit half-open Vulkan ticket range for --present-tsv; repeatable')
    parser.add_argument('--json', action='store_true', help='write the complete report as JSON')
    args = parser.parse_args()
    if args.target_fps is not None and not (math.isfinite(args.target_fps) and args.target_fps > 0):
        parser.error('--target-fps must be finite and positive')
    if args.tickets and not args.present_tsv:
        parser.error('--tickets requires --present-tsv')
    try:
        rows, malformed = read_frames(args.tsv)
        if not any('@t_s' in r and r.get('@frame_ms', 0) > 0 for r in rows.values()):
            raise ValueError('no complete NVN frame timings in ' + str(args.tsv))
        windows = requested_windows(args) or [Window('all', 'frames', min(rows), max(rows) + 1)]
        result = dict(source=str(args.tsv), present_source=args.present_source, malformed_metric_rows=malformed,
                      windows=[summarize(rows, w, args.target_fps, args.present_source) for w in windows])
        if args.vk_log:
            result['vulkan_600_present_periods'] = vulkan_periods(args.vk_log)
        if args.present_tsv:
            result['presentation_gpu_periods'] = presentation_gpu(args.present_tsv, args.tickets)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    if args.json:
        print(json.dumps(result, indent=2, allow_nan=False))
        return
    print(f'Presentation sample source: {args.present_source}. Incomplete or malformed rows: {malformed}')
    for w in result['windows']:
        print(f"\n{w['tag']}  {w['units']} [{w['start']}, {w['end']})  {w['intervals']} complete intervals")
        if not w['intervals']:
            continue
        print(f"Production {w['production_fps']} fps; sampled present intervals {w['present_interval_rate_fps']} fps; "
              f"discarded {w['present_samples']['reported_discarded']}, unknown {w['present_samples']['unknown']}")
        c = w['timestamped_present_cadence']
        print(f"Timestamped presents: {c['fps']} fps over {c['observed_intervals']} intervals "
              f"in {c['observed_duration_ms']} ms ({c['source']})")
        print('metric\tn\tp50_ms\tp95_ms\tp99_ms\tmax_ms')
        for name, stats in w['metrics'].items():
            print(name, *(stats[k] if stats[k] is not None else '-' for k in ('n', 'p50', 'p95', 'p99', 'maximum')), sep='\t')
        if 'against_requested_target' in w:
            print('Target comparison', json.dumps(w['against_requested_target']))
    if args.vk_log:
        for p in result['vulkan_600_present_periods']:
            print('Vulkan period', json.dumps(p))
    if args.present_tsv:
        for p in result['presentation_gpu_periods']:
            print('Presentation GPU period', json.dumps(p))


if __name__ == '__main__':
    main()
