"""Check path-proved integer layer conversions without changing float Phi uses."""

import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[3] / 'porttools/android'
sys.path[:0] = [str(TOOLS), str(TOOLS.parents[1] / 'devtools')]
from phi_layer_spv import lower, repair_bundle


@unittest.skipUnless(all(shutil.which(x) for x in ('spirv-as', 'spirv-val')), 'SPIR-V tools unavailable')
class PhiLayer(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)

    def assemble(self, text, name='test'):
        asm = self.directory / f'{name}.spvasm'
        binary = asm.with_suffix('.spv')
        asm.write_text(text)
        subprocess.run(['spirv-as', '--target-env', 'vulkan1.1', str(asm), '-o', str(binary)],
                       check=True, capture_output=True)
        data = binary.read_bytes()
        self.validate(data)
        return data

    def validate(self, binary):
        path = self.directory / 'validate.spv'
        path.write_bytes(binary)
        result = subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(path)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)

    def fragment(self, layer=2, unsigned=False, wrong_predicate=False, wrong_arm=False,
                 loop=False, integer_constant=True, name='test'):
        integer = '%uint' if unsigned else '%int'
        conversion = 'OpConvertUToF' if unsigned else 'OpConvertSToF'
        predicate = '%inverted' if wrong_predicate else '%condition'
        targets = '%finish %sampleBlock' if wrong_arm else '%sampleBlock %finish'
        constant = f'%layerConst = OpConstant {integer} {layer}' if integer_constant else ''
        start = '''OpBranch %loop
%loop = OpLabel
OpLoopMerge %exit %continue None
OpBranch %origin
%origin = OpLabel''' if loop else ''
        origin = '%origin' if loop else '%entry'
        end = '''OpBranch %continue
%continue = OpLabel
OpBranchConditional %condition %loop %exit
%exit = OpLabel''' if loop else ''
        return self.assemble(f'''
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %input %output
OpExecutionMode %main OriginUpperLeft
OpDecorate %input Location 0
OpDecorate %output Location 0
OpDecorate %tex DescriptorSet 0
OpDecorate %tex Binding 0
%void = OpTypeVoid
%bool = OpTypeBool
%float = OpTypeFloat 32
%int = OpTypeInt 32 1
%uint = OpTypeInt 32 0
%v3bool = OpTypeVector %bool 3
%v3float = OpTypeVector %float 3
%v4float = OpTypeVector %float 4
%image = OpTypeImage %float 2D 0 1 0 1 Unknown
%sampled = OpTypeSampledImage %image
%ptrSampled = OpTypePointer UniformConstant %sampled
%ptrInput = OpTypePointer Input %float
%ptrOutput = OpTypePointer Output %v4float
%fn = OpTypeFunction %void
%zero = OpConstant %float 0
%literal = OpConstant %float {f'0x1p-{150-layer}' if layer in (1, 2) else '0x1.8p-148'}
%zero3 = OpConstantComposite %v3float %zero %zero %zero
{constant}
%tex = OpVariable %ptrSampled UniformConstant
%input = OpVariable %ptrInput Input
%output = OpVariable %ptrOutput Output
%main = OpFunction %void None %fn
%entry = OpLabel
{start}
%x = OpLoad %float %input
%condition = OpFOrdGreaterThan %bool %x %zero
%inverted = OpLogicalNot %bool %condition
OpSelectionMerge %merge None
OpBranchConditional %condition %literalBlock %merge
%literalBlock = OpLabel
OpBranch %merge
%merge = OpLabel
%phi = OpPhi %float %x {origin} %literal %literalBlock
%arithmetic = OpFAdd %float %phi %zero
%defaultColor = OpCompositeConstruct %v4float %arithmetic %zero %zero %zero
OpStore %output %defaultColor
OpSelectionMerge %finish None
OpBranchConditional {predicate} {targets}
%sampleBlock = OpLabel
%sampler = OpLoad %sampled %tex
%word = OpBitcast {integer} %phi
%layer = {conversion} %float %word
%coord = OpCompositeConstruct %v3float %zero %zero %layer
%nan = OpIsNan %v3bool %coord
%safeCoord = OpSelect %v3float %nan %zero3 %coord
%color = OpImageSampleImplicitLod %v4float %sampler %safeCoord
OpStore %output %color
OpBranch %finish
%finish = OpLabel
{end}
OpReturn
OpFunctionEnd
''', name)

    def test_both_integer_types_and_literal_bits(self):
        for layer in (1, 2):
            for unsigned in (False, True):
                with self.subTest(layer=layer, unsigned=unsigned):
                    before = self.fragment(layer=layer, unsigned=unsigned)
                    after, sites = lower(before)
                    self.assertEqual([site['layer'] for site in sites], [layer])
                    self.assertEqual(len(after), len(before))
                    self.assertEqual(after[:20], before[:20])
                    words = struct.unpack(f'<{len(before) // 4}I', before)
                    changed = struct.unpack(f'<{len(after) // 4}I', after)
                    edits = [i for i, (a, b) in enumerate(zip(words, changed)) if a != b]
                    self.assertEqual(len(edits), 1)
                    offset = edits[0]
                    self.assertEqual(words[offset - 3] & 65535, 112 if unsigned else 111)
                    self.assertEqual(words[offset], sites[0]['bitcast'])
                    self.validate(after)
                    self.assertEqual(lower(after), (after, []))

    def test_declines_unproved_paths_and_other_literals(self):
        for kwargs in ({'wrong_arm': True}, {'wrong_predicate': True}, {'loop': True},
                       {'layer': 3}, {'integer_constant': False}):
            with self.subTest(kwargs=kwargs):
                binary = self.fragment(**kwargs)
                self.assertEqual(lower(binary), (binary, []))

    def test_bundle_preserves_index_reflection_and_unmatched_payload(self):
        changed = self.fragment(name='changed')
        unchanged = self.fragment(wrong_arm=True, name='unchanged')
        refl1, refl2 = b'reflection one', b'reflection two'
        for version, fmt in ((1, struct.Struct('<Q6I')), (2, struct.Struct('<QIQIQII'))):
            with self.subTest(version=version):
                first = 12 + fmt.size * 2
                second = first + len(changed) + len(refl1)
                source = self.directory / f'original{version}.dmsv'
                output = self.directory / f'corrected{version}.dmsv'
                source.write_bytes(struct.pack('<4sII', b'DMSV', version, 2) +
                                   fmt.pack(1, 1, first, len(changed), first + len(changed), len(refl1), 34) +
                                   fmt.pack(2, 1, second, len(unchanged), second + len(unchanged), len(refl2), 2) +
                                   changed + refl1 + unchanged + refl2)
                original = source.read_bytes()
                report = repair_bundle(source, output)
                self.assertEqual(report['changed_modules'], 1)
                self.assertEqual(report['changed_sites'], 1)
                self.assertEqual(report['modules'][0]['flags'], 34)
                self.assertEqual(source.read_bytes(), original)
                corrected = output.read_bytes()
                self.assertEqual(corrected[:first], original[:first])
                self.assertEqual(corrected[first + len(changed):], original[first + len(changed):])
                self.validate(corrected[first:first + len(changed)])


if __name__ == '__main__':
    unittest.main()
