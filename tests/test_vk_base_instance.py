"""Vertex driver constants that refer to the actual Vulkan draw."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'))
from shader_vk import vertex_base_instance  # noqa: E402


@unittest.skipUnless(all(shutil.which(tool) for tool in ('glslangValidator', 'spirv-val', 'spirv-dis')),
                     'requires SPIR-V tools')
class VertexBaseInstance(unittest.TestCase):
    def test_base_instance_load_with_and_without_an_existing_builtin(self):
        for use_builtin in (False, True):
            with self.subTest(use_builtin=use_builtin), tempfile.TemporaryDirectory() as directory:
                source = Path(directory) / 'test.vert'
                binary = source.with_suffix('.spv')
                value = ' + gl_BaseInstanceARB' if use_builtin else ''
                source.write_text('''#version 460
#extension GL_ARB_shader_draw_parameters : require
layout(binding=0,std140) uniform Driver { vec4 words[101]; } vp_c0;
void main(){
    int base = floatBitsToInt(vp_c0.words[100].y)''' + value + ''';
    gl_Position = vec4(float(base), vp_c0.words[100].x, 0, 1);
}
''')
                subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.1',
                                str(source), '-o', str(binary)], check=True, capture_output=True)
                original = binary.read_bytes()
                lowered = vertex_base_instance(original)
                self.assertNotEqual(lowered, original)
                self.assertEqual(vertex_base_instance(lowered), lowered)
                subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', '-'],
                               input=lowered, check=True, capture_output=True)
                assembly = subprocess.run(['spirv-dis', '-'], input=lowered,
                                          check=True, capture_output=True).stdout
                self.assertEqual(assembly.count(b'BuiltIn BaseInstance'), 1)
                self.assertEqual(assembly.count(b'OpLoad %float'), 1)
