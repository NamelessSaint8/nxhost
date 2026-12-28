"""Validate numeric layer transport on a synthetic three-stage Vulkan program."""

import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


TOOLS = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'
sys.path.insert(0, str(TOOLS))
import layer_index_spv
import shader_vk


VERTEX = '''#version 460
layout(set = 0, binding = 1) uniform Layers { int first; } layers;
layout(location = 1) out vec4 slice;
layout(location = 2) out vec4 unrelated;
void main() {
    gl_Position = vec4(0, 0, 0, 1);
    slice.x = intBitsToFloat(gl_InstanceIndex - gl_BaseInstance + layers.first);
    unrelated.x = intBitsToFloat(layers.first);
}
'''
GEOMETRY = '''#version 450
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 1) in vec4 slice[];
layout(location = 1) flat out vec4 forwarded;
void main() {
    for (int i = 0; i < 3; ++i) {
        float layer = slice[i].x;
        gl_Position = gl_in[i].gl_Position;
        gl_Layer = floatBitsToInt(layer);
        forwarded.x = layer;
        EmitVertex();
    }
    EndPrimitive();
}
'''
FRAGMENT = '''#version 450
layout(location = 1) flat in vec4 slice;
layout(location = 0) out vec4 color;
void main() {
    color = vec4(float(floatBitsToUint(slice.x)) / 31.0);
}
'''
SPIRV_TOOLS = all(shutil.which(tool) for tool in ('glslangValidator', 'spirv-val'))


def compile_shader(directory, suffix, source):
    shader = Path(directory) / f'layer.{suffix}'
    shader.write_text(source)
    output = shader.with_suffix('.spv')
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.1', '-o', str(output), str(shader)],
                   check=True, capture_output=True)
    return output.read_bytes()


def member_builtins(binary):
    module = layer_index_spv.Module(binary)
    return [ins[4] for ins in module.ins if ins[0] & 65535 == layer_index_spv.OP_MEMBER_DECORATE and
            len(ins) == 5 and ins[3] == layer_index_spv.BUILTIN]


class LayerIndex(unittest.TestCase):
    def test_rules_are_keyed_by_shader_content(self):
        with tempfile.TemporaryDirectory() as temp:
            rules = Path(temp) / 'rules.tsv'
            self.assertEqual(layer_index_spv.read_rules(rules), {})
            rules.write_text('# shader key stage location component\n1234567890abcdef vs 1 0\n')
            self.assertEqual(layer_index_spv.read_rules(rules), {'1234567890abcdef': ('vs', 1, 0)})
            rules.write_text('1234567890abcdef vs 1 0\n1234567890abcdef ps 1 0\n')
            with self.assertRaisesRegex(ValueError, 'rules.tsv:2: expected unique shader key'):
                layer_index_spv.read_rules(rules)

    @unittest.skipUnless(SPIRV_TOOLS, 'SPIR-V tools are required')
    def test_rewrites_only_the_layer_bitcasts(self):
        vertex_with_draw_offset = VERTEX.replace(' + layers.first);', ' + layers.first + 1);')
        geometry_with_builtin_only = GEOMETRY.replace('layout(location = 1) flat out vec4 forwarded;\n', '')
        geometry_with_builtin_only = geometry_with_builtin_only.replace('        forwarded.x = layer;\n', '')
        sources = [('vs', 'vert', VERTEX, 111), ('vs', 'vert', vertex_with_draw_offset, 111),
                   ('gs', 'geom', GEOMETRY, 110), ('gs', 'geom', geometry_with_builtin_only, 110),
                   ('ps', 'frag', FRAGMENT, 109)]
        with tempfile.TemporaryDirectory() as temp:
            for stage, suffix, source, conversion in sources:
                with self.subTest(stage=stage):
                    original = compile_shader(temp, suffix, source)
                    lowered = layer_index_spv.lower(original, stage, 1, 0)
                    self.assertEqual(len(original), len(lowered))
                    diffs = [(a[0], b[0]) for a, b in zip(struct.iter_unpack('<I', original), struct.iter_unpack('<I', lowered)) if a != b]
                    self.assertEqual(diffs, [((4 << 16) | 124, (4 << 16) | conversion)])
                    subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=lowered, check=True)
                    with self.assertRaisesRegex(ValueError, 'layer varying 1.1'):
                        layer_index_spv.lower(original, stage, 1, 1)

    @unittest.skipUnless(SPIRV_TOOLS, 'SPIR-V tools are required')
    def test_trims_matching_blocks_and_preserves_live_members(self):
        vertex = VERTEX.replace('    slice.x', '    gl_PointSize = 1.0;\n    slice.x')
        with tempfile.TemporaryDirectory() as temp:
            for stage, suffix, source, blocks in (('vs', 'vert', vertex, 1), ('gs', 'geom', GEOMETRY, 2)):
                with self.subTest(stage=stage):
                    original = compile_shader(temp, suffix, source)
                    self.assertEqual(member_builtins(original), [0, 1, 3, 4] * blocks)
                    lowered = layer_index_spv.lower(original, stage, 1, 0)
                    trimmed = layer_index_spv.trim_per_vertex(lowered, stage)
                    self.assertEqual(member_builtins(trimmed), [0, 1] * blocks)
                    subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=trimmed, check=True)

            live_distance = vertex.replace('    slice.x', '    gl_ClipDistance[0] = 1.0;\n    slice.x')
            module = compile_shader(temp, 'vert', live_distance)
            with self.assertRaisesRegex(ValueError, 'distances are in use'):
                layer_index_spv.trim_per_vertex(module, 'vs')

    @unittest.skipUnless(SPIRV_TOOLS, 'SPIR-V tools are required')
    def test_every_geometry_shader_loses_its_unused_distances(self):
        # shader_vk.py trims geometry shaders no layer rule names (Stellar Blade's point-light shadow pass): written distances, ruled keys and other stages stay
        live = GEOMETRY.replace('        gl_Layer', '        gl_ClipDistance[0] = 1.0;\n        gl_Layer')
        with tempfile.TemporaryDirectory() as temp:
            plain, used, vertex = compile_shader(temp, 'geom', GEOMETRY), compile_shader(temp, 'geom', live), compile_shader(temp, 'vert', VERTEX)
            spvs = {'plain': plain, 'used': used, 'ruled': plain, 'vertex': vertex}
            stages = {'plain': 'gs', 'used': 'gs', 'ruled': 'gs', 'vertex': 'vs'}
            self.assertEqual(shader_vk.trim_geometry_distances(spvs, stages, {'ruled'}), 1)
            self.assertEqual(member_builtins(spvs['plain']), [0, 1] * 2)
            self.assertEqual((spvs['used'], spvs['ruled'], spvs['vertex']), (used, plain, vertex))
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'], input=spvs['plain'], check=True)
