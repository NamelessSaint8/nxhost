"""Unreal shader records with NVN and NVN2 control sections."""

import contextlib
import io
import struct
import unittest

from engine.tools.tests.test_split_gzip import ss


def record(version, code, control_size, code_size_offset):
    control = bytearray(control_size)
    struct.pack_into('<II', control, 0, 0x98761234, version)
    struct.pack_into('<I', control, code_size_offset, len(code))
    head = b'LSLGSVsource\0' + struct.pack('<I', len(code))
    return head + code + struct.pack('<I', len(control)) + control + bytes(44), bytes(control)


def archive(entries):
    header = struct.pack('<III', 2, 0, len(entries)) + bytes(20 * len(entries))
    table = bytearray()
    offset = 0
    for frequency, shader in entries:
        table += struct.pack('<QIIB', offset, len(shader), len(shader), frequency)
        offset += len(shader)
    return (header + struct.pack('<II', 0, len(entries)) + table + bytes(8)
            + b''.join(shader for _, shader in entries))


class UnrealShaderRecords(unittest.TestCase):
    def test_reads_both_control_layouts(self):
        code = bytes(256)
        for version, size, offset in ((1, 0x880, 0x704), (0xc9, 0xe0, 0x44)):
            with self.subTest(version=version):
                shader, control = record(version, code, size, offset)
                self.assertEqual(ss.uepak.lslg(shader), ('SV', control, code))
                self.assertIsNone(ss.uepak.lslg(shader[:-45]))

    def test_rejects_mismatched_code_length(self):
        shader, _ = record(0xc9, bytes(256), 0xe0, 0x44)
        changed = bytearray(shader)
        struct.pack_into('<I', changed, len(b'LSLGSVsource\0'), 128)
        self.assertIsNone(ss.uepak.lslg(changed))

    def test_reports_ray_stages_without_dropping_vertex_shader(self):
        code = struct.pack('<I', 0x0461) + bytes(0xfc)
        shader, control = record(0xc9, code, 0xe0, 0x44)
        source = archive([(8, b'LSLGS1' + bytes(32)), (0, shader)])
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertEqual(ss.ue_shaders(source, 'archive'), [('archive#UE1', 'vs', control, code)])
        self.assertIn('1 ray-tracing shaders omitted', output.getvalue())

    def test_pixel_cover_reads_the_nvn2_shader_header(self):
        control = struct.pack('<II', 0x98761234, 0xc9) + bytes(0x48)
        first = bytearray(0x80)
        first[24 + 2] = 1
        second = bytearray(0x80)
        second[24 + 7] = 1
        keys = {'v': ('archive#UE0', 'vs', control, bytes(0x80)),
                'p1': ('archive#UE1', 'ps', control, first),
                'p2': ('archive#UE2', 'ps', control, second)}
        self.assertEqual(ss.separable_pairs(keys), ({('v', 'p1'), ('v', 'p2')}, ['p1', 'p2']))
