"""NVN VertexA/VertexB inputs to the Android shader cook."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'))
import shader_vk  # noqa: E402


EXIT = (0xE30 << 52) | 0xA000F
CONDITIONAL_EXIT = (0xE30 << 52) | 0xA000E
HEADER = bytes.fromhex('78563412') + bytes(0x2C)
SPH_A = struct.pack('<20I', 1, 128, 0, 0, 0, 2, *([0] * 14))
SPH_B = struct.pack('<20I', 0x401, 64, 0, 0, 0, 4, *([0] * 14))
INSTRUCTIONS_A = struct.pack('<4Q', EXIT, EXIT, CONDITIONAL_EXIT, 0)
INSTRUCTIONS_B = struct.pack('<4Q', 1, 2, 3, 4)


def record(code, c1_offset, vertex_parts=()):
    control = bytearray(0x880)
    control[:4] = bytes.fromhex('34127698')
    struct.pack_into('<2I', control, 0x700, c1_offset, len(code))
    if vertex_parts:
        struct.pack_into('<6I', control, 0x748, *vertex_parts)
    return b'BTCDBTCD' + bytes(0x30) + code + control


def pair(constants_before_b, trailing=None):
    a = SPH_A + INSTRUCTIONS_A
    b = SPH_B + INSTRUCTIONS_B
    constants = bytes(range(32))
    c1_offset = len(HEADER + a) + 0x20
    before = constants if constants_before_b else b''
    if trailing is None:
        trailing = bytes(0x20) if constants_before_b else constants
    b_offset = c1_offset + len(before) + len(HEADER)
    code = HEADER + a + bytes(0x20) + before + HEADER + b + trailing
    expected_c1 = before + HEADER if constants_before_b else trailing
    return record(code, c1_offset, (0x30, len(a), 0, b_offset, len(b), 0)), expected_c1


class VertexAB(unittest.TestCase):
    def cook(self, data):
        with tempfile.TemporaryDirectory() as folder, patch.object(shader_vk, 'FACTS', {}, create=True):
            job, c1 = shader_vk.job_for('0123456789abcdef', 'vs', data, folder)
            self.assertEqual(job['c1'], c1.hex())
            return Path(job['code']).read_bytes(), c1

    def test_merges_both_layouts_and_preserves_the_constant_span(self):
        for constants_before_b in (False, True):
            with self.subTest(constants_before_b=constants_before_b):
                data, expected_c1 = pair(constants_before_b)
                code, c1 = self.cook(data)
                self.assertEqual(struct.unpack_from('<6I', code), (0x401, 128, 0, 0, 0, 6))
                branch = (0xE24 << 52) | (16 << 20) | (EXIT & 0xFFFFF)
                self.assertEqual(code[0x50:], struct.pack('<4Q', EXIT, branch, CONDITIONAL_EXIT, 0) + INSTRUCTIONS_B)
                self.assertEqual(c1, expected_c1)

    def test_leaves_a_single_type_zero_vertex_shader_alone(self):
        code = SPH_A + INSTRUCTIONS_A
        self.assertEqual(self.cook(record(HEADER + code, len(HEADER + code))), (code, b''))

    def test_rejects_unmergeable_constants_on_both_sides_of_b(self):
        data, _ = pair(True, b'other constants')
        with self.assertRaisesRegex(SystemExit, 'constants on both sides'):
            self.cook(data)
