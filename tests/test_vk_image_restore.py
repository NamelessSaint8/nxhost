"""Exercise the real file-read and queued restore helpers with fake Vulkan fences."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ImageRestore(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_whole_depth_clear_replay_guard(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_exec.c').read_text()
        begin = src.index('    if (!S.pass_open && S.rt_set && S.rt_has_dep', src.index('static void clear_ds('))
        guard = src[begin:src.index('    if (!begin_pass_for_clear(', begin)]
        code = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef struct { struct { unsigned width,height; } d; } tex_t;
typedef struct { int marker; } view_t;
typedef struct { float depth; int depth_mask,stencil,stencil_mask; } p_clear_ds;
static struct { int pass_open,rt_set,rt_has_dep,rt_bad_dep,rt_n,rt_has_col[8],rt_bad[8],sc_set,rt_has_dview;
    tex_t rt_dep; view_t rt_dview; struct { int x,y,w,h; } sc; } S;
static int calls;
static void vk_tex_clear_paged_depth(const tex_t *t,const view_t *v,float depth){
    assert(t==&S.rt_dep && (!S.rt_has_dview ? !v : v==&S.rt_dview) && depth==0.5f); ++calls;
}
static void try_clear(const p_clear_ds *c){
''' + guard + r'''
}
int main(void){
    S.rt_set=1;S.rt_has_dep=1;S.rt_dep.d.width=521;S.rt_dep.d.height=522;
    p_clear_ds c={.depth=0.5f,.depth_mask=1};
    try_clear(&c);assert(calls==1);
    S.pass_open=2;try_clear(&c);S.pass_open=0;
    S.rt_set=0;try_clear(&c);S.rt_set=1;
    S.rt_has_dep=0;try_clear(&c);S.rt_has_dep=1;
    S.rt_bad_dep=1;try_clear(&c);S.rt_bad_dep=0;
    S.rt_n=1;S.rt_has_col[0]=1;try_clear(&c);S.rt_has_col[0]=0;
    S.rt_bad[0]=1;try_clear(&c);S.rt_bad[0]=0;
    c.depth_mask=0;try_clear(&c);c.depth_mask=1;
    c.depth=NAN;try_clear(&c);c.depth=1.1f;try_clear(&c);c.depth=0.5f;
    S.sc_set=1;S.sc.w=520;S.sc.h=522;try_clear(&c);
    S.sc.w=521;S.sc.h=521;try_clear(&c);
    S.sc.x=1;S.sc.w=521;S.sc.h=522;try_clear(&c);
    assert(calls==1); // all incomplete or ambiguous clears fall through
    S.sc.x=-5;S.sc.y=-9;S.sc.w=526;S.sc.h=531;S.rt_has_dview=1;try_clear(&c);
    assert(calls==2); // negative origins are safe only with exact whole coverage
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'clear.c', Path(d) / 'clear'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipIf(os.name == 'nt', 'the harness is POSIX-only (pread, setenv)')
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_queued_restore_data_fences_and_fallback(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_image_file.inc').read_text()
        io = src[src.index('static void image_file_io_at('):src.index('static void image_file_io(')]
        size = src[src.index('static unsigned image_file_bpp('):src.index('static void image_file_transfer(')]
        complete = src[src.index('static int image_restore_complete('):src.index('static void image_restore_slot_release(')]
        take = src[src.index('static image_restore_slot *image_restore_take('):src.index('static uint64_t image_file_budget(')]
        restore = src[src.index('typedef struct {\n    uint64_t alloc_ns'):src.index('static void image_file_pixels(')]
        clear = src[src.index('static void image_file_clear_depth('):src.index('static void image_file_after_save(')]
        code = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define IF_STAGE (8u << 20)
#define VKCHK(expr) assert((expr) == VK_SUCCESS)
#define VKLOG(...) do {} while(0)
enum { VK_SUCCESS = 0, VK_TIMEOUT = 2, VK_TRUE = 1,
    VK_IMAGE_ASPECT_COLOR_BIT = 1, VK_IMAGE_ASPECT_DEPTH_BIT = 2,
    VK_IMAGE_ASPECT_STENCIL_BIT = 4, VK_FORMAT_D16_UNORM = 124,
    VK_IMAGE_LAYOUT_UNDEFINED = 0, VK_IMAGE_LAYOUT_GENERAL = 1,
    VK_IMAGE_USAGE_TRANSFER_DST_BIT = 2, VK_STRUCTURE_TYPE_MEMORY_BARRIER = 44,
    VK_ACCESS_HOST_WRITE_BIT = 4, VK_ACCESS_TRANSFER_READ_BIT = 8,
    VK_ACCESS_TRANSFER_WRITE_BIT = 16, VK_ACCESS_HOST_READ_BIT = 32,
    VK_PIPELINE_STAGE_HOST_BIT = 1, VK_PIPELINE_STAGE_TRANSFER_BIT = 2,
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO = 45, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT = 1,
    VK_STRUCTURE_TYPE_SUBMIT_INFO = 46 };
typedef int VkResult;
typedef unsigned VkImageAspectFlags;
typedef unsigned VkBuffer;
typedef unsigned VkFence;
typedef unsigned VkCommandBuffer;
typedef uint64_t VkDeviceSize;
typedef struct { unsigned sType, srcAccessMask, dstAccessMask; } VkMemoryBarrier;
typedef struct { unsigned sType, flags; } VkCommandBufferBeginInfo;
typedef struct { unsigned sType, commandBufferCount; const VkCommandBuffer *pCommandBuffers; } VkSubmitInfo;
typedef struct { VkDeviceSize bufferOffset; struct { unsigned aspect, mip, layer, layers; } imageSubresource;
    struct { unsigned width, height, depth; } imageExtent; } VkBufferImageCopy;
typedef struct { float depth; unsigned stencil; } VkClearDepthStencilValue;
typedef struct { unsigned aspectMask,baseMipLevel,levelCount,baseArrayLayer,layerCount; } VkImageSubresourceRange;
typedef struct { unsigned compressed, bc, bpb; } vkfmt_t;
typedef struct { unsigned samples, levels, layers, d, w, h, aspect, fmt, nvn_format, layout, usage, img;
    uint64_t file_offset, file_bytes; int file_paged; } vkimg_t;
typedef struct { VkCommandBuffer cmd; VkFence fence; VkBuffer buffer; uint8_t *map; vkimg_t *im; } image_restore_slot;
enum { IF_RESTORE_SLOTS = 2 };
static image_restore_slot image_restore_ring[IF_RESTORE_SLOTS];
static unsigned image_restore_next;
static int image_restore_disabled;
static int g_if_fd, sub_open, prepared, copy_count, barriers, submits, wait_count, clear_count;
static int auditing, readback_count;
static uint64_t g_tex_frame, g_if_paged, g_if_cleared_count, g_if_cleared_bytes;
static uint8_t stage[2][128];
static uint8_t image_bytes[128];
static int ready[2];
static struct { int dev, q; } V;
static pthread_mutex_t g_vk_queue_mu = PTHREAD_MUTEX_INITIALIZER;
static vkfmt_t format = {0, 0, 4};
static const vkfmt_t *vk_fmt(int unused) { (void)unused; return &format; }
static int vk_sub_open(void) { return sub_open; }
static uint64_t image_file_clock(void) { static uint64_t tick; return ++tick; }
static void die(const char *msg, ...) { fputs(msg, stderr); abort(); }
static VkResult vkWaitForFences(int dev,unsigned n,const VkFence *fence,int all,uint64_t timeout) {
    assert(dev == V.dev && n == 1 && all && *fence >= 10 && *fence < 12);
    unsigned i = *fence - 10;
    if (ready[i]) return VK_SUCCESS;
    if (!timeout) return VK_TIMEOUT;
    ++wait_count; ready[i] = 1; return VK_SUCCESS;
}
static int image_restore_slot_init(image_restore_slot *slot) {
    if (!slot->cmd) {
        unsigned i = (unsigned)(slot - image_restore_ring);
        assert(i < 2);
        *slot = (image_restore_slot){.cmd=8+i,.fence=10+i,.buffer=3+i,.map=stage[i]};
    }
    return 1;
}
static VkResult vkResetCommandBuffer(VkCommandBuffer cb,unsigned flags) {
    assert(cb >= 8 && cb < 10 && !flags && !image_restore_ring[cb-8].im); return VK_SUCCESS;
}
static VkResult vkResetFences(int dev,unsigned n,const VkFence *fence) {
    assert(dev == V.dev && n == 1 && *fence >= 10 && *fence < 12); ready[*fence-10]=0; return VK_SUCCESS;
}
static VkResult vkBeginCommandBuffer(VkCommandBuffer cb,const VkCommandBufferBeginInfo *begin) {
    assert(cb >= 8 && cb < 10 && begin->flags == VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT); return VK_SUCCESS;
}
static void vk_tex_prepare(VkCommandBuffer cb, vkimg_t *im) {
    assert(cb >= 8 && cb < 10 && im->layout == VK_IMAGE_LAYOUT_UNDEFINED);
    ++prepared; im->layout = VK_IMAGE_LAYOUT_GENERAL;
}
static void vkCmdPipelineBarrier(VkCommandBuffer cb,unsigned from,unsigned to,unsigned flags,
    unsigned count,const VkMemoryBarrier *barrier,unsigned nbuf,const void *buf,unsigned nimg,const void *img) {
    assert(cb >= 8 && cb < 10 && !flags && count == 1 && !nbuf && !buf && !nimg && !img);
    if(from == VK_PIPELINE_STAGE_HOST_BIT){
        assert(to == VK_PIPELINE_STAGE_TRANSFER_BIT && barrier->srcAccessMask == VK_ACCESS_HOST_WRITE_BIT);
        assert(barrier->dstAccessMask == VK_ACCESS_TRANSFER_READ_BIT);
    }else{
        assert(auditing && from == VK_PIPELINE_STAGE_TRANSFER_BIT && to == VK_PIPELINE_STAGE_HOST_BIT);
        assert(barrier->srcAccessMask == VK_ACCESS_TRANSFER_WRITE_BIT && barrier->dstAccessMask == VK_ACCESS_HOST_READ_BIT);
    }
    ++barriers;
}
static void vkCmdCopyBufferToImage(VkCommandBuffer cb,VkBuffer buf,unsigned img,unsigned layout,
    unsigned count,const VkBufferImageCopy *copy) {
    assert(cb >= 8 && cb < 10 && buf == cb - 5 && img >= 7 && img < 20 && layout == VK_IMAGE_LAYOUT_GENERAL && count == 1);
    assert(!copy->bufferOffset && copy->imageSubresource.aspect == VK_IMAGE_ASPECT_COLOR_BIT);
    assert(!copy->imageSubresource.mip && !copy->imageSubresource.layer && copy->imageSubresource.layers == 1);
    assert(copy->imageExtent.width == 4 && copy->imageExtent.height == 3 && copy->imageExtent.depth == 1);
    assert(prepared == copy_count + clear_count + 1);
    memcpy(image_bytes,stage[buf-3],48);
    if(auditing)memset(stage[buf-3],0x33,48); // the audit must actually recover the written bytes
    ++copy_count;
}
static void vkCmdCopyImageToBuffer(VkCommandBuffer cb,unsigned img,unsigned layout,VkBuffer buf,unsigned count,const VkBufferImageCopy *copy){
    assert(auditing && cb>=8 && cb<10 && img>=7 && img<20 && layout==VK_IMAGE_LAYOUT_GENERAL && buf==cb-5 && count==1 && !copy->bufferOffset);
    memcpy(stage[buf-3],image_bytes,48);++readback_count;
}
static void vkCmdClearDepthStencilImage(VkCommandBuffer cb,unsigned img,unsigned layout,const VkClearDepthStencilValue *value,unsigned count,const VkImageSubresourceRange *range){
    assert(cb>=8 && cb<10 && img==20 && layout==VK_IMAGE_LAYOUT_GENERAL && count==1);
    assert(value->depth==0.25f && value->stencil==0 && range->aspectMask==VK_IMAGE_ASPECT_DEPTH_BIT && !range->baseMipLevel && range->levelCount==1 && !range->baseArrayLayer && range->layerCount==1);
    ++clear_count;
}
static void vk_img_barrier_all(VkCommandBuffer cb) { assert(cb >= 8 && cb < 10); ++barriers; }
static VkResult vkEndCommandBuffer(VkCommandBuffer cb) { assert(cb >= 8 && cb < 10); return VK_SUCCESS; }
static VkResult vkQueueSubmit(int q,unsigned count,const VkSubmitInfo *submit,VkFence fence) {
    assert(q == V.q && count == 1 && submit->commandBufferCount == 1 && *submit->pCommandBuffers == fence - 2);
    assert(!ready[fence - 10] && !image_restore_ring[fence - 10].im && copy_count + clear_count == submits + 1);
    ++submits; return VK_SUCCESS;
}
static void image_file_adopt_image(vkimg_t *im,vkimg_t *fresh){im->img=fresh->img;im->layout=fresh->layout;}
''' + io + size + complete + take + restore + clear + r'''
int main(void) {
    vkimg_t im = {.samples=1,.levels=1,.layers=1,.d=1,.w=4,.h=3,.aspect=VK_IMAGE_ASPECT_COLOR_BIT,
        .layout=VK_IMAGE_LAYOUT_UNDEFINED,.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT,.img=7,
        .file_offset=12,.file_bytes=48};
    image_restore_timing timing = {0};
    unsetenv("DM_VK_IMAGE_RESTORE_QUEUED"); sub_open = 1;
    assert(!image_file_restore_queued(&im, &timing));
    setenv("DM_VK_IMAGE_RESTORE_QUEUED", "1", 1); sub_open = 0;
    assert(!image_file_restore_queued(&im, &timing)); sub_open = 1;
    im.layers = 2; assert(!image_file_restore_queued(&im, &timing)); im.layers = 1;
    im.file_bytes = 47; assert(!image_file_restore_queued(&im, &timing)); im.file_bytes = 48;
    im.aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    assert(!image_file_restore_queued(&im, &timing)); im.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    im.layout = VK_IMAGE_LAYOUT_GENERAL; assert(!image_file_restore_queued(&im, &timing)); im.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    format.bpb = 3; assert(!image_file_restore_queued(&im, &timing)); format.bpb = 4;
    assert(!submits && !copy_count && !timing.queued);
    FILE *file = tmpfile(); assert(file); g_if_fd = fileno(file);
    uint8_t input[180]; for (unsigned i = 0; i < sizeof input; ++i) input[i] = (uint8_t)(i * 7);
    assert(write(g_if_fd, input, sizeof input) == sizeof input);
    memset(stage, 0xa5, sizeof stage);
    vkimg_t im2=im, im3=im; im2.img=8; im2.file_offset=60; im3.img=9; im3.file_offset=108;
    assert(image_file_restore_queued(&im, &timing));
    assert(im.layout == VK_IMAGE_LAYOUT_GENERAL && image_restore_ring[0].im == &im && !wait_count);
    assert(timing.queued && timing.transfers == 1 && timing.read_ns && timing.enqueue_ns);
    assert(!timing.transfer_ns && !timing.snapshot_ns && !timing.ring_wait_ns);
    assert(!memcmp(stage[0], input + 12, 48));
    timing = (image_restore_timing){0};
    assert(image_file_restore_queued(&im2, &timing));
    assert(image_restore_ring[1].im == &im2 && !wait_count && !timing.ring_wait_ns);
    assert(!memcmp(stage[1], input + 60, 48) && !memcmp(stage[0], input + 12, 48));
    timing = (image_restore_timing){0};
    assert(image_file_restore_queued(&im3, &timing));
    assert(wait_count == 1 && timing.ring_wait_ns && image_restore_ring[0].im == &im3);
    assert(!memcmp(stage[0], input + 108, 48) && !memcmp(stage[1], input + 60, 48));
    for (unsigned slot = 0; slot < 2; ++slot) for (unsigned i = 48; i < sizeof stage[slot]; ++i) assert(stage[slot][i] == 0xa5);
    image_restore_finish(&im); assert(wait_count == 1);
    image_restore_finish(&im2); assert(wait_count == 2 && !image_restore_ring[1].im);
    ready[0] = 1;
    image_restore_finish(&im3); assert(wait_count == 2 && !image_restore_ring[0].im);
    assert(prepared == 3 && submits == 3 && copy_count == 3 && barriers == 6);
    auditing=1;setenv("DM_VK_IMAGE_RESTORE_AUDIT","1",1);
    for(unsigned i=0;i<4;i++){
        vkimg_t a=im;a.layout=VK_IMAGE_LAYOUT_UNDEFINED;a.img=10+i;
        timing=(image_restore_timing){0};
        assert(image_file_restore_queued(&a,&timing) && timing.audit && timing.transfer_ns && timing.queued);
        assert(!image_restore_ring[0].im && !image_restore_ring[1].im);
        assert(readback_count==(int)i+1);
    }
    auditing=0;
    vkimg_t a=im;a.layout=VK_IMAGE_LAYOUT_UNDEFINED;a.img=14;
    timing=(image_restore_timing){0};
    assert(image_file_restore_queued(&a,&timing) && !timing.audit && readback_count==4);
    image_restore_finish(&a);
    vkimg_t depth=im;depth.aspect=VK_IMAGE_ASPECT_DEPTH_BIT;depth.file_paged=1;
    vkimg_t fresh={.img=20,.layout=VK_IMAGE_LAYOUT_UNDEFINED};
    g_if_paged=depth.file_bytes;
    image_restore_slot *slot=image_restore_take(NULL);
    assert(slot);
    uint8_t before[128];memcpy(before,slot->map,sizeof before);
    image_file_clear_depth(&depth,&fresh,slot,0.25f);
    assert(!depth.file_paged && !g_if_paged && g_if_cleared_count==1 && g_if_cleared_bytes==depth.file_bytes);
    assert(slot->im==&depth && !memcmp(before,slot->map,sizeof before)); // clear has no staging read/write
    assert(clear_count==1 && submits==copy_count+clear_count);
    image_restore_finish(&depth);
    fclose(file);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'restore.c', Path(d) / 'restore'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', '-pthread', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_saved_image_waits_longer_each_time(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_image_file.inc').read_text()
        idle = src[src.index('static int image_file_idle('):src.index('static void image_file_trim(')]
        self.assertIn('if (im->file_saves < 3) im->file_saves++;', src)   # the shifts below stay in range
        code = r'''
#include <assert.h>
#include <stdint.h>
typedef struct { uint64_t used,touch_ns; int file_saves; } vkimg_t;
static uint64_t g_tex_frame;
''' + idle + r'''
int main(void){
    const uint64_t s=1000000000ull;
    for(int saves=0;saves<=3;saves++){
        vkimg_t im={.used=100,.touch_ns=0,.file_saves=saves};uint64_t presents=60ull<<2*saves;
        g_tex_frame=100+presents-1;assert(!image_file_idle(&im,0));
        g_tex_frame=100+presents;assert(image_file_idle(&im,0));
        g_tex_frame=101;im.touch_ns=10*s;   // few presents (a loading screen): the clock decides
        assert(!image_file_idle(&im,10*s+(5*s<<2*saves)-1));assert(image_file_idle(&im,10*s+(5*s<<2*saves)));
        assert(!image_file_idle(&im,9*s));
    }
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'idle.c', Path(d) / 'idle'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_image_written_over_later_is_superseded(self):
        src = (ROOT / 'nxnative/dm/android/gfx_vk_tex.c').read_text()
        at = src.index('static int image_superseded(')
        rule = src[at:src.index('extern uint64_t g_tex_frame;', at)]
        self.assertIn('if(im)im->wseq=++g_wseq;', src)   # every GPU write is ordered, not only attachments
        code = r'''
#include <assert.h>
#include <stdint.h>
typedef struct vkimg { struct vkimg *ovl[8]; int novl; uint64_t wseq; } vkimg_t;
''' + rule + r'''
int main(void){
    vkimg_t a={.wseq=5},b={.wseq=3};a.ovl[0]=&b;a.novl=1;b.ovl[0]=&a;b.novl=1;
    assert(!image_superseded(&a) && image_superseded(&b));   // b was written before a, over some of the same memory
    b.wseq=9;assert(image_superseded(&a) && !image_superseded(&b));
    vkimg_t alone={.wseq=1};assert(!image_superseded(&alone));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 'over.c', Path(d) / 'over'
            c.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
