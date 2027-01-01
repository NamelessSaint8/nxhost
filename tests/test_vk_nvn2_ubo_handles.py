"""Check that NVN2 pool handles keep their source and descriptor types."""

import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


TOOLS = Path(__file__).resolve().parents[1] / 'porttools/android'
sys.path.insert(0, str(TOOLS))
import nvn2_ubo_handles
import shader_vk


SOURCE = '''#version 450
layout(local_size_x=8) in;
layout(set=0,binding=0) uniform Driver {uvec4 words[64];} c0;
layout(set=0,binding=1,std430) readonly buffer Table {uint handles[];} table;
layout(set=0,binding=2) uniform texture2D cp_t_cb0_40000000[64];
layout(set=0,binding=3) uniform sampler cp_s_cb0_40000000[4096];
layout(set=0,binding=4,rgba8) writeonly uniform image2D cp_i_cb0_40000000_[32];
void main() {
    uint base = c0.words[46].x;
    uint aligned = base & 0xffffff00u;
    uint inputHandle = table.handles[(base + 48u - aligned) >> 2u];
    uint outputHandle = table.handles[(base + 32u - aligned) >> 2u];
    vec4 color = textureLod(sampler2D(cp_t_cb0_40000000[min(inputHandle & 0xfffffu, 1048575u)],
                                      cp_s_cb0_40000000[min(inputHandle >> 20u, 4095u)]), vec2(0.25), 0.0);
    imageStore(cp_i_cb0_40000000_[min(outputHandle & 0xfffffu, 31u)], ivec2(gl_GlobalInvocationID.xy), color);
}
'''
RESOURCES = {0: {'kind': 'drvcb', 'bank': 0}, 1: {'kind': 'ubo_ptr', 'reg': 13}}


@unittest.skipUnless(all(shutil.which(tool) for tool in ('glslangValidator', 'spirv-opt', 'spirv-val')),
                     'SPIR-V compiler and tools are required')
class Nvn2UboHandles(unittest.TestCase):
    def compile(self, text):
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / 'layout.comp'
            source.write_text(text)
            binary = source.with_suffix('.spv')
            subprocess.run(['glslangValidator', '-V', '-o', str(binary), str(source)], check=True, capture_output=True)
            return binary.read_bytes()

    def test_combined_sample_and_storage_image(self):
        result = nvn2_ubo_handles.lower(self.compile(SOURCE), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        module = nvn2_ubo_handles.spv.Module(result)
        names = {module.names.get(var) for var in module.vars}
        self.assertIn('cp_t_cb16_C', names)
        self.assertIn('cp_i_cb16_8', names)
        self.assertFalse(any(name and '_cb0_40000000' in name for name in names))
        self.assertTrue(any(ins[0] & 0xffff == 99 for ins in module.ins))

    def test_refuses_nonconstant_or_different_buffer_offset(self):
        for text in (SOURCE.replace('32u - aligned', 'gl_LocalInvocationID.x - aligned'),
                     SOURCE.replace('words[46]', 'words[45]')):
            with self.assertRaises(ValueError):
                nvn2_ubo_handles.lower(self.compile(text), RESOURCES)

    def test_prunes_phi_input_when_the_sample_guard_excludes_it(self):
        text = SOURCE.replace('    vec4 color = textureLod', '''
    bool sampleEnabled = gl_LocalInvocationID.x != 0u;
    uint selected = inputHandle;
    if (!sampleEnabled) {
        selected = inputHandle >> 20u;
    }
    vec4 color = vec4(0.0);
    if (sampleEnabled) {
        color = textureLod''')
        text = text.replace('min(inputHandle', 'min(selected')
        text = text.replace('    imageStore', '    }\n    imageStore')

        result = nvn2_ubo_handles.lower(self.compile(text), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        self.assertIn('cp_t_cb16_C', nvn2_ubo_handles.spv.Module(result).names.values())

        # A different predicate allows both incoming values to reach the sample.
        text = text.replace('if (sampleEnabled)', 'if (gl_LocalInvocationID.x != 1u)')
        with self.assertRaisesRegex(ValueError, 'handle is not loaded through one storage buffer word'):
            nvn2_ubo_handles.lower(self.compile(text), RESOURCES)

    def test_guard_set_before_a_loop_holds_after_it(self):   # the ray march of e6b7066ec6c2a2e1, Stellar Blade's haze volume
        text = SOURCE.replace('    vec4 color = textureLod', '''
    bool sampleEnabled = gl_LocalInvocationID.x != 0u;
    uint selected = 0u;
    if (sampleEnabled) selected = inputHandle;
    vec4 color = vec4(0.0);
    for (uint i = 0u; i < gl_WorkGroupID.x; i++) {
        bool odd = (i & 1u) != 0u;
        if (GUARD) color += textureLod''').replace('min(inputHandle', 'min(selected').replace('    imageStore', '    }\n    imageStore')
        result = nvn2_ubo_handles.lower(self.compile(text.replace('GUARD', 'sampleEnabled')), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        self.assertIn('cp_t_cb16_C', nvn2_ubo_handles.spv.Module(result).names.values())

        # The same test inside the loop: the value chosen in one round is sampled in a later one, where the test came out the other way.
        text = text.replace('    for (', '    uint held = inputHandle;\n    for (').replace('if (GUARD)', 'uint now = held;\n        if (odd) held = inputHandle; else held = 0u;\n        if (odd)')
        with self.assertRaisesRegex(ValueError, 'handle is not loaded through one storage buffer word'):
            nvn2_ubo_handles.lower(self.compile(text.replace('min(selected', 'min(now')), RESOURCES)

    def guarded(self, choose, sample, before=''):
        """Lower SOURCE with its texture handle chosen under one condition and sampled under another."""
        text = SOURCE.replace('    vec4 color = textureLod', f'''
    uint x = gl_LocalInvocationID.x;
    bool p = x != 0u, q = gl_WorkGroupID.y != 3u;
    {before}
    uint selected = 0u;
    if ({choose}) selected = inputHandle;
    vec4 color = vec4(0.0);
    {sample} {{
        color = textureLod''').replace('min(inputHandle', 'min(selected').replace('    imageStore', '    }\n    imageStore')
        result = nvn2_ubo_handles.lower(self.compile(text), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        return nvn2_ubo_handles.spv.Module(result).names.values()

    def test_what_a_condition_says_about_its_parts(self):
        packed = 'uint bits = (p ? 1u : 0u) | (q ? 2u : 0u);'   # how the game's compiler keeps several predicates in one register
        for name, choose, proved, unproved, before in (
                ('and', 'p', 'if (p && q)', 'if (p || q)', ''),
                ('or', '!p', 'if (p || q) {} else', 'if (p && q) {} else', ''),
                ('same comparison written twice', 'x != 0u', 'if (x != 0u)', 'if (x != 1u)', ''),
                ('one packed bit', 'q', 'if ((bits & 2u) != 0u)', 'if ((bits & 1u) != 0u)', packed),
                ('no packed bit', '!p', 'if ((bits & 3u) != 0u) {} else', 'if ((bits & 2u) != 0u) {} else', packed),
                ('either packed bit', 'p', 'if ((bits & 1u) != 0u)', 'if ((bits & 3u) != 0u)', packed)):
            with self.subTest(name):
                self.assertIn('cp_t_cb16_C', self.guarded(choose, proved, before))
                with self.assertRaisesRegex(ValueError, 'handle is not loaded through one storage buffer word'):
                    self.guarded(choose, unproved, before)

    def test_guard_computed_again_in_every_round_of_a_loop(self):
        text = SOURCE.replace('    vec4 color = textureLod', '''
    vec4 color = vec4(0.0);
    for (uint i = 0u; i < gl_WorkGroupID.x; i++) {
        bool odd = (i & 1u) != 0u;
        uint selected = 0u;
        if (odd) selected = inputHandle;
        if (odd) color += textureLod''').replace('min(inputHandle', 'min(selected').replace('    imageStore', '    }\n    imageStore')
        result = nvn2_ubo_handles.lower(self.compile(text), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        self.assertIn('cp_t_cb16_C', nvn2_ubo_handles.spv.Module(result).names.values())

    def test_address_register_reused_where_the_handle_is_not_read(self):
        text = SOURCE.replace('    uint inputHandle = table.handles[(base + 48u - aligned) >> 2u];', '''
    bool sampleEnabled = gl_LocalInvocationID.x != 0u;
    uint address = base + 48u;
    if (!sampleEnabled) address = gl_LocalInvocationID.y;
    uint inputHandle = table.handles[(address - aligned) >> 2u];''').replace('    vec4 color = textureLod', '''
    vec4 color = vec4(0.0);
    if (GUARD) color = textureLod''')
        result = nvn2_ubo_handles.lower(self.compile(text.replace('GUARD', 'sampleEnabled')), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        self.assertIn('cp_t_cb16_C', nvn2_ubo_handles.spv.Module(result).names.values())
        with self.assertRaisesRegex(ValueError, 'nonconstant displacement'):
            nvn2_ubo_handles.lower(self.compile(text.replace('GUARD', 'gl_LocalInvocationID.x != 1u')), RESOURCES)

        # An address that moves on every round names no single word, and the search for one must end.
        text = SOURCE.replace('    vec4 color = textureLod', '''
    vec4 color = vec4(0.0);
    uint address = base + 48u;
    for (uint i = 0u; i < gl_WorkGroupID.x; i++, address += 4u) {
        inputHandle = table.handles[(address - aligned) >> 2u];
        color += textureLod''').replace('    imageStore', '    }\n    imageStore')
        with self.assertRaisesRegex(ValueError, 'nonconstant displacement'):
            nvn2_ubo_handles.lower(self.compile(text), RESOURCES)

    def test_shader_literal_in_ubo_address(self):
        text = SOURCE.replace('void main() {', 'layout(set=0,binding=5) uniform C1 {uvec4 words[8];} c1;\nvoid main() {')
        text = text.replace('base + 32u - aligned', 'base + c1.words[0].x - 32u - aligned')
        resources = RESOURCES | {5: {'kind': 'c1'}}
        result = nvn2_ubo_handles.lower(self.compile(text), resources, b'\x40\0\0\0')
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        self.assertIn('cp_i_cb16_8', nvn2_ubo_handles.spv.Module(result).names.values())

    def test_separate_sampler_word(self):
        text = SOURCE.replace('    uint outputHandle', '    inputHandle |= table.handles[(base + 96u - aligned) >> 2u];\n    uint outputHandle')
        result = nvn2_ubo_handles.lower(self.compile(text), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        binding = next(b for b in shader_vk.spirv_bindings(result)[0] if b['name'].startswith('cp_t'))
        entry = shader_vk.classify('cs', binding, {})
        self.assertEqual((entry['kind'], entry['reg'], entry['off'], entry['samp_ubo']), ('tex_ubo', 13, 48, [13, 96]))

        # The sampler's word below the texture's: the order no longer tells which is which.
        with self.assertRaisesRegex(ValueError, 'cannot tell the texture word'):
            nvn2_ubo_handles.lower(self.compile(text.replace('base + 96u', 'base + 16u')), RESOURCES)

    def test_separate_words_loaded_under_the_guard_of_the_sample(self):   # 0454a35eebaef334: each half of the OR is its own phi
        text = SOURCE.replace('    vec4 color = textureLod', '''
    bool sampleEnabled = gl_LocalInvocationID.x != 0u;
    uint textureWord = 0u, samplerWord = 0u;
    if (sampleEnabled) {
        textureWord = inputHandle;
        samplerWord = table.handles[(base + 96u - aligned) >> 2u];
    }
    vec4 color = vec4(0.0);
    if (GUARD) {
        uint selected = textureWord | samplerWord;
        color = textureLod''').replace('min(inputHandle', 'min(selected').replace('    imageStore', '    }\n    imageStore')
        result = nvn2_ubo_handles.lower(self.compile(text.replace('GUARD', 'sampleEnabled')), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        binding = next(b for b in shader_vk.spirv_bindings(result)[0] if b['name'].startswith('cp_t'))
        self.assertEqual(shader_vk.classify('cs', binding, {})['samp_ubo'], [13, 96])
        with self.assertRaisesRegex(ValueError, 'handle is not loaded through one storage buffer word'):
            nvn2_ubo_handles.lower(self.compile(text.replace('GUARD', 'gl_LocalInvocationID.x != 1u')), RESOURCES)

    def test_image_atomic_read_and_size(self):
        text = SOURCE.replace('rgba8) writeonly uniform image2D', 'r32ui) uniform uimageBuffer')
        text = text[:text.index('    imageStore')] + '''    int at = int(min(outputHandle & 0xfffffu, 31u));
    if (gl_LocalInvocationID.x < uint(imageSize(cp_i_cb0_40000000_[at])))
        imageStore(cp_i_cb0_40000000_[at], int(color.x), imageLoad(cp_i_cb0_40000000_[at], 1) + imageAtomicAdd(cp_i_cb0_40000000_[at], 0, 1u).xxxx);
}
'''
        result = nvn2_ubo_handles.lower(self.compile(text), RESOURCES)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=result, check=True)
        module = nvn2_ubo_handles.spv.Module(result)
        self.assertEqual([module.names.get(var) for var in module.vars if module.names.get(var, '').startswith('cp_i')], ['cp_i_cb16_8'])
        self.assertTrue({60, 98, 99, 104} <= {ins[0] & 0xffff for ins in module.ins})


def inst(hi, lo): return struct.pack('<QQ', lo, hi)


@unittest.skipUnless(os.environ.get('DMSH_TEST_XLATE') and shutil.which('spirv-opt'), 'set DMSH_TEST_XLATE to the offline translator')
class TranslatedHandles(unittest.TestCase):
    """Handles as Stellar Blade's depth of field loads them (ab090e16cc85f443, its encodings): the translator must keep the read for the lowering to resolve.
    Each instruction waits for the scoreboards of the results it uses (S2R 0, LDG 2, TEX 5), as the translator models them."""
    TABLE = inst(0x000fe40000000a00, 0x0000380000047ab9)       # ULDC.64 UR4, c[0][0xe0]: uniform buffer 13, the handle table (+0x000)
    TEXTURE = inst(0x000ea8000c1ea900, 0x00005004ff097981)     # LDG.U32 R9, [UR4 + 0x50] (+0x020, its result in R9)
    SAMPLER = inst(0x000ea8000c1ea900, 0x00006004ff087981)     # LDG.U32 R8, [UR4 + 0x60] (+0x010)
    COMBINE = inst(0x084fe400078efcff, 0x0000000809097212)     # LOP3.OR R9, R9, R8 (+0x210)
    ENABLE = inst(0x001fe20003f06070, 0x000000200200780c)      # ISETP.GE P0, R2, 0x20
    REUSE = inst(0x004fe40000011609, 0x00000014ff098819)       # @!P0 SHF.R.U32.HI R9, RZ, 0x14, R9: the register without the read
    COORDS = inst(0x000fc60000000f00, 0x3e80000000067802) + inst(0x000fc60000000f00, 0x3e80000000077802)   # MOV R6 / R7, 0.25
    IMAGE = inst(0x000ea2000c1ea900, 0x00002004ff0a7981)       # LDG.U32 R10, [UR4 + 0x20] (+0x260)
    STORE = inst(0x0241e60000100f0a, 0x600000000400799c)       # SUST [R0:R1], R4:R7, R10 (+0x410): keeps the read's result
    EXIT = inst(0x000fea0003800000, 0x000000000000794d)
    THREAD = inst(0x000e280000002100, 0x0000000000027919)      # S2R R2, SR_TID.X

    OUTPUT = ('img_ubo', 13, 0x20, None)
    # The light grid's register-handle forms (3412199306d4e801, fc02e018708b33e9), and the reduction of 6a856cd49206ea2b, on this test's registers
    ATOMIC = 0x004ea200001ee00a, 0x2000000206047394            # SUATOM.ADD.U32 R4, [R6], R2, R10: a buffer image (3412199306d4e801 +0x11b0)
    REDUCE = 0x0041f4000090e00a, 0x20000002060073a0            # SURED.MIN.U32 [R6], R2, R10 (+0x1060)
    FETCH = inst(0x014f4200009e0fff, 0x1800000906047367)       # TLD.LZ R4:R7, R6, R9: a texel buffer (fc02e018708b33e9 +0x350)
    GATHER = inst(0x004f4200001e0fff, 0x3800000906047364)      # TLD4.R R4:R7, R6:R7, R9 (f3d5a6e7274157f7 +0x360)
    FETCH_UNIFORM_BUFFER = inst(0x000f4200009e0fff, 0x140008ff06047b66)   # TLD.LZ R4:R7, R6, c[0x10][0x20]: a mesh's normals (89ce968b0ab53685 +0x0f0)
    UNIFORM = inst(0x004e2400000e0000, 0x000000000a0a73c2)     # R2U UR10, R10 (0b951b24d840eed2 +0x040)
    STORE_UNIFORM = 0x0011e20008100f00, 0x60000a0400007f9b     # SUST [R0:R1], R4:R7, UR10 (0b951b24d840eed2 +0x2d0, its 3D image a 2D one)
    # Stellar Blade's ambient light pass (43d7a3165c445039 +0x8b0, +0x8f0) on this test's registers: the handle's words in the game's uniform buffer, under P0
    WORD = 0x000fe20000000f00, 0x04000c0000090a02              # @P0 MOV R9, c[0x10][0x30]
    PAIR = inst(0x000fc600078efcff, 0x0400400009090a12)        # @P0 LOP3.OR R9, R9, c[0x10][0x100]
    AGAIN = inst(0x001fe20003f26070, 0x000000300200780c)       # ISETP.GE P1, R2, 0x30: the read's own predicate, true only where P0 is
    LOAD = inst(0x000e640000000800, 0x0100000002097b82)        # LDC R9, c[4][R2] (ea2fd2ac012caad7 +0x1b60): another value in the register

    SIZE = inst(0x001f420008000703, 0x00000a0003047f6f)        # TXQ R4:R5:R3, R3, UR10: width, height and depth (0b951b24d840eed2 +0x060)

    @staticmethod
    def tex(predicate):   # TEX.LZ R4, R6:R7, R9 (+0x240, its result in R4)
        return inst(0x000f4800009e01ff, 0x3800000906040361 | predicate << 12)

    def cook(self, *code, **options):
        with tempfile.TemporaryDirectory() as work:
            work = Path(work); (work / 'k.bin').write_bytes(b''.join(code))
            job = dict(key='k', stage='cs', arch='sm86', code=str(work / 'k.bin'), tex={}, img={}, attr={}, fout={}, local=[64, 1, 1], shared=0x400, debug=False,
                       reduced=True, sb_align=256, nvn2_cs=[14, 0, 0, 0xf0, 0], uniform_image_handles=True, ubo_handles=True) | options
            (work / 'jobs.json').write_text(json.dumps([job]))
            xlate = os.environ['DMSH_TEST_XLATE']
            subprocess.run([*(['dotnet'] if xlate.endswith('.dll') else []), xlate, str(work / 'jobs.json'), str(work)], check=True, capture_output=True)
            spv, res = shader_vk.formatless_image_capabilities((work / 'k.spv').read_bytes())[0], json.loads((work / 'k.res.json').read_text())
        self.assertFalse([n for n in res.get('notes', ()) if 'Failed to find handle' in n])
        kinds = lambda module: {b['binding']: shader_vk.classify('cs', b, res) for b in shader_vk.spirv_bindings(module)[0]}
        result = nvn2_ubo_handles.lower(spv, kinds(spv))
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', '-'], input=result, check=True)
        self.ops = {ins[0] & 0xffff for ins in nvn2_ubo_handles.spv.Module(result).ins}
        return [(e['kind'], e['reg'], e['off'], e.get('samp_ubo')) for e in kinds(result).values() if e['kind'] in ('tex_ubo', 'img_ubo', 'tbuf_ubo')]

    def test_texture_word_with_a_separate_sampler(self):
        self.assertEqual(self.cook(self.TABLE, self.TEXTURE, self.SAMPLER, self.COMBINE, self.COORDS, self.tex(7), self.IMAGE, self.STORE, self.EXIT), [('tex_ubo', 13, 0x50, [13, 0x60]), self.OUTPUT])

    def test_register_reused_where_the_read_does_not_run(self):
        self.assertEqual(self.cook(self.THREAD, self.TABLE, self.TEXTURE, self.ENABLE, self.REUSE, self.COORDS, self.tex(0), self.IMAGE, self.STORE, self.EXIT), [('tex_ubo', 13, 0x50, None), self.OUTPUT])

    def test_words_of_the_games_uniform_buffer_joined_under_another_predicate(self):   # a graphics shader's setting; removed, the read is 0
        hi, lo = self.WORD; always = 7 << 12
        for name, before in (('a number', inst(0x000fe20000000f00, 0x3e80000000097802)), ('the texture word', inst(hi, lo | always)),
                             ('the sampler word', inst(hi, (lo | always) & ~(0xffff << 40) | 0x4000 << 40)), ('a loaded number', self.LOAD)):
            with self.subTest(register=name):
                wait = inst(0x002fe40000000f00, 0x0000000900087202) if name == 'a loaded number' else b''   # MOV R8, R9 waits for the load
                self.assertEqual(self.cook(self.THREAD, self.ENABLE, self.AGAIN, before, wait, inst(hi, lo), self.PAIR, self.COORDS, self.tex(1), self.TABLE, self.IMAGE, self.STORE, self.EXIT,
                                           ubo_texel_buffers=True), [('tex_ubo', 13, 0x30, [13, 0x100]), self.OUTPUT])

    def test_register_handle_atomic(self):   # 60 OpImageTexelPointer, 234 OpAtomicIAdd, 237 OpAtomicUMin
        for (hi, lo), atomic in ((self.ATOMIC, 234), (self.REDUCE, 237)):
            with self.subTest(opcode=hex(lo & 0xfff)):
                self.assertEqual(self.cook(self.THREAD, self.TABLE, self.IMAGE, self.COORDS, inst(hi, lo), self.EXIT), [self.OUTPUT])
                self.assertTrue({60, atomic} <= self.ops)

    def test_uniform_register_handle_store(self):   # 99 OpImageWrite
        hi, lo = self.STORE_UNIFORM
        for dim in (3, 5):   # 2D, 3D
            with self.subTest(dim=dim):
                self.assertEqual(self.cook(self.TABLE, self.IMAGE, self.UNIFORM, inst(hi, lo & (1 << 61) - 1 | dim << 61), self.EXIT), [self.OUTPUT])
                self.assertIn(99, self.ops)
        with self.assertRaises(subprocess.CalledProcessError):   # another mode is refused, not guessed
            self.cook(self.TABLE, self.IMAGE, self.UNIFORM, inst(hi ^ 1 << 20, lo), self.EXIT)

    def test_depth_of_a_volume_through_a_uniform_register(self):   # OpTypeImage 25: Dim 3D is 2; a 2D query's depth is the constant 0
        hi, lo = self.STORE_UNIFORM
        stored = inst(hi | 1 << 57, lo & ((1 << 61) - 1) & ~(0xff << 32) | 5 << 61 | 3 << 32)   # the depth, R3, is what it stores first (it waits for the query)
        self.assertEqual(self.cook(self.TABLE, self.IMAGE, self.UNIFORM, self.SIZE, stored, self.EXIT), [('tex_ubo', 13, 0x20, None), self.OUTPUT])
        self.assertIn(103, self.ops)   # OpImageQuerySizeLod

    def test_atomic_whose_handle_register_is_reused_where_it_does_not_run(self):   # P0 guards it, as the append counters of 1291a0213d09ea52
        hi, lo = self.ATOMIC
        reuse = inst(0x004fe4000001160a, 0x00000014ff0a8819)   # @!P0 SHF.R.U32.HI R10, RZ, 0x14, R10
        self.assertEqual(self.cook(self.THREAD, self.TABLE, self.IMAGE, self.ENABLE, reuse, self.COORDS, inst(hi, lo & ~0xf000), self.EXIT), [self.OUTPUT])

    def test_register_handle_fetch_and_gather(self):   # 95 OpImageFetch, 96 OpImageGather
        for read, kind, op in ((self.FETCH, 'tbuf_ubo', 95), (self.GATHER, 'tex_ubo', 96)):
            with self.subTest(kind=kind):
                self.assertEqual(self.cook(self.TABLE, self.TEXTURE, self.COORDS, read, self.IMAGE, self.STORE, self.EXIT), [(kind, 13, 0x50, None), self.OUTPUT])
                self.assertIn(op, self.ops)

    def test_gather_bias(self):   # 103 OpImageQuerySizeLod, for the 1/512 texel that Adreno needs; without the job's switch (the Apple chain) nothing is added
        for options, biased in (({}, False), (dict(gather_bias=8), True)):
            with self.subTest(options=options):
                self.assertEqual(self.cook(self.TABLE, self.TEXTURE, self.COORDS, self.GATHER, self.IMAGE, self.STORE, self.EXIT, **options), [('tex_ubo', 13, 0x50, None), self.OUTPUT])
                self.assertEqual((96 in self.ops, 103 in self.ops), (True, biased))

    def test_texel_buffer_named_by_the_games_uniform_buffer(self):   # a graphics shader's setting (shader_vk.py): without it Unreal's vertex fetch read a 1D texture, so zero
        for setting, kind in ((True, 'tbuf_ubo'), (False, 'tex_ubo')):
            with self.subTest(setting=setting):
                self.assertEqual(self.cook(self.TABLE, self.COORDS, self.FETCH_UNIFORM_BUFFER, self.IMAGE, self.STORE, self.EXIT, ubo_texel_buffers=setting), [(kind, 13, 0x20, None), self.OUTPUT])
