"""Validate production device-argument SPIR-V rewrites without game inputs."""
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]


@unittest.skipUnless(all(shutil.which(x) for x in ('clang', 'spirv-as', 'spirv-val')),
                     'requires clang and SPIR-V tools')
class MeshIndirect(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='mesh-indirect-')
        cls.folder = Path(cls.temp.name)
        cls.tool = cls.folder / 'rewrite'
        subprocess.run(['clang', '-O1', '-Wall', '-Wextra', '-Werror',
                        str(ROOT / 'probes/spv_mesh_indirect.c'), '-o', str(cls.tool)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def source(self, name, body, offset=4):
        text = f'''
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %pc %output
OpExecutionMode %main LocalSize 1 1 1
OpDecorate %Draw Block
OpMemberDecorate %Draw 0 Offset 0
OpMemberDecorate %Draw 1 Offset {offset}
OpDecorate %Out Block
OpMemberDecorate %Out 0 Offset 0
OpDecorate %output DescriptorSet 0
OpDecorate %output Binding 0
%void = OpTypeVoid
%uint = OpTypeInt 32 0
%zero = OpConstant %uint 0
%one = OpConstant %uint 1
%Draw = OpTypeStruct %uint %uint
%Out = OpTypeStruct %uint
%pcptr = OpTypePointer PushConstant %Draw
%pcuint = OpTypePointer PushConstant %uint
%outptr = OpTypePointer StorageBuffer %Out
%outuint = OpTypePointer StorageBuffer %uint
%pc = OpVariable %pcptr PushConstant
%output = OpVariable %outptr StorageBuffer
%function = OpTypeFunction %void
%main = OpFunction %void None %function
%label = OpLabel
{body}
%destination = OpAccessChain %outuint %output %zero
OpStore %destination %sum
OpReturn
OpFunctionEnd
'''
        assembly = self.folder / (name + '.spvasm')
        binary = self.folder / (name + '.spv')
        assembly.write_text(text)
        subprocess.run(['spirv-as', '--target-env', 'vulkan1.2', str(assembly), '-o', str(binary)], check=True)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(binary)], check=True)
        return binary

    def transform(self, binary, accepted=True):
        output = binary.with_suffix('.indirect.spv')
        result = subprocess.run([str(self.tool), str(binary), str(output)], capture_output=True)
        self.assertEqual(result.returncode, 0 if accepted else 1, result.stderr)
        if accepted:
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(output)], check=True)
            return output.read_bytes()
        self.assertFalse(output.exists())

    def test_scalar_loads(self):
        binary = self.source('scalar', '''
%pfirst = OpAccessChain %pcuint %pc %zero
%pcount = OpInBoundsAccessChain %pcuint %pc %one
%first = OpLoad %uint %pfirst
%count = OpLoad %uint %pcount
%sum = OpIAdd %uint %first %count''')
        self.assertNotEqual(self.transform(binary), binary.read_bytes())

    def test_whole_block_load(self):
        binary = self.source('whole', '''
%block = OpLoad %Draw %pc
%first = OpCompositeExtract %uint %block 0
%count = OpCompositeExtract %uint %block 1
%sum = OpIAdd %uint %first %count''')
        self.assertNotEqual(self.transform(binary), binary.read_bytes())

    def test_unused_push_block_stays_identical(self):
        binary = self.source('unused', '%sum = OpIAdd %uint %one %one')
        self.assertEqual(self.transform(binary), binary.read_bytes())

    def test_unknown_layout_is_rejected(self):
        binary = self.source('layout', '''
%pointer = OpAccessChain %pcuint %pc %one
%sum = OpLoad %uint %pointer''', offset=8)
        self.transform(binary, accepted=False)

    def test_truncated_instruction_is_rejected(self):
        binary = self.source('truncated', '%sum = OpIAdd %uint %one %one')
        binary.write_bytes(binary.read_bytes() + struct.pack('<I', 5 << 16 | 61))
        self.transform(binary, accepted=False)


if __name__ == '__main__':
    unittest.main()
