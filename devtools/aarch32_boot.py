#!/usr/bin/env python3
"""Build an AArch32 Android APK and its separate startup data."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
from porter import datapack, lock  # noqa: E402
from porter.paths import ENGINE, signing_key  # noqa: E402
from porter.upstream import BuildError, android_profile, game, nacp, nsp, profile_guess  # noqa: E402

from pack_aarch32 import pack  # noqa: E402


def registered_profile(program, extracted):
    profile = game.by_title(program)
    if not profile or not profile.table('android.tsv').is_file():
        return None
    android = android_profile.AndroidProfile(profile)
    if android.runtime != 'aarch32':
        return None
    version = profile.get('package')
    mismatch = nsp.build_mismatch(extracted, version, profile)
    if mismatch:
        raise ValueError(f'{android.name} requires its registered {version} build: {", ".join(mismatch)}')
    return android


def build(args, staging):
    extracted = args.extracted.resolve()
    exefs = extracted / 'ExeFS'
    _, program = profile_guess.npdm(exefs / 'main.npdm')
    if not program:
        raise ValueError('main.npdm does not identify a program')
    title = f'{program:016X}'
    android = registered_profile(program, extracted)
    package = args.package or (android.package if android else f'org.nx2a.t{title.lower()}.test.a32boot')   # no profile yet: a test build (porttools/android/standards.py)
    if not re.fullmatch(r'[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+', package) or not package.endswith('.a32boot'):
        raise ValueError('use an Android package ending in .a32boot so it installs beside normal game builds')
    control = extracted / 'control.nacp'
    name = android.name if android else ' '.join((nacp.name(control) or title).split())
    if android and not (args.romfs_image and args.shaders):
        raise ValueError(f'{name} requires --romfs-image and --shaders')
    out = args.out.resolve()
    data = staging / 'AArch32Boot-data'
    mods = data / 'mods'
    mods.mkdir(parents=True, exist_ok=True)
    count = pack(exefs, mods / 'aarch32.dma')
    print(f'Packed {count} original AArch32 segments', flush=True)
    hooks = mods / 'aarch32-hooks.tsv'
    if android or args.sdk_init_hooks:
        subprocess.run([sys.executable, Path(__file__).with_name('aarch32_sdk_hooks.py'), exefs, hooks], check=True)
    settings = list(android.env) if android else []
    if args.trace_svc:
        settings.append('DM_A32_TRACE_SVC=1')
    if args.romfs_image:
        image = args.romfs_image.resolve()
        if not image.is_file():
            raise ValueError(f'{image} is not a RomFS image file')
        nsp.rfs.Image(image)
        datapack.link_or_copy(image, data / 'RomFS.img')
        settings.append(f'DM_ROMFS={datapack.files_folder(package)}/RomFS.img')
    if args.shaders:
        bundle = args.shaders.resolve()
        with bundle.open('rb') as source:
            header = source.read(12)
        if len(header) != 12:
            raise ValueError(f'{bundle}: incomplete Vulkan shader bundle header')
        magic, version, count = struct.unpack('<4sII', header)
        if magic != b'DMSV' or version != 1 or not count or 12 + 32 * count > bundle.stat().st_size:
            raise ValueError(f'{bundle}: invalid Vulkan shader bundle index')
        datapack.link_or_copy(bundle, data / 'shaders.dmsv')

    if android:
        profiles = android.game.dir.parent
        for name_in_pack, path in datapack.matching_cheat_files(None, exefs / 'main', android.game.dir).items():
            (data / name_in_pack).parent.mkdir(exist_ok=True)
            shutil.copyfile(path, data / name_in_pack)
    else:
        profiles = out / 'boot-profile'
        profile = profiles / title
        profile.mkdir(parents=True, exist_ok=True)
        # Unregistered translations need defaults for the shared Android front end.
        rows = dict(title_id=title, program_id=title, name=name, modules='main',
                    romfs_marker='', mem_reserve='0x100000000', mem_alias='0',
                    mem_stack='0x800000', app_pool='0x80000000')
        (profile / 'game.tsv').write_text(''.join(f'{key}\t{value}\n' for key, value in rows.items()), encoding='utf-8')
    env = dict(os.environ, DM_GAMES_DIR=str(profiles), DM_GAMES_FIRST='1')
    release_flags = ['--release'] if args.release else []
    host = out / ('android-host-release' if args.release else 'android-host')
    subprocess.run([sys.executable, ENGINE / 'android/build.py', '--game', title,
                    '--ndk', args.ndk, '--out', host, '--lib', '--jobs', str(args.jobs),
                    '--aarch32-dynarmic', args.dynarmic, *release_flags], env=env, check=True)
    apk = staging / 'AArch32Boot.apk'
    icon = []
    if (source := extracted / 'icon.jpg').is_file():
        from PIL import Image
        Image.open(source).convert('RGB').resize((256, 256), Image.LANCZOS).save(staging / 'icon.png')
        icon = ['--icon', staging / 'icon.png']
    label = name if android else f'{name} AArch32 Boot Test'
    version = android.game.get('package') if android else 'v0'
    display = android.game.builds()[version]['display'] if android else nacp.version(control) or '1.0'
    subprocess.run([sys.executable, ENGINE / 'android/apk/mkapk.py', host / 'libdmhost.so', apk,
                    signing_key(), '--package', package, '--label', label, '--version-name', display,
                    '--version-code', str(nsp.vnum(version) + 1), '--lib', 'dmhost',
                    *(['--landscape'] if not android or android.landscape else []), *icon, *release_flags], check=True)
    notices = args.dynarmic / 'share/licenses/dynarmic'
    if notices.is_dir():
        shutil.copytree(notices, staging / 'dynarmic-notices')
    (data / 'env.txt').write_text(''.join(f'{setting}\n' for setting in settings), encoding='utf-8')
    if android and android.settings:
        (data / 'settings.txt').write_text(''.join(f'{key}={value}\n' for key, value in android.settings.items()), encoding='utf-8')
    files = [path for path in data.rglob('*') if path.is_file()]
    manifest = {'package': package, 'title_id': title, 'name': label, 'version': version, 'display': display,
                'requires': android.requires if android else [], 'files': len(files), 'bytes': sum(path.stat().st_size for path in files),
                'status': android.status if android else 'aarch32-boot-test'}   # what `porter install` reads
    (data / 'nx2a-data.json').write_text(json.dumps(manifest) + '\n', encoding='utf-8')
    artifacts = out / 'artifacts'
    nsp.swap_in(staging, artifacts)
    print(f'{artifacts / apk.name}\n{artifacts / data.name}\nAndroid package: {package}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('extracted', type=Path, help='survey extraction containing ExeFS and control.nacp')
    parser.add_argument('--out', type=Path, required=True, help='build and output directory')
    parser.add_argument('--ndk', type=Path, required=True)
    parser.add_argument('--dynarmic', type=Path, required=True, help='install prefix from build_dynarmic.py')
    parser.add_argument('--package', help='optional package name ending in .a32boot')
    build_mode = parser.add_mutually_exclusive_group()
    build_mode.add_argument('--trace-svc', action='store_true')
    build_mode.add_argument('--release', action='store_true',
                            help='strip the host and package a non-debuggable APK')
    parser.add_argument('--romfs-image', type=Path, help='include the title’s extracted DMROMFS1 image')
    parser.add_argument('--shaders', type=Path, help='include a Vulkan shader bundle built by shader_vk.py')
    parser.add_argument('--sdk-init-hooks', action='store_true',
                        help='use the typed nxhost SDK startup hooks and trace entry to nnMain')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    try:
        with lock.take(args.out.resolve(), 'aarch32-boot'):
            with tempfile.TemporaryDirectory(prefix='.a32-', dir=args.out.resolve()) as staging:
                build(args, Path(staging))
    except (BuildError, android_profile.ProfileError, OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f'AArch32 boot build: {error}')


if __name__ == '__main__':
    main()
