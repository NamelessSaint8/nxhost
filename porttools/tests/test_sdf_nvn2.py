"""Switch 2 RE Engine shader stages in a synthetic KPKA archive."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'devtools/fuzz'))
from fuzz_shader_split import ss, sdf


def program(sph, marker):
    control, code = bytearray(0xe0), bytearray(0x100)
    struct.pack_into('<II', control, 0, 0x98761234, 0xc9)
    struct.pack_into('<I', control, 0x30, len(control))
    struct.pack_into('<I', control, 0x44, len(code))
    struct.pack_into('<II', code, 0, sph, marker)
    return bytes(control), bytes(code)


def nvn2_sdf(stages):
    data = bytearray(0x10 + 0x110)
    struct.pack_into('<4sHH', data, 0, b'SDF\0', 1, 1)
    for slot, (control, code) in stages:
        struct.pack_into('<Q', data, 0x28 + slot * 8, len(data))
        header = bytearray(0x60)
        struct.pack_into('<II', header, 8, len(control), len(code))
        data.extend(header + control + code)
    return data


class SdfNvn2(unittest.TestCase):
    def test_plain_table_dispatches_each_sdf_layout(self):
        stages = [(0, program(0x020c0481, 1)), (1, program(0x020c0481, 2)), (4, program(0x000c5482, 3))]
        with tempfile.TemporaryDirectory() as tmp:
            pak = Path(tmp) / 're_chunk_000.pak'
            for minor, flags, data, expected in ((0, 0, sdf(), ['vs', 'ps']), (2, 0x20, nvn2_sdf(stages), ['vs', 'vs', 'ps'])):
                with self.subTest(minor=minor):
                    header = struct.pack('<4sBBHII', b'KPKA', 4, minor, flags, 1, 0)
                    entry = struct.pack('<6Q', 1, 64, len(data), len(data), 0, 0)
                    pak.write_bytes(header + entry + data)
                    _, keys, pairs, extra = ss.scan_file((str(pak), pak.name, ss.kpka_entries(pak)))
                    self.assertEqual([row[1] for row in keys.values()], expected)
                    self.assertEqual((len(pairs), extra), (1, {}))
