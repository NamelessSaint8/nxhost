"""MT Framework ARC v7 archives with the two name widths used for Switch shaders."""
import io
import os
import struct
import sys
import unittest
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'porttools/shaders'))
previous_game = os.environ.get('DM_GAME')
os.environ['DM_GAME'] = '010036E00FB20000'
import shader_split as ss
if previous_game is None:
    del os.environ['DM_GAME']
else:
    os.environ['DM_GAME'] = previous_game

NON_SHADER = b'normal resource'
SHADER = b'SPK\0' + b'shader record' * 20
DATA_OFFSET = 0x200


def archive(name_size):
    packed = zlib.compress(SHADER)
    names = [b'model\\object', b'sc\\NX_64\\root']
    entries = (
        struct.pack('<4I', 0x3e363245, len(NON_SHADER), len(NON_SHADER), DATA_OFFSET),
        struct.pack('<4I', ss.MTSPK_TYPE, len(packed), 0x40000000 | len(SHADER), DATA_OFFSET + len(NON_SHADER)),
    )
    table = b''.join(name.ljust(name_size, b'\0') + entry for name, entry in zip(names, entries))
    header = b'ARC\0' + struct.pack('<HH', 7, len(entries))
    return (header + table).ljust(DATA_OFFSET, b'\0') + NON_SHADER + packed


class ShaderArchiveTests(unittest.TestCase):
    def test_compact_and_long_tables(self):
        for name_size in (0x40, 0x80):
            with self.subTest(name_size=name_size):
                members = ss.mtarc_members(io.BytesIO(archive(name_size)), '/root.arc')
                self.assertEqual(list(members), [('model/object', NON_SHADER), ('sc/NX_64/root', SHADER)])

    def test_non_shader_payload_is_not_read(self):
        class ShaderReader(io.BytesIO):
            def read(self, size=-1):
                if self.tell() <= DATA_OFFSET < self.tell() + size:
                    raise AssertionError('read includes a non-shader payload')
                return super().read(size)

        members = ss.mtarc_members(ShaderReader(archive(0x40)), '/root.arc', ss.MTSPK_TYPE)
        self.assertEqual(list(members), [('sc/NX_64/root', SHADER)])

    def test_payload_must_fit_outside_the_table(self):
        valid = archive(0x40)
        for offset in (8, len(valid)):
            with self.subTest(offset=offset):
                data = bytearray(valid)
                struct.pack_into('<I', data, 8 + 0x4c, offset)
                with self.assertRaisesRegex(SystemExit, '/broken.arc: ARC entry table'):
                    list(ss.mtarc_members(io.BytesIO(data), '/broken.arc'))


if __name__ == '__main__':
    unittest.main()
