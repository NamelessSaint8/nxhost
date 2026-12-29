# Where things are: the repository (SRC: what a port builds from, engine/ and porttools/), the player's own folder (settings, the APK signing key).
# When frozen the bundle's resource root is read-only (a signed .app, a DMG, Program Files): the port builds from a copy of its engine in the player's folder.
import os, shutil, stat, sys, time
from pathlib import Path

FROZEN = getattr(sys, 'frozen', False)
if FROZEN and sys.platform == 'darwin': REPO = Path(sys.executable).parent.parent / 'Resources'   # inside a .app the data files are in Contents/Resources
elif FROZEN: REPO = Path(sys.executable).parent   # the bundle: src/ beside nxhost.exe
else: REPO = Path(__file__).resolve().parent.parent
LOCAL_TOOLS = REPO / 'tools'   # a developer's toolchains next to the repository (not committed); the player installs their own


def user_dir():
    """The player's settings folder: %APPDATA%\\nx2android on Windows, ~/Library/Application Support/nx2android on a Mac, ~/.config/nx2android elsewhere.
    It keeps the app's first name: it holds the signing key, and without that key installed games cannot be updated. NX2A_HOME overrides it (tests)"""
    if os.environ.get('NX2A_HOME'): d = Path(os.environ['NX2A_HOME'])
    elif os.name == 'nt': d = Path(os.environ.get('APPDATA') or Path.home() / 'AppData/Roaming') / 'nx2android'
    elif sys.platform == 'darwin': d = Path.home() / 'Library/Application Support/nx2android'
    else: d = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'nx2android'
    d.mkdir(parents=True, exist_ok=True)
    return d


def _writable(root):   # copystat carries a DMG's or a chmod a-w bundle's read-only modes: dotnet could not create obj/ there
    for r, dirs, files in os.walk(root):
        for n in dirs + files:
            p = os.path.join(r, n)
            if not os.path.islink(p): os.chmod(p, os.stat(p).st_mode | stat.S_IWUSR)


def _engine():
    """The engine a frozen port builds from: <user dir>/engine/<ENGINE id>/src, a writable copy of the bundle's src/ made on first use
    (dotnet build writes obj/ into the engine's projects, and nothing may be written into the bundle)"""
    try: eid = (REPO / 'ENGINE').read_text(encoding='utf-8').strip()
    except OSError: eid = ''
    if not eid.isalnum(): return REPO / 'src'   # a bundle built before the copy existed
    base = user_dir() / 'engine'; dst = base / eid
    if (dst / 'src').is_dir(): return dst / 'src'
    tmp = base / f'{eid}.tmp-{os.getpid()}'   # copy aside, then one rename: a racing porter (the GUI starts three at once) never sees half a copy
    try:
        shutil.copytree(REPO / 'src', tmp / 'src', symlinks=True); _writable(tmp)
        for n in range(5):   # WR-03: on Windows the rename fails for a moment while an antivirus scans the ~1,450 files just written
            try: os.rename(tmp, dst); break
            except OSError:
                if (dst / 'src').is_dir(): shutil.rmtree(tmp, ignore_errors=True); break   # another porter got there first
                if n == 4: raise
                # WR-03: a dst without src (part-deleted, quarantined) blocks every rename into it: move it aside, the prune below removes it
                try: os.rename(dst, base / f'{eid}.old-{os.getpid()}')
                except OSError: pass
                time.sleep(0.5)
    except OSError as e:   # WR-03: this runs at import, in the GUI too: no 150 MB temp folder left behind, and a message that says what to do
        _writable(tmp); shutil.rmtree(tmp, ignore_errors=True)   # a part copy has the bundle's read-only folders: rmtree alone leaves it
        raise OSError(f'[RED] could not copy the engine to {dst}: {e}. Free some disk space or let your antivirus allow that folder, then start nxhost again') from e
    # the copies of other bundle versions go once this one is in place; a same-id temp folder may be another porter still copying
    # shortcut: a same-id temp folder left by a copy that was killed stays until the next version, upgrade if disk use is reported
    for p in base.iterdir():
        if p.name != eid and not p.name.startswith(f'{eid}.tmp-'): shutil.rmtree(p, ignore_errors=True)
    return dst / 'src'


SRC = _engine() if FROZEN else REPO
ENGINE = SRC / 'engine'


def player_tools():   # the toolchains `porter tools --download` fetched for the player: android-ndk-r27c/, dotnet/, platform-tools/
    return user_dir() / 'toolchains'


def signing_key():   # one key per player: every app they port keeps its signer, so a new port installs over the last one
    return user_dir() / 'signing-key.json'
