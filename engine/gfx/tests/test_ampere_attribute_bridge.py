"""Validate the generated geometry and the remapped fragment interface."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'porttools/android'))
import ampere_attribute_bridge as bridge
import dmsv_pad


@unittest.skipUnless(shutil.which('glslangValidator') and shutil.which('spirv-val'),
                     'requires the Vulkan shader tools')
class AttributeBridge(unittest.TestCase):
    def test_flat_raw_attributes_and_weighted_barycentrics(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            source = path / 'raw.frag'
            source.write_text('''#version 450
layout(location=0) in vec4 interpolated;
layout(location=1) flat in uvec4 packedWords;
layout(location=2) noperspective in vec4 numerators;
layout(location=0) out vec4 color;
void main() {
    color = interpolated + uintBitsToFloat(packedWords) * numerators.x;
}
''')
            fragment = path / 'raw.spv'
            subprocess.run(['glslangValidator', '-V', str(source), '-o', str(fragment)],
                           check=True, capture_output=True)
            words = dmsv_pad._words(fragment.read_bytes())
            chunks = dmsv_pad._chunks(words)
            inputs = {c[2] for c in chunks if dmsv_pad._op(c) == dmsv_pad.OP_VARIABLE and c[3] == dmsv_pad.SC_INPUT}
            for c in chunks:
                if dmsv_pad._op(c) == dmsv_pad.OP_DECORATE and c[1] in inputs and c[2] == 30:
                    c[3] = {1: bridge.RAW_BASE + 3 * 4 + 1, 2: bridge.BARYCENTRIC}.get(c[3], c[3])
            translated = dmsv_pad._blob(words[:5] + [word for c in chunks for word in c])
            geometry = path / 'bridge.spv'
            patched, trailer = bridge.build(translated, geometry)
            fragment.write_bytes(patched)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(fragment)],
                           check=True, capture_output=True)
            self.assertEqual(trailer[:-8], geometry.read_bytes())
            self.assertEqual(trailer[-8:-4], b'TRM1')
            self.assertIn('floatBitsToUint(a4[1])', geometry.with_suffix('.geom').read_text())
            fragment_vars = dmsv_pad._io_locations(dmsv_pad._chunks(dmsv_pad._words(patched)), dmsv_pad.SC_INPUT)
            geometry_vars = dmsv_pad._io_locations(dmsv_pad._chunks(dmsv_pad._words(trailer[:-8])), dmsv_pad.SC_OUTPUT)
            self.assertEqual(fragment_vars, geometry_vars)
