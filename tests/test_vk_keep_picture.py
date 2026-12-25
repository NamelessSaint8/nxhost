"""Which picture is shown again after a chip stop (gfx_vk_keep.inc), without a Vulkan device."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


SOURCE = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/gfx_vk_keep.inc'


class KeepPicture(unittest.TestCase):
    def test_only_the_broken_picture_is_replaced(self):
        cc = shutil.which('cc') or shutil.which('clang')
        if not cc:
            self.skipTest('a C compiler is needed')
        src = SOURCE.read_text(encoding='utf-8')
        logic = src[src.index('enum { KEEP_SLOTS'):src.index('// ---- the copy')]
        harness = r'''
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#define VKLOG(...) ((void)0)
typedef struct { uint32_t x, y, z; } VkDispatchIndirectCommand;
''' + logic + r'''
static VkDispatchIndirectCommand args[KEEP_SLOTS];
static void show(uint64_t ticket, uint64_t fence) { keep_presented(ticket, fence); keep_begin(ticket % KEEP_SLOTS, ticket, 1920, 1080); }
int main(void) {
    g_keep_args = args;
    show(1, 10); show(2, 12); show(3, 15);   // picture 3 is fences 13 to 15
    assert(args[3].x == 240 && args[3].y == 135 && args[3].z == 0);
    vk_keep_stalled(13);
    assert(args[1].z == 0 && args[2].z == 0 && args[3].z == 1);
    show(4, 17); vk_keep_stalled(16);        // never two in a row
    assert(args[4].z == 0);
    vk_keep_stalled(20);                     // seen before the present is recorded
    show(5, 21);
    assert(args[5].z == 1);
    show(6, 23); show(7, 25); vk_keep_stalled(25);
    assert(args[6].z == 0 && args[7].z == 1);
    show(8, 27);                             // the next use of a slot starts whole, and an old stop does not come back
    for (uint64_t t = 9; t < 40; t++) { show(t, 10 + 2 * t + 2); assert(args[t % KEEP_SLOTS].z == 0); }
    g_keep_of[7].ticket = 0; args[7].z = 0;  // a redraw of the last picture
    vk_keep_stalled(g_keep_of[7].hi);
    assert(args[7].z == 0);
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 't.c', Path(d) / 't'
            c.write_text(harness, encoding='utf-8')
            subprocess.run([cc, '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(c), '-lpthread'], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
