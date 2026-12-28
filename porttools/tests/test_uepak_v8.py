"""Version 8 pak entries, with synthetic stored, Zstd and Zlib data."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

try:
    from compression import zstd
except ImportError:
    from backports import zstd

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / 'porttools/shaders'))
import uepak


def fstring(text):
    encoded = text.encode() + b'\0'
    return struct.pack('<i', len(encoded)) + encoded


def write_pak(path, slots, files):
    data = bytearray()
    index = bytearray(fstring('../../../') + struct.pack('<i', len(files)))
    method_fmt = '<B' if slots == 4 else '<I'
    for name, method, raw in files:
        stored = raw
        block_table = b''
        block_size = 64
        if method:
            compress = zstd.compress if method == 1 else zlib.compress
            blocks = [compress(raw[i:i + block_size]) for i in range(0, len(raw), block_size)]
            start = 49 + struct.calcsize(method_fmt) + 4 + 16 * len(blocks)
            block_table = bytearray(struct.pack('<I', len(blocks)))
            for block in blocks:
                block_table += struct.pack('<QQ', start, start + len(block))
                start += len(block)
            stored = b''.join(blocks)
        entry = struct.pack('<QQ', len(stored), len(raw)) + struct.pack(method_fmt, method)
        entry += bytes(20) + block_table + struct.pack('<BI', 0, block_size if method else 0)
        index += fstring(name) + struct.pack('<Q', len(data)) + entry
        data += bytes(8) + entry + stored
    footer = bytes(17) + struct.pack('<IIQQ', uepak.PAK_MAGIC, 8, len(data), len(index)) + bytes(20)
    methods = b'Zstd'.ljust(32, b'\0') + b'Zlib'.ljust(32, b'\0') + bytes(32 * (slots - 2))
    path.write_bytes(data + index + footer + methods)


class PakVersion8(unittest.TestCase):
    def test_reads_stored_and_relative_compressed_entries(self):
        files = [
            ('Game/Stored.uexp', 0, b'stored'),
            ('Game/Zstd.uexp', 1, b'zstd' * 41),
            ('Game/Zlib.uexp', 2, b'zlib' * 23),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            for slots in (4, 5):
                with self.subTest(slots=slots):
                    path = Path(tmp, f'v8-{slots}.pak')
                    write_pak(path, slots, files)
                    self.assertTrue(uepak.inline_shaders(str(path)))
                    self.assertFalse(uepak.inline_needs_game_decoder(str(path)))
                    pak = uepak.Pak(str(path))
                    with pak.f:
                        self.assertEqual(pak.mount, '../../../')
                        self.assertEqual(pak.version, 8)
                        for name, _, raw in files:
                            self.assertEqual(pak.read(name), raw)

    def test_zstd_requires_one_complete_frame(self):
        raw = b'x' * 128
        frame = zstd.compress(raw)
        for malformed in (frame[:-1], frame + frame):
            with self.assertRaises(ValueError):
                uepak.zstd_block(malformed, len(raw))
        with self.assertRaises(ValueError):
            uepak.zstd_block(frame, len(raw) // 2)


if __name__ == '__main__':
    unittest.main()
