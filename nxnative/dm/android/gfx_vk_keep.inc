// A picture the chip broke is not shown: the one before it stays. Included by gfx_vk_present.c.
// Adreno's driver repairs a hung chip by itself: the work stands still for 316-343 ms, the pass it hung in is dropped and the rest of the frame runs on. In
// nine recordings of Stellar Blade 106 of 111 such stops left exactly one near-black picture, the first one after the stop. The completion thread sees the
// stop 200 ms in, while the picture's present is still queued behind it, and sets the group count of an indirect dispatch in that present: the picture
// before is copied over the broken one. On every other picture the dispatch has 0 groups. DM_VK_KEEP_PICTURE=0 (live) shows the broken picture.
enum { KEEP_SLOTS = 8, KEEP_FENCES = 16 };
static pthread_mutex_t g_keep_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t ticket, lo, hi; } g_keep_of[KEEP_SLOTS];   // the picture a present slot shows, and the fences of its submissions: (lo, hi]
static VkDispatchIndirectCommand *g_keep_args;                      // one per present slot, in host-coherent memory
static uint64_t g_keep_fence[KEEP_FENCES];                          // by ticket: the last fence when the game presented it
static uint64_t g_keep_stalled, g_keep_last;                        // the last fence that stood still, the last ticket whose picture was replaced
static void keep_check(uint32_t k) {   // under g_keep_mu
    uint64_t t = g_keep_of[k].ticket;
    // never two in a row: were every frame this slow, the screen would stand still for good
    if (!t || g_keep_stalled <= g_keep_of[k].lo || g_keep_stalled > g_keep_of[k].hi || t == g_keep_last || t == g_keep_last + 1) return;
    __atomic_store_n(&g_keep_args[k].z, 1, __ATOMIC_RELEASE); g_keep_last = t;
    VKLOG("[RED] the chip stood still for over 200 ms in picture %llu (fence %llu): the one before is shown again", (unsigned long long)t, (unsigned long long)g_keep_stalled);
}
static void keep_begin(uint32_t k, uint64_t ticket, uint32_t w, uint32_t h) {   // under g_keep_mu, before the slot's submit
    g_keep_args[k] = (VkDispatchIndirectCommand){(w + 7) / 8, (h + 7) / 8, 0};
    g_keep_of[k].ticket = ticket; g_keep_of[k].lo = g_keep_fence[(ticket - 1) % KEEP_FENCES]; g_keep_of[k].hi = g_keep_fence[ticket % KEEP_FENCES];
    keep_check(k);   // the stop may have been seen before the present was recorded
}
static void keep_presented(uint64_t ticket, uint64_t fence) { pthread_mutex_lock(&g_keep_mu); g_keep_fence[ticket % KEEP_FENCES] = fence; pthread_mutex_unlock(&g_keep_mu); }
void vk_keep_stalled(uint64_t fence) {   // the completion thread: this submission has kept the chip for 200 ms
    pthread_mutex_lock(&g_keep_mu); g_keep_stalled = fence;
    for (uint32_t k = 0; k < KEEP_SLOTS; k++) keep_check(k);
    pthread_mutex_unlock(&g_keep_mu);
}
// ---- the copy
#include "present_keep_comp.spv.h"
static struct { VkImage img; uint32_t w, h; } g_keep_prev;   // the picture presented before, in the game's own window texture
static struct { VkDescriptorSetLayout dsl; VkPipelineLayout layout; VkPipeline pipe; VkSampler samp; VkBuffer buf; VkDescriptorSet set[KEEP_SLOTS]; VkImageView view[KEEP_SLOTS][2]; } g_keep;
void vk_keep_forget(VkImage img) { pthread_mutex_lock(&g_keep_mu); if (g_keep_prev.img == img) g_keep_prev.img = VK_NULL_HANDLE; pthread_mutex_unlock(&g_keep_mu); }   // img_drop
static void keep_init(void) {
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}, {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, b}; VKCHK(vkCreateDescriptorSetLayout(V.dev, &li, NULL, &g_keep.dsl));
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &g_keep.dsl, 0, NULL}; VKCHK(vkCreatePipelineLayout(V.dev, &pl, NULL, &g_keep.layout));
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; VKCHK(vkCreateSampler(V.dev, &si, NULL, &g_keep.samp));
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, KEEP_SLOTS}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, KEEP_SLOTS}}; VkDescriptorPool pool;
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, KEEP_SLOTS, 2, ps}; VKCHK(vkCreateDescriptorPool(V.dev, &pi, NULL, &pool));
    for (int i = 0; i < KEEP_SLOTS; i++) { VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &g_keep.dsl}; VKCHK(vkAllocateDescriptorSets(V.dev, &ai, &g_keep.set[i])); }
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, sizeof(VkDispatchIndirectCommand) * KEEP_SLOTS, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &g_keep.buf)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, g_keep.buf, &rq); VkDeviceMemory mem; void *p;
    VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
    VKCHK(vk_memory_allocate(V.dev, &ma, NULL, &mem)); VKCHK(vkBindBufferMemory(V.dev, g_keep.buf, mem, 0)); VKCHK(vkMapMemory(V.dev, mem, 0, VK_WHOLE_SIZE, 0, &p)); g_keep_args = p;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof present_keep_comp_spv, present_keep_comp_spv}; VkShaderModule m; VKCHK(vkCreateShaderModule(V.dev, &mi, NULL, &m));
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = g_keep.layout,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", NULL}};
    VKCHK(vkCreateComputePipelines(V.dev, V.pcache, 1, &ci, NULL, &g_keep.pipe)); vkDestroyShaderModule(V.dev, m, NULL);
}
static VkImageView keep_view(VkImage img) {
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView v; VKCHK(vkCreateImageView(V.dev, &vi, NULL, &v)); return v;
}
// shortcut: 8-bit RGBA window textures only, copied through UNORM views so sRGB bytes stay as they are; add the format of the first game that logs the line below
static int keep_fits(const vkimg_t *im) {
    const VkFormat u = VK_FORMAT_R8G8B8A8_UNORM; const VkImageUsageFlags need = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if ((im->fmt == u || (im->fmt == VK_FORMAT_R8G8B8A8_SRGB && (!im->fixed_fmt || im->fmt2 == u))) && im->samples == 1 && (im->usage & need) == need) return 1;
    VKRED_ONCE(160, "window texture format %d (usage %#x): a picture broken by a chip stop cannot be replaced", im->fmt, im->usage); return 0;
}
// In the present's command buffer, behind its first full barrier; the slot's fence is signalled. ticket 0: a redraw of the last picture
// shortcut: a game with only two window textures may already be drawing into the picture before; keep a copy of it when one shows that
static void keep_record(VkCommandBuffer cb, uint32_t k, vkimg_t *im, uint64_t ticket) {
    for (int i = 0; i < 2; i++) if (g_keep.view[k][i]) { vkDestroyImageView(V.dev, g_keep.view[k][i], NULL); g_keep.view[k][i] = VK_NULL_HANDLE; }
    const char *e = getenv("DM_VK_KEEP_PICTURE");
    pthread_mutex_lock(&g_keep_mu);
    g_keep_of[k].ticket = 0;
    if (ticket) {
        int fits = keep_fits(im); typeof(g_keep_prev) p = g_keep_prev;
        g_keep_prev.img = fits ? im->img : VK_NULL_HANDLE; g_keep_prev.w = im->w; g_keep_prev.h = im->h;
        if (fits && p.img && p.img != im->img && p.w == im->w && p.h == im->h && !(e && !atoi(e))) {
            if (!g_keep.pipe) keep_init();
            g_keep.view[k][0] = keep_view(p.img); g_keep.view[k][1] = keep_view(im->img);
            VkDescriptorImageInfo ii[2] = {{g_keep.samp, g_keep.view[k][0], VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, g_keep.view[k][1], VK_IMAGE_LAYOUT_GENERAL}};
            VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_keep.set[k], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[0]},
                                         {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_keep.set[k], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[1]}};
            vkUpdateDescriptorSets(V.dev, 2, w, 0, NULL);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_keep.pipe);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g_keep.layout, 0, 1, &g_keep.set[k], 0, NULL);
            vkCmdDispatchIndirect(cb, g_keep.buf, k * sizeof(VkDispatchIndirectCommand));   // the count is read when the chip gets here, after the stop
            vk_img_barrier_all(cb);
            keep_begin(k, ticket, im->w, im->h);
        }
    }
    pthread_mutex_unlock(&g_keep_mu);
}
