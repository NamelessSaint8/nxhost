#!/usr/bin/env python3
"""Generate scene-local foliage quality overlays from extracted BYML resources.

The presets apply only to explicitly authored fields in the selected scene files.
The original ROMFS stays intact. This tool supports the little-endian v7 BYML
schema used by Foliage/ResFoliageScene resources; unfamiliar node types fail closed.
It emits an audit manifest to stdout. A new game still needs semantic and visual
validation of its named fields before using these presets.
"""

import argparse
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile


SUFFIX = '.game__foliage__ResFoliageScene.bgyml'
RELATIVE_ROOT = Path('Foliage/ResFoliageScene')
TYPE_NAMES = {0xa0: 'string', 0xc1: 'dict', 0xd0: 'bool', 0xd1: 'int32',
              0xd2: 'float32', 0xd3: 'uint32', 0xff: 'null'}
DENSITY = ('TurfDensity',)
MIN_BLADES = ('TurfMinBlades',)
UNDERGROWTH4 = ('IsEnableUndergrowth4',)
DISTANCES = tuple((setting, field) for setting in ('LodSetting', 'LodSetting_hh')
                  for field in ('Dist_Undergrowth0', 'Dist_Undergrowth1'))


@dataclass(frozen=True)
class Field:
    kind: int
    offset: int
    value: object


class Byml:
    """Bounds-checked dictionary, string-table and inline scalar reader.

    Dictionaries may share identical nodes, as some scene profiles do. Cycles
    and overlapping regions are rejected. Unsupported containers and indirect values
    are rejected rather than guessed at. Unknown keys of supported types are
    preserved verbatim, including their original scalar encodings.
    """

    def __init__(self, data):
        self.data = data
        if len(data) < 16 or data[:4] != b'YB\x07\x00':
            raise ValueError('expected little-endian BYML version 7')
        self.regions = [(0, 16)]
        key_offset, string_offset, root = struct.unpack_from('<III', data, 4)
        self.keys = self.string_table(key_offset)
        self.strings = self.string_table(string_offset) if string_offset else []
        if len(set(self.keys)) != len(self.keys):
            raise ValueError('duplicate key-table strings')
        self.fields = {}
        self.dictionaries = set()
        self.dictionary(root, (), ())

    def bounds(self, offset, size):
        if offset < 0 or size < 0 or offset + size > len(self.data):
            raise ValueError(f'BYML region out of bounds at {offset:#x}')

    def claim(self, offset, size):
        self.bounds(offset, size)
        if any(offset < end and start < offset + size for start, end in self.regions):
            raise ValueError(f'overlapping or aliased BYML region at {offset:#x}')
        self.regions.append((offset, offset + size))

    def count(self, offset, kind):
        self.bounds(offset, 4)
        if offset % 4 or self.data[offset] != kind:
            raise ValueError(f'expected aligned node {kind:#x} at {offset:#x}')
        return int.from_bytes(self.data[offset + 1:offset + 4], 'little')

    def string_table(self, offset):
        count = self.count(offset, 0xc2)
        header_size = 4 + 4 * (count + 1)
        self.bounds(offset, header_size)
        offsets = struct.unpack_from(f'<{count + 1}I', self.data, offset + 4)
        if offsets[0] < header_size or any(a >= b for a, b in zip(offsets, offsets[1:])):
            raise ValueError(f'invalid string-table offsets at {offset:#x}')
        self.claim(offset, offsets[-1])
        strings = []
        for start, end in zip(offsets, offsets[1:]):
            raw = self.data[offset + start:offset + end]
            if not raw.endswith(b'\0') or b'\0' in raw[:-1]:
                raise ValueError(f'invalid string-table entry at {offset + start:#x}')
            strings.append(raw[:-1].decode('utf-8'))
        return strings

    def dictionary(self, offset, parent, ancestors):
        if offset in ancestors:
            raise ValueError(f"cyclic BYML dictionary at {offset:#x}")
        if len(parent) >= 64:
            raise ValueError('BYML dictionary nesting too deep')
        count = self.count(offset, 0xc1)
        if offset not in self.dictionaries:
            self.claim(offset, 4 + count * 8)
            self.dictionaries.add(offset)
        for i in range(count):
            entry = offset + 4 + i * 8
            index = int.from_bytes(self.data[entry:entry + 3], 'little')
            if index >= len(self.keys):
                raise ValueError(f'invalid dictionary key index at {entry:#x}')
            path = parent + (self.keys[index],)
            if path in self.fields:
                raise ValueError(f'duplicate dictionary key {".".join(path)}')
            kind = self.data[entry + 3]
            word_offset = entry + 4
            word, = struct.unpack_from('<I', self.data, word_offset)
            if kind == 0xc1:
                self.fields[path] = Field(kind, word_offset, word)
                self.dictionary(word, path, ancestors + (offset,))
            else:
                value = self.scalar(kind, word, word_offset)
                self.fields[path] = Field(kind, word_offset, value)

    def scalar(self, kind, word, offset):
        if kind == 0xa0:
            if word >= len(self.strings):
                raise ValueError(f'invalid string index at {offset:#x}')
            return self.strings[word]
        if kind == 0xd0:
            if word not in (0, 1):
                raise ValueError(f'invalid bool at {offset:#x}')
            return bool(word)
        if kind == 0xd1:
            return struct.unpack_from('<i', self.data, offset)[0]
        if kind == 0xd2:
            return struct.unpack_from('<f', self.data, offset)[0]
        if kind == 0xd3:
            return word
        if kind == 0xff:
            return None
        raise ValueError(f'unsupported BYML node type {kind:#x} at {offset:#x}')


def hash64(data):
    """FNV-1a-64, matching the host's DM_FSLOG_HASH full-read value."""
    value = 0xcbf29ce484222325
    for byte in data:
        value = ((value ^ byte) * 0x100000001b3) & 0xffffffffffffffff
    return f'{value:016x}'


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def preset_edits(quality, fields):
    """Select scaling operations and validate each applicable field's type."""
    targets = {DENSITY: (0xd2, 4 / 3 if quality == 'mild' else 2),
               MIN_BLADES: (0xd1, 0.5)}
    targets.update({path: (0xd2, 0.75) for path in DISTANCES})
    for setting in ('LodSetting', 'LodSetting_hh'):
        node = fields.get((setting,))
        if node is not None and node.kind != 0xc1:
            raise ValueError(f'{setting} must be a dictionary')
    for path, (kind, _) in targets.items():
        field = fields.get(path)
        if field is None:
            continue
        name = '.'.join(path)
        if field.kind != kind:
            raise ValueError(f'{name} must be {TYPE_NAMES[kind]}')
        if not math.isfinite(field.value) or field.value < 0 or (path == DENSITY and field.value == 0):
            raise ValueError(f'{name} has an invalid original value {field.value}')
    if quality in ('full', 'control'):
        return {}, []
    if quality == 'mild':
        targets = {DENSITY: targets[DENSITY]}
    missing = ['.'.join(path) for path in targets if path not in fields]
    present = {path: rule for path, rule in targets.items() if path in fields}
    if not present:
        raise ValueError('no explicit fields for preset; inherited defaults need a separate verified resource')
    return present, missing


def overlay(source, quality, disable_undergrowth4=False):
    original = source.read_bytes()
    fields = Byml(original).fields
    targets, missing = preset_edits(quality, fields)
    if disable_undergrowth4:
        field = fields.get(UNDERGROWTH4)
        if field is None or field.kind != 0xd0:
            raise ValueError('IsEnableUndergrowth4 must be an explicitly authored bool')
        targets[UNDERGROWTH4] = (0xd0, False)
    result = bytearray(original)
    mutable_offsets = set()
    expected_words = {}
    edits = []
    for path, (kind, parameter) in targets.items():
        field = fields[path]
        if kind == 0xd0:
            value = parameter
            packed = struct.pack('<I', value)
        elif kind == 0xd1:
            packed = struct.pack('<i', field.value // 2)
            value, = struct.unpack('<i', packed)
        else:
            try:
                packed = struct.pack('<f', field.value * parameter)
            except OverflowError as exc:
                raise ValueError(f'{".".join(path)} overflows float32') from exc
            value, = struct.unpack('<f', packed)
            if not math.isfinite(value) or (path == DENSITY and value <= 0):
                raise ValueError(f'{".".join(path)} scales to an invalid value')
        old = original[field.offset:field.offset + 4]
        expected_words[path] = packed
        result[field.offset:field.offset + 4] = packed
        mutable_offsets.update(range(field.offset, field.offset + 4))
        if old != packed:
            edits.append({'field': '.'.join(path), 'type': TYPE_NAMES[kind],
                          'type_code': hex(kind), 'offset': hex(field.offset),
                          'before': field.value, 'after': value,
                          'old_hex': old.hex(), 'new_hex': packed.hex()})
    result = bytes(result)
    changed = [i for i, (old, new) in enumerate(zip(original, result)) if old != new]
    if len(result) != len(original) or not set(changed) <= mutable_offsets:
        raise ValueError('overlay changed bytes outside selected scalar slots')
    verified = Byml(result).fields
    if fields.keys() != verified.keys() or any(
            (field.kind, field.offset) != (verified[path].kind, verified[path].offset)
            for path, field in fields.items()):
        raise ValueError('overlay changed BYML field structure')
    # Shared dictionaries can expose one scalar slot under multiple paths.
    # A write is safe only if every path retains its independently intended word.
    for path, field in fields.items():
        start = field.offset
        wanted = expected_words.get(path, original[start:start + 4])
        if result[start:start + 4] != wanted:
            raise ValueError(f'conflicting alias at {".".join(path)}')
    return result, {'source': str(source), 'bytes': len(original),
                    'source_sha256': sha256(original), 'output_sha256': sha256(result),
                    'source_full_read_fnv1a64': hash64(original),
                    'full_read_fnv1a64': hash64(result),
                    'edits': edits, 'absent_fields': missing,
                    'changed_byte_offsets': [hex(offset) for offset in changed]}


def source_files(root, scenes):
    selected = set()
    for scene in scenes:
        if Path(scene).name != scene or '\\' in scene or scene in ('', '.', '..'):
            raise ValueError(f'expected an exact scene name or filename: {scene}')
        filename = scene if scene.endswith(SUFFIX) else scene + SUFFIX
        if filename in selected:
            raise ValueError(f'duplicate selected scene: {filename}')
        selected.add(filename)
        source = root / filename
        if not source.is_file() or not source.resolve().is_relative_to(root):
            raise ValueError(f'no scene resource under source root: {filename}')
        yield source


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source-root', type=Path, required=True,
                        help='extracted Foliage/ResFoliageScene directory')
    parser.add_argument('--output-root', type=Path, required=True,
                        help='new or empty overlay directory for DM_ROMFS_OVERLAY')
    parser.add_argument('--scene', action='append', required=True,
                        help='exact scene stem or resource filename; repeat to select more scenes')
    parser.add_argument('--quality', choices=('control', 'full', 'mild', 'reduced'), required=True,
                        help='control/full copies original; mild uses a 4/3 turf divisor; '
                             'reduced doubles the divisor, halves the minimum blade floor, and '
                             'sets explicit handheld/docked undergrowth distances to 75%%')
    parser.add_argument('--disable-undergrowth4', action='store_true',
                        help='disable the explicitly authored Undergrowth4 layer; requires a bool in every selected scene')
    args = parser.parse_args()
    try:
        root = args.source_root.resolve(strict=True)
        output = args.output_root.resolve()
        if not root.is_dir():
            raise ValueError('source root must be a directory')
        if output.is_relative_to(root) or root.is_relative_to(output):
            raise ValueError('overlay root must be separate from source root')
        if args.output_root.is_symlink() or (output.exists() and
                (not output.is_dir() or any(output.iterdir()))):
            raise ValueError('output root must be a new or empty directory')
        planned = []
        for source in source_files(root, args.scene):
            try:
                data, report = overlay(source, args.quality, args.disable_undergrowth4)
            except (ValueError, OSError, struct.error) as exc:
                raise ValueError(f'{source.name}: {exc}') from exc
            relative = RELATIVE_ROOT / source.name
            report['relative_path'] = relative.as_posix()
            planned.append((relative, data, report))
        output.parent.mkdir(parents=True, exist_ok=True)
        # Validate all sources first, then publish a complete overlay directory.
        with tempfile.TemporaryDirectory(prefix='.foliage-overlay-', dir=output.parent) as temporary:
            staged = Path(temporary) / 'overlay'
            for relative, data, _ in planned:
                destination = staged / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_bytes(data)
                if destination.read_bytes() != data:
                    raise ValueError(f'overlay write verification failed: {relative}')
            staged.rename(output)
        print(json.dumps({'quality': args.quality, 'disable_undergrowth4': args.disable_undergrowth4,
                          'source_root': str(root),
                          'output_root': str(output), 'files': [report for _, _, report in planned]}, indent=2))
    except (ValueError, OSError, struct.error) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
