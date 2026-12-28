"""Half-precision pairs: F2FP packs two floats (PACK_AB) or one float and a half of a third source (MERGE_C, .H1 taking its high half); HADD2 takes a
packed immediate as its second source in form 2, whose sign bits are the constant's own."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'probes'))
import make_f2ip_proof as proof

STORE = proof.inst(0x000fe80000000800, 1 << 32 | 255 << 24 | 0x7388) + proof.inst(0x000fea0003800000, 0x794d)


@unittest.skipUnless(os.environ.get('DMSH_TEST_XLATE') and shutil.which('spirv-dis'), 'set DMSH_TEST_XLATE, with spirv-dis on PATH')
class Half(unittest.TestCase):
    def translate(self, codes):   # {name: the instruction that leaves its result in R1} → {name: SPIR-V text}
        with tempfile.TemporaryDirectory(prefix='half-') as directory:
            out = Path(directory); jobs = []; texts = {}
            for key, code in codes.items():
                (out / (key + '.bin')).write_bytes(proof.sreg(2, 33) + proof.sreg(3, 34) + code + STORE)
                jobs.append(dict(key=key, stage='cs', arch='sm86', code=str(out / (key + '.bin')), local=[32, 1, 1], shared=512, tex={}, img={}, attr={}, fout={},
                                 reduced=True, nvn2_cs=[0, 0, 0, 0x40, 0]))
            (out / 'jobs.json').write_text(json.dumps(jobs))
            xlate = os.environ['DMSH_TEST_XLATE']
            result = subprocess.run([*(['dotnet'] if xlate.endswith('.dll') else []), xlate, str(out / 'jobs.json'), str(out)], capture_output=True, text=True)
            for key in codes:
                self.assertTrue((out / (key + '.spv')).is_file(), key + result.stdout + result.stderr)
                texts[key] = subprocess.run(['spirv-dis', str(out / (key + '.spv'))], capture_output=True, text=True, check=True).stdout
            return texts

    def test_f2fp_forms(self):
        forms = dict(pack_ab=(0, 'OpExtInst'), merge_c=(1 << 14, 'OpShiftLeftLogical'), merge_c_h1=(1 << 14 | 1 << 8, 'OpBitwiseAnd'))
        texts = self.translate({k: proof.inst(0x000fe20000000000 | flags | 3, 2 << 32 | 2 << 24 | 1 << 16 | 7 << 12 | 0x23e) for k, (flags, _) in forms.items()})
        for key, (_, op) in forms.items():
            with self.subTest(key=key):
                self.assertIn('PackHalf2x16', texts[key])
                self.assertIn(op, texts[key])

    def test_hadd2_immediate_is_the_second_source(self):   # MOUSE: P.I. For Hire's text: HADD2 R10, -R10, 1.0 (000fe20000000900 3c003c000a0a7430)
        imm = {'float_1': 0x3c003c00, 'float_n1': 0xbc00bc00}
        texts = self.translate({k: proof.inst(0x000fe20000000800, v << 32 | 2 << 24 | 1 << 16 | 7 << 12 | 0x430) for k, v in imm.items()})
        for key in imm:
            with self.subTest(key=key):
                self.assertRegex(texts[key], rf'OpFAdd %float %\w+ %{key}\b')
                self.assertNotIn('OpFNegate', texts[key])


if __name__ == '__main__':
    unittest.main()
