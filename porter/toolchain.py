# The tools a port needs on the player's machine, found and checked (`porter doctor`, the GUI's setup screen). Nothing here is shipped with the tool:
# the player installs the Android NDK (r27c), the .NET SDK (10) and, to install from the tool, platform-tools (adb), or has `porter tools --download` (porter.fetch)
# fetch them from Google and Microsoft into their settings folder (paths.player_tools()), which the finders here also search, and the known places a bare PATH hides
# (porter/hosttools.py).
import glob, importlib.util, json, os, re, shutil, subprocess, sys
from dataclasses import dataclass, field
from pathlib import Path

from porter import childenv, config, distro, hosttools, probe
from porter.paths import LOCAL_TOOLS, player_tools, signing_key

NDK_REVISION = '27.2.12479018'   # r27c: the NDK the Android host is built and tested with
NDK_RELEASE = 'r27c'
DOTNET_MAJOR = 10
PY_MODULES = {'lz4.block': 'lz4', 'capstone': 'capstone'}   # the rewriter (capstone) and the NSO reader (lz4)
EXE = '.exe' if os.name == 'nt' else ''
DISK_GB = 20   # the setup check's free space: a NEO-sized port (7 GB of build folder) with room to spare


class ToolError(Exception):
    pass


@dataclass
class Check:
    name: str
    ok: bool
    detail: str
    required: bool = True
    path: str = ''
    fix: str = ''
    source: str = ''    # where it was found (D-13): configured / env / PATH / known place / Android SDK / downloaded
    version: str = ''
    note: str = ''      # shown beside a passing row and repeated in a port's log (the community NDK, an adb without -Z)

    def as_dict(self): return dict(self.__dict__)


def _sdk_roots():   # Android SDK folders that may hold ndk/<version> and platform-tools
    out = [os.environ.get(k) for k in ('ANDROID_HOME', 'ANDROID_SDK_ROOT')]
    if os.name == 'nt': out.append(os.path.join(os.environ.get('LOCALAPPDATA', ''), 'Android', 'Sdk'))
    elif sys.platform == 'darwin': out.append(os.path.expanduser('~/Library/Android/sdk'))
    else: out.append(os.path.expanduser('~/Android/Sdk'))
    return [Path(p) for p in out if p]


def ndk_revision(d):   # Pkg.Revision from an NDK folder's source.properties, None when it is not an NDK
    try: t = (Path(d) / 'source.properties').read_text(errors='replace')
    except OSError: return None
    m = re.search(r'Pkg\.Revision\s*=\s*([\d.]+)', t)
    return m.group(1) if m else None


def find_ndk(cfg=None):
    """(folder, revision) of the NDK to build with: the configured one, ANDROID_NDK_HOME / ANDROID_NDK_ROOT, then the usual install places; r27c is preferred when several are found"""
    cfg = cfg if cfg is not None else config.load()
    given = [cfg.get('ndk'), os.environ.get('ANDROID_NDK_HOME'), os.environ.get('ANDROID_NDK_ROOT')]
    for d in filter(None, given):   # an explicit choice is taken as it is, even when it is not r27c (the check says so)
        if ndk_revision(d): return Path(d), ndk_revision(d)
    found = [Path(p) for t in (LOCAL_TOOLS, player_tools()) for p in glob.glob(str(t / 'android-ndk-*'))] + [p for r in _sdk_roots() for p in sorted((r / 'ndk').glob('*'))] + [r / 'ndk-bundle' for r in _sdk_roots()]
    found = [(d, ndk_revision(d)) for d in found if ndk_revision(d)]
    if not found: return None, None
    return next((x for x in found if x[1] == NDK_REVISION), found[-1])


def find_dotnet(cfg=None):
    """The dotnet to use: the configured one as it is; otherwise the first of DOTNET_ROOT, PATH and the usual places that has SDK 10 (a runtime-only dotnet, as Windows
    installs for apps, cannot build nx_extract), else the first found"""
    cfg = cfg if cfg is not None else config.load()
    if cfg.get('dotnet') and Path(cfg['dotnet']).is_file(): return Path(cfg['dotnet'])
    progs = [os.environ.get(k) for k in ('ProgramFiles', 'ProgramW6432')] if os.name == 'nt' else []
    cands = [os.environ.get('DOTNET_ROOT') and str(Path(os.environ['DOTNET_ROOT']) / f'dotnet{EXE}'), shutil.which('dotnet'), *hosttools.known('dotnet'), str(LOCAL_TOOLS / 'dotnet' / f'dotnet{EXE}'), str(player_tools() / 'dotnet' / f'dotnet{EXE}'),
             str(Path.home() / '.dotnet' / f'dotnet{EXE}'), *[str(Path(p) / 'dotnet' / f'dotnet{EXE}') for p in progs if p], '/usr/local/share/dotnet/dotnet']
    found = {}   # by the real file: Homebrew's /opt/homebrew/bin/dotnet links to /usr/local/share/dotnet/dotnet, asked once under its earliest spelling
    for c in cands:
        if c and Path(c).is_file(): found.setdefault(Path(c).resolve(), Path(c))
    found = list(found.values())
    return next((d for d in found if any(int(s.split('.')[0]) >= DOTNET_MAJOR for s in dotnet_sdks(d))), found[0] if found else None)


def dotnet_sdks(dotnet):   # ['10.0.402', ...]
    try: r = subprocess.run([str(dotnet), '--list-sdks'], capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired): return []
    return re.findall(r'^(\d+\.\d+\.\d+)', r.stdout, re.M)


def find_adb(cfg=None):
    cfg = cfg if cfg is not None else config.load()
    for c in dict.fromkeys([cfg.get('adb'), shutil.which('adb'), *hosttools.known('adb'), *[str(r / 'platform-tools' / f'adb{EXE}') for r in _sdk_roots()], str(LOCAL_TOOLS / 'platform-tools' / f'adb{EXE}'), str(player_tools() / 'platform-tools' / f'adb{EXE}')]):   # D-13 order; each path tried once
        if c and Path(c).is_file(): return Path(c)
    return None


FLOORS = {11: 13, 12: 11, 13: 4}   # CVE-2025-4517 and its siblings: tarfile's 'data' filter could be bypassed before these micro versions (gh-135034)


def python_ok(v=None, marker=None):
    """3.11+ with the tarfile fix (D-13). A distro's patched build keeps its old micro version (Ubuntu 24.04's 3.12.3), but the fix added os.path.ALLOW_MISSING"""
    v = v or sys.version_info; marker = 'ALLOW_MISSING' in vars(os.path) if marker is None else marker
    return tuple(v) >= (3, 11) and (tuple(v[:2]) >= (3, 14) or v[2] >= FLOORS[v[1]] or marker)


def _importable(m):
    try: return importlib.util.find_spec(m) is not None
    except (ImportError, ValueError): return False


def _signing_key_check():
    # here, not only in mkapk.py: a broken key would otherwise stop the port at the APK stage, 20 minutes in, and mkapk.py must never be left to replace it
    p = signing_key(); bad = None
    if p.exists():
        try: d = json.loads(p.read_text(encoding='utf-8')); [int(v) for a, v in d.items() if a != 'cert']; bytes.fromhex(d['cert'])
        except (OSError, ValueError, KeyError, TypeError, AttributeError) as e: bad = e
    return Check('Signing key', bad is None, f'{p} cannot be read ({bad})' if bad else (str(p) if p.exists() else f'made on the first port: {p}'), path=str(p) if p.exists() else '',
                 fix='restore it from a backup; or remove it on purpose and reinstall every port with --replace-signer (their saves on the device go with them)' if bad else '')


def _shader_tools_check(ndk):
    """What the Vulkan shader step starts by name, looked up as its scripts will find it (childenv.tool_path). Soft: the NDK's own SPIRV-Tools are enough for most games"""
    path = childenv.tool_path(os.environ.get('PATH', ''), ndk)
    at = {t: shutil.which(t, path=path) for t in ('spirv-opt', 'spirv-val', 'glslangValidator')}
    miss = [t for t, w in at.items() if not w]; own = [t for t, w in at.items() if w and ndk and Path(w).is_relative_to(ndk)]
    detail = '; '.join(([f'{", ".join(own)} from the NDK, older than some games need'] if own else []) + ([f'not found: {", ".join(miss)}, which some games need'] if miss else []))
    return Check('Shader tools', not detail, detail or ', '.join(dict.fromkeys(str(Path(w).parent) for w in at.values())), required=False, path=at['spirv-opt'] or '',
                 fix='' if not detail else 'brew install glslang spirv-tools' if sys.platform == 'darwin' else 'install the Vulkan SDK (vulkan.lunarg.com)' if os.name == 'nt' else
                 'install glslang (glslang-tools on Debian and Ubuntu) and spirv-tools from your distribution')


def checks(cfg=None, keys=None):
    """Every requirement, as Check rows (the order the setup screen shows them)"""
    cfg = cfg if cfg is not None else config.load()
    out = []
    v = sys.version_info
    out.append(Check('Python', python_ok(), f'{v.major}.{v.minor}.{v.micro} ({sys.executable})',
                     fix='Python 3.11.13, 3.12.11, 3.13.4 or 3.14+ (the tarfile fix for CVE-2025-4517); the bundle needs no Python'))
    miss = [pip for m, pip in PY_MODULES.items() if not _importable(m)]
    if not (_importable('compression.zstd') or _importable('backports.zstd')): miss.append('backports.zstd')   # zstd: in the standard library from Python 3.14
    out.append(Check('Python modules', not miss, 'missing: ' + ', '.join(miss) if miss else 'lz4, capstone, zstd', fix='pip install ' + ' '.join(miss) if miss else ''))
    out.append(Check('Pillow', _importable('PIL'), 'the app icon from the game\'s icon' if _importable('PIL') else 'missing: the app gets no icon', required=False, fix='pip install pillow'))
    ndk, rev = find_ndk(cfg)
    if not ndk: out.append(Check('Android NDK', False, 'not found', fix=f'Download missing tools, or install NDK {NDK_RELEASE} (developer.android.com/ndk/downloads) and set its folder'))
    else:   # D-11: no NDK row is green until it has compiled and linked an Android program here
        pr = probe.probe(ndk); ok = rev == NDK_REVISION and pr['ok']
        out.append(Check('Android NDK', ok, f'{rev} at {ndk}' + ('' if rev == NDK_REVISION else f': the host is built with {NDK_RELEASE} ({NDK_REVISION}); others are untested') + ('' if pr['ok'] else f': {pr["detail"]}'),
                         required=not pr['ok'] or rev.split('.')[0] == NDK_REVISION.split('.')[0], path=str(ndk), fix=pr['fix'] if not pr['ok'] else '' if rev == NDK_REVISION else f'install NDK {NDK_RELEASE}',
                         source=hosttools.source_of(ndk, cfg, 'ndk', _sdk_roots()), version=rev, note=probe.note(ndk, pr['version']) if ok else ''))
    dn = find_dotnet(cfg)
    sdks = dotnet_sdks(dn) if dn else []
    good = [s for s in sdks if int(s.split('.')[0]) >= DOTNET_MAJOR]
    out.append(Check('.NET SDK', bool(good), (f'{", ".join(sdks) or "no SDK"} ({dn})' if dn else 'dotnet not found'), path=str(dn or ''), fix='' if good else f'Download missing tools, or install the .NET SDK {DOTNET_MAJOR} (dotnet.microsoft.com)',
                     source=hosttools.source_of(dn, cfg, 'dotnet', _sdk_roots()) if dn else '', version=max(good, key=lambda s: tuple(map(int, s.split('.'))), default='')))
    adb = find_adb(cfg)   # soft (D-03): without it the APK and data pack are still made
    if not adb: out.append(Check('adb', False, 'not found: the tool cannot install on a device (the APK and data pack are still made)', required=False, fix=distro.adb_hint()))
    else:   # D-12: an adb before 30.0.0 has no push compression, so it pushes without -Z; one below protocol 1.0.39 lacks what porter uses
        v = hosttools.adb_version(adb) or {}; ver = v.get('version') or ''
        too_old = v.get('protocol') is not None and v['protocol'] < hosttools.ADB_MIN_PROTOCOL
        out.append(Check('adb', not too_old, f'adb {ver} at {adb} is too old for nxhost' if too_old else str(adb), required=False, path=str(adb),
                         fix='install a newer adb from your distribution' + ('' if hosttools.linux_arm64() else ', or Download missing tools') if too_old else '',
                         source=hosttools.source_of(adb, cfg, 'adb', _sdk_roots()), version=ver,
                         note=f'adb {ver}: pushes without -Z (it has no push compression to turn off)' if v.get('major') is not None and v['major'] < hosttools.ADB_Z_MAJOR else ''))
    out.append(_shader_tools_check(ndk))
    k = keys or cfg.get('keys')
    out.append(Check('prod.keys', bool(k) and Path(k).is_file(), k if k and Path(k).is_file() else (f'no such file: {k}' if k else 'not set'), path=k or '',
                     fix='' if k and Path(k).is_file() else 'dump prod.keys from your own Switch and set its path'))
    out.append(_signing_key_check())
    where = Path(cfg.get('out') or Path.home())   # the output folder's drive, or the home folder's (a port's build folder goes beside the game files: the port checks that drive itself)
    where = next((p for p in (where, *where.parents) if p.exists()), Path.home())
    free = shutil.disk_usage(where).free / 2**30
    out.append(Check('Disk space', free >= DISK_GB, f'{free:.0f} GB free on {where.anchor}', required=False,
                     fix='' if free >= DISK_GB else f'a port takes about twice its game files on the game folder\'s drive (NEO: 7 GB); keep {DISK_GB} GB free'))
    return out


def require(cfg=None, keys=None, adb=False, mac=False):
    """The checked tools for a port: {'ndk', 'dotnet', 'adb', 'notes'} (notes: every passing row's note, for the port's log); ToolError naming every missing requirement.
    mac: a Mac app's port, which builds the host with Xcode and signs nothing with the APK key, so the NDK and the signing key are not requirements (the .NET SDK is:
    nx_extract and the shader translator are built with it)"""
    rows = checks(cfg, keys)
    optional = ('Android NDK', 'Signing key') if mac else ()
    bad = [r for r in rows if not r.ok and (r.required or (adb and r.name == 'adb')) and r.name not in optional]
    if bad: raise ToolError('missing requirements: ' + '; '.join(f'{r.name}: {r.detail}' + (f' ({r.fix})' if r.fix else '') for r in bad))
    by = {r.name: r for r in rows}
    return {'ndk': None if mac else Path(by['Android NDK'].path), 'dotnet': Path(by['.NET SDK'].path), 'adb': Path(by['adb'].path) if by['adb'].ok else None,
            'notes': [r.note for r in rows if r.ok and r.note]}
