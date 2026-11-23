"""Prove complete shadow-handle candidate sets and rejection boundaries."""
import ctypes
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT/'nxnative/dm/android/tools'))
import shadow_pool  # noqa: E402


@unittest.skipUnless(all(shutil.which(x) for x in ('clang', 'glslangValidator', 'spirv-opt', 'spirv-val')),
                     'requires C and SPIR-V tools')
class ShadowPools(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='shadow-pool-')
        cls.folder = Path(cls.temporary.name)
        source = cls.folder/'eval.c'
        source.write_text('#include "'+str(ROOT/'nxnative/dm/android/gfx_vk_texture_expr_eval.inc')+'"\n'
                          '#include "'+str(ROOT/'nxnative/dm/android/gfx_vk_shadow_distinct.inc')+'"\n'+r'''
static int load(void *p,uint32_t kind,uint32_t reg,uint32_t extra,uint32_t offset,uint32_t *value){
    (void)reg;(void)extra;(void)offset;if(kind)return 0;*value=*(uint32_t*)p;return 1;}
int evaluate(const void *data,size_t bytes,uint32_t word,uint32_t result[2]){
    return tex_expr_eval(data,bytes,load,&word,result,result+1);}
int parameter_only(const void *tape,size_t bytes){return shadow_parameter_only(tape,bytes);}
long long distinct(const uint32_t *data,size_t words,uint32_t *out){size_t n=shadow_distinct(data,words,out);return n==SIZE_MAX?-1:(long long)n;}
''')
        library = cls.folder/'eval.dylib'
        subprocess.run(['clang', '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror',
                        str(source), '-o', str(library)], check=True)
        cls.library = ctypes.CDLL(str(library))
        cls.library.evaluate.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32,
                                        ctypes.POINTER(ctypes.c_uint32)]
        cls.library.evaluate.restype = ctypes.c_int
        cls.library.parameter_only.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
        cls.library.distinct.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint32)]
        cls.library.distinct.restype = ctypes.c_longlong

    def distinct(self, words):
        data, out = (ctypes.c_uint32*max(1, len(words)))(*words), (ctypes.c_uint32*4096)()
        n = self.library.distinct(data, len(words), out)
        return None if n < 0 else list(out[:n])

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def shader(self, index='h&1048575u', shadow=True, writable=False, wide=False, query_only=False):
        sampler = 'samplerShadow' if shadow else 'sampler'
        sampled = 'sampler2DShadow' if shadow else 'sampler2D'
        coordinate = 'vec3(.5)' if shadow else 'vec2(.5)'
        expression = f'textureLod({sampled}(fp_t2ds_cb0_40000000[{index}],fp_s_cb0_40000000[h>>20u]),{coordinate},0.0)'
        if query_only:
            expression = 'vec4(textureSize(fp_t2ds_cb0_40000000[h&1048575u],0),0,1)'
        source = self.folder/'input.frag'
        source.write_text('''#version 460
layout(binding=0,std430)'''+('' if writable else 'readonly ')+'''buffer fp_s0{uint words[];}sb;
layout(binding=1)uniform texture2D fp_t2ds_cb0_40000000[1048576];
layout(binding=2)uniform '''+sampler+''' fp_s_cb0_40000000[4096];
layout(location=0)out vec4 color;
void main(){uint h=sb.words[uint(gl_FragCoord.x)&1u];'''+('sb.words[0]=h;' if writable else '')+
                          'color=vec4('+expression+');}\n')
        if query_only:
            source.write_text(source.read_text().replace('#version 460', '#version 460\n#extension GL_EXT_samplerless_texture_functions : require'))
        if wide:
            source.write_text(source.read_text().replace('#version 460', '#version 460\n#extension GL_ARB_gpu_shader_int64 : require')
                              .replace('uint words[];', 'uint64_t words[];')
                              .replace('h=sb.words[uint(gl_FragCoord.x)&1u];', 'h=uint(sb.words[uint(gl_FragCoord.x)&1u]);'))
        binary = source.with_suffix('.spv')
        r = subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(source), '-o', str(binary)], capture_output=True)
        self.assertEqual(r.returncode, 0, r.stdout+r.stderr)
        return binary.read_bytes()

    def lower(self, binary):
        return shadow_pool.lower(binary, {0: {'kind': 'sbuf', 'reg': 0, 'rw': False}}, self.folder/'output')

    def records(self, metadata):
        magic, capacity, count, reserved = struct.unpack_from('<4I', metadata)
        self.assertEqual((magic, capacity, reserved), (shadow_pool.MAGIC, 256, 0))
        at, result = 16, []
        for _ in range(count):
            kind, reg, extra, size = struct.unpack_from('<4I', metadata, at)
            self.assertEqual((kind, reg, extra), (4, 0, 0))
            at += 16
            result.append(metadata[at:at+size])
            at += size
        self.assertEqual(at, len(metadata))
        return result

    def test_per_pixel_address_stays_on_gpu_and_candidates_are_exact(self):
        binary, recipes = self.lower(self.shader())
        target = self.folder/'checked.spv';target.write_bytes(binary)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
        self.assertIn(b'gl_FragCoord', binary)
        self.assertIn(b'dm_shadow_images', binary)
        tapes = self.records(recipes['dm_shadow_map'])
        self.assertEqual(len(tapes), 2)
        for word in (0, 0x00100011, 0x1a505a00, 0x80000000, 0xffffffff):
            candidates = []
            for tape in tapes:
                data = ctypes.create_string_buffer(tape);result = (ctypes.c_uint32*2)()
                self.assertEqual(self.library.evaluate(data, len(tape), word, result), 1)
                candidates.append(tuple(result))
            self.assertIn((word & 1048575, 0), candidates)
            self.assertIn((0, word >> 20), candidates)

    def test_real_tapes_evaluate_each_distinct_word_once(self):
        _, recipes = self.lower(self.shader())
        for tape in self.records(recipes['dm_shadow_map']):
            data = ctypes.create_string_buffer(tape)
            self.assertEqual(self.library.parameter_only(data, len(tape)), 1)
            other = bytearray(tape)
            for at in range(16, len(other), 24):   # the same tape reading another binding must evaluate every word
                if struct.unpack_from('<I', other, at)[0] == 1001: struct.pack_into('<I', other, at+4, 2)
            self.assertEqual(self.library.parameter_only(ctypes.create_string_buffer(bytes(other)), len(other)), 0)
            self.assertEqual(self.library.parameter_only(data, len(tape)-1), 0)

    def test_distinct_words_keep_first_seen_order_and_the_robust_zero(self):
        import random
        rng = random.Random(7)
        cases = [[], [0], [5, 5, 7, 5, 9, 7], [0, 3, 0, 3], [0xffffffff]*100]
        cases += [[rng.choice((0, 1, 2, 0x80000000, rng.getrandbits(32))) for _ in range(rng.randrange(1, 3000))] for _ in range(50)]
        for _ in range(3):   # repeated calls start from an empty set
            for words in cases:
                self.assertEqual(self.distinct(words), list(dict.fromkeys(words + [0])))

    def test_too_many_distinct_words_fall_back_to_every_word(self):
        self.assertEqual(len(self.distinct(list(range(1, 4096)))), 4096)   # 4095 words and the zero fit
        self.assertIsNone(self.distinct(list(range(1, 4097))))
        self.assertEqual(self.distinct([4, 4]), [4, 0])

    def test_colour_pool_is_not_silently_compacted_as_depth(self):
        with self.assertRaisesRegex(ValueError, 'depth-comparison'):
            self.lower(self.shader(shadow=False))

    def test_query_only_pool_does_not_establish_depth_type(self):
        with self.assertRaisesRegex(ValueError, 'proven depth-comparison use'):
            self.lower(self.shader(query_only=True))

    def test_invocation_arithmetic_after_handle_load_is_rejected(self):
        with self.assertRaises(ValueError):
            self.lower(self.shader('(h+uint(gl_FragCoord.y))&1048575u'))

    def test_two_different_storage_values_are_not_correlated(self):
        with self.assertRaisesRegex(ValueError, 'multiple storage values'):
            self.lower(self.shader('(h+sb.words[3])&1048575u'))

    def test_wide_source_words_are_not_treated_as_independent_uint32s(self):
        with self.assertRaisesRegex(ValueError, '32-bit scalar'):
            self.lower(self.shader(wide=True))

    def test_storage_writes_are_rejected_without_trusting_reflection(self):
        with self.assertRaisesRegex(ValueError, 'storage writes'):
            self.lower(self.shader(writable=True))

    def test_shader_binding_numbers_are_compacted(self):
        binary = self.shader()
        words = list(struct.unpack('<'+'I'*(len(binary)//4), binary))
        at = 5
        while at < len(words):
            n, op = words[at] >> 16, words[at] & 65535
            if op == 71 and words[at+2] == 33 and words[at+3] == 0:
                words[at+3] = 1052697
            at += n
        binary = struct.pack('<'+'I'*len(words), *words)
        result, _ = shadow_pool.lower(binary, {1052697: {'kind': 'sbuf', 'reg': 0, 'rw': False}}, self.folder/'high')
        m = shadow_pool.expr.spv.Module(result)
        self.assertLess(max(d[33][0] for d in m.decos.values() if 33 in d), 100)


if __name__ == '__main__':
    unittest.main()
