"""F2IP accepts verified conversions and rejects unknown packing semantics."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'probes'))
import make_f2ip_proof as proof


@unittest.skipUnless(os.environ.get('DMSH_TEST_XLATE'), 'set DMSH_TEST_XLATE')
class F2ip(unittest.TestCase):
    def test_verified_conversions_compile(self):
        with tempfile.TemporaryDirectory(prefix='f2ip-proof-') as directory:
            self.assertEqual(proof.build(Path(directory), Path(os.environ['DMSH_TEST_XLATE'])), 12)

    def test_unverified_forms_fail_translation(self):
        forms = dict(packed_a=dict(ra=3), packed_c=dict(rc=3),
                     signed=dict(flags=0x1400), relu=dict(flags=0xc00),
                     no_ntz=dict(flags=0), floor=dict(mode=1), ceil=dict(mode=2),
                     reserved=dict(flags=0x2400))
        with tempfile.TemporaryDirectory(prefix='f2ip-reject-') as directory:
            out = Path(directory)
            jobs = []
            for key, fields in forms.items():
                binary = out / (key + '.bin')
                binary.write_bytes(proof.opcode(**fields) + proof.inst(0x000fea0003800000, 0x794d))
                jobs.append(dict(key=key, stage='cs', arch='sm86', code=str(binary),
                                 local=[32, 1, 1], shared=512, tex={}, img={}, attr={}, fout={},
                                 reduced=True, nvn2_cs=[0, 0, 0, 0x40, 0]))
            job_file = out / 'jobs.json'
            job_file.write_text(json.dumps(jobs))
            result = subprocess.run([os.environ['DMSH_TEST_XLATE'], str(job_file), str(out)],
                                    capture_output=True, text=True)
            self.assertEqual((result.stdout + result.stderr).count('unverified F2IP packing'), len(forms))
            self.assertFalse(list(out.glob('*.spv')))


if __name__ == '__main__':
    unittest.main()
