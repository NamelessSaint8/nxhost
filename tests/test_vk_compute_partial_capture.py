"""Exercise the Android compute capture binding selection and replay rejection."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
class PartialComputeCapture(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = (ROOT / 'nxnative/dm/android/gfx_vk_capture.inc').read_text()
        start = source.index('static void cscap_select_bindings(')
        selection = source[start:source.index('static void cscap_write(', start)]
        start = source.index('enum { CSC_SLICES')
        limits = source[start:source.index(';', start) + 1]

        replay = (ROOT / 'probes/vk_compute_replay.c').read_text()
        start = replay.index('if(sscanf(line,"buffer %u %u %llu"')
        legacy = replay[start:replay.index('for(unsigned j=0;j<nr;j++)', start)]

        code = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

typedef uint64_t VkDeviceSize;
typedef struct { uint16_t binding; } dmsv_bind;
typedef struct { int nbind; const dmsv_bind *b; } vkshader_t;
static struct {
    FILE *file;
    unsigned n, nselected;
    uint16_t selected[32];
    VkDeviceSize selected_bytes;
    struct { unsigned binding; } item[32];
} g_cscap;

static _Noreturn void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

#define REQUIRE(x) do { if(!(x)) die("invalid replay: %s", #x); } while(0)
''' + limits + '\n' + selection + r'''

typedef struct {
    unsigned binding, type, image, w, h, fmt, view_fmt, bpp, swz[4];
    size_t size;
} resource;

static void legacy_resource(const char *line) {
    unsigned long long bytes;
    resource record = {0};
    resource *r = &record;
''' + legacy + r'''
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    if(!strcmp(argv[1], "legacy")) {
        assert(argc == 3);
        legacy_resource(argv[2]);
        return 0;
    }

    // Sparse actual binding IDs include the largest reflected uint16_t ID.
    dmsv_bind bindings[40];
    for(unsigned i=0;i<39;i++) bindings[i].binding=i;
    bindings[39].binding=65535;
    if(!strcmp(argv[1], "ambiguous")) bindings[39].binding=2;
    vkshader_t cs={40,bindings};
    cscap_select_bindings(&cs);
    // No descriptor callbacks may record anything outside an active capture.
    assert(!cscap_wants_binding(2));
    g_cscap.file=stdout;

    if(!strcmp(argv[1], "complete")) {
        assert(g_cscap.nselected==3);
        assert(cscap_wants_binding(0) && cscap_wants_binding(2) && cscap_wants_binding(65535));
        assert(!cscap_wants_binding(1));
        // Capture order can differ from request order, but each ID appears once.
        g_cscap.n=3;
        g_cscap.item[0].binding=2;
        g_cscap.item[1].binding=65535;
        g_cscap.item[2].binding=0;
        assert(cscap_complete(&cs));
        g_cscap.item[2].binding=2;
        assert(!cscap_complete(&cs));
        g_cscap.item[2].binding=1;
        assert(!cscap_complete(&cs));
        g_cscap.n=2;
        assert(!cscap_complete(&cs));
    } else if(!strcmp(argv[1], "full")) {
        assert(!g_cscap.nselected && cscap_wants_binding(42));
        g_cscap.n=40;
        assert(cscap_complete(&cs));
        g_cscap.n=39;
        assert(!cscap_complete(&cs));
        cscap_charge_selected(CSC_IMAGE_LIMIT+1);
        assert(!g_cscap.selected_bytes);
    } else if(!strcmp(argv[1], "budget")) {
        cscap_charge_selected(CSC_IMAGE_LIMIT);
        assert(g_cscap.selected_bytes==CSC_IMAGE_LIMIT);
        cscap_charge_selected(1);
    }
    return 0;
}
'''
        temp = tempfile.TemporaryDirectory(prefix='vk-partial-capture-')
        cls.addClassCleanup(temp.cleanup)
        directory = Path(temp.name)
        harness = directory / 'partial.c'
        harness.write_text(code)
        cls.exe = directory / 'partial'
        subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                        str(harness), '-o', str(cls.exe)], check=True)

    def run_harness(self, mode, binding_list=None, *args, expected=0):
        env = os.environ.copy()
        env.pop('DM_VK_CAPTURE_CS_BINDINGS', None)
        if binding_list is not None:
            env['DM_VK_CAPTURE_CS_BINDINGS'] = binding_list
        result = subprocess.run([str(self.exe), mode, *args], env=env, capture_output=True, text=True)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)

    def test_full_and_partial_completeness(self):
        self.run_harness('full')
        self.run_harness('full', '')
        self.run_harness('complete', '0,2,65535')
        self.run_harness('parse', '0')
        self.run_harness('parse', ','.join(map(str, range(32))))

    def test_invalid_binding_lists(self):
        for value in ('0,2,0', '0,00', '0,', '0,,2', ',2', '0 2', '0, 2', '+2', '-1',
                      '65536', '4294967295', '99', ','.join(map(str, range(33)))):
            with self.subTest(value=value):
                self.run_harness('parse', value, expected=2)
        self.run_harness('ambiguous', '2', expected=2)

    def test_partial_capture_is_bounded(self):
        self.run_harness('budget', '0', expected=2)

    def test_legacy_replay_rejects_diagnostic_rows(self):
        self.run_harness('legacy', None, 'buffer 0 6 64')
        self.run_harness('legacy', None, 'image 1 1 128 72 122 122 4 3 4 5 2')
        self.run_harness('legacy', None, 'image3d 1 1 128 72 96 122 122 4 3 4 5 2', expected=2)
        self.run_harness('legacy', None, 'partial 3 22 2,3,4', expected=2)


if __name__ == '__main__':
    unittest.main()
