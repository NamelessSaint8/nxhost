"""The Android runtime's alpha test variant (gfx_vk_spv_alpha.inc): valid SPIR-V, one test per return, nothing else changed."""
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
MAIN = '''
#include <stdio.h>
#include "%s"
int main(int c, char **v) {
    FILE *f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); uint32_t *w = malloc((size_t)n), k, *o; (void)c;
    if (fread(w, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f); o = spv_alpha_test(w, (uint32_t)n / 4, (uint32_t)atoi(v[3]), &k); free(w); if (!o) return 3;
    f = fopen(v[2], "wb"); fwrite(o, 4, k, f); fclose(f); free(o); return 0;
}
''' % (ROOT / 'nxnative/dm/android/gfx_vk_spv_alpha.inc')
COMPARE = {1: 184, 2: 184, 3: 180, 4: 188, 5: 186, 6: 183, 7: 190}


def ops(data):
    words = struct.unpack(f'<{len(data) // 4}I', data); i = 5; out = []
    while i < len(words): out.append(words[i:i + (words[i] >> 16)]); i += words[i] >> 16
    return out


@unittest.skipUnless(all(shutil.which(x) for x in ('clang', 'glslangValidator', 'spirv-val')), 'shader tools unavailable')
class AlphaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='android-alpha-'); cls.d = Path(cls.tmp.name)
        (cls.d / 'main.c').write_text(MAIN)
        subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', str(cls.d / 'main.c'), '-o', str(cls.d / 'cli')], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def variant(self, glsl, func=7, env='vulkan1.2'):   # (the module's instructions, the variant's or None)
        (self.d / 's.frag').write_text('#version 450\n' + glsl); raw, out = self.d / 's.spv', self.d / 'o.spv'
        subprocess.run(['glslangValidator', '-V', '--target-env', env, str(self.d / 's.frag'), '-o', str(raw)], check=True, capture_output=True)
        code = subprocess.run([str(self.d / 'cli'), str(raw), str(out), str(func)], capture_output=True, text=True)
        self.assertIn(code.returncode, (0, 3), code.stderr)
        if code.returncode: return ops(raw.read_bytes()), None
        valid = subprocess.run(['spirv-val', '--target-env', env, str(out)], text=True, capture_output=True); self.assertEqual(valid.returncode, 0, valid.stderr)
        return ops(raw.read_bytes()), ops(out.read_bytes())

    def test_every_function_and_return(self):
        glsl = 'layout(location=0)in vec4 v;layout(location=0)out vec4 c;layout(location=1)out vec4 d;float half_(float x){return x*.5;}\nvoid main(){c=v;d=v;if(v.x>.5){c.a=half_(v.y);return;}c.a=.25;}'
        for env in ('vulkan1.0', 'vulkan1.2'):   # SPIR-V 1.0 and 1.5: the entry point lists the push constants from 1.4 on
            for func, compare in COMPARE.items():
                raw, out = self.variant(glsl, func, env)
                returns = sum(o[0] & 65535 == 253 for o in raw); self.assertEqual(sum(o[0] & 65535 == 253 for o in out), returns)
                self.assertEqual(sum(o[0] & 65535 == 252 for o in out), returns)   # OpKill
                self.assertEqual(sum(o[0] & 65535 == compare for o in out) - sum(o[0] & 65535 == compare for o in raw), returns)
                offset = [o[4] for o in out if o[0] & 65535 == 72 and o[3] == 35]; self.assertEqual(offset, [8])

    def test_modules_that_cannot_test(self):
        self.assertIsNone(self.variant('layout(location=0)out uvec4 c;void main(){c=uvec4(1);}')[1])
        self.assertIsNone(self.variant('layout(location=0)out vec2 c;void main(){c=vec2(1);}')[1])
        self.assertIsNone(self.variant('layout(location=1)out vec4 c;void main(){c=vec4(1);}')[1])
        self.assertIsNone(self.variant('layout(push_constant)uniform P{float f;};layout(location=0)out vec4 c;void main(){c=vec4(f);}')[1])
        for func in (0, 8): self.assertIsNone(self.variant('layout(location=0)out vec4 c;void main(){c=vec4(1);}', func)[1])

    def test_second_blend_source_is_not_tested(self):
        raw, out = self.variant('layout(location=0,index=1)out vec4 b;layout(location=0,index=0)out vec4 a;void main(){a=vec4(1);b=vec4(0);}')
        index = {o[1]: o[3] for o in raw if o[0] & 65535 == 71 and o[2] == 32}
        last = [o for o in out if o[0] & 65535 == 61 and o[3] in index][-1]; self.assertEqual(index[last[3]], 0)


if __name__ == '__main__':
    unittest.main()
