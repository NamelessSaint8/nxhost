"""Loose NARC members reach the shader reader even when packed."""
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

from engine.gfx.tests.test_cra import narc
from engine.tools.tests.test_split_gzip import fz, ss


class LooseNarc(unittest.TestCase):
    def test_packed_and_plain_members_produce_the_same_shaders(self):
        member = fz.bnsh()
        compressed = zlib.compress(member)
        packed = b'\x10' + struct.pack('>I', len(member)) + bytes(11) + compressed
        packed_archive = narc([packed])
        self.assertNotIn(b'BNSH\0\0\0\0', packed_archive)

        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / 'court.bin'
            path.write_bytes(narc([member]))
            plain = ss.scan_file((str(path), path.name))
            path.write_bytes(packed_archive)
            actual = ss.scan_file((str(path), path.name))

        self.assertEqual(len(plain[1]), 2)
        self.assertEqual(len(plain[2]), 1)
        self.assertEqual(actual, plain)
