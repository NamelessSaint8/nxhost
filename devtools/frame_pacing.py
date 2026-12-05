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


def verify_version(adb, package, expected):
    dump = adb.shell(f'dumpsys package {shlex.quote(package)}')
    match = re.search(r'^\s+versionCode=(\d+)\b', dump, re.MULTILINE)
    if match is None:
        raise CaptureError(f'Cannot read the installed version of {package}')
    if int(match[1]) != expected:
        raise CaptureError(f'{package} has versionCode {match[1]}, but this benchmark requires {expected}')


def activity_layer(listing, package):
    pattern = rf'(?:^|\{{)({re.escape(package)}/android\.app\.NativeActivity#\d+)(?=[ \r\n}}]|$)'
    matches = set(re.findall(pattern, listing, re.MULTILINE))
    if len(matches) != 1:
        raise CaptureError(f'Expected one NativeActivity layer for {package}; use --layer to select one')
    activity = matches.pop()
    # The direct Vulkan bridge presents through a child SurfaceControl.
    activity_id = activity.rsplit('#', 1)[1]
    pattern = rf'\{{(NX guest Vulkan video#\d+) parentId={activity_id}(?=[ \r\n}}]|$)'
    children = set(re.findall(pattern, listing))
    if len(children) > 1:
        raise CaptureError(f'Expected one guest Vulkan layer for {package}; use --layer to select one')
    return children.pop() if children else activity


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
        raise CaptureError('No displayed frames yet. Open the scene before starting capture.')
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
    raise CaptureError('Capture did not reach the requested duration. Keep the app in the foreground.')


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


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--profile', metavar='TITLE_ID', help='load an Android game profile')
    parser.add_argument('--benchmark', metavar='NAME', help='use the profile benchmark duration and start cue')
    parser.add_argument('--package', help='installed Android package name (defaults to the selected profile package)')
    parser.add_argument('--device', help='ADB serial (auto-selects the only connected device)')
    parser.add_argument('--layer', help='exact SurfaceFlinger layer name, if auto-detection fails')
    parser.add_argument('--seconds', type=float, help='capture duration (default: the benchmark duration or 45 seconds)')
    parser.add_argument('--samples', type=Path, help='save the displayed timestamps as a one-column TSV')
    parser.add_argument('--now', action='store_true', help='start sampling immediately')
    args = parser.parse_args(argv)
    args.cue = 'Press Enter when the scene is ready.'
    args.reference = None
    if bool(args.profile) != bool(args.benchmark):
        parser.error('--profile and --benchmark must be used together')
    if args.profile:
        from porter import profiles
        from porter.pipeline import version_code
        from porter.upstream import android_profile

        if not re.fullmatch(r'[0-9a-fA-F]{16}', args.profile):
            parser.error('--profile must be a 16-digit title ID')
        title_id = args.profile.upper()
        try:
            game, profile = profiles.by_title(int(title_id, 16))
            if game is not None and profile is None:
                profile = profiles.versioned_android(game)
            if profile is None:
                parser.error(f'{title_id} has no Android profile')
            benchmark = profile.benchmark(args.benchmark)
        except android_profile.ProfileError as error:
            parser.error(str(error))
        args.package = args.package or profile.package
        args.cue = benchmark.cue
        if args.seconds is None:
            args.seconds = benchmark.seconds
        args.reference = {'title_id': title_id, 'name': args.benchmark, 'version': benchmark.version}
        args.version_code = version_code(benchmark.version)
    if not args.package:
        parser.error('provide --package or select a profile benchmark')
    if args.seconds is None:
        args.seconds = 45
    if not math.isfinite(args.seconds) or args.seconds <= 0:
        parser.error('--seconds must be a positive finite number')
    return args


def main():
    args = parse_args()
    adb = Adb(str(find_adb() or 'adb'), args.device)

    try:
        adb.pick()
        if args.reference:
            verify_version(adb, args.package, args.version_code)
        if not args.now:
            print(args.cue, file=sys.stderr, flush=True)
            input()
        layer = args.layer or activity_layer(adb.shell('dumpsys SurfaceFlinger --list'), args.package)
        command = f'dumpsys SurfaceFlinger --latency {shlex.quote(layer)}'
        refresh, stamps = capture(lambda: adb.shell(command, timeout=3, retries=1), args.seconds)
        result = timing(stamps)
        if args.samples:
            args.samples.write_text('displayed_ns\n' + ''.join(f'{stamp}\n' for stamp in stamps),
                                    encoding='utf-8')
        if args.reference:
            result['benchmark'] = args.reference
        print(json.dumps({'package': args.package, 'layer': layer, 'refresh_ns': refresh, **result}, indent=2))
    except (AdbError, CaptureError, EOFError, OSError) as error:
        sys.exit(f'frame pacing: {error}')


if __name__ == '__main__':
    main()
