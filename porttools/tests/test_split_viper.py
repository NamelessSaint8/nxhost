import io
import random
import struct
import unittest
import zipfile
import zlib

import lz4.block

from engine.tools.tests.test_split_gzip import ss


class ViperSources(unittest.TestCase):
    def test_chained_vzip_member_can_expand_on_disk(self):
        first = random.Random(21).randbytes(ss.VIPER_CHUNK)
        second = first[-512:]
        blocks = [lz4.block.compress(first, store_size=False),
                  lz4.block.compress(second, store_size=False, dict=first)]
        self.assertGreater(len(blocks[0]), len(first))
        self.assertLess(len(blocks[1]), len(second))
        archive = io.BytesIO(ss.VZIP)
        with zipfile.ZipFile(archive, 'a') as z:
            z.writestr('shader', b''.join(struct.pack('<I', len(block)) + block for block in blocks))
        expected = first + second
        with zipfile.ZipFile(archive) as z:
            info = z.getinfo('shader')
            info.file_size = len(expected)
            info.CRC = zlib.crc32(expected)
            self.assertEqual(ss.viper_zip_member(z, info), expected)
            info.CRC ^= 1
            with self.assertRaisesRegex(SystemExit, 'CRC mismatch'):
                ss.viper_zip_member(z, info)

    def test_wrapped_vertex_stage(self):
        code = struct.pack('<I', 0x0461) + bytes(0x7c) + bytes.fromhex('0f00000000000000') * 8
        control = bytearray(0xd8)
        struct.pack_into('<II', control, 0, 0x98761234, 0xc9)
        struct.pack_into('<I', control, 0x30, len(control))
        struct.pack_into('<I', control, 0x44, len(code))
        wrapped = ss.VIPER_GLSLC + struct.pack('<IIIQ', len(code), len(control), 0, 0) + code + control
        found = []
        ss.scan_blob(wrapped, 'data.zip/member', found)
        self.assertEqual(found, [('data.zip/member#VIPER', 'vs', control, code)])
        self.assertIsNone(ss.viper_shader(wrapped + b'\0', 'data.zip/member'))
