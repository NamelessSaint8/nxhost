"""The Android stand-in for NVN2's DLSS (gfx_vk_exec.c dlss): which history a frame reads, when there is none, and when the frame is scaled by itself."""
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'
SOURCE = (DM / 'android/gfx_vk_exec.c').read_text()
SHADERS = [(DM / 'android/shaders' / n).read_text() for n in ('dlss_temporal.comp', 'dlss_dots.comp')]

HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan_core.h>
enum { NVN_TEXTURE_TARGET_2D = 1, NVN_TEXTURE_FLAGS_LINEAR = 2, NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET = 4, NVN_COPY_FLAGS_LINEAR_FILTER_BIT = 1 };
typedef struct { struct { int target, format, samples; uint32_t width, height, flags; } d; } tex_t;
typedef struct { VkImage img; VkFormat fmt; } vkimg_t; typedef struct view_t view_t;
typedef struct { int xoffset, yoffset, zoffset, width, height, depth; } region;
typedef struct { const tex_t *src, *dst; region sr, dr; uint32_t flags; } p_copy_t2t;
@P_DLSS@
#define H(T, n) ((T)(uintptr_t)(n))
static struct { VkDevice dev; VkPhysicalDevice pd; } V;
static const uint32_t dlss_temporal_comp_spv[1], dlss_dots_comp_spv[2];
static uintptr_t handles = 1000; static int created, freed, spatial, dispatches, blits, marked; static uint32_t groups[2], dot_groups[2];
static struct { int32_t color_base[2], in_size[2], out_size[2], motion_base[2], motion_size[2], depth_base[2]; float jitter[2], motion_jitter[2], motion_scale[2], exposure, history_valid, dots; } k;
static VkImageView bound[8]; static VkImage view_of[4096], blitted; static VkImageBlit blit; static VkPipeline pipeline;
#define VKCHK(x) assert((x) == VK_SUCCESS)
#define VKRED_ONCE(id, ...) ((void)0)
static void VKLOG(const char *f, ...) {}
static vkimg_t images[8]; static int nimages; static const tex_t *textures[8];
static vkimg_t *vk_tex(const tex_t *t) { for (int i = 0; i < nimages; i++) if (textures[i] == t) return &images[i]; textures[nimages] = t; images[nimages] = (vkimg_t){H(VkImage, 10 + nimages), 1}; return &images[nimages++]; }
static VkImageView vk_tex_view(const tex_t *t, const view_t *v, int dim, int arrayed, int purpose, vkimg_t **im) { assert(!v && dim == 1 && !arrayed && !purpose); *im = vk_tex(t); return H(VkImageView, (uintptr_t)(*im)->img); }
static VkCommandBuffer vk_cmd(void) { return NULL; }
static void vk_tex_prepare(VkCommandBuffer cb, vkimg_t *im) { assert(im); } static void vk_img_barrier_all(VkCommandBuffer cb) {} static void vk_end_pass_land(void) {}
static void vk_tex_mark_gpu_write(vkimg_t *im) { assert(im); } static void vk_tex_wrote(vkimg_t *im, const tex_t *t, int how, const char *d) {}
static void copy_t2t(const p_copy_t2t *c) { spatial++; }
static uint32_t vk_mem_type(uint32_t b, VkMemoryPropertyFlags w, VkMemoryPropertyFlags a) { return 0; }
static VkResult vk_memory_allocate(VkDevice d, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *a, VkDeviceMemory *m) { *m = H(VkDeviceMemory, ++handles); return 0; }
static void vk_defer_free_view(VkImageView v) {} static void vk_defer_free_image(VkImage i, VkDeviceMemory m) { freed++; }
static VkDescriptorSet vk_alloc_set(VkDescriptorSetLayout l) { return H(VkDescriptorSet, 1); }
void vk_dsl_register(VkDescriptorSetLayout l, const VkDescriptorSetLayoutBinding *b, uint32_t n) { assert(n == 8 && b[5].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && b[6].descriptorType == b[5].descriptorType && b[7].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE); }
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice d, VkFormat f, VkFormatProperties *p) { memset(p, 0, sizeof *p); p->optimalTilingFeatures = f ? VK_FORMAT_FEATURE_BLIT_DST_BIT : 0; }
VkResult vkCreateImage(VkDevice d, const VkImageCreateInfo *i, const VkAllocationCallbacks *a, VkImage *o) { created++; *o = H(VkImage, ++handles); return 0; }
void vkGetImageMemoryRequirements(VkDevice d, VkImage i, VkMemoryRequirements *r) { *r = (VkMemoryRequirements){1, 1, 1}; }
VkResult vkBindImageMemory(VkDevice d, VkImage i, VkDeviceMemory m, VkDeviceSize o) { return 0; }
VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *i, const VkAllocationCallbacks *a, VkImageView *o) { *o = H(VkImageView, ++handles); view_of[handles] = i->image; return 0; }
void vkCmdPipelineBarrier(VkCommandBuffer c, VkPipelineStageFlags s, VkPipelineStageFlags t, VkDependencyFlags f, uint32_t a, const VkMemoryBarrier *b, uint32_t d, const VkBufferMemoryBarrier *e, uint32_t g, const VkImageMemoryBarrier *h) {}
VkResult vkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkDescriptorSetLayout *o) { *o = H(VkDescriptorSetLayout, 1); return 0; }
VkResult vkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkPipelineLayout *o) { assert(i->pPushConstantRanges->size == sizeof k); *o = H(VkPipelineLayout, 1); return 0; }
VkResult vkCreateSampler(VkDevice d, const VkSamplerCreateInfo *i, const VkAllocationCallbacks *a, VkSampler *o) { assert(i->magFilter == VK_FILTER_LINEAR && i->addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE); *o = H(VkSampler, 1); return 0; }
VkResult vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *a, VkShaderModule *o) { *o = H(VkShaderModule, i->codeSize); return 0; }
void vkDestroyShaderModule(VkDevice d, VkShaderModule m, const VkAllocationCallbacks *a) {}
VkResult vkCreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o) { *o = H(VkPipeline, (uintptr_t)i->stage.module); return 0; }   // (the shader's size: 4 dlss_temporal.comp, 8 dlss_dots.comp)
void vkUpdateDescriptorSets(VkDevice d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t m, const VkCopyDescriptorSet *c) { assert(n == 8); for (uint32_t i = 0; i < n; i++) { assert(w[i].dstBinding == i && w[i].pImageInfo->imageView); bound[i] = w[i].pImageInfo->imageView; } }
void vkCmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint b, VkPipeline p) { pipeline = p; }
void vkCmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t f, uint32_t n, const VkDescriptorSet *s, uint32_t m, const uint32_t *o) {}
void vkCmdPushConstants(VkCommandBuffer c, VkPipelineLayout l, VkShaderStageFlags s, uint32_t o, uint32_t n, const void *p) { assert(n == sizeof k); memcpy(&k, p, n); }
// The dots are marked before the frame that reads them is resolved
void vkCmdDispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) {
    if (pipeline == H(VkPipeline, 8)) { assert(marked++ == dispatches && k.dots > 0); dot_groups[0] = x; dot_groups[1] = y; return; }
    assert(pipeline == H(VkPipeline, 4) && marked == (k.dots > 0 ? dispatches + 1 : dispatches)); marked = ++dispatches; groups[0] = x; groups[1] = y;
}
void vkCmdBlitImage(VkCommandBuffer c, VkImage s, VkImageLayout a, VkImage d, VkImageLayout b, uint32_t n, const VkImageBlit *r, VkFilter f) { assert(s == view_of[(uintptr_t)bound[4]]); blits++; blitted = d; blit = *r; }
'''

MAIN = r'''
static VkImageView wrote;
static int temporal(const p_dlss *c) { int s = spatial, d = dispatches, b = blits; dlss(c); assert(dispatches - d == blits - b && dispatches - d + spatial - s == 1); wrote = bound[3]; return dispatches - d; }
int main(void) {
    tex_t in = {{1, 1, 1, 640, 360, 0}}, motion = {{1, 1, 1, 1280, 720, 0}}, small = {{1, 1, 1, 640, 360, 0}}, out = {{1, 1, 1, 1280, 720, 0}}, big = {{1, 1, 1, 1920, 1080, 0}};
    p_dlss c = {.tex = {[DLSS_COLOR] = &in, [DLSS_MOTION] = &motion, [DLSS_OUTPUT] = &out}, .net = 7, .iw = 640, .ih = 360, .ow = 1280, .oh = 720, .mv = {1, 1}, .jitter = {.25f, -.5f}, .pre_exposure = 2, .flags = 8};
    // The first frame has no history. The next reads what it wrote, at this frame's exposure
    assert(temporal(&c) && !k.history_valid && created == 4 && groups[0] == 160 && groups[1] == 90 && blitted == vk_tex(&out)->img);
    assert(k.in_size[0] == 640 && k.out_size[1] == 720 && k.motion_size[0] == 1280 && k.jitter[1] == -.5f && !k.motion_jitter[0] && !k.motion_jitter[1]);
    VkImageView last = wrote; c.pre_exposure = 3;
    assert(temporal(&c) && k.history_valid == 1 && k.exposure == 1.5f && bound[2] == last && bound[3] != last && created == 4);
    last = wrote; assert(temporal(&c) && bound[2] == last && bound[3] != last && k.exposure == 1);
    // A reset, another network in between, another output size
    c.reset = 1; assert(temporal(&c) && !k.history_valid); c.reset = 0; assert(temporal(&c) && k.history_valid); last = wrote;
    c.net = 8; assert(temporal(&c) && !k.history_valid && created == 8); c.net = 7; assert(temporal(&c) && k.history_valid && bound[2] == last);
    c.tex[DLSS_OUTPUT] = &big; c.ow = 1920; c.oh = 1080; c.base[DLSS_OUTPUT][0] = 1; assert(!temporal(&c));   // outside its texture: scaled by itself
    c.base[DLSS_OUTPUT][0] = 0; c.ow = 960; c.oh = 540; c.base[DLSS_OUTPUT][0] = 960; assert(temporal(&c) && !k.history_valid && freed == 4 && blit.dstOffsets[0].x == 960 && blit.dstOffsets[1].x == 1920 && !blit.srcOffsets[0].x);
    c.base[DLSS_OUTPUT][0] = 0; c.tex[DLSS_OUTPUT] = &out; c.ow = 1280; c.oh = 720; assert(temporal(&c) && !k.history_valid); assert(temporal(&c) && k.history_valid);
    // Motion vectors at the input's size carry its jitter: by the network's flag or by their texture's size
    c.flags |= 2; assert(temporal(&c) && k.motion_size[0] == 640 && k.motion_jitter[0] == .25f); c.flags &= ~2u;
    c.tex[DLSS_MOTION] = &small; assert(temporal(&c) && k.motion_size[1] == 360 && k.motion_jitter[1] == -.5f);
    // A frame scaled by itself leaves a hole: this network's history ends, another's stays
    c.tex[DLSS_MOTION] = NULL; assert(!temporal(&c)); c.tex[DLSS_MOTION] = &motion; assert(temporal(&c) && !k.history_valid);
    c.net = 8; assert(temporal(&c) && k.history_valid); c.net = 7;
    setenv("DM_VK_DLSS", "0", 1); assert(!temporal(&c)); unsetenv("DM_VK_DLSS"); assert(temporal(&c) && !k.history_valid);
    vk_tex(&out)->fmt = 0; assert(!temporal(&c)); vk_tex(&out)->fmt = 1;   // a format no blit can write
    // A fifth network takes the place of the one unused for longest (8)
    int n = created; for (uint64_t i = 20; i < 22; i++) { c.net = i; assert(temporal(&c) && !k.history_valid); }
    c.net = 7; assert(temporal(&c) && !k.history_valid); assert(temporal(&c) && k.history_valid && created == n + 8);
    c.net = 30; assert(temporal(&c) && !k.history_valid && created == n + 8); c.net = 8; assert(temporal(&c) && !k.history_valid);
    // The dot patterns are marked from a depth that covers the input, into an image of the history that the frame then samples. Without one the colour stands in, unread
    tex_t depth = {{1, 130, 1, 641, 360, 0}}, layers = {{1, 130, 4, 641, 360, 0}};
    assert(!k.dots && !dot_groups[0] && bound[6] == bound[0] && bound[5] == bound[7] && bound[5] != bound[2] && bound[5] != bound[3] && bound[5] != bound[4]);
    c.tex[DLSS_DEPTH] = &depth; c.base[DLSS_DEPTH][0] = 1;
    assert(temporal(&c) && k.dots == 0.001f && k.depth_base[0] == 1 && !k.depth_base[1] && dot_groups[0] == 80 && dot_groups[1] == 45 && bound[6] == H(VkImageView, (uintptr_t)vk_tex(&depth)->img) && bound[5] == bound[7]);
    setenv("DM_VK_DLSS_DOTS", "0.0005", 1); assert(temporal(&c) && k.dots == 0.0005f); setenv("DM_VK_DLSS_DOTS", "0", 1); assert(temporal(&c) && !k.dots && bound[6] == bound[0]); unsetenv("DM_VK_DLSS_DOTS");
    c.base[DLSS_DEPTH][0] = 2; assert(temporal(&c) && !k.dots); c.base[DLSS_DEPTH][0] = 1;   // it does not cover the input
    c.tex[DLSS_DEPTH] = &layers; assert(temporal(&c) && !k.dots); c.tex[DLSS_DEPTH] = &depth; assert(temporal(&c) && k.dots && k.history_valid);
    c.iw = 1281; assert(!temporal(&c)); in.d.width = motion.d.width = 1281; c.tex[DLSS_DEPTH] = &motion; c.base[DLSS_DEPTH][0] = 0; assert(temporal(&c) && !k.dots && k.in_size[0] == 1281);   // an input larger than the image of the dots
    return 0;
}
'''


class DlssTemporal(unittest.TestCase):
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_history_and_fallbacks(self):
        obj = (DM / 'gfx/nvn/nvn_obj.h').read_text()
        params = obj[obj.index('enum { DLSS_COLOR,'):]
        params = params[:params.index('} p_dlss;') + len('} p_dlss;')]
        start = SOURCE.index('#include "dlss_temporal_comp.spv.h"\n') + len('#include "dlss_temporal_comp.spv.h"\n')
        end = SOURCE.index('\n}\n', SOURCE.index('static void dlss(const p_dlss *c) {')) + 3
        with tempfile.TemporaryDirectory() as d:
            src, exe = Path(d) / 't.c', Path(d) / 't'
            src.write_text(HARNESS.replace('@P_DLSS@', params) + SOURCE[start:end] + MAIN)
            r = subprocess.run(['cc', '-std=gnu11', '-w', '-Werror=implicit-function-declaration', f'-I{DM / "third_party/vulkan-headers/include"}', '-o', str(exe), str(src)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)

    def test_push_constants_match_the_shader(self):
        c = re.search(r'struct \{ (int32_t color_base\[2\].*?) \} k = ', SOURCE, re.S).group(1)
        kinds = {('int32_t', '[2]'): 'ivec2', ('float', '[2]'): 'vec2', ('float', ''): 'float'}
        c = [(kinds[t, size], n) for t, names in re.findall(r'(\w+) ([^;]+);?', c) for n, size in re.findall(r'(\w+)(\[2\])?', names)]
        for shader in SHADERS:
            glsl = re.search(r'push_constant\) uniform Frame \{(.*?)\} f;', shader, re.S).group(1)
            glsl = [(t, n.strip()) for t, names in re.findall(r'(\w+) ([\w, ]+);', re.sub(r'//.*', '', glsl)) for n in names.split(',')]
            self.assertEqual(glsl, c)


if __name__ == '__main__':
    unittest.main()
