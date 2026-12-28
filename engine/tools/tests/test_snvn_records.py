"""Shader extraction from synthetic Retro archives, including SDK 19 records."""
import os
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(REPO / 'engine/gfx/tools'), str(REPO / 'engine/tools')]
with patch.dict(os.environ, DM_GAME='010012101468C000'):
    import shader_split as ss
import romfs
import romfs_image


def stage(kind, entry_count):
    code = bytearray(0x80)
    code[:4] = ss.GFX_MAGIC
    struct.pack_into('<I', code, 0x30, kind << 10)
    control = bytearray(0x880 + 12 * entry_count)
    control[:4] = ss.CTL_MAGIC
    struct.pack_into('<I', control, 0x20, 0x880)
    struct.pack_into('<I', control, 0x704, len(code))
    struct.pack_into('<III', control, 0x7e8, 0x880, 12 * entry_count, entry_count)
    return bytes(code), bytes(control)


def archive(entry_size, order, compress, snvn_compress=None):
    vertex, vertex_control = stage(1, 1)
    pixel, pixel_control = stage(5, 2)
    code = vertex + pixel
    controls = vertex_control + bytes(-len(vertex_control) % 16) + pixel_control
    stream = (snvn_compress or compress)(code + controls)
    record = struct.pack(order + 'IIBI', len(code), len(controls), 0, len(stream)) + stream
    snvn = struct.pack(order + '4sQ12x', b'SNVN', len(record)) + record
    material = struct.pack(order + '4sQ8x4s8x', ss.RFRM, len(snvn), b'MTRL') + compress(snvn)
    offset = 0x20 + 0x1c + entry_size
    entry = b'MTRL' + bytes(range(16))
    if entry_size != 36:
        entry += bytes(8)
    entry += struct.pack(order + 'QQ', offset, len(material))
    if entry_size != 36:
        entry += struct.pack(order + 'Q', len(material))
    if entry_size == 60:
        entry += bytes(8)
    header = struct.pack(order + '4sQ8x4s8x', ss.RFRM, offset + len(material) - 0x20, b'PACK')
    directory = struct.pack(order + '4sQ12xI', b'ADIR', 4 + len(entry), 1) + entry
    return header + directory + material


class SnvnRecords(unittest.TestCase):
    def test_legacy_packs_keep_both_aligned_stages(self):
        for entry_size, order in ((36, '>'), (52, '<')):
            with self.subTest(entry_size=entry_size):
                stages = ss.rfrm_shaders(archive(entry_size, order, zlib.compress), 'legacy')
                self.assertEqual([(kind, len(control)) for _, kind, control, _ in stages],
                                 [('vs', 0x88c), ('ps', 0x898)])

    def test_60_byte_directory_and_concatenated_zstd_frames(self):
        zstd = ss.zstd_mod()

        def zstd_stream(data):
            return zstd.compress(data) + zstd.compress(b'')

        pack = archive(60, '<', zstd.compress, zstd_stream)
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp) / 'files'
            folder.mkdir()
            (folder / 'initial.txt').write_text('a separate image entry')
            (folder / 'startup.pak').write_bytes(pack)
            image = Path(tmp) / 'RomFS.img'
            romfs_image.pack(folder, image)
            for root in (folder, romfs.Path(image)):
                with self.subTest(root=root):
                    _, keys, pairs, diagnostics = ss.scan_file((str(root / 'startup.pak'), 'startup.pak'))
                    self.assertEqual(len(keys), 2)
                    self.assertEqual(len(pairs), 1)
                    self.assertEqual(diagnostics, {})


if __name__ == '__main__':
    unittest.main()
