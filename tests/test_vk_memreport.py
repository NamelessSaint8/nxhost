"""The DM_VK_MEMREPORT bookkeeping (gfx_vk_memreport.inc) without a Vulkan device: frees subtract what their allocation added."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class MemoryReport(unittest.TestCase):
    def test_live_and_peak_per_type(self):
        cc = shutil.which('cc') or shutil.which('clang')
        if not cc:
            self.skipTest('a C compiler is needed for the memory report check')
        harness = r'''
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan_core.h>
#include "nvn_hmap.h"
#include "gfx_vk_memreport.inc"
#define MB (1ull << 20)
int main(void) {
    static memreport_t m = {.mu = PTHREAD_MUTEX_INITIALIZER, .ids = {.klen = sizeof(uint64_t)}};
    char line[512];
    assert(!memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATE_EXT, 1, 40 * MB, VK_OBJECT_TYPE_PIPELINE));
    assert(memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATE_EXT, 2, 30 * MB, VK_OBJECT_TYPE_UNKNOWN));     // 70 MB: past the step
    assert(!memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_IMPORT_EXT, 3, 5 * MB, (VkObjectType)1000150000));   // an extension type
    assert(m.live[VK_OBJECT_TYPE_PIPELINE] == 40 * MB && m.live[MR_TYPES - 1] == 5 * MB && m.total == 75 * MB);
    assert(!memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT, 1, 0, VK_OBJECT_TYPE_UNKNOWN));            // size and type from the allocation
    assert(m.live[VK_OBJECT_TYPE_PIPELINE] == 0 && m.peak[VK_OBJECT_TYPE_PIPELINE] == 40 * MB && m.total == 35 * MB);
    assert(!memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT, 99, 0, VK_OBJECT_TYPE_UNKNOWN));           // an id never seen: ignored
    assert(m.total == 35 * MB);
    assert(memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_UNIMPORT_EXT, 2, 0, VK_OBJECT_TYPE_UNKNOWN));         // 70 -> 5 MB: past the step down
    memreport_event(&m, VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATION_FAILED_EXT, 4, 8 * MB, VK_OBJECT_TYPE_IMAGE);
    assert(m.total == 5 * MB && m.peak_total == 75 * MB && m.failed == 1);
    memreport_line(&m, line, sizeof line);
    assert(!strcmp(line, "driver memory: live 5 MB (peak 75), unknown 0 (peak 30), pipeline 0 (peak 40), extension object 5 (peak 5); 1 allocations failed"));
    assert(memreport_line(&m, line, 16) == 15 && strlen(line) == 15);   // a short buffer is cut, not overrun
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as tmp:
            c, exe = Path(tmp) / 'memreport.c', Path(tmp) / 'memreport'
            c.write_text(harness, encoding='utf-8')
            build = subprocess.run([cc, '-std=c11', '-Wall', '-Werror', '-I', str(ROOT / 'third_party/vulkan-headers/include'), '-I', str(ROOT / 'gfx/nvn'),
                                    '-I', str(ROOT / 'android'), str(c), '-o', str(exe), '-lpthread'], capture_output=True, text=True)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == '__main__':
    unittest.main()
