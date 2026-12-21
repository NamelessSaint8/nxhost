"""Exercise Android descriptor lookup for uniform-buffer and command-buffer handles."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class UniformBufferPools(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_driver_table_memo_checks_slot_changes_and_submission(self):
        source = (DM / 'android/gfx_vk_exec.c').read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        start = source.index('typedef struct { uint64_t epoch; VkBuffer buffer; VkDeviceSize offset; } drv_c2_memo_t;')
        declarations = source[start:source.index('\nuint64_t g_set_hits', start)]
        code = r'''
#include <assert.h>
#include <stdint.h>
typedef int VkBuffer;
typedef uint64_t VkDeviceSize;
enum { OP_BIND_TEX, OP_BIND_TEX1, OP_BIND_SAMP, OP_BIND_IMG };
static uint64_t g_set_epoch = 1;
static int g_drv_c2_reuse = 1, g_x_nodrvc, g_x_setverify, builds, bad_bytes;
static void drv_shared_content(int st, int bank, VkBuffer *buffer, VkDeviceSize *offset) {
    *buffer = ++builds;
    *offset = (st + bank) * 4096;
}
''' + declarations + r'''
static int drv_c2_memo_verify(int st, const drv_c2_memo_t *keep) {
    assert(st == 1 && keep->buffer > 0);
    return !bad_bytes;
}
''' + function('static void drv_shared(') + '\n' + function('static void drv_c2_invalidate(') + r'''
int main(void) {
    VkBuffer buffer;
    VkDeviceSize offset;
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 1 && offset == 12288 && g_drv_c2_builds == 1);
    drv_c2_invalidate(0, OP_BIND_TEX, 0);
    drv_c2_invalidate(1, OP_BIND_TEX, 32);
    drv_c2_invalidate(1, OP_BIND_TEX, 127);
    drv_c2_invalidate(1, OP_BIND_IMG, 8);
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 1 && g_drv_c2_hits == 1);
    drv_c2_invalidate(1, OP_BIND_TEX1, 128);
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 2);
    drv_c2_invalidate(1, OP_BIND_TEX, 31);
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 3);
    drv_c2_invalidate(1, OP_BIND_IMG, 7);
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 4);
    drv_c2_invalidate(1, OP_BIND_SAMP, 127);
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 5);
    g_set_epoch++;
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 6);
    g_x_setverify = 2;
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 6 && g_drv_c2_checks == 1);
    bad_bytes = 1;
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 7 && g_drv_c2_checks == 2);
    g_x_nodrvc = 1;
    drv_shared(1, 2, &buffer, &offset);
    assert(buffer == 8 && g_drv_c2_builds == 7);
    drv_shared(1, 0, &buffer, &offset);
    assert(buffer == 9 && offset == 4096 && g_drv_c2_builds == 7);
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-driver-table-memo-') as tmp:
            cfile, exe = Path(tmp) / 'memo.c', Path(tmp) / 'memo'
            cfile.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(cfile), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_memo_keeps_only_unused_slot_changes(self):
        header = (DM / 'android/gfx_vk.h').read_text()
        bindings = header[header.index('enum { RK_SUPPORT'):header.index('_Static_assert(sizeof(dmsv_bind)')]
        source = (DM / 'android/gfx_vk_exec.c').read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        code = '#include <assert.h>\n#include <stdint.h>\n' + bindings + r'''
typedef struct {
    int setmemo_tracks_slots;
    uint64_t setmemo_tex_slots[4], setmemo_samp_slots[2];
} vkshader_t;
typedef struct {
    uint64_t epoch, pass;
    vkshader_t *s;
} set_memo_t;
enum { OP_BIND_TEX, OP_BIND_TEX1, OP_BIND_SAMP, OP_BIND_IMG };
static set_memo_t g_smemo[8];
static uint64_t g_set_epoch = 2, g_cmd_gen = 3, g_bind_gen[8], g_setmemo_unused_changes;
''' + function('static void set_memo_note_slot_reads(') + '\n' + function('static void set_memo_handle_changed(') + r'''
int main(void) {
    vkshader_t shader = {.setmemo_tracks_slots = 1};
    g_smemo[1] = (set_memo_t){g_set_epoch, g_cmd_gen, &shader};
    const dmsv_bind direct = {.kind = RK_TEX, .reg = 129, .samp = RS_SLOT, .samp_arg = 67};
    set_memo_note_slot_reads(&shader, &direct);
    set_memo_handle_changed(1, OP_BIND_TEX, 128);
    set_memo_handle_changed(1, OP_BIND_SAMP, 66);
    assert(g_bind_gen[1] == 0 && g_setmemo_unused_changes == 2);
    set_memo_handle_changed(1, OP_BIND_TEX1, 129);
    set_memo_handle_changed(1, OP_BIND_SAMP, 67);
    set_memo_handle_changed(1, OP_BIND_IMG, 0);
    assert(g_bind_gen[1] == 3);

    const dmsv_bind table = {.kind = RK_DRV, .reg = 2};
    set_memo_note_slot_reads(&shader, &table);
    assert(!shader.setmemo_tracks_slots);
    set_memo_handle_changed(1, OP_BIND_TEX, 255);
    assert(g_bind_gen[1] == 4);

    shader = (vkshader_t){.setmemo_tracks_slots = 1};
    const dmsv_bind indirect = {.kind = RK_TEX_C2A};
    set_memo_note_slot_reads(&shader, &indirect);
    assert(!shader.setmemo_tracks_slots);
    shader = (vkshader_t){.setmemo_tracks_slots = 1};
    const dmsv_bind atlas = {.kind = RK_TEX, .flags = 16};
    set_memo_note_slot_reads(&shader, &atlas);
    assert(!shader.setmemo_tracks_slots);

    shader = (vkshader_t){.setmemo_tracks_slots = 1};
    g_cmd_gen++;
    set_memo_handle_changed(1, OP_BIND_TEX, 128);
    assert(g_bind_gen[1] == 5 && g_setmemo_unused_changes == 2);
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-descriptor-memo-') as tmp:
            cfile, exe = Path(tmp) / 'memo.c', Path(tmp) / 'memo'
            cfile.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(cfile), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_bound_pool_lookup(self):
        header = (DM / 'android/gfx_vk.h').read_text()
        bindings = header[header.index('enum { RK_SUPPORT'):header.index('_Static_assert(sizeof(dmsv_bind)')]
        source = (DM / 'android/gfx_vk_exec.c').read_text()

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        helpers = '\n'.join(function(signature) for signature in (
            'static int ubo_pool_id(', 'static int texture_id(', 'static uint32_t ubo_tex_handle(', 'static VkSampler samp_for('))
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
    uint32_t handle = ubo_tex_handle(1, &binding, 0);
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
    handle = ubo_tex_handle(1, &binding, 0);
    assert(samp_for(1, &binding, handle, 0) == 4354);

    // Stellar Blade: the shader ORs the two words in either order, so the
    // translator can name the sampler's word as the texture's.
    dmsv_bind swapped = binding;
    swapped.off = 0;
    swapped.samp_arg = 8 << 8;
    assert(ubo_tex_handle(1, &swapped, 0) == handle);
    assert(texture_id(&swapped, handle) == 4796);
    // A null texture stays null and keeps its sampler.
    fragment_ubo[2] = 0;
    assert(ubo_tex_handle(1, &binding, 0) == ubo_tex_handle(1, &swapped, 0));
    assert(texture_id(&binding, ubo_tex_handle(1, &binding, 0)) == 0);
    assert(samp_for(1, &binding, ubo_tex_handle(1, &binding, 0), 0) == 4354);
    // Each word gives only its own field when both are combined handles.
    fragment_ubo[2] = 9u << 20 | 444;
    fragment_ubo[0] = 2050u << 20 | 7;
    assert(ubo_tex_handle(1, &binding, 0) == handle);
    fragment_ubo[2] = 444;
    fragment_ubo[0] = 2050u << 20;

    binding.samp = RS_NONE;  // legacy combined UBO handle
    assert(ubo_tex_handle(1, &binding, 0) == 444);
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
