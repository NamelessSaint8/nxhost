# A profile's change to one translated shader (patches.py SHADER_GLSL, porttools/android/shader_vk.py rework): Tears of the Kingdom's enlarging step gets FSR 1.0's EASU
import shutil, subprocess, sys, tempfile, unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'porttools/android'))
import shader_vk

TOTK = REPO / 'games/0100F2C0115B6000'
# the names and bindings of the game's program, with a body of our own
STEP = '''#version 460
layout(set = 0, binding = 2, std140) uniform fp_c3 { vec4 _m0[4096]; } fp_c3_1;
layout(set = 0, binding = 1) uniform sampler2D fp_t_tcb_8;
layout(location = 0) in vec4 _29;
layout(location = 0) out vec4 _32;
void main()
{
    _32 = texelFetch(fp_t_tcb_8, ivec2(_29.xy * fp_c3_1._m0[0].xy), 0);
}
'''

def have_tools():
    try: return bool(shutil.which('glslangValidator') and shutil.which('spirv-val')) and subprocess.run([shader_vk.TOOLS / 'spirv_cross_bin/spirv-cross', '--help'], capture_output=True).returncode == 0
    except OSError: return False

class ShaderRework(unittest.TestCase):
    def test_profiles(self):
        self.assertEqual(list(shader_vk.shader_reworks(TOTK)), ['ac58fc18eda5f387'])
        self.assertEqual(shader_vk.shader_reworks(REPO / 'games/0100000000010000'), {})   # a profile without the table

    @unittest.skipUnless(have_tools(), 'glslangValidator, spirv-val and a spirv-cross that runs here are required')
    def test_rework(self):
        enlarge = shader_vk.shader_reworks(TOTK)['ac58fc18eda5f387']
        change = lambda s, easu: enlarge(s.replace('_RESERVED_IDENTIFIER_FIXUP_m0', '_m0'), easu)   # the game's program has no member names, so spirv-cross writes _m0 itself
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / 'in.frag'; p.write_text(STEP); subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(p), '-o', d + '/in.spv'], check=True, capture_output=True)
            spv = Path(d, 'in.spv').read_bytes()
            new = shader_vk.rework(spv, 'ps', d + '/out.spv', change)
            self.assertGreater(len(new), 3 * len(spv)); self.assertIn('dm_easu', Path(d, 'out.frag').read_text())
            with self.assertRaises(ValueError):   # a change may not ask for a binding the game does not fill
                shader_vk.rework(spv, 'ps', d + '/bad.spv', lambda s, easu: s.replace('binding = 1)', 'binding = 9)'))

if __name__ == '__main__': unittest.main()
