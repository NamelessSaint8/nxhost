"""Make the one changed settings archive of this port, from the game's own: the limit of the 3D picture in handheld mode goes from 1080 to 1440 lines.

The game draws 65 % of that limit in a race on a Legion Y700, so 1664x936 instead of 1248x700. The text of the settings belongs to the game, so the
repository only holds the change. The game reads the result over its own file (DM_ROMFS_OVERLAY).

Usage: settings_1440.py <romfs folder> <overlay folder>"""
import struct
import sys
from pathlib import Path

try: from compression import zstd
except ImportError: from backports import zstd

ARCHIVE = 'System/GymlArchive/general_format.Product_180.sarc.zs'
SETTINGS = 'Gyml/GamePerformanceGraphicsConfigGParam/30_Extendted.game__GamePerformanceGraphicsConfigGParam.bgyml'
CHANGE = {'ResolutionLowFor3D': 1440}
METHOD = 'EasuRcas'   # the game's own name for FSR 1.0; races do not read it, patches.py has the step they use


def text(data, start): return data[start:data.index(b'\0', start)].decode()


def read(d):   # a BYML file of dictionaries and plain values, little endian
    def u32(o): return struct.unpack_from('<I', d, o)[0]
    def u24(o): return int.from_bytes(d[o:o + 3], 'little')
    _, _, keys, strings, root = struct.unpack_from('<2sHIII', d)
    def table(o): return [text(d, o + u32(o + 4 + 4 * i)) for i in range(u24(o + 1))] if o else []
    K, S = table(keys), table(strings)
    def value(kind, o):
        if kind == 0xa0: return S[u32(o)]
        if kind == 0xc1: return node(u32(o))
        if kind == 0xd0: return bool(u32(o))
        if kind in (0xd1, 0xd2): return struct.unpack_from('<i' if kind == 0xd1 else '<f', d, o)[0]
        raise SystemExit(f'an unknown value type {kind:#x}: not the settings file of update 1.8.0')
    def node(o): return {K[u24(o + 4 + 8 * i)]: value(d[o + 7 + 8 * i], o + 8 + 8 * i) for i in range(u24(o + 1))}
    return node(root)


def write(v):
    keys, strings = set(), set()
    def walk(x):
        if isinstance(x, dict):
            keys.update(x)
            for y in x.values(): walk(y)
        elif isinstance(x, str): strings.add(x)
    walk(v); K, S = sorted(keys, key=str.encode), sorted(strings, key=str.encode); out = bytearray(16)
    def table(names):
        if not names: return 0
        at = len(out); out.extend(b'\xc2' + len(names).to_bytes(3, 'little')); pos, body = 4 + 4 * (len(names) + 1), b''
        for s in names: out.extend(struct.pack('<I', pos + len(body))); body += s.encode() + b'\0'
        out.extend(struct.pack('<I', pos + len(body)) + body); out.extend(bytes(-len(out) % 4)); return at
    key_table, string_table = table(K), table(S)
    def node(d):
        at = len(out); out.extend(b'\xc1' + len(d).to_bytes(3, 'little') + bytes(8 * len(d)))
        for i, k in enumerate(sorted(d, key=str.encode)):
            x = d[k]
            kind, word = (0xd0, struct.pack('<I', x)) if isinstance(x, bool) else (0xd1, struct.pack('<i', x)) if isinstance(x, int) else (0xd2, struct.pack('<f', x)) if isinstance(x, float) \
                else (0xa0, struct.pack('<I', S.index(x))) if isinstance(x, str) else (0xc1, struct.pack('<I', node(x)))
            out[at + 4 + 8 * i:at + 12 + 8 * i] = K.index(k).to_bytes(3, 'little') + bytes([kind]) + word
        return at
    root = node(v); out[:16] = struct.pack('<2sHIII', b'YB', 7, key_table, string_table, root); return bytes(out)


def main(romfs, overlay):
    d = bytearray(zstd.decompress((Path(romfs) / ARCHIVE).read_bytes())); entries = 0x14; data, = struct.unpack_from('<I', d, 12); count, = struct.unpack_from('<H', d, entries + 6)
    names = entries + 12 + 16 * count + 8; N = [struct.unpack_from('<IIII', d, entries + 12 + 16 * i) for i in range(count)]
    found = [i for i, n in enumerate(N) if text(d, names + (n[1] & 0xffffff) * 4) == SETTINGS]
    if len(found) != 1: raise SystemExit(f'no {SETTINGS}: not the settings archive of update 1.8.0')
    start, end = N[found[0]][2:]; room = min(n[2] for n in N if n[2] >= end) - start; old = bytes(d[data + start:data + end]); v = read(old)
    if write(v) != old: raise SystemExit('the settings file does not come back byte for byte: not the one of update 1.8.0')
    v.update(CHANGE); v['PostProcess']['UpscaleMethod'] = METHOD; new = write(v)
    if read(new) != v or len(new) > room: raise SystemExit('the changed settings do not fit in the place of the old ones')
    d[data + start:data + start + room] = new.ljust(room, b'\0'); struct.pack_into('<I', d, entries + 12 + 16 * found[0] + 12, start + len(new))
    target = Path(overlay) / ARCHIVE; target.parent.mkdir(parents=True, exist_ok=True); target.write_bytes(zstd.compress(bytes(d), level=3)); print(target)


if __name__ == '__main__':
    if len(sys.argv) != 3: raise SystemExit(__doc__)
    main(*sys.argv[1:])
