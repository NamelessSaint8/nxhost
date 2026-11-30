"""Measure displayed frame intervals from an Android app's SurfaceFlinger layer."""

import argparse
import json
import math
import re
import shlex
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from porter.adb import Adb, AdbError  # noqa: E402
from porter.toolchain import find_adb  # noqa: E402


NS = 1_000_000_000
PENDING = 2**63 - 1


class CaptureError(RuntimeError):
    pass


def activity_layer(listing, package):
    pattern = rf'(?:^|\{{)({re.escape(package)}/android\.app\.NativeActivity#\d+)(?=[ \r\n}}]|$)'
    matches = set(re.findall(pattern, listing, re.MULTILINE))
    if len(matches) != 1:
        raise CaptureError(f'Expected one NativeActivity layer for {package}; use --layer to select one')
    return matches.pop()


def latency_sample(output):
    lines = output.splitlines()
    if not lines or not lines[0].strip().isdecimal() or int(lines[0]) <= 0:
        raise CaptureError('SurfaceFlinger did not return a refresh period for this layer')
    displayed = set()
    for line in lines[1:]:
        fields = line.split()
        if len(fields) == 3 and fields[1].isdecimal():
            timestamp = int(fields[1])
            if 0 < timestamp < PENDING:
                displayed.add(timestamp)
    return int(lines[0]), displayed


def capture(read_latency, seconds):
    refresh, initial = latency_sample(read_latency())
    if not initial:
        raise CaptureError('No displayed frames yet; start the replay before starting capture')
    stamps = [max(initial)]
    end = stamps[0] + round(seconds * NS)
    deadline = time.monotonic() + seconds + 5
    while time.monotonic() < deadline:
        time.sleep(0.15)
        period, current = latency_sample(read_latency())
        if period != refresh:
            raise CaptureError('Display refresh period changed during capture')
        if stamps[-1] not in current:
            raise CaptureError('Surface changed or the SurfaceFlinger history rolled over during capture')
        for timestamp in sorted(t for t in current if t > stamps[-1]):
            if timestamp >= end:
                if timestamp == end:
                    stamps.append(timestamp)
                return refresh, stamps
            stamps.append(timestamp)
    raise CaptureError('Capture did not reach the requested duration; keep the replay in the foreground')


def timing(stamps):
    if len(stamps) < 2:
        raise CaptureError('Capture contains fewer than two displayed frames')
    gaps = sorted(after - before for before, after in zip(stamps, stamps[1:]))
    span = (stamps[-1] - stamps[0]) / NS
    result = {
        'displayed_fps': len(gaps) / span,
        'elapsed_s': span,
        'displayed_frames': len(stamps),
        'max_ms': gaps[-1] / 1e6,
        'gaps_around_33_ms': sum(31_500_000 <= gap <= 35_500_000 for gap in gaps),
        'over_50_ms': sum(gap > 50_000_000 for gap in gaps),
    }
    for percent in (50, 95, 99):
        result[f'p{percent}_ms'] = gaps[math.ceil(percent * len(gaps) / 100) - 1] / 1e6
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, help='the installed Android package name')
    parser.add_argument('--device', help='ADB serial (auto-selects the only connected device)')
    parser.add_argument('--layer', help='exact SurfaceFlinger layer name, if auto-detection fails')
    parser.add_argument('--seconds', type=float, default=45, help='capture duration (default: 45)')
    parser.add_argument('--samples', type=Path, help='save the displayed timestamps as a one-column TSV')
    parser.add_argument('--now', action='store_true', help='start sampling immediately')
    args = parser.parse_args()
    if not math.isfinite(args.seconds) or args.seconds <= 0:
        parser.error('--seconds must be a positive finite number')
    adb = Adb(str(find_adb() or 'adb'), args.device)

    try:
        adb.pick()
        if not args.now:
            print('Start the replay, then press Enter when the match clock is counting down.',
                  file=sys.stderr, flush=True)
            input()
        layer = args.layer or activity_layer(adb.shell('dumpsys SurfaceFlinger --list'), args.package)
        command = f'dumpsys SurfaceFlinger --latency {shlex.quote(layer)}'
        refresh, stamps = capture(lambda: adb.shell(command, timeout=3, retries=1), args.seconds)
        result = timing(stamps)
        if args.samples:
            args.samples.write_text('displayed_ns\n' + ''.join(f'{stamp}\n' for stamp in stamps),
                                    encoding='utf-8')
        print(json.dumps({'package': args.package, 'layer': layer, 'refresh_ns': refresh, **result}, indent=2))
    except (AdbError, CaptureError, EOFError, OSError) as error:
        parser.exit(1, f'frame pacing: {error}\n')


if __name__ == '__main__':
    main()
