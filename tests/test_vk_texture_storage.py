"""Check the Vulkan texture storage key without creating a device."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class TextureStorage(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_rgba8_srgb_and_unorm_share_storage(self):
        source = (DM / 'android/gfx_vk_tex.c').read_text()
        key_end = source.index('} akey;') + len('} akey;')
        key_type = source[source.rindex('typedef struct', 0, key_end):key_end]
        start = source.index('static akey storage_key(')
        storage_key = source[start:source.index('\n}', start) + 2]
        code = r'''
#include <assert.h>
#include <string.h>
#include "include/nvn.h"
#include "nvn_tex.h"

typedef struct { const void *pool; int64_t off; nvn_texdesc d; } tex_t;
typedef struct { int depth, stencil; } vkfmt_t;
''' + key_type + '\n' + storage_key + r'''

static int same_storage(akey a, akey b) {
    return memcmp(&a, &b, sizeof a) == 0;
}

int main(void) {
    int pool;
    vkfmt_t color = {0};
    tex_t linear = { .pool = &pool, .off = 4096,
        .d = { .format = NVN_FORMAT_RGBA8, .width = 128, .height = 128, .levels = 1 } };
    tex_t srgb = linear;
    srgb.d.format = NVN_FORMAT_RGBA8_SRGB;

    akey original = storage_key(&linear, &color);
    assert(same_storage(original, storage_key(&srgb, &color)));
    assert(srgb.d.format == NVN_FORMAT_RGBA8_SRGB);

    srgb.off += 4096;
    assert(!same_storage(original, storage_key(&srgb, &color)));
    srgb.off = linear.off;
    srgb.d.format = NVN_FORMAT_RGBA8I;
    assert(!same_storage(original, storage_key(&srgb, &color)));
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-texture-storage-') as temp:
            path = Path(temp)
            source_file = path / 'storage.c'
            binary = path / 'storage'
            source_file.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-I' + str(DM / 'gfx/nvn'), str(source_file),
                            '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
