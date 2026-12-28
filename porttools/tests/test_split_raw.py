"""Raw NVN shaders stored at an unaligned offset in the executable."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'devtools/fuzz'))
import fuzz_shader_split as fixture


class RawShaderTest(unittest.TestCase):
    def test_packed_code_before_unaligned_control(self):
        ctl, code = fixture.PS
        packed = b'\0\0' + code + ctl
        found = fixture.ss.raw_shaders(packed, 'main')
        self.assertEqual(found, [(f'main#RAW@{len(code) + 2:#x}', 'ps', ctl, code)])
        self.assertEqual(fixture.ss.raw_shaders(packed, 'main', known={ctl}), [])
        self.assertEqual(fixture.ss.raw_shaders(b'\0\0' + ctl + code, 'main'), [])
