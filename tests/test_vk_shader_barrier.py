"""Check which NVN barriers leave the Vulkan render pass open (gfx_vk_exec.c barrier_keeps_pass), compiled with the host cc."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ShaderBarrier(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_rule(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_exec.c').read_text()
        start = src.index('static int barrier_keeps_pass(')
        helper = src[start:src.index('\n', start) + 1]
        code = r'''
#include <stdint.h>
#include <assert.h>
''' + helper + r'''
int main(void) {
    assert(barrier_keeps_pass(0x20, 1, 0));     // shader caches only, nothing written
    assert(barrier_keeps_pass(0x20, 2, 0));     // a pass set up but not begun keeps its clears
    assert(!barrier_keeps_pass(0x20, 1, 1));    // a draw stored into a buffer or an image
    assert(!barrier_keeps_pass(0x20, 0, 0));    // no pass to keep: the full barrier runs
    for (int bit = 1; bit <= 0x80; bit <<= 1)   // any bit that orders work or drops texture caches
        if (bit != 0x20) assert(!barrier_keeps_pass(bit, 1, 0) && !barrier_keeps_pass(bit | 0x20, 1, 0));
    assert(!barrier_keeps_pass(0, 1, 0));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'barrier.c', Path(d) / 'barrier'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
