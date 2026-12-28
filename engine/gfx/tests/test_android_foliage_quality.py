"""Synthetic scene profiles for the Android foliage overlay generator."""

import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path[:0] = [str(Path(__file__).resolve().parents[3] / d) for d in ('porttools/android', 'devtools')]
import foliage_quality


def byml(root):
    """Build a v7 fixture with shared dictionaries preserved by object identity."""
    keys, strings = set(), set()

    def collect(node):
        keys.update(node)
        for kind, value in node.values():
            if kind == 0xc1:
                collect(value)
            elif kind == 0xa0:
                strings.add(value)

    collect(root)
    keys, strings = sorted(keys), sorted(strings)
    data = bytearray(b'YB\x07\x00' + b'\0' * 12)

    def table(values):
        start = len(data)
        entries = [value.encode() + b'\0' for value in values]
        offsets = [4 + 4 * (len(entries) + 1)]
        for entry in entries:
            offsets.append(offsets[-1] + len(entry))
        data.extend(b'\xc2' + len(entries).to_bytes(3, 'little'))
        data.extend(struct.pack(f'<{len(offsets)}I', *offsets))
        data.extend(b''.join(entries))
        data.extend(b'\0' * (-len(data) % 4))
        return start

    key_offset, string_offset = table(keys), table(strings) if strings else 0
    nodes = {}

    def dictionary(node):
        if id(node) in nodes:
            return nodes[id(node)]
        entries = []
        for name, (kind, value) in sorted(node.items()):
            if kind == 0xc1:
                value = dictionary(value)
            elif kind == 0xa0:
                value = strings.index(value)
            fmt = {0xd2: '<f', 0xd1: '<i'}.get(kind, '<I')
            entries.append(keys.index(name).to_bytes(3, 'little') + bytes([kind]) + struct.pack(fmt, value))
        start = len(data)
        nodes[id(node)] = start
        data.extend(b'\xc1' + len(entries).to_bytes(3, 'little') + b''.join(entries))
        return start

    root_offset = dictionary(root)
    struct.pack_into('<III', data, 4, key_offset, string_offset, root_offset)
    return bytes(data)


def fixture(density=150., minimum=17, near=20., far=40.):
    return {'TurfDensity': (0xd2, density), 'TurfMinBlades': (0xd1, minimum),
            'LodSetting_hh': (0xc1, {'Dist_Undergrowth0': (0xd2, near),
                                    'Dist_Undergrowth1': (0xd2, far), 'Dist_LowTree': (0xd2, 50.)}),
            'DropParam': (0xa0, 'Example'), 'UnknownEnable': (0xd0, True)}


class FoliageQuality(unittest.TestCase):
    def run_overlay(self, data, quality, disable_undergrowth4=False):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary) / 'scene.bgyml'
            source.write_bytes(data)
            result, report = foliage_quality.overlay(source, quality, disable_undergrowth4)
            self.assertEqual(source.read_bytes(), data)
            return result, report

    def test_presets_and_exact_roundtrip(self):
        original = byml(fixture())
        for preset, expected, count in (
                ('control', original, 0), ('full', original, 0),
                ('mild', byml(fixture(density=200.)), 1),
                ('reduced', byml(fixture(density=300., minimum=8, near=15., far=30.)), 4)):
            with self.subTest(preset=preset):
                result, report = self.run_overlay(original, preset)
                self.assertEqual(result, expected)
                self.assertEqual(len(report['edits']), count)
                self.assertEqual(report['source_sha256'], hashlib.sha256(original).hexdigest())
                self.assertEqual(report['output_sha256'], hashlib.sha256(expected).hexdigest())
                self.assertEqual(report['changed_byte_offsets'], [hex(i) for i, (a, b) in
                                 enumerate(zip(original, expected)) if a != b])
        self.assertEqual(foliage_quality.hash64(b'hello'), 'a430d84680aabd0b')

    def test_shared_handheld_and_docked_settings(self):
        scene = fixture()
        scene['LodSetting'] = scene['LodSetting_hh']
        result, report = self.run_overlay(byml(scene), 'reduced')
        fields = foliage_quality.Byml(result).fields
        for path, value in (('Dist_Undergrowth0', 15.), ('Dist_Undergrowth1', 30.), ('Dist_LowTree', 50.)):
            docked, handheld = fields['LodSetting', path], fields['LodSetting_hh', path]
            self.assertEqual(docked.offset, handheld.offset)
            self.assertEqual((docked.value, handheld.value), (value, value))
        self.assertEqual(len(report['edits']), 6)

    def test_rejects_conflicting_alias(self):
        scene = fixture()
        scene['OtherSetting'] = scene['LodSetting_hh']
        with self.assertRaisesRegex(ValueError, 'conflicting alias'):
            self.run_overlay(byml(scene), 'reduced')

    def test_rejects_wrong_scalar_type_and_truncation(self):
        scene = fixture()
        scene['TurfDensity'] = (0xd1, 150)
        with self.assertRaisesRegex(ValueError, 'TurfDensity must be float32'):
            self.run_overlay(byml(scene), 'reduced')
        with self.assertRaisesRegex(ValueError, 'out of bounds'):
            self.run_overlay(byml(fixture())[:-1], 'reduced')

    def test_inherited_only_requires_explicit_fields(self):
        original = byml({'UnknownEnable': (0xd0, True)})
        self.assertEqual(self.run_overlay(original, 'full')[0], original)
        for preset in ('mild', 'reduced'):
            with self.subTest(preset=preset), self.assertRaisesRegex(ValueError, 'no explicit fields'):
                self.run_overlay(original, preset)


    def test_optional_undergrowth4_disable_and_noop(self):
        scene = fixture()
        scene['IsEnableUndergrowth4'] = (0xd0, True)
        original = byml(scene)
        scene['IsEnableUndergrowth4'] = (0xd0, False)
        expected = byml(scene)
        result, report = self.run_overlay(original, 'control', True)
        self.assertEqual(result, expected)
        self.assertEqual(len(report['edits']), 1)
        edit = report['edits'][0]
        self.assertEqual((edit['field'], edit['type'], edit['before'], edit['after']),
                         ('IsEnableUndergrowth4', 'bool', True, False))
        self.assertEqual((edit['old_hex'], edit['new_hex']), ('01000000', '00000000'))
        self.assertEqual(len(report['changed_byte_offsets']), 1)
        result, report = self.run_overlay(expected, 'control', True)
        self.assertEqual((result, report['edits']), (expected, []))
        result, report = self.run_overlay(original, 'reduced', True)
        reduced = fixture(density=300., minimum=8, near=15., far=30.)
        reduced['IsEnableUndergrowth4'] = (0xd0, False)
        self.assertEqual(result, byml(reduced))
        self.assertEqual(len(report['edits']), 5)

    def test_undergrowth4_requires_authored_bool(self):
        scene = fixture()
        with self.assertRaisesRegex(ValueError, 'explicitly authored bool'):
            self.run_overlay(byml(scene), 'control', True)
        scene['IsEnableUndergrowth4'] = (0xd1, 1)
        with self.assertRaisesRegex(ValueError, 'explicitly authored bool'):
            self.run_overlay(byml(scene), 'control', True)

    def test_undergrowth4_cli_manifest_and_all_scene_validation(self):
        with tempfile.TemporaryDirectory() as temporary:
            source_root = Path(temporary) / 'source'
            source_root.mkdir()
            output_root = Path(temporary) / 'output'
            scene = fixture()
            scene['IsEnableUndergrowth4'] = (0xd0, True)
            (source_root / ('First' + foliage_quality.SUFFIX)).write_bytes(byml(scene))
            (source_root / ('Second' + foliage_quality.SUFFIX)).write_bytes(byml(fixture()))
            command = [sys.executable, '-B', foliage_quality.__file__, '--source-root', str(source_root),
                       '--output-root', str(output_root), '--quality', 'control', '--scene', 'First',
                       '--disable-undergrowth4']
            rejected = subprocess.run(command + ['--scene', 'Second'], capture_output=True, text=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertFalse(output_root.exists())
            manifest = json.loads(subprocess.check_output(command, text=True))
            self.assertIs(manifest['disable_undergrowth4'], True)
            self.assertEqual(len(manifest['files']), 1)
            self.assertEqual(manifest['files'][0]['edits'][0]['field'], 'IsEnableUndergrowth4')

if __name__ == '__main__':
    unittest.main()
