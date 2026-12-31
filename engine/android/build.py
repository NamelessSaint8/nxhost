#!/usr/bin/env python3
# Android build of the host (the counterpart of engine/host/Makefile): the same host and graphics sources, the Darwin compatibility layer (engine/android/compat)
# and the Android front end / graphics backend (engine/android/*.c), built with the NDK's clang for arm64.
#   build.py --game <title ID> [--ndk <NDK dir>] [--out <dir>] [--jobs N] [--exe] [--lib] [--only-compile] [--release]
# --release: no debug information, the library stripped, DM_RELEASE defined (the app ignores DM_CTL), outputs in engine/android/out/<title ID>-release.
# Outputs in <out> (default engine/android/out/<title ID>): dmhost (an executable for adb shell runs: headless, no window) and libdmhost.so (the app's NativeActivity).
# Objects are rebuilt when a source or a header it includes changed (clang -MMD dependency files).
import argparse, concurrent.futures as cf, os, platform, re, shutil, subprocess, sys
from pathlib import Path

DM = Path(__file__).resolve().parent.parent          # engine/
ap = argparse.ArgumentParser()
ap.add_argument('--game', required=True)
ap.add_argument('--ndk', default=os.environ.get('ANDROID_NDK_HOME') or str(DM.parent / 'tools/android-ndk-r27c'))
ap.add_argument('--out')
ap.add_argument('--api', default='31')
ap.add_argument('--jobs', type=int, default=os.cpu_count() or 8)
ap.add_argument('--exe', action='store_true'); ap.add_argument('--lib', action='store_true')
ap.add_argument('--only-compile', action='store_true', help='compile every source and report errors, no link')
ap.add_argument('--keep-going', action='store_true')
ap.add_argument('-O', default='2')
ap.add_argument('--gfx', default='vk', choices=('vk', 'null'), help='graphics backend: Vulkan or the null device')
ap.add_argument('--guest-vulkan', action='store_true', help='include the native Android bridge for guest Vulkan imports')
ap.add_argument('--aarch32-dynarmic', type=Path, help='Dynarmic prefix for an experimental AArch32 boot build')
ap.add_argument('--release', action='store_true', help='a build to keep installed: no debug information, stripped, no DM_CTL')
a = ap.parse_args()
if not (a.exe or a.lib): a.exe = a.lib = True
if a.aarch32_dynarmic and a.guest_vulkan:
    ap.error('--aarch32-dynarmic is incompatible with --guest-vulkan')

host = 'windows-x86_64' if os.name == 'nt' else 'linux-x86_64' if sys.platform.startswith('linux') else 'darwin-x86_64'
if sys.platform.startswith('linux') and platform.machine().lower() in ('aarch64', 'arm64'):   # an arm64 NDK's own host folder (community builds: linux-arm64; never prebuilt/*, it also has a linux-x86_64 link)
    host = next((h for h in ('linux-arm64', 'linux-aarch64') if (Path(a.ndk) / 'toolchains/llvm/prebuilt' / h).is_dir()), host)
bin_ = Path(a.ndk) / 'toolchains/llvm/prebuilt' / host / 'bin'
CC = str(bin_ / ('clang.exe' if os.name == 'nt' else 'clang'))
CXX = str(bin_ / ('clang++.exe' if os.name == 'nt' else 'clang++'))
TARGET = f'--target=aarch64-linux-android{a.api}'
suffix = ('-a32boot' if a.aarch32_dynarmic else '') + ('-release' if a.release else '')
out = Path(a.out) if a.out else DM / 'android/out' / (a.game + suffix)
DBG = [] if a.release else ['-g']
obj = out / 'obj'; gen = out / 'gen'; obj.mkdir(parents=True, exist_ok=True); (gen / a.game).mkdir(parents=True, exist_ok=True)

# the game profile header, as the Makefile makes it
subprocess.run([sys.executable, str(DM.parent / 'games/game.py'), 'header', a.game, str(gen / a.game / 'game_profile.h')], check=True)
# and its Android keys (android.tsv): the on-screen gamepad's layout
subprocess.run([sys.executable, str(DM.parent / 'porttools/android/android_profile.py'), 'header', a.game, str(gen / a.game / 'android_profile.h')], check=True)

# the backend's own small shaders (engine/android/shaders): compiled with the NDK's glslc, embedded as gen/<name>_<stage>.spv.h
GLSLC = Path(a.ndk) / 'shader-tools' / host / ('glslc.exe' if os.name == 'nt' else 'glslc')
if not GLSLC.is_file() and shutil.which('glslc'):   # a player-built arm64 NDK may lack shader-tools: the distro's shaderc
    print(f'[RED] no glslc in the NDK ({GLSLC}): using the system one, {shutil.which("glslc")}', file=sys.stderr); GLSLC = Path(shutil.which('glslc'))
for sh in sorted((DM / 'android/shaders').glob('*.*')):
    hdr = gen / a.game / f'{sh.stem}_{sh.suffix[1:]}.spv.h'
    if hdr.exists() and hdr.stat().st_mtime >= sh.stat().st_mtime: continue
    spv = gen / f'{sh.name}.spv'
    subprocess.run([str(GLSLC), '--target-env=vulkan1.1', '-O', str(sh), '-o', str(spv)], check=True)
    words = spv.read_bytes(); n = len(words) // 4
    import struct as _st
    body = ', '.join(f'{w:#010x}' for w in _st.unpack(f'<{n}I', words))
    hdr.write_text(f'// generated from engine/android/shaders/{sh.name} by build.py (glslc)\nstatic const uint32_t {sh.stem}_{sh.suffix[1:]}_spv[] = {{{body}}};\n')

def srcs(*globs): return [p for g in globs for p in sorted(DM.glob(g))]
HOST = [p for p in srcs('host/*.c') if p.name not in ('hle_movie_avc.c', 'hle_movie_av1.c')]   # VideoToolbox: engine/android/movie_avc.c / movie_av1.c instead
if a.aarch32_dynarmic:
    HOST += srcs('host/aarch32/*.c', 'host/aarch32/*.cpp')
GFX = srcs('gfx/*.c', 'gfx/nvn/*.c', 'gfx/tex/*.c')
PORT = [p for p in srcs('android/compat/*.c', 'android/*.c') if not (p.name == 'gfx_null.c' and a.gfx != 'null') and not (p.name.startswith('gfx_vk') and a.gfx != 'vk')]   # one graphics backend
if not a.guest_vulkan: PORT = [p for p in PORT if p.name != 'guest_vk.c']
elif a.gfx == 'vk': PORT += srcs('android/guest_*.cpp')  # NDK surface_control.h uses C++ references
PORT += srcs('android/launch_screen.cpp')   # every backend (C++ for the same header)
ASM = srcs('host/entry.S', 'gfx/nvn/nvn_entry.S', 'gfx/nvn/nvn_thunks.S')
VPX = srcs('third_party/libvpx/**/*.c')
# dav1d (engine/third_party/dav1d): the AV1 movie decoder (android/movie_av1.c). The same source list and arm64 assembly the Mac host builds.
DAV1D = ([p for p in srcs('third_party/dav1d/src/*.c') if not p.name.endswith('_tmpl.c')] + [DM / 'third_party/dav1d/src/arm/cpu.c'] +
         srcs('third_party/dav1d/config/tmpl/*.c') + [p for p in srcs('third_party/dav1d/src/arm/64/*.S') if not p.name.endswith('_tmpl.S') and p.name != 'util.S'])
DAV1D_INC = [f'-I{DM / "android/dav1d"}', f'-I{DM / "third_party/dav1d"}', f'-I{DM / "third_party/dav1d/include"}', f'-I{DM / "third_party/dav1d/config"}']
DAV1D_FLAGS = [TARGET, '-O2'] + DBG + ['-fPIC', '-fvisibility=hidden'] + DAV1D_INC

INC = ['-include', str(DM / 'android/compat/include/darwin_compat.h'), f'-I{DM / "android/compat/include"}', f'-I{DM / "host"}', f'-I{DM / "gfx/nvn"}', f'-I{DM / "gfx/tex"}', f'-I{DM / "gfx/nvn/include"}',
       f'-I{DM / "third_party/vulkan-headers/include"}', f'-I{gen / a.game}', f'-I{DM / "third_party/libvpx"}', f'-I{DM / "third_party/dav1d/include"}', f'-I{DM / "third_party/stb_vorbis"}', f'-I{DM / "android"}']
CFLAGS = [TARGET, f'-O{a.O}'] + DBG + ['-fPIC', '-fno-omit-frame-pointer', '-ffixed-x18', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-but-set-variable',
          '-Wno-format', '-Wno-deprecated-declarations', '-Wno-gnu-folding-constant', '-Werror=implicit-function-declaration', '-Werror=return-type',
          '-Werror=incompatible-pointer-types', '-Werror=int-conversion', '-D_GNU_SOURCE', '-DDM_ANDROID=1', '-fno-strict-aliasing', '-fvisibility=hidden'] + (['-DDM_RELEASE=1'] if a.release else [])
VPX_FLAGS = [TARGET, '-O2'] + DBG + ['-fPIC', f'-I{DM / "third_party/libvpx"}', f'-I{DM / "third_party/libvpx/config"}', '-w']
if a.guest_vulkan: CFLAGS.append('-DDM_GUEST_VULKAN=1')
if a.aarch32_dynarmic:
    prefix = a.aarch32_dynarmic.resolve()
    dynarmic_libs = [str(prefix / 'lib' / f'lib{name}.a') for name in ('dynarmic', 'fmt', 'mcl')]
    headers = ['dynarmic/interface/A32/a32.h', 'boost/variant.hpp']
    if any(not (prefix / 'include' / header).is_file() for header in headers) or any(not Path(lib).is_file() for lib in dynarmic_libs):
        ap.error(f'{prefix} is not an Android AArch32 Dynarmic prefix (see tools/build_dynarmic.py)')
    A32_FLAGS = [TARGET, '-std=c++20', f'-O{a.O}'] + DBG + ['-fPIC', '-fvisibility=hidden', f'-I{prefix / "include"}']
    CFLAGS.append('-DDM_AARCH32_BOOT=1')
else:
    A32_FLAGS, dynarmic_libs = [], []

import hashlib, shutil
_stamp = obj / 'flags.stamp'; _flags = hashlib.sha256(repr((CFLAGS, INC, VPX_FLAGS, DAV1D_FLAGS, CC, A32_FLAGS)).encode()).hexdigest()
if not _stamp.exists() or _stamp.read_text() != _flags:   # compiler flags changed: every object is rebuilt
    shutil.rmtree(obj, ignore_errors=True); obj.mkdir(parents=True, exist_ok=True); _stamp.write_text(_flags)

def dep_stale(o, d, s):
    if not o.exists() or o.stat().st_mtime < s.stat().st_mtime: return True
    if not d.exists(): return True
    t = o.stat().st_mtime
    txt = d.read_text(errors='replace').replace('\\\n', ' ')
    for f in re.split(r'(?<!\\)\s+', txt.split(':', 1)[1] if ':' in txt else ''):
        f = f.replace('\\ ', ' ').strip()
        if f and Path(f).exists() and Path(f).stat().st_mtime > t: return True
    return False

def compile_one(s):
    rel = s.relative_to(DM); o = obj / (str(rel).replace(os.sep, '_').replace('/', '_') + '.o'); d = o.with_suffix('.d')
    src = s
    rels = str(rel).replace(os.sep, '/')
    if s.suffix == '.S' and 'third_party/dav1d/' not in rels:   # Mach-O assembly → ELF (dav1d's arm64 assembly is already ELF)
        src = gen / (s.stem + '.elf.S')
        conv = DM.parent / 'porttools/android/darwin2elf.py'
        if not src.exists() or max(s.stat().st_mtime, conv.stat().st_mtime) > src.stat().st_mtime:
            subprocess.run([sys.executable, str(conv), str(s), str(src)], check=True)
    if not dep_stale(o, d, src): return s, o, 0, ''
    compiler = CC
    if s.name == 'aarch32_cpu.cpp': compiler, flags = CXX, A32_FLAGS
    elif 'third_party/dav1d/' in rels: flags = DAV1D_FLAGS
    elif 'third_party/libvpx' in rels: flags = VPX_FLAGS
    elif s.suffix == '.S': flags = [TARGET] + DBG
    else: flags = CFLAGS + INC
    r = subprocess.run([compiler] + flags + ['-MMD', '-MF', str(d), '-c', str(src), '-o', str(o)], capture_output=True, text=True, errors='replace')
    return s, o, r.returncode, r.stderr

def build(files):
    objs, failed = [], []
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for s, o, rc, err in ex.map(compile_one, files):
            objs.append(o)
            if rc: failed.append(s); print(f'--- {s.relative_to(DM)}\n{err.strip()}\n', file=sys.stderr)
            elif err.strip() and '--verbose' in sys.argv: print(err, file=sys.stderr)
    return objs, failed

all_files = HOST + GFX + PORT + ASM + DAV1D
objs, failed = build(all_files)
vobjs, vfailed = build(VPX)
failed += vfailed
print(f'compiled {len(all_files) + len(VPX)} sources, {len(failed)} failed' + (': ' + ', '.join(str(f.relative_to(DM)) for f in failed) if failed else ''))
if failed and not a.keep_going: sys.exit(1)
if a.only_compile: sys.exit(1 if failed else 0)

LIBS = ['-landroid', '-llog', '-lvulkan', '-laaudio', '-lnativewindow', '-lmediandk', '-lm', '-ldl']
LDFLAGS = [TARGET, '-fuse-ld=lld', '-Wl,--error-limit=0', '-Wl,-z,max-page-size=16384', '-Wl,--build-id', '-Wl,-z,nostart-stop-gc']
LINKER = CXX if a.aarch32_dynarmic else CC
if a.aarch32_dynarmic:
    LDFLAGS += ['-static-libstdc++']
    LIBS = dynarmic_libs + LIBS
if a.exe:
    r = subprocess.run([LINKER] + LDFLAGS + ['-pie', '-o', str(out / 'dmhost')] + [str(o) for o in objs + vobjs] + LIBS, capture_output=True, text=True, errors='replace')
    print(r.stderr.strip() if r.returncode else f'linked {out / "dmhost"}', file=sys.stderr if r.returncode else sys.stdout)
    if r.returncode: sys.exit(1)
if a.lib:
    r = subprocess.run([LINKER] + LDFLAGS + ['-shared', '-Wl,-soname,libdmhost.so', '-o', str(out / 'libdmhost.so')] + [str(o) for o in objs + vobjs] + LIBS, capture_output=True, text=True, errors='replace')
    print(r.stderr.strip() if r.returncode else f'linked {out / "libdmhost.so"}', file=sys.stderr if r.returncode else sys.stdout)
    if r.returncode: sys.exit(1)
    for exe in (out / 'dmhost', out / 'libdmhost.so'):   # dlopen (and the linker's --error-limit=0) let an unresolved project symbol through; the device refuses to load it.
        if not exe.is_file(): continue   # every project-namespaced symbol must resolve (found the hard way on an API 36 emulator: mtl_pso_prebuild_tool, M2)
        import re as _re
        nm = subprocess.run([str(bin_ / 'llvm-nm'), '-D', '--defined-only', str(exe)], capture_output=True, text=True).stdout
        defd = {l.split()[-1] for l in nm.splitlines() if len(l.split()) == 3}
        nm = subprocess.run([str(bin_ / 'llvm-nm'), '-D', '--undefined-only', str(exe)], capture_output=True, text=True).stdout
        # ELF permits absent weak hooks (nm's lowercase w/v), such as the
        # optional Metal sparse-descriptor invalidation callback. Only strong
        # undefined project symbols prevent the Android loader from starting.
        und = {l.split()[-1].split('@')[0] for l in nm.splitlines() if len(l.split()) >= 2 and l.split()[-2] not in ('w', 'v')}
        bad = sorted(n for n in und - defd if _re.match(r'^(mtl_|nvn_|dm_|dmsh_)', n))
        if bad: sys.exit(f'{exe.name}: unresolved project symbols: {" ".join(bad)}')
    if a.release:   # the static symbol table goes too (the dynamic one stays: ANativeActivity_onCreate)
        shutil.copy2(out / 'libdmhost.so', out / 'libdmhost.unstripped.so')
        subprocess.run([str(bin_ / ('llvm-strip.exe' if os.name == 'nt' else 'llvm-strip')), '--strip-unneeded', str(out / 'libdmhost.so')], check=True)
        print(f'stripped {out / "libdmhost.so"}: {(out / "libdmhost.so").stat().st_size // 1024} KB')
