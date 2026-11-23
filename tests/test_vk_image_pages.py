"""Check the 4 KB page runs images take (gfx_vk_image_pages.inc) against a byte-per-page reference, compiled with the host cc."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ImagePages(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_runs_match_a_first_fit_reference(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_image_pages.inc').read_text()
        helpers = src[src.index('static unsigned image_page_run('):src.index('enum { IMAGE_PAGE_BYTES')]
        code = '#include <assert.h>\n#include <stdint.h>\n#include <string.h>\n' + helpers + r'''
enum { PAGES = 512, SLOTS = 128 };
static uint32_t next(void) { static uint32_t s = 259096351; s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
int main(void) {
    uint64_t mask[PAGES / 64]; unsigned char want[PAGES]; struct { unsigned first, count; } slot[SLOTS] = {{0, 0}};
    memset(mask, 0xff, sizeof mask); memset(want, 1, sizeof want);
    assert(image_page_run(mask, PAGES, PAGES) == 0);
    unsigned taken = 0, full = 0, crossed = 0;
    for (unsigned i = 0; i < 250000; i++) {
        unsigned k = next() % SLOTS, first = slot[k].first, count = slot[k].count;
        if (count) { image_page_mark(mask, first, count, 1); memset(want + first, 1, count); slot[k].count = 0; }
        else {
            count = 1 + next() % 145; first = image_page_run(mask, PAGES, count);
            unsigned run = 0, ref = PAGES;   // the first run of count free pages
            for (unsigned j = 0; j < PAGES; j++) { run = want[j] ? run + 1 : 0; if (run == count) { ref = j + 1 - count; break; } }
            assert(first == ref);
            if (first == PAGES) { full++; continue; }
            image_page_mark(mask, first, count, 0); memset(want + first, 0, count); slot[k].first = first; slot[k].count = count;
            taken++; crossed += first / 64 != (first + count - 1) / 64;
        }
        for (unsigned j = 0; j < PAGES; j++) assert((int)((mask[j / 64] >> (j % 64)) & 1) == want[j]);
    }
    assert(taken && full && crossed);   // the sequence reached allocations across words and a full mask
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'pages.c', Path(d) / 'pages'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
