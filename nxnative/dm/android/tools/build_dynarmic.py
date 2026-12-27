#!/usr/bin/env python3
"""Build the optional Dynarmic A32 JIT for Android arm64 with the Android NDK."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


DYNARMIC_URL = 'https://github.com/azahar-emu/dynarmic.git'
DYNARMIC_REVISION = 'a46601580d5512d324104f985b5f0209dc980ddc'
BOOST_URL = 'https://github.com/Vita3K/ext-boost.git'
BOOST_REVISION = 'ff5f55bd97a93b23d6e5cb6d192290fb49b3f002'
# Dynarmic's pinned gitlinks select these four dependencies for the arm64 backend.
EXTERNALS = ('fmt', 'mcl', 'oaknut', 'robin-map')
PATCH_DIR = Path(__file__).with_name('patches')
RSB_PATCH = PATCH_DIR / 'dynarmic-a32-cache-wrap.patch'
# The halt flag is 32 bits wide; upstream loads 64, a bus error when that crosses 16 bytes.
HALT_PATCH = PATCH_DIR / 'dynarmic-a32-halt-flag.patch'
# Upstream clears and collects the sticky float flags in every block and switches the float mode around every vector
# operation: a third of the translated code's time in Valkyria Chronicles' battle. The flags now stay in the host
# register, and Unsafe_IgnoreStandardFPCRValue works on arm64 as it does on x64.
FLOAT_PATCH = PATCH_DIR / 'dynarmic-a32-float-state.patch'
# Indirect branches find their block in a table instead of a call into C++ (8% of the same thread's time).
DISPATCH_PATCH = PATCH_DIR / 'dynarmic-a32-dispatch-table.patch'
VLD1_PATCH = PATCH_DIR / 'dynarmic-vld1-ram.patch'


def git_output(directory, *args):
    return subprocess.check_output(['git', '-C', directory, *args], text=True).strip()


def checkout(directory, url, revision):
    if not directory.exists():
        subprocess.run(['git', 'init', '--quiet', directory], check=True)
    if not (directory / '.git').is_dir():
        raise ValueError(f'{directory} is not a Git checkout')
    current = subprocess.run(
        ['git', '-C', directory, 'rev-parse', '--verify', '-q', 'HEAD'],
        capture_output=True, text=True, check=False,
    ).stdout.strip()
    if not current:
        subprocess.run(['git', '-C', directory, 'fetch', '--depth=1', url, revision], check=True)
        subprocess.run(['git', '-C', directory, 'checkout', '--detach', revision], check=True)
    elif current != revision or git_output(directory, 'status', '--porcelain', '--ignore-submodules=none'):
        raise ValueError(f'{directory} must be a clean checkout of {revision}; use a new --out directory')


def tool(name, override, ndk):
    if override:
        return override
    if path := shutil.which(name):
        return path
    binary = f'{name}.exe' if os.name == 'nt' else name
    sdk_cmake = ndk.parents[1] / 'cmake'
    installs = [directory for directory in sdk_cmake.glob('*') if all(p.isdecimal() for p in directory.name.split('.'))]
    for directory in sorted(installs, key=lambda p: tuple(map(int, p.name.split('.'))), reverse=True):
        if (path := directory / 'bin' / binary).is_file():
            return path
    raise ValueError(f'{name} was not found in PATH or the Android SDK; supply --{name}')


def prepare_patched_source(source, out, *patches):
    patch_content = b'\0'.join(patch.read_bytes() for patch in patches)
    digest = hashlib.sha256(DYNARMIC_REVISION.encode() + patch_content).hexdigest()[:12]
    prepared = out / f'source-{digest}'
    if not prepared.exists():
        with tempfile.TemporaryDirectory(prefix='.dynarmic-', dir=out) as temp:
            staged = Path(temp) / 'source'
            shutil.copytree(source, staged, ignore=shutil.ignore_patterns('.git'))
            # Treat the snapshot as a standalone tree even if --out is inside a repo.
            env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(staged.parent))
            subprocess.run(['git', 'apply', '--whitespace=error', *patches], cwd=staged, env=env, check=True)
            staged.rename(prepared)
    return prepared, digest


def build(args):
    ndk = args.ndk.resolve()
    toolchain = ndk / 'build/cmake/android.toolchain.cmake'
    if not toolchain.is_file():
        raise ValueError(f'Invalid Android NDK: {toolchain} was not found')
    cmake = tool('cmake', args.cmake, ndk)
    ninja = tool('ninja', args.ninja, ndk)

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source, boost, prefix = (out / name for name in ('source', 'boost', 'prefix'))
    checkout(source, DYNARMIC_URL, DYNARMIC_REVISION)
    subprocess.run(
        ['git', '-C', source, 'submodule', 'update', '--init', '--depth=1', '--jobs', str(args.jobs), '--',
         *(f'externals/{name}' for name in EXTERNALS)], check=True,
    )
    checkout(boost, BOOST_URL, BOOST_REVISION)
    patches = (RSB_PATCH, HALT_PATCH, FLOAT_PATCH, DISPATCH_PATCH, *([VLD1_PATCH] if args.coalesce_vld1 else []))
    source, digest = prepare_patched_source(source, out, *patches)
    work = out / f'build-{digest}'

    subprocess.run([
        cmake, '-S', source, '-B', work, '-G', 'Ninja',
        f'-DCMAKE_MAKE_PROGRAM={ninja}', f'-DCMAKE_TOOLCHAIN_FILE={toolchain}',
        '-DANDROID_ABI=arm64-v8a', f'-DANDROID_PLATFORM=android-{args.api}', '-DANDROID_STL=c++_static',
        '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON',
        f'-DCMAKE_INSTALL_PREFIX={prefix}', '-DCMAKE_INSTALL_LIBDIR=lib',
        '-DCMAKE_POLICY_DEFAULT_CMP0167=OLD', f'-DBoost_INCLUDE_DIR={boost}',
        '-DBoost_NO_SYSTEM_PATHS=ON', '-DBoost_NO_BOOST_CMAKE=ON',
        '-DBUILD_SHARED_LIBS=OFF', '-DDYNARMIC_FRONTENDS=A32', '-DDYNARMIC_USE_BUNDLED_EXTERNALS=ON',
        '-DDYNARMIC_TESTS=OFF', '-DDYNARMIC_WARNINGS_AS_ERRORS=OFF', '-DDYNARMIC_USE_PRECOMPILED_HEADERS=OFF',
        '-DDYNARMIC_ENABLE_NO_EXECUTE_SUPPORT=ON',
    ], check=True)
    subprocess.run([cmake, '--build', work, '--parallel', str(args.jobs)], check=True)
    subprocess.run([cmake, '--install', work], check=True)
    # Dynarmic installs its translation-hook headers, which expose Boost types.
    shutil.copytree(boost / 'boost', prefix / 'include' / 'boost', dirs_exist_ok=True)

    licenses = {
        'dynarmic': source / 'LICENSE.txt',
        'boost': boost / 'LICENSE_1_0.txt',
        **{name: source / 'externals' / name / 'LICENSE' for name in EXTERNALS},
    }
    license_dir = prefix / 'share' / 'licenses' / 'dynarmic'
    license_dir.mkdir(parents=True, exist_ok=True)
    for name, file in licenses.items():
        shutil.copyfile(file, license_dir / f'{name}.txt')
    print(f'Dynarmic Android arm64 install prefix: {prefix}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--ndk', type=Path, required=True, help='Android NDK root')
    parser.add_argument('--out', type=Path, required=True, help='source, build and install working directory')
    parser.add_argument('--cmake', help='CMake executable, found in PATH or the Android SDK by default')
    parser.add_argument('--ninja', help='Ninja executable, found in PATH or the Android SDK by default')
    parser.add_argument('--api', type=int, default=31, help='Android API level (default: 31)')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 1, help='parallel build and download jobs')
    parser.add_argument('--coalesce-vld1', action='store_true',
                        help='combine little-endian AArch32 VLD1.32 reads in normal guest RAM')
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error('--jobs must be positive')
    try:
        build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f'Dynarmic build: {error}')


if __name__ == '__main__':
    main()
