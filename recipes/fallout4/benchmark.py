"""Record displayed frames on a Fallout 4 benchmark route."""

import argparse
import json
import os
from pathlib import Path
import re
import shlex
import signal
import subprocess
import sys


PACKAGE = 'org.nx2a.fallout4.test'
DURATION = 24
DENSE_DURATION = 120
RECIPE = Path(__file__).resolve().parent
WALK = ('move-y/-1:1450', 'move-y/1:1450')
SWEEP = ('look-x/-1:320', 'look-x/1:320')
ROUTES = {
    'vault': (
        'Vault 111 hallway walk and camera sweep',
        'Load the first-person Vault 111 checkpoint facing the closed 111 door and press Enter. ',
        ('look-x/1:85', *WALK, *SWEEP, *WALK, *SWEEP, *WALK,
         'look-x/-1:320', 'look-x/1:235', *WALK),
    ),
    'sanctuary': (
        'Sanctuary Hills evacuation street and camera sweep',
        'Load the outdoor Sanctuary Hills save facing the blue Vault-Tec van and press Enter. ',
        ('move-y/-1:1170', 'look-x/1:410', 'look-x/1:86', 'move-y/-1:3300',
         'look-x/1:113', 'move-y/-1:5300', 'look-x/-1:140', 'move-y/-1:1400',
         'look-x/-1:340', 'wait:1000', 'look-x/1:650', 'wait:1000', 'look-x/-1:320'),
    ),
    'sanctuary-pan': (
        'Sanctuary Hills fixed-position street camera sweep',
        'Load the outdoor Sanctuary Hills save facing the blue Vault-Tec van and press Enter. ',
        ('look-x/1:320', 'wait:1100', 'look-x/-1:640', 'wait:1100',
         'look-x/1:320', 'wait:700') * 4,
    ),
    'sanctuary-sidewalk': (
        'Sanctuary Hills sidewalk traversal',
        'Load the outdoor Sanctuary Hills save facing the blue Vault-Tec van and press Enter. ',
        ('move-x/1:2300', 'wait:450', 'move-x/-1:4600', 'wait:450',
         'move-x/1:4600', 'wait:450', 'move-x/-1:4600', 'wait:450', 'move-x/1:2300'),
    ),
    'diamond-city-market': (
        'Diamond City market traversal',
        'Start at the market entrance facing the stalls. After capture starts, hold the camera for '
        'ten seconds, walk through the market, sweep across the crowd and storefronts, and return '
        'to the entrance view. Press Enter when ready. ',
        (),
    ),
    'sanctuary-built': (
        'Built-up Sanctuary Hills traversal',
        'Start at the roadside facing the main build with the workshop menu closed. After capture starts, '
        'hold the camera for ten seconds, walk through the build past structures and lights, and return '
        'to the starting view. Press Enter when ready. ',
        (),
    ),
}


def screenshot(adb, remote_directory, output):
    remote = f'{remote_directory}/{output.name}'
    adb.shell(f'screencap -p {shlex.quote(remote)}')
    adb.run('pull', remote, output)


def run(args):
    sys.path.insert(0, str(args.checkout.resolve()))
    from porter.adb import Adb
    from devtools.frame_pacing import activity_layer, capture, latency_sample, timing, verify_version
    from porter.toolchain import find_adb

    adb = Adb(find_adb() or 'adb', args.device, timeout=10, log=lambda message: print(message, file=sys.stderr))
    serial = adb.pick()
    verify_version(adb, PACKAGE, 1)
    volumes = adb.shell('sm list-volumes all')
    adopted = set(re.findall(r'^private:\S+ mounted ([0-9a-f-]+)$', volumes, re.M))
    portable = re.findall(r'^public:\S+ mounted ([0-9a-fA-F-]+)$', volumes, re.M)
    apk = adb.shell(f'pm path {PACKAGE}').strip().removeprefix('package:')
    if not any(apk.startswith(f'/mnt/expand/{volume}/') for volume in adopted):
        raise RuntimeError(f'{PACKAGE} must be installed on the adopted microSD volume')

    files = None
    for volume in portable:
        candidate = f'/storage/{volume}/Android/data/{PACKAGE}/files'
        manifest = adb.shell(f'cat {shlex.quote(candidate + "/nx2a-data.json")}', check=False).strip()
        info = json.loads(manifest) if manifest else {}
        if (info.get('title_id'), info.get('display'), info.get('package')) == (
            '0400B7A02454A000', '1.11.290.0', PACKAGE,
        ):
            files = candidate
            break
    if files is None:
        raise RuntimeError('The Fallout 4 1.11.290.0 data pack must be mounted on the portable microSD volume')
    route, cue, actions = ROUTES[args.route]
    if not args.now:
        input(cue)

    args.output.mkdir(parents=True, exist_ok=False)
    digest = adb.shell(f'sha256sum {shlex.quote(apk)}').split()[0]
    layer = activity_layer(adb.shell('dumpsys SurfaceFlinger --list'), PACKAGE)
    image_directory = None
    if not actions:
        captures = shlex.quote(f'{files}/captures')
        template = shlex.quote(f'{files}/captures/{args.route}.XXXXXX')
        image_directory = adb.shell(f'mkdir -p {captures} && mktemp -d {template}').strip()
        screenshot(adb, image_directory, args.output / 'start.png')

    query = f'dumpsys SurfaceFlinger --latency {shlex.quote(layer)}'
    initial = adb.shell(query, timeout=3, retries=1)
    if not latency_sample(initial)[1]:
        raise RuntimeError('The Fallout 4 game layer has no displayed frames')

    def sample():
        nonlocal initial
        if initial is not None:
            output, initial = initial, None
            return output
        return adb.shell(query, timeout=3, retries=1)

    if actions:
        env = dict(os.environ, NX2A_DEVICE=serial, NX2A_ADB=adb.exe)
        with subprocess.Popen([sys.executable, str(RECIPE / 'pad.py'), *actions], env=env) as pad:
            try:
                refresh, stamps = capture(sample, DURATION)
                if pad.wait(timeout=3):
                    raise RuntimeError('The controller route failed')
            finally:
                if pad.poll() is None:
                    pad.send_signal(signal.SIGINT)
                    try:
                        pad.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        pad.kill()
    else:
        print(f'Capturing the next {DENSE_DURATION} seconds. Follow the route now.', flush=True)
        refresh, stamps = capture(sample, DENSE_DURATION)

    (args.output / 'presents.tsv').write_text('displayed_ns\n' + ''.join(f'{stamp}\n' for stamp in stamps))
    (args.output / 'runtime.log').write_text(adb.shell(f'cat {shlex.quote(files + "/log.txt")}'))
    result = {
        'route': route,
        'apk_sha256': digest,
        'package': PACKAGE,
        'layer': layer,
        'refresh_ns': refresh,
        **timing(stamps),
    }
    if image_directory:
        result['device_captures'] = image_directory
    report = json.dumps(result, indent=2) + '\n'
    (args.output / 'timings.json').write_text(report)
    if image_directory:
        screenshot(adb, image_directory, args.output / 'end.png')
    print(report, end='')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('checkout', type=Path, help='nxhost checkout')
    parser.add_argument('output', type=Path, help='directory for this run, which must be new')
    parser.add_argument('--device', default=os.environ.get('NX2A_DEVICE'), help='ADB serial')
    parser.add_argument('--route', choices=ROUTES, default='vault', help='benchmark route')
    parser.add_argument('--now', action='store_true', help='start immediately from the checkpoint')
    try:
        run(parser.parse_args())
    except Exception as error:
        sys.exit(f'Fallout 4 benchmark: {error}')
