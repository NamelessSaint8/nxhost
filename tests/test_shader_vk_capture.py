"""Run-time shader captures read by shader_vk.py --capture (the porter's re-port passes the app's captured_shaders)."""

import contextlib
import hashlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'))
import shader_vk  # noqa: E402

CONTROL = bytes.fromhex('34127698') + bytes(0x60)


def write_capture(folder, code):
    key_control = bytearray(CONTROL[:0x48]); key_control[0x30:0x34] = bytes(4)   # the NVN2 key, as captured() hashes it
    name = hashlib.sha256(key_control + code).hexdigest()[:16]
    Path(folder, name + '.bin').write_bytes(b'DMSC' + struct.pack('<2I', len(CONTROL), len(code)) + CONTROL + code)
    return name


class CapturedTest(unittest.TestCase):
    def test_refused_mesh_capture_is_skipped_and_the_rest_kept(self):
        refused_code, good_code = bytes(0x100), b'\x01' + bytes(0xff)

        def metadata(control, area):
            if area == refused_code: raise ValueError('NVN2 mesh output is not a triangle list')
            return {'kind': 7}

        with tempfile.TemporaryDirectory() as d, \
                patch.object(shader_vk.dmsh_ampere, 'is_nvn2', return_value=True), \
                patch.object(shader_vk.dmsh_nvn2_mesh, 'metadata', side_effect=metadata):
            refused, good = write_capture(d, refused_code), write_capture(d, good_code)
            out = io.StringIO()
            with contextlib.redirect_stdout(out): got = shader_vk.captured(d)
        self.assertEqual(set(got), {good})
        self.assertEqual(got[good][0], 'cs')
        self.assertIn(f'[RED] capture {refused}.bin: NVN2 mesh output is not a triangle list', out.getvalue())


if __name__ == '__main__':
    unittest.main()
