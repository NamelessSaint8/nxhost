"""Exercise Android descriptor lookup for uniform-buffer and command-buffer handles."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class UniformBufferPools(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_bound_pool_lookup(self):
        header = (DM / 'android/gfx_vk.h').read_text()
        bindings = header[header.index('enum { RK_SUPPORT'):header.index('_Static_assert(sizeof(dmsv_bind)')]
        source = (DM / 'android/gfx_vk_exec.c').read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        helpers = '\n'.join(function(signature) for signature in (
            'static int ubo_pool_id(', 'static int texture_id(', 'static VkSampler samp_for('))
        code = '#include <assert.h>\n#include "nvn_obj.h"\n' + bindings + r'''
static struct {
    const dpool_t *tex_pool, *samp_pool;
    int tex_base, samp_base;
    uint64_t samp[8][128];
} S;
static uint32_t fragment_ubo[3] = {0, 0, 444};
static uint32_t ubo_word(int stage, int reg, int offset) {
    assert(stage == 1 && reg == 0 && (offset == 0 || offset == 8));
    return fragment_ubo[offset / 4];
}
typedef int VkSampler;
#define VK_NULL_HANDLE 0
#define VKLOG(...) ((void)0)
#define g_tracing 0
static VkSampler samp_cached(int id) { return id; }
static VkSampler vk_dummy_sampler(void) { return -1; }
static VkSampler vk_dummy_compare_sampler(void) { return -2; }
''' + helpers + r'''
int main(void) {
    const dpool_t textures = {.n = 4352}, samplers = {.n = 2304};
    S.tex_pool = &textures;
    S.samp_pool = &samplers;
    dmsv_bind binding = {.kind = RK_TEX_UBO, .samp = RS_UBO, .reg = 0, .off = 8};
    uint32_t handle = ubo_word(1, binding.reg, binding.off);
    assert(texture_id(&binding, handle) == 444);

    // FFX's final draw uses a local texture ID at byte 8 and a null sampler at byte 0.
    S.tex_base = 4352;
    S.samp_base = 2304;
    assert(texture_id(&binding, handle) == 4796);
    assert(samp_for(1, &binding, handle, 0) == vk_dummy_sampler());
    assert(texture_id(&binding, 0) == 0);
    assert(texture_id(&binding, textures.n) == 0);
    binding.kind = RK_IMG_UBO;
    assert(texture_id(&binding, handle) == 4796);
    binding.kind = RK_TBUF_UBO;
    assert(texture_id(&binding, handle) == 4796);

    // A global sampler can exceed the 12 bits used by a guest sampler ID.
    fragment_ubo[0] = 2050u << 20;
    binding.kind = RK_TEX_UBO;
    assert(samp_for(1, &binding, handle, 0) == 4354);
    binding.samp = RS_NONE;  // legacy combined UBO handle
    assert(samp_for(1, &binding, fragment_ubo[0] | handle, 0) == 4354);

    // The command buffer already resolved this combined handle against its pool.
    uint64_t recorded = ((uint64_t)4354 << 20) | 4796;
    binding.kind = RK_TEX;
    binding.samp = RS_TEX;
    assert(texture_id(&binding, recorded) == 4796);
    assert(samp_for(1, &binding, recorded, 0) == 4354);

    // A driver-table array element carries its own sampler, even when
    // legacy reflection leaves the sampler source unset.
    binding.kind = RK_TEX_C2A;
    binding.samp = RS_NONE;
    assert(texture_id(&binding, recorded) == 4796);
    assert(samp_for(1, &binding, recorded, 1) == 4354);
    assert(samp_for(1, &binding, 0, 1) == vk_dummy_compare_sampler());
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-ubo-pool-') as tmp:
            cfile, exe = Path(tmp) / 'lookup.c', Path(tmp) / 'lookup'
            cfile.write_text(code)
            nvn = DM / 'gfx/nvn'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            '-I', str(nvn), '-I', str(nvn / 'include'), str(cfile), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
