"""The counter-report hash map (DM_VK_REPORT_MAPS, gfx_vk_exec.c) answers as the scanned 4096-entry set did, compiled with the host cc."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ReportMaps(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_map_matches_scanned_set(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_exec.c').read_text()
        start = src.index('static uint64_t g_rc_occ[4096];')
        sets = src[start:src.index('static void rc_note(', start)]
        code = ('#include <assert.h>\n#include <stdint.h>\n#include <stdlib.h>\n#include "' + str(ROOT / 'nxnative/dm/gfx/nvn/nvn_hmap.h') + '"\n'
                + sets + r'''
static uint64_t next(void) { static uint64_t s = 88172645463325252ull; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
int main(void) {
    for (unsigned i = 0; i < 12000; i++) {   // past the 4096 limit, with repeats and zero among the addresses
        uint64_t a = next() % 3 ? (next() % 20000) << 4 : 0;
        g_rc_maps = 0; rc_occ_add(a); g_rc_maps = 1; rc_occ_add(a);
        for (unsigned q = 0; q < 8; q++) {
            uint64_t b = q ? (next() % 25000) << 4 : 0;
            g_rc_maps = 0; int scanned = rc_occ_has(b); g_rc_maps = 1; assert(rc_occ_has(b) == scanned);
        }
    }
    assert(g_rc_occ_map.n == 4096);
    return 0;
}
''')
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'maps.c', Path(d) / 'maps'
            c.write_text(code)
            subprocess.run(['cc', '-std=gnu11', '-O1', '-Wall', '-Wno-unused-function', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
