"""Validate the runtime varying-array ABI conversion on synthetic modules."""
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]


@unittest.skipUnless(all(shutil.which(x) for x in ('clang', 'glslangValidator', 'spirv-val')), 'shader tools unavailable')
class InterfaceArrays(unittest.TestCase):
    def test_matching_types_and_private_pointer_provenance(self):
        cases = [
            ('frag', 1, '#version 450\nlayout(location=0)in vec4 a[16];layout(location=16)in vec4 b;layout(location=0)out vec4 color;void main(){color=a[int(gl_FragCoord.x)&15]+b;}', set(range(17))),
            ('frag', 1, '#version 450\nlayout(location=0)in vec4 a[2];layout(location=4)in vec4 b[3];layout(location=0)out vec4 color;void main(){color=a[int(gl_FragCoord.x)&1]+b[int(gl_FragCoord.y)%3];}', {0, 1, 4, 5, 6}),
            ('vert', 0, '#version 450\nlayout(location=2)out vec4 a[4];void main(){for(int i=0;i<4;i++)a[i]=vec4(i);gl_Position=vec4(0,0,0,1);if(gl_VertexIndex==0)return;a[gl_VertexIndex&3].w=1;}', {2, 3, 4, 5}),
        ]
        with tempfile.TemporaryDirectory(prefix='android-interface-') as directory:
            d = Path(directory)
            cli = d/'interface'
            subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', str(ROOT/'probes/spv_interface.c'), '-o', str(cli)], check=True, capture_output=True)
            for index, (stage, number, source, locations) in enumerate(cases):
                src, raw, output = d/f'{index}.{stage}', d/f'{index}.spv', d/f'{index}.flat.spv'
                src.write_text(source)
                subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(src), '-o', str(raw)], check=True, capture_output=True)
                subprocess.run([str(cli), str(raw), str(output), str(number)], check=True, capture_output=True)
                valid = subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(output)], capture_output=True, text=True)
                self.assertEqual(valid.returncode, 0, valid.stderr)
                words = struct.unpack('<'+'I'*(output.stat().st_size//4), output.read_bytes())
                types, variables, decorations = {}, {}, {}
                i = 5
                while i < len(words):
                    n, op = words[i] >> 16, words[i] & 65535
                    if 19 <= op <= 39: types[words[i+1]] = words[i:i+n]
                    if op == 59: variables[words[i+2]] = (words[i+1], words[i+3])
                    if op == 71 and n == 4 and words[i+2] == 30: decorations[words[i+1]] = words[i+3]
                    i += n
                varying = {loc: types[types[variables[var][0]][3]][0] & 65535 for var, loc in decorations.items() if var in variables and variables[var][1] == (1 if number else 3)}
                self.assertEqual(varying, dict.fromkeys(locations, 23))
                again = d/'again.spv'
                subprocess.run([str(cli), str(output), str(again), str(number)], check=True, capture_output=True)
                self.assertEqual(again.read_bytes(), output.read_bytes())
                untouched = d/'geometry.spv'
                subprocess.run([str(cli), str(raw), str(untouched), '2'], check=True, capture_output=True)
                self.assertEqual(untouched.read_bytes(), raw.read_bytes())


if __name__ == '__main__':
    unittest.main()
