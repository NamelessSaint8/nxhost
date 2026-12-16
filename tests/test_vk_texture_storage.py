"""Check the Vulkan texture storage key without creating a device."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class TextureStorage(unittest.TestCase):
    def run_harness(self, code):
        with tempfile.TemporaryDirectory(prefix='vk-texture-storage-') as temp:
            path = Path(temp)
            source_file = path / 'storage.c'
            binary = path / 'storage'
            source_file.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-I' + str(DM / 'gfx/nvn'), str(source_file),
                            '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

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
        self.run_harness(code)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_nvn_1d_storage_matches_translated_2d_sampler(self):
        source = (DM / 'android/gfx_vk_tex.c').read_text()
        start = source.index('static unsigned layers_of(')
        end = source.index('\n}', source.index('static VkImageType image_type_of(')) + 2
        code = r'''
#include <assert.h>
#include "include/nvn.h"
#include "nvn_tex.h"

typedef enum {
    VK_IMAGE_VIEW_TYPE_1D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_3D,
    VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_VIEW_TYPE_1D_ARRAY, VK_IMAGE_VIEW_TYPE_2D_ARRAY,
    VK_IMAGE_VIEW_TYPE_CUBE_ARRAY
} VkImageViewType;
typedef enum { VK_IMAGE_TYPE_1D, VK_IMAGE_TYPE_2D, VK_IMAGE_TYPE_3D } VkImageType;
''' + source[start:end] + r'''

int main(void) {
    nvn_texdesc lut = { .target = NVN_TEXTURE_TARGET_1D, .width = 256, .height = 1 };
    assert(layers_of(&lut) == 1);
    assert(vtype_of(lut.target) == VK_IMAGE_VIEW_TYPE_2D);
    assert(image_type_of(vtype_of(lut.target)) == VK_IMAGE_TYPE_2D);

    nvn_texdesc layers = { .target = NVN_TEXTURE_TARGET_1D_ARRAY, .width = 128, .height = 4 };
    assert(layers_of(&layers) == 4);
    assert(vtype_of(layers.target) == VK_IMAGE_VIEW_TYPE_2D_ARRAY);
    assert(image_type_of(vtype_of(layers.target)) == VK_IMAGE_TYPE_2D);

    assert(image_type_of(VK_IMAGE_VIEW_TYPE_1D) == VK_IMAGE_TYPE_1D);
    assert(image_type_of(VK_IMAGE_VIEW_TYPE_1D_ARRAY) == VK_IMAGE_TYPE_1D);
    assert(image_type_of(vtype_of(NVN_TEXTURE_TARGET_3D)) == VK_IMAGE_TYPE_3D);
}
'''
        self.run_harness(code)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_sampled_mip_chains_upload_unflushed_uncached_storage(self):
        source = (DM / 'android/gfx_vk_tex.c').read_text()
        start = source.index('static int initial_cpu_content(', source.index('uint64_t vk_tex_tracking_count('))
        function = source[start:source.index('\n}', start) + 2]
        code = r'''
#include <assert.h>
#include <string.h>
#include "include/nvn.h"
#include "nvn_tex.h"

#define DM_GAME_TEX_DIRTY_UPLOAD 0
#define VK_IMAGE_USAGE_STORAGE_BIT 8
typedef struct { unsigned flags; } pool_t;
typedef struct {
    uint64_t serial;
    pool_t *pool;
    const uint8_t *mem;
    int has_layout;
    nvn_texdesc d;
    nvn_texlayout L;
} tex_t;
typedef struct { int compressed, bc, depth, stencil; } vkfmt_t;
typedef struct { uint64_t initial_cpu_serial; unsigned usage; } vkimg_t;
static int gpu_owned;
static int vk_tex_gpu_content(const tex_t *texture) { (void)texture; return gpu_owned; }
static int nvn_flushed(const void *memory, uint64_t length) { (void)memory; (void)length; return 0; }
''' + function + r'''

int main(void) {
    pool_t pool = { .flags = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED };
    const uint8_t pixels[] = { 16, 32, 64, 0, 0, 0, 0, 0 };
    tex_t cube = {
        .serial = 1, .pool = &pool, .mem = pixels,
        .d = { .target = NVN_TEXTURE_TARGET_CUBEMAP, .format = NVN_FORMAT_RGBA8_SRGB, .levels = 8 },
        .L = { .size = sizeof pixels },
    };
    vkfmt_t format = {0};
    vkimg_t image = { .usage = VK_IMAGE_USAGE_STORAGE_BIT };
    assert(!initial_cpu_content(&cube, &format, &image, 0));
    assert(initial_cpu_content(&cube, &format, &image, 1));
    assert(!initial_cpu_content(&cube, &format, &image, 1));

    image.initial_cpu_serial = 0;
    gpu_owned = 1;
    assert(!initial_cpu_content(&cube, &format, &image, 1));

    image.initial_cpu_serial = 0;
    gpu_owned = 0;
    pool.flags = NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    assert(!initial_cpu_content(&cube, &format, &image, 1));

    pool.flags = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    tex_t palette = cube;
    palette.serial = 2;
    palette.d = (nvn_texdesc){ .target = NVN_TEXTURE_TARGET_2D, .format = NVN_FORMAT_BGRA8_SRGB,
                               .width = 64, .height = 64, .levels = 7 };
    assert(!initial_cpu_content(&palette, &format, &image, 0));
    assert(initial_cpu_content(&palette, &format, &image, 1));
    assert(!initial_cpu_content(&palette, &format, &image, 1));

    image.initial_cpu_serial = 0;
    gpu_owned = 1;
    assert(!initial_cpu_content(&palette, &format, &image, 1));

    image.initial_cpu_serial = 0;
    gpu_owned = 0;
    palette.d.levels = 1;
    assert(!initial_cpu_content(&palette, &format, &image, 1));
}
'''
        self.run_harness(code)
