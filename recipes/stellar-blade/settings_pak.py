"""Make the small patch pak with the settings this port changes, from the game's own Switch 2 settings files.

The files' text belongs to the game, so the repository only holds the changes below. Unreal reads the pak over its own one
(DM_ROMFS_OVERLAY); the game's data stays as it is.

Usage: settings_pak.py <RomFS.img> <overlay folder>"""
import hashlib
import io
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'nxnative/dm/gfx/tools'))
import uepak

CONFIG = 'SB/Config/Sage/'
BASE = 'SB/Content/Paks/pakchunk0-Sage.pak'
PATCH = 'SB/Content/Paks/nx2a-settings_0_P.pak'


def once(pattern, replacement, text):
    text, count = re.subn(pattern, replacement, text)
    if count != 1:
        sys.exit(f'{pattern!r} found {count} times: these are not the settings files of version 1.0.0')
    return text


def section(text, name):
    found = re.search(rb'\[' + re.escape(name) + rb'\]\r?\n((?:[^\[\r\n].*\n)+)', text)
    if not found:
        sys.exit(f'no section {name!r}: these are not the settings files of version 1.0.0')
    return found


def newline(text):
    return b'\r\n' if b'\r\n' in text else b'\n'


def changed(read):
    profiles = read('SageDeviceProfiles.ini')
    # No generated in-between pictures: the port shows every drawn picture and holds 30 a second.
    for name in (b'SB.FFXFI.Active', b'r.FidelityFX.FI.Enabled'):
        profiles = once(rb'(\+CVars=' + re.escape(name) + rb'=)\S+', rb'\g<1>0', profiles)
    # Half the sharpening. The file ends with the docked quality profile, so the line belongs to that one.
    profiles = profiles.rstrip() + newline(profiles) + b'+CVars=r.Tonemapper.Sharpen=0.5' + newline(profiles)

    # Character models and textures at the values the game keeps for its higher levels.
    levels = read('SageGameUserSettings.ini')
    for low, high in ((b'CharacterObjectDetail@LOW', b'CharacterObjectDetail@HIGH'),
                      (b'CharacterTextures@MEDIUM', b'CharacterTextures@VERYHIGH')):
        target, source = section(levels, low), section(levels, high).group(1)
        levels = levels[:target.start(1)] + source + levels[target.end(1):]

    # The first visit to a place builds many pipelines. Unreal closes the game after 25 s without a new picture; this turns that off.
    engine = read('SageEngine.ini')
    if b'[Core.System]' in engine:
        sys.exit('SageEngine.ini already has a [Core.System] section: these are not the settings files of version 1.0.0')
    nl = newline(engine)
    engine = engine.rstrip() + nl + nl + b'[Core.System]' + nl + b'PresentHangDuration=0' + nl
    return {CONFIG + 'SageDeviceProfiles.ini': profiles, CONFIG + 'SageGameUserSettings.ini': levels, CONFIG + 'SageEngine.ini': engine}


def pack(files):
    """An Unreal pak, version 11: stored, not encrypted, full directory index and no path hash index (layout: uepak.py)."""
    def string(text):
        data = text.encode() + b'\0'
        return struct.pack('<i', len(data)) + data

    def sha(data):
        return hashlib.sha1(data).digest()

    out, entries = io.BytesIO(), b''
    folders = {'/': {}, 'SB/': {}, 'SB/Config/': {}, CONFIG: {}}
    for name, data in files.items():
        offset = out.tell()
        out.write(struct.pack('<QQQI', 0, len(data), len(data), 0) + sha(data) + struct.pack('<BI', 0, 0) + data)
        folders[CONFIG][name.removeprefix(CONFIG)] = len(entries)
        entries += struct.pack('<III', 0xE0000000, offset, len(data))
    directory = struct.pack('<i', len(folders)) + b''.join(
        string(folder) + struct.pack('<i', len(names)) + b''.join(string(n) + struct.pack('<i', at) for n, at in names.items())
        for folder, names in folders.items())
    directory_at = out.tell()
    out.write(directory)
    index_at = out.tell()
    index = (string('../../../') + struct.pack('<iQ', len(files), 0) + struct.pack('<i', 0)
             + struct.pack('<iQQ', 1, directory_at, len(directory)) + sha(directory)
             + struct.pack('<i', len(entries)) + entries + struct.pack('<i', 0))
    out.write(index + bytes(16) + struct.pack('<BIIQQ', 0, uepak.PAK_MAGIC, 11, index_at, len(index)) + sha(index) + bytes(160))
    return out.getvalue()


def main():
    romfs, overlay = sys.argv[1:]
    base = uepak.Pak(f'{romfs}/{BASE}')
    files = changed(lambda name: base.read(CONFIG + name))
    path = Path(overlay) / PATCH
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(pack(files))
    written = uepak.Pak(str(path))
    if written.mount != base.mount or {name: written.read(name) for name in written.files} != files:
        sys.exit(f'{path} does not read back')
    print(f'{path}: {path.stat().st_size:,} bytes, SHA-256 {hashlib.sha256(path.read_bytes()).hexdigest()}')


if __name__ == '__main__':
    main()
