"""Prove handle extraction, rejection boundaries and the production evaluator."""
import ctypes
import importlib.util
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT/'nxnative/dm/android/tools'))
spec = importlib.util.spec_from_file_location('texture_expr', ROOT/'nxnative/dm/android/tools/texture_expr.py')
expr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(expr)


@unittest.skipUnless(all(shutil.which(x) for x in ('clang', 'glslangValidator', 'spirv-opt', 'spirv-val')),
                     'requires C and SPIR-V tools')
class TextureExpressions(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='texture-expr-')
        cls.directory = Path(cls.temporary.name)
        source = cls.directory/'eval.c'
        source.write_text('#include "'+str(ROOT/'nxnative/dm/android/gfx_vk_texture_expr_eval.inc')+'"\n'+r'''
typedef struct {const uint32_t *words;unsigned count,loads;} context;
static int read_word(void *p,uint32_t kind,uint32_t reg,uint32_t extra,uint32_t offset,uint32_t *value){
    context *c=p;(void)extra;c->loads++;if(reg || (kind!=1 && kind!=4) || (offset&3))return 0;
    unsigned index=(kind==4?32:0)+offset/4;if(index>=c->count)return 0;*value=c->words[index];return 1;}
int evaluate(const void *program,size_t bytes,const uint32_t *words,unsigned count,uint32_t result[3]){
    context c={words,count,0};int ok=tex_expr_eval(program,bytes,read_word,&c,result,result+1);result[2]=c.loads;return ok;}
''')
        library = cls.directory/'eval.dylib'
        subprocess.run(['clang', '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror',
                        str(source), '-o', str(library)], check=True)
        cls.library = ctypes.CDLL(str(library))
        cls.library.evaluate.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                                        ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint,
                                        ctypes.POINTER(ctypes.c_uint32)]
        cls.library.evaluate.restype = ctypes.c_int

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def evaluate(self, tape, words=()):
        data = ctypes.create_string_buffer(tape)
        memory = (ctypes.c_uint32*len(words))(*words)
        result = (ctypes.c_uint32*3)()
        ok = self.library.evaluate(data, len(tape), memory, len(words), result)
        return ok, tuple(result)

    def shader(self, body, writable=False, invocation=False):
        source = self.directory/'input.frag'
        source.write_text('''#version 450
layout(binding=0,std140)uniform fp_c3{uvec4 data;}cb;
layout(binding=1,std430)'''+('' if writable else 'readonly ')+'''buffer fp_s0{uint words[];}sb;
layout(binding=2)uniform texture2D fp_t2d_cb0_40000000[1048576];
layout(binding=3)uniform sampler fp_s_cb0_40000000[4096];
layout(location=0)out vec4 color;
'''+('layout(location=0)flat in uint index;\n' if invocation else '')+'''
void main(){'''+body+'''}''')
        binary = source.with_suffix('.spv')
        compiled = subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(source),
                                   '-o', str(binary)], capture_output=True, text=True)
        self.assertEqual(compiled.returncode, 0, compiled.stdout+compiled.stderr)
        return binary.read_bytes()

    def lower(self, binary):
        return expr.lower(binary, {0: {'kind': 'cbuf', 'reg': 0},
                                   1: {'kind': 'sbuf', 'reg': 0, 'rw': False}})

    def test_storage_handle_matches_production_interpreter(self):
        binary = self.shader('uint h=sb.words[cb.data.x];color=texture(sampler2D('
                             'fp_t2d_cb0_40000000[h&1048575u],fp_s_cb0_40000000[h>>20u]),vec2(.5));')
        lowered, programs = self.lower(binary)
        self.assertEqual(len(programs), 1)
        target = self.directory/'lowered.spv'
        target.write_bytes(lowered)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
        self.assertNotIn(b'_cb0_40000000', lowered)
        words = [0]*64
        words[0], words[34] = 2, 0x10205a00
        ok, result = self.evaluate(next(iter(programs.values())), words)
        self.assertEqual((ok, result[:2]), (1, (23040, 258)))

    def test_invocation_dependent_handle_is_rejected(self):
        binary = self.shader('uint h=sb.words[index];color=texture(sampler2D('
                             'fp_t2d_cb0_40000000[h&1048575u],fp_s_cb0_40000000[h>>20u]),vec2(.5));', invocation=True)
        with self.assertRaises(ValueError):
            self.lower(binary)

    def test_storage_writes_are_rejected_independently_of_reflection(self):
        binary = self.shader('sb.words[0]=cb.data.x;uint h=sb.words[1];color=texture(sampler2D('
                             'fp_t2d_cb0_40000000[h&1048575u],fp_s_cb0_40000000[h>>20u]),vec2(.5));', writable=True)
        with self.assertRaisesRegex(ValueError, 'storage writes'):
            self.lower(binary)

    def test_conditional_storage_load_is_speculative(self):
        binary = self.shader('color=vec4(1);if(cb.data.y!=0u){uint h=sb.words[cb.data.x];'
                             'color=texture(sampler2D(fp_t2d_cb0_40000000[h&1048575u],'
                             'fp_s_cb0_40000000[h>>20u]),vec2(.5));}')
        _, programs = self.lower(binary)
        tape = next(iter(programs.values()))
        words = [0]*64
        words[0], words[34] = 2, 0x10205a00
        ok, result = self.evaluate(tape, words)
        self.assertEqual((ok, result[:2]), (1, (23040, 258)))
        words[0] = 1000   # the branch would not run: the read falls outside the buffer and reads 0
        self.assertEqual(self.evaluate(tape, words)[:2], (1, (0, 0, 2)))
        unmarked = bytearray(tape)   # without the speculative mark, the same failed read still fails the recipe
        for row in range(struct.unpack_from('<I', tape, 4)[0]):
            if struct.unpack_from('<I', tape, 16+row*24)[0] == expr.LOAD: struct.pack_into('<I', unmarked, 16+row*24+20, 0)
        self.assertEqual(self.evaluate(bytes(unmarked), words)[0], 0)

    def test_float_index_converts_like_the_shader(self):
        binary = self.shader('uint h=uint(int(uintBitsToFloat(sb.words[cb.data.x])));color=texture(sampler2D('
                             'fp_t2d_cb0_40000000[h&1048575u],fp_s_cb0_40000000[h>>20u]),vec2(.5));')
        _, programs = self.lower(binary)
        tape = next(iter(programs.values()))
        words = [0]*64
        for bits, handle in ((struct.unpack('<I', struct.pack('<f', 23040.7))[0], 23040), (0x7fc00000, 0), (0x4f800000, 0x7fffffff)):
            words[0], words[34] = 2, bits   # 23040.7 truncates; NaN reads 0; 2^32 saturates
            ok, result = self.evaluate(tape, words)
            self.assertEqual((ok, result[:2]), (1, (handle & 1048575, handle >> 20)))

    def test_evaluator_select_does_not_read_unused_input(self):
        rows = [(1000, 0, 0, 0, 0, 0), (1000, 7, 0, 0, 0, 0),
                (1001, 4, 0, 0, 0, 0), (169, 0, 2, 1, 0, 0)]
        words = [expr.MAGIC, len(rows), 3, 1, *(x for row in rows for x in row)]
        tape = struct.pack('<'+'I'*len(words), *words)
        self.assertEqual(self.evaluate(tape), (1, (7, 7, 0)))

    def test_bad_length_and_forward_edge_are_rejected(self):
        words = [expr.MAGIC, 1, 0, 0, 128, 0, 0, 0, 0, 0]
        tape = struct.pack('<10I', *words)
        self.assertEqual(self.evaluate(tape)[0], 0)
        self.assertEqual(self.evaluate(tape[:-4])[0], 0)


if __name__ == '__main__':
    unittest.main()
