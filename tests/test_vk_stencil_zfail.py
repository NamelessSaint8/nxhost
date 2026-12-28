"""Check which stencil states count as writing on depth fail (gfx_vk_exec.c zfail_writes), compiled with the host cc."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class StencilZfail(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_rule(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_exec.c').read_text()
        start = src.index('static int zfail_writes(')
        helper = src[start:src.index('\n}\n', start) + 3]
        code = r'''
#include <stdint.h>
#include <assert.h>
''' + helper + r'''
int main(void) {
    assert(zfail_writes(6, 6, 0x10, 0x10));    // a light volume's mark: INVERT on both faces
    assert(zfail_writes(1, 4, 0xff, 0xff));    // one face is enough
    assert(!zfail_writes(1, 1, 0xff, 0xff));   // KEEP
    assert(!zfail_writes(6, 6, 0, 0));         // nothing may be written
    assert(!zfail_writes(6, 1, 0, 0xff));      // the face with an op is masked, the other keeps
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'zfail.c', Path(d) / 'zfail'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
