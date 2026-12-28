"""Shader wrapper fixtures built without game data."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'porttools/shaders'))
import shader_split as split


def shader(switch2=False):
    code = bytearray(0x100)
    ctl = bytearray(0xe0 if switch2 else 0x880)
    ctl[:4] = split.CTL_MAGIC
    if switch2:
        struct.pack_into('<I', ctl, 4, 0xc9)
        struct.pack_into('<I', ctl, 0x44, len(code))
    else:
        code[:4] = split.GFX_MAGIC
        struct.pack_into('<I', code, 0x30, 0x461)
        struct.pack_into('<I', ctl, 0x20, len(ctl))
        struct.pack_into('<I', ctl, 0x704, len(code))
    header = bytearray(0x80)
    header[:8] = split.DXDHSC
    struct.pack_into('<I', header, 8, 1)
    struct.pack_into('<4I', header, 0x48, len(header), len(code), len(header) + len(code), len(ctl))
    return header + code + ctl, bytes(ctl), bytes(code)


class DxdhscTests(unittest.TestCase):
    def test_wrapper_is_read_as_one_stage_in_archives_and_loose(self):
        data, ctl, code = shader()
        found = []
        split.scan_blob(data, '/pack/lighting.vsb', found)
        self.assertEqual(found, [('/pack/lighting.vsb#DXDHSC', 'vs', ctl, code)])
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'no_extension'
            path.write_bytes(data)
            _, keys, _, _ = split.scan_file((str(path), path.name))
        self.assertEqual(keys[split.skey(ctl, code)][1:], ('vs', ctl, code))

    def test_switch2_companion_is_skipped(self):
        data, _, _ = shader(switch2=True)
        self.assertEqual(split.dxdhsc_shaders(data, '/ounce/lighting.vsb'), [])

    def test_short_or_overlapping_payload_is_rejected(self):
        data, _, _ = shader()
        with self.assertRaisesRegex(SystemExit, 'lie outside'):
            split.dxdhsc_shaders(data[:-1], '/truncated')
        struct.pack_into('<I', data, 0x50, 0x170)
        with self.assertRaisesRegex(SystemExit, 'invalid NNDXDHSC section offsets'):
            split.dxdhsc_shaders(data, '/overlapping')


if __name__ == '__main__':
    unittest.main()
