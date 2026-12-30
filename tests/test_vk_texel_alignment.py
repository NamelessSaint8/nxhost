"""A sampled buffer texture below the device's texel alignment reads its own bytes, not a dummy (gfx_vk_tex.c texel_aligned, vk_tbuf_view)."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ANDROID = Path(__file__).resolve().parents[1] / 'engine/android'


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index('\n}\n', start) + 3]


class TexelAlignment(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_misaligned_views_read_their_bytes(self):
        tex = (ANDROID / 'gfx_vk_tex.c').read_text()
        core = (ANDROID / 'gfx_vk_core.c').read_text()
        code = r'''
#include <assert.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint64_t VkDeviceSize; typedef uint8_t *VkBuffer, *VkCommandBuffer; typedef int VkFormat;
typedef struct { VkBuffer buffer; VkFormat format; VkDeviceSize offset, range; } view_t; typedef view_t *VkBufferView;
typedef struct { int sType; void *pNext; int flags; VkBuffer buffer; VkFormat format; VkDeviceSize offset, range; } VkBufferViewCreateInfo;
typedef struct { VkDeviceSize srcOffset, dstOffset, size; } VkBufferCopy;
typedef struct { VkBuffer backing, scratch; VkBufferCopy copy; uint64_t address; } vk_texel_copy;
typedef struct { uint64_t lo, hi, serial; } vkpool_t;
typedef struct { int vk, bpb; } vkfmt_t;
typedef struct { uint8_t *mem; struct { int format; uint32_t width; } d; } tex_t;
typedef struct { uint64_t *keys; int klen; } nvn_hmap;
#define VK_NULL_HANDLE NULL
enum { VK_FORMAT_UNDEFINED = 0, VK_FORMAT_R32_UINT = 98, VK_FORMAT_R32_SINT, VK_FORMAT_R32_SFLOAT, VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
static struct { int dev; struct { struct { VkDeviceSize minTexelBufferOffsetAlignment; uint32_t maxTexelBufferElements; } limits; } props; } V = {0, {{64, 1 << 27}}};
static _Alignas(4096) uint8_t pool_mem[8192], scratch[65536];
static vkpool_t pool; static uint64_t g_fence; static size_t used; static int copies, reds, nviews; static view_t views[64];
static void VKLOG(const char *f, ...) { (void)f; }
#define VKRED_ONCE(id, ...) (reds++)
static vkpool_t *vk_pool_of(uint64_t a, uint64_t n) { (void)a; (void)n; return &pool; }
static VkBuffer vk_pool_buffer(vkpool_t *p) { (void)p; return pool_mem; }
static const vkfmt_t *vk_fmt(int f) { static const vkfmt_t u = {VK_FORMAT_R32_UINT, 4}; (void)f; return &u; }
static void *nvn_hm_get(nvn_hmap *m, const void *k) { (void)m; (void)k; return NULL; }
static void nvn_hm_put(nvn_hmap *m, const void *k, void *v) { (void)m; (void)k; (void)v; }
static uint64_t mtl_last_fence(void) { return g_fence; }
static uint64_t vk_fence_done(void) { return 0; }
static void *vk_scratch(VkDeviceSize n, VkDeviceSize align, VkBuffer *b, VkDeviceSize *o) { used = (used + align - 1) / align * align; *b = scratch; *o = used; used += n; assert(used <= sizeof scratch); return scratch + *o; }
static void vk_scratch_texels(VkDeviceSize n, VkDeviceSize align, VkBuffer *b, VkDeviceSize *o) { vk_scratch(n, align, b, o); }
static VkCommandBuffer vk_upload_cmd(void) { return NULL; }
static void vk_img_barrier_all(VkCommandBuffer cb) { (void)cb; }
static void vk_defer_free_buffer_view(VkBufferView v) { (void)v; }
static void vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer s, VkBuffer d, int n, const VkBufferCopy *r) { (void)cb; (void)n; copies++; memcpy(d + r->dstOffset, s + r->srcOffset, r->size); }
static int vkCreateBufferView(int dev, const VkBufferViewCreateInfo *c, void *a, VkBufferView *v) { (void)dev; (void)a;
    assert(c->offset % 64 == 0); views[nviews] = (view_t){c->buffer, c->format, c->offset, c->range}; *v = &views[nviews++]; return 0; }
enum { MAX_SUBMISSION_SLOTS = 24 };
#define die(m) abort()
''' + core[core.index('typedef struct { uint64_t lo, hi; } gw_range;'):core.index('void vk_gpu_wrote(uint64_t a, uint64_t n) {')] + function(core, 'int vk_gpu_wrote_open(') + function(tex, 'static void texel_aligned(') + function(tex, 'VkBufferView vk_tbuf_view(') + r'''
static VkBufferView sampled(uint32_t at, uint32_t n) { tex_t t = {pool_mem + at, {0, n}}; return vk_tbuf_view(&t, 0, 0, NULL); }
static void reads(VkBufferView v, uint32_t at, uint32_t n) { assert(v && v->range == n * 4 && !memcmp(v->buffer + v->offset, pool_mem + at, n * 4)); }
int main(void) {
    for (size_t i = 0; i < sizeof pool_mem; i++) pool_mem[i] = (uint8_t)(i * 7 + i / 256);
    pool = (vkpool_t){(uint64_t)(uintptr_t)pool_mem, (uint64_t)(uintptr_t)pool_mem + sizeof pool_mem, 1};
    VkBufferView v = sampled(128, 16); assert(v->buffer == pool_mem && v->offset == 128 && !copies);   // aligned: in place
    v = sampled(272, 100); reads(v, 272, 100); assert(v->buffer == scratch && copies == 1);            // 16 past an alignment
    assert(sampled(272, 100) == v);                                                                      // the same texture: the same view
    reads(sampled(272 + 128, 68), 272 + 128, 68); assert(copies == 1);                                   // inside the copy, whole alignments on
    reads(sampled(272 + 132, 67), 272 + 132, 67); assert(copies == 2);                                   // inside it at another distance
    reads(sampled(272 + 64, 100), 272 + 64, 100); assert(copies == 3);                                   // ends past it
    g_fence++; pool_mem[272] ^= 0xff;                                                                    // the next submission: memory has changed
    reads(sampled(272, 100), 272, 100); assert(copies == 4 && !reds);
    gws_add(g_fence, pool.lo + 1000, 200);                                    // an earlier submission's write: the copy follows it
    reads(sampled(1004, 8), 1004, 8); assert(!reds);
    gws_add(g_fence + 1, pool.lo + 2000, 200);                                // this submission's: reported
    reads(sampled(2004, 8), 2004, 8); assert(reds == 1);
    tex_t st = {pool_mem + 272, {0, 8}}; assert(!vk_tbuf_view(&st, 0, 1, NULL) && reds == 2);             // storage has its own path: refused without one
    vk_texel_copy copy; assert(vk_tbuf_view(&st, 0, 1, &copy) && copy.copy.srcOffset % 64 == 0 && copy.copy.dstOffset == 272);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'texel.c', Path(d) / 'texel'
            c.write_text(code)
            subprocess.run(['cc', '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
