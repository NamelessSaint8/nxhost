"""Android should carry the NVN control section's tessellation modes into SPIR-V."""
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'))
from shader_vk import set_tessellation_modes, tessellation_modes


class TessellationModes(unittest.TestCase):
    def test_quad_domain_preserves_fractional_even_spacing(self):
        control = bytearray(0x748)
        struct.pack_into('<4I', control, 0x738, 7, 0x8e7c, 0, 0x900)
        header = [0x07230203, 0x00010000, 0, 2, 0]
        mode = (3 << 16) | 16
        words = header + [mode, 1, 22, mode, 1, 1, mode, 1, 4, mode, 1, 10]
        binary = struct.pack('<17I', *words)

        result = set_tessellation_modes(binary, tessellation_modes(control))
        updated = struct.unpack('<17I', result)
        self.assertEqual(updated[7::3], (24, 2, 5, 10))

    def test_truncated_control_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'truncated'):
            tessellation_modes(bytes(0x747))
