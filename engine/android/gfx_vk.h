// Android port: the Vulkan backend behind the replay interface of nvn_mtl.h (what nvn_mtl.m implements on Metal).
// Files: gfx_vk_core.c (device, memory pools, submissions, completion), gfx_vk_tex.c (formats, textures, samplers, registration tables),
// gfx_vk_shader.c (shader bundle, modules, layouts), gfx_vk_exec.c (command replay: passes, pipelines, descriptors, draws, copies), gfx_vk_present.c (window, swapchain).
// Version 1 is correct-first: whole-pipeline barriers between passes, full pipelines with a small dynamic state set, descriptor sets per draw.
#pragma once
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include "dm.h"
#include "nvn_obj.h"
#include "nvn_mtl.h"

#define VKLOG(...) LOG("[vk] " __VA_ARGS__)
#define VKRED_ONCE(id, ...) do { static int once_##id; if (!once_##id++) LOG("[RED] [vk] " __VA_ARGS__); } while (0)
#define VKCHK(x) do { VkResult r_ = (x); if (r_ < 0) die("[vk] %s failed: %d", #x, r_); } while (0)

// ---- Vulkan entry points (loaded from libvulkan.so) ----
#define VK_FNS(X) \
    X(vkCreateInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceFeatures2) \
    X(vkGetPhysicalDeviceExternalBufferProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr) \
    X(vkEnumerateDeviceExtensionProperties) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkCreateAndroidSurfaceKHR) X(vkDestroySurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR)
#define VK_DEV_FNS(X) \
    X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkBindImageMemory) X(vkGetBufferMemoryRequirements) X(vkGetBufferMemoryRequirements2) X(vkGetBufferDeviceAddress) \
    X(vkGetImageMemoryRequirements) X(vkCreateImage) X(vkDestroyImage) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler) X(vkDestroySampler) X(vkMapMemory) X(vkUnmapMemory) \
    X(vkCreateCommandPool) X(vkResetCommandPool) X(vkResetCommandBuffer) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkDeviceWaitIdle) \
    X(vkCreateSemaphore) X(vkWaitSemaphores) X(vkGetSemaphoreCounterValue) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkDestroyFence) \
    X(vkCmdPipelineBarrier) X(vkCmdCopyBuffer) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkCmdFillBuffer) X(vkCmdUpdateBuffer) \
    X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCmdClearAttachments) X(vkCmdResolveImage) \
    X(vkCreateRenderPass) X(vkCreateRenderPass2) X(vkDestroyRenderPass) X(vkGetRenderAreaGranularity) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) \
    X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetBlendConstants) X(vkCmdSetStencilReference) X(vkCmdSetStencilCompareMask) X(vkCmdSetStencilWriteMask) \
    X(vkCmdSetDepthBias) X(vkCmdSetLineWidth) X(vkCmdDraw) X(vkCmdPushConstants) X(vkCmdDrawIndexed) X(vkCmdDrawIndirect) X(vkCmdDrawIndexedIndirect) X(vkCmdDrawIndirectCount) X(vkCmdDrawIndexedIndirectCount) X(vkCmdDispatch) X(vkCmdDispatchIndirect) \
    X(vkCmdBindVertexBuffers2) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateComputePipelines) X(vkCreatePipelineCache) \
    X(vkGetPipelineCacheData) X(vkCreateDescriptorPool) X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreateBufferView) X(vkDestroyBufferView) X(vkGetAndroidHardwareBufferPropertiesANDROID) \
    X(vkCreateQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCmdBeginQuery) X(vkCmdEndQuery) \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) \
    X(vkCmdBindTransformFeedbackBuffersEXT) X(vkCmdBeginTransformFeedbackEXT) X(vkCmdEndTransformFeedbackEXT) \
    X(vkGetRefreshCycleDurationGOOGLE) X(vkGetPastPresentationTimingGOOGLE) X(vkCmdDrawMeshTasksEXT) X(vkCmdDrawMeshTasksIndirectEXT)
#define VK_DECL(f) extern PFN_##f f;
VK_FNS(VK_DECL) VK_DEV_FNS(VK_DECL)

// ---- device ----
typedef struct {
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qf;
    VkPhysicalDeviceProperties props; VkPhysicalDeviceMemoryProperties mem;
    VkPipelineCache pcache;
    int has_bc, has_astc, has_gs, has_depth_clip_ctl, has_custom_border, has_robust2, has_xfb, has_imageless, has_dtiming, has_dynrender, has_gpl, has_cache_feedback;
    int has_coarse_fragment, has_npu_dma, has_npu_storage;
    float max_aniso;
    int has_task, has_mesh, has_tess;
    int has_indirect_count, has_bda, has_precise_occ, has_shadow_pool, robust_storage_bounds;
    VkPhysicalDeviceMeshShaderPropertiesEXT mesh;
} vkdev_t;
extern vkdev_t V;
uint32_t vk_mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid);
void vk_init(void);   // once, from mtl_init or the first use
int vk_npu_mode_requested(void); // modes that may execute Hexagon reconstruction
void vk_npu_prewarm(void); // optional FastRPC/model initialization before guest allocations
int vk_compact_dirty_pools(int at_present);

// ---- memory pools (gfx_vk_core.c): the guest's pool memory is GPU memory (AHardwareBuffer mapped over it) ----
typedef struct { uint64_t lo, hi; VkBuffer buf; VkDeviceMemory mem; void *ahb; int zero_copy; uint8_t *shadow; uint64_t serial, base, end; int flags, synced, cpu_file, lazy; uint32_t gpu_used, linear_gpu_aliases; uint64_t stamp, stamp0; const void *span; } vkpool_t;   // serial: unique per pool made (caches of views over a pool's buffer key on it); [base, end): the game's pool, of which [lo, hi) is one chunk (ZC_CHUNK); flags: the NVN pool's (vk_pool_set_flags); synced, stamp, stamp0, span: a copied pool's incremental sync
VkBuffer vk_pool_buffer(vkpool_t *pool);
VkBuffer vk_pool_sparse_buffer(vkpool_t *pool);
void vk_pool_add_flags(const void *memory, uint64_t size, int flags);
vkpool_t *vk_pool_of(uint64_t addr, uint64_t len);   // the pool containing [addr, addr+len), NULL if none
int vk_gpu_wrote_open(uint64_t a, uint64_t n);   // a GPU write recorded in the open submission overlaps [a, a+n) (gfx_vk_core.c)
int vk_pool_cpu_exact(const vkpool_t *p, uint64_t a, uint64_t n);   // a CPU read of [a, a+n) sees what the GPU would read now (gfx_vk_core.c)
int vk_pool_sparse_cpu_exact(const vkpool_t *p, uint64_t a, uint64_t n);
int vk_ubd_plain(uint64_t a, uint64_t n);   // vk_ubd_read of [a, a+n) would be memory unchanged (no deferred or in-flight update over it)
vkpool_t *vk_pool_of_buffer(VkBuffer buffer); // diagnostics: registered pool backing this exact buffer, NULL for scratch
int vk_buf_at(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off);   // GPU buffer + offset of a pool address range
int vk_indirect_buf_at(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off);
// Pools that could not be made zero-copy keep a GPU copy refreshed before each submission (vk_pools_sync, called from mtl_sub_commit)
void vk_pools_sync(VkCommandBuffer cb);
#define VK_GMEM_WIDE_ENTRIES (2 * DMSH_GMEM_MAP_ENTRIES)
#define DMSV_WIDE_GMEM_MAP 16u
#define DMSV_DIRECT_SPARSE_STORE 256u
#define DMSV_BIND_DIRECT_SPARSE_STORE 32u
void vk_gmem_descriptor(int log, unsigned entries, uint64_t key, VkDescriptorBufferInfo *out);
void vk_gmem_finish(void); // complete indirect stores and publish their logged pages before another replay operation reads guest memory
int vk_gmem_coherent(void); // current immutable map contains no copied destination
void vk_gmem_report(uint64_t frame);

// ---- submissions (gfx_vk_core.c) ----
typedef struct vksub vksub_t;
VkCommandBuffer vk_cmd(void);          // the current submission's main command buffer (recording)
void vk_copy_texture_source(const void *address, uint64_t size);
void vk_cmd_sync_host(void);           // submit pending work, wait, and resume recording without publishing NVN completion
uint64_t vk_pace_compile_start(void);  // 0 unless a replay wait could contaminate an open GPU span
void vk_pace_compile_end(uint64_t start);
typedef struct {
    uint64_t raw_frame_plus_one, selected_frame_plus_one, raw_ns, selected_ns;
    unsigned raw_compile_overlap, skipped;
} vk_pace_gpu_sample;
double vk_pace_gpu_ms(vk_pace_gpu_sample *sample);
int vk_occ_enabled(void);
void vk_occ_reset(void);
void vk_occ_unknown(void);             // required guest draw work was omitted
uint32_t vk_occ_begin(VkCommandBuffer cb); // scope only actual NVN graphics commands
void vk_occ_end(VkCommandBuffer cb,uint32_t query);
void vk_occ_end_mesh(VkCommandBuffer cb,uint32_t query,VkBuffer args,VkDeviceSize offset,uint32_t limit);
int vk_occ_counter_value(uint64_t addr,uint64_t *value); // -1 untracked, 0 unknown, 1 known
int vk_occ_counter_tracked(uint64_t addr);
void vk_occ_report(void);
void vk_compute_ts(int end, uint64_t key, uint32_t x, uint32_t y, uint32_t z); // DM_VK_PASS_TIMES includes compute steps
int vk_sub_open(void);                 // a submission is being recorded
VkCommandBuffer vk_upload_cmd(void);   // the current submission's upload command buffer (runs before the main one)
void *vk_scratch(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off);   // host-visible memory that lives until this submission completes
void vk_scratch_gpu(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off);
void vk_scratch_texels(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off);
void vk_scratch_gpu_rewind(void);
const void *vk_scratch_read(VkBuffer buf, VkDeviceSize off, VkDeviceSize n);   // diagnostic: NULL unless the whole range is in this submission's scratch
void vk_scratch_stats(uint64_t *live,uint64_t *peak,uint64_t *released);
void vk_image_heap_stats(uint64_t *reserved,uint64_t *occupied,uint64_t *empty);
uint64_t vk_descriptor_pool_count(void);
void vk_tex_memory_census(void);
void vk_pool_memory_census(void);
void vk_defer_free_buffer(VkBuffer b, VkDeviceMemory m);   // destroyed once the GPU has passed the current submission
void vk_defer_free_image(VkImage i, VkDeviceMemory m);
VkDeviceMemory vk_image_memory(const VkMemoryRequirements *req, uint32_t type, VkDeviceSize *off, void **sub);   // NULL on failure; *sub: a slot of a shared block, or NULL (memory of its own)
void vk_defer_free_image_sub(VkImage i, void *sub);
void vk_free_completed_image(VkImage i,VkDeviceMemory m,void *sub); // Caller proves the image's last-use fence completed
void vk_defer_free_view(VkImageView v);
VkResult vk_memory_allocate_at(VkDevice device, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *callbacks, VkDeviceMemory *memory,const char *site,int line);
#define vk_memory_allocate(...) vk_memory_allocate_at(__VA_ARGS__,__func__,__LINE__)
void vk_memory_free(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *callbacks);
void vk_memory_stats(uint64_t *live, uint64_t *peak, uint64_t *allocations);
void vk_pipeline_cache_save(void);
void vk_pipeline_cache_schedule(void);
void vk_pipeline_cache_compiled(const VkPipelineCreationFeedback *feedback);
void vk_pipeline_cache_feedback_stats(uint64_t *hits, uint64_t *unconfirmed);
void vk_compiler_memory_release(void);   // optional measured reclamation of unused allocator pages
uint64_t vk_memory_size(VkDeviceMemory memory);
void vk_deferred_memory_stats(uint64_t *ready,uint64_t *pending,uint64_t *objects);
void vk_memory_census(void);
void vk_memory_census_request(void);
void vk_fragment_library_stats(uint64_t *created,uint64_t *reused);
void vk_sparse_cpu_poll(void);   // invalidate sampled descriptors when a tracked depth snapshot changes
uint64_t vk_sparse_cpu_epoch(void);
uint64_t nvn_dirty_gpu_count(void);
extern uint64_t g_exec_serial;   // changes where the replay of a submission starts and where it ends (gfx_vk_core.c)
uint64_t vk_dirty_now(void);
// a live switch read in a per-draw path: looked up once per submission
#define VK_LIVE_ENV(name) ({ static const char *live_; static uint64_t live_at_ = ~0ull; if (live_at_ != g_exec_serial) { live_ = getenv(name); live_at_ = g_exec_serial; } live_; })
VkDescriptorSet vk_alloc_set(VkDescriptorSetLayout l);    // from this submission's descriptor pools
uint64_t vk_fence_done(void);   // the highest submission fence the GPU has completed

// ---- formats and textures (gfx_vk_tex.c) ----
typedef struct { VkFormat vk; VkComponentMapping swz; uint8_t kind; uint8_t depth, stencil, compressed, is_int, is_sint, bw, bh, bpb;
                 uint8_t bc, sbw, sbh, sbpb; } vkfmt_t;   // bc: the NVN BC format decompressed into this one, and the guest's block width, height and bytes
const vkfmt_t *vk_fmt(int nvn_format);   // NULL when the format has no Vulkan counterpart on this device
int vk_color_num(VkFormat format);   // attachment numeric type: 0 float, 1 uint, 2 sint
typedef struct vkimg vkimg_t;
struct vkimg {
    uint64_t device_bytes;
    uint64_t file_offset,file_bytes;int file_paged,file_saves;   // file_saves: times saved to the backing file (capped), see image_file_trim
    VkImageUsageFlags usage; VkImageCreateFlags cflags;   // as created (an imageless framebuffer names them)
    VkImage img; VkDeviceMemory mem; void *sub; VkFormat fmt; VkImageViewType vtype; VkImageAspectFlags aspect;
    uint32_t w, h, d, layers, levels, samples; int target, nvn_format;
    VkImageLayout layout;           // version 1 keeps every image in GENERAL after its first use
    int packaged;                   // filled from guest memory (deswizzled upload), re-uploaded when its pages change
    uint64_t initial_cpu_serial;    // initial storage examined once per API object, including command snapshots
    uint64_t pkg_stamp; const void *pkg_span; uint64_t pkg_seen;
    nvn_sparse_run *sparse_runs; size_t sparse_run_count; uint64_t sparse_stamp;
    vkimg_t **sparse_versions, *sparse_prev, *sparse_next;
    uint64_t sparse_revision;
    int sparse_snapshot;
    const uint8_t *pkg_mem; size_t pkg_len; uint64_t pkg_used; int pkg_released;   // its storage, the present it was last drawn at, protection given up (vk_tex_sweep)
    uint64_t used;                  // the present it was last looked up at (vk_tex: evict_overlaps)
    uint64_t fdz_frame;             // depth images: 1 + the present at which a fragment shader that replaces depth last wrote it (gfx_vk_exec.c fdz)
    _Atomic int gpu_w;              // actual GPU destination; read by guest-thread dirty polling as well as replay (lin_copy keeps it until a CPU write)
    int texlogged;                  // DM_VK_TEXLOG has said where its contents came from (one line per image)
    uint64_t lin_stamp; const void *lin_span; const uint8_t *lin_mem; size_t lin_len;   // lin_copy: the storage watched since the GPU wrote it
    uint64_t lin_gen;               // linear textures: the upload command buffer (g_up_gen) that last copied it from its pool (vk_tex: lin_copy)
    uint64_t depth_sub;   // the submission (gfx_vk_exec.c g_set_epoch) whose passes last used it as their depth attachment
    uint64_t depth_cut;   // and the command buffer within it (gfx_vk_exec.c g_cuts)
    int fixed_fmt;   // created with a format list (DM_VK_UBWC): views only in its format or its listed alternate
    VkFormat fmt2;   // with fixed_fmt: the other format of its list, VK_FORMAT_UNDEFINED when the list is its format alone
    VkImageView full;               // a view of the whole image as created
    VkBufferView tbuf;              // buffer textures: a texel buffer view of the pool
    uint64_t last_use,touch_ns;     // last submission fence and monotonic use time
    uint64_t pool; int64_t off, size; int flags;   // its storage (pool, offset, layout size) and NVN texture flags: images over the same memory find each other
    struct vkimg *ovl[8]; int novl;   // the other images over some of the same memory (a texture of another description over it: on the Switch it sees these texels)
    uint64_t wseq, rseen;             // when it was last rendered to (gfx_vk_tex.c g_wseq); the newest overlapping write already reported
};
vkimg_t *vk_tex(const tex_t *t);                                 // the image of a texture object (created, uploaded or refreshed as needed)
int vk_tex_gpu_content(const tex_t *t); // GPU destinations, including sparse versions and overlapping aliases
uint64_t vk_image_ownership_gen(void);   // changes whenever an image's GPU ownership changes or an image is created or dropped (vk_atlas_version)
void vk_tex_mark_gpu_write(vkimg_t *im);
void vk_tex_note_use(vkimg_t *im);
void vk_tex_clear_paged_depth(const tex_t *t,const view_t *v,float depth); // caller has proved a whole depth-only clear
void vk_lrz_forget(vkimg_t *im);                                 // an image is being dropped: the pass code forgets it (gfx_vk_exec.c)
VkImageView vk_tex_view(const tex_t *t, const view_t *v, int dim, int arrayed, int purpose, vkimg_t **img_out);   // 0 sampled, 1 attachment, 2 storage, 3 fully cleared attachment
VkImageView vk_tbuf_rows_view(const tex_t *t, const view_t *v, vkimg_t **img_out);
int vk_tex_view_description(vkimg_t *im, VkImageView view, VkImageViewCreateInfo *out); // diagnostic: exact cached view parameters
void vk_watch(const vkimg_t *im, const char *what);   // DM_VK_WATCH (gfx_vk_exec.c)
void vk_geometry_census_frame(void);   // one-shot direct indexed draw census (gfx_vk_geometry_census.inc)
void vk_tex_wrote(vkimg_t *im, const tex_t *t, int how, const char *detail);   // DM_VK_TEXLOG's write side: 1 attachment, 2 storage image, 3 buffer copy, 4 image copy, 5 clear, 6 writeback
void vk_tex_writeback_linear(vkimg_t *im, const tex_t *t, int from_transfer);
vkimg_t *vk_tex_by_id(int tid, const view_t **view_out, const tex_t **tex_out);   // registered texture ID → image (NULL if none)
void vk_registry_dump(const char *directory);   // registered texture and sampler metadata
VkSampler vk_samp_by_id(int sid);
int vk_samp_parameters(VkSampler sampler, samp_par *out);
int vk_atlas_enabled(void);
void vk_atlas_require(void); // a checked texture-expression binding needs atlas-aware sparse sampling
int vk_atlas_candidate(const tex_t *t);
int vk_atlas_descriptor(const tex_t *t, const view_t *v, VkSampler sampler, VkDescriptorImageInfo *image, VkDescriptorBufferInfo *metadata,int directional);
void vk_atlas_drop_pool(const void *pool);
void vk_atlas_sweep(uint64_t frame);
void vk_atlas_stats(uint64_t *allocated, uint64_t *uploaded, uint64_t *reused, uint64_t *metadata);
uint64_t vk_atlas_version(void);   // changes whenever an atlas descriptor could change for the same texture, view and sampler (key of the setmemo 3 memo)
extern __thread VkFormat vk_view_fmt; extern __thread uint32_t vk_view_layers;   // the format and layer count of the view vk_tex_view last returned on this thread
enum { VK_DUMMY_FLOAT, VK_DUMMY_UINT, VK_DUMMY_DEPTH };
VkImageView vk_dummy_view(int dim, int arrayed, int ms, int storage, int numeric);
VkSampler vk_dummy_sampler(void);
VkSampler vk_dummy_compare_sampler(void);
VkSampler vk_samp_nearest(VkSampler sampler);
VkBufferView vk_dummy_tbuf(int storage);
void vk_defer_free_buffer_view(VkBufferView view);
typedef struct {
    VkBuffer backing, scratch;
    VkBufferCopy copy;
    uint64_t address;
} vk_texel_copy;
VkBufferView vk_tbuf_view(const tex_t *t, int float_view, int storage, vk_texel_copy *unaligned);
void vk_end_pass_land(void);   // vk_end_pass, then the deferred uniform updates land (before copies, dispatches, the submission's end)
void vk_img_barrier_all(VkCommandBuffer cb);   // version 1: one global memory barrier (all images stay in GENERAL)
void vk_tex_prepare(VkCommandBuffer cb, vkimg_t *im);   // first use: transition from UNDEFINED to GENERAL (and upload a packaged texture)

// ---- shaders (gfx_vk_shader.c) ----
enum { RK_SUPPORT, RK_CBUF, RK_C1, RK_DRV, RK_SBUF, RK_UBO_PTR, RK_SBUF_UBO, RK_TEX, RK_TBUF, RK_IMG, RK_IMG_TBUF, RK_TEX_C2A, RK_TEX_UBO, RK_TBUF_UBO, RK_IMG_UBO, RK_ATLAS, RK_WORKGROUP, RK_GMEM_MAP, RK_GMEM_LOG, RK_TEX_EXPR, RK_SHADOW_MAP, RK_SHADOW_IMAGES, RK_SHADOW_SAMPLERS, RK_SBUF_PUSH, RK_UNKNOWN = 255 };
enum { RD_UBO, RD_SSBO, RD_SAMPLED, RD_STORAGE, RD_TBUF, RD_STORAGE_TBUF, RD_IMAGE, RD_SAMPLER };
enum { RS_NONE, RS_TEX, RS_SLOT, RS_ID, RS_UBO };
// For RK_SBUF_PUSH, positive samp_arg records the minimum byte extent of a
// verified address/u32 length pair. Older records infer only aligned rows.
typedef struct __attribute__((packed)) { uint8_t kind, desc, dim, flags; uint16_t binding, count; int16_t reg; uint8_t samp, fmt; int32_t off, samp_arg; } dmsv_bind;
_Static_assert(sizeof(dmsv_bind) == 20, "dmsv_bind");
// DMSV entry.pad bits: 0 native trailer, 1 NVN2 ABI, 2 fragment atlas metadata v2, 3 workgroup spill ABI, 5 EXP1 handle expressions.
// The native trailer follows bindings + c1 when bit0 is set.
typedef struct { uint32_t version, threads, payload_bytes, shared_bytes, vertices, primitives, primitive_mask, vertex_mask, task_input; } dmsv_mesh;
_Static_assert(sizeof(dmsv_mesh) == 36, "dmsv_mesh");
typedef struct { uint64_t um, im; uint32_t xo; int fd; VkShaderModule mod; uint32_t pm, ou, oi, mi, at; } vkshader_variant;
typedef struct vkshader {
    uint64_t key; int stage,nvn2; uint32_t workgroup_spill; // bytes per group; zero for native shared memory
    VkShaderModule mod;
    VkDescriptorSetLayout dsl; int set;   // the set this stage's bindings were moved to (vertex 0, fragment 1, geometry 2, compute/task 0, mesh 2)
    int nbind; const dmsv_bind *b;
    uint64_t float_storage_texels;      // storage texel buffer bindings declared with a float sample type
    uint64_t compare_arrays;           // c2 bindings declared as depth-comparison image arrays
    int direct_reuse;   // all resources can be reused for consecutive draws in the same pass
    const uint8_t *c1; uint32_t c1_len; VkBuffer c1_buf; VkDeviceSize c1_off;
    const uint8_t *expressions; uint32_t expression_bytes; // EXP1 tapes after c1/native trailer, entry.pad bit5
    const uint8_t *shadow_map; uint32_t shadow_bytes; // PSH1 range-enumeration recipes, entry.pad bit6
    uint32_t local[3];
    dmsv_mesh mesh;
    uint8_t dyn[96]; int ndyn;          // bindings of uniform buffers bound with a dynamic offset (gfx_vk_exec.c stage_set), and their count
    int xfb; uint32_t xfb_stride[4];    // a vertex shader that captures transform feedback (its SPIR-V has the Xfb execution mode), and each buffer's stride
    uint32_t *spv, nspv;                // its SPIR-V as the module was made from it, for the variants below
    struct vkshader *attribute_bridge;  // geometry that supplies a fragment's raw per-vertex inputs
    int bridge_needs_builtins;          // vertex outputs beyond position, forwarded only by native geometry
    uint64_t atlas_specs;              // sampler binding bits whose mode is a pipeline specialization constant
    uint64_t atlas_directional;        // implicit/gradient sampling by image binding number
    vkshader_variant *var; int nvar, capvar;   // variants whose sampled bindings (bit = index in b) of an integer view read uint (um) / int (im) texels,
                                                                                    // that declare the vec4 outputs xo (bit = location) the next stage reads, and (fd) that write gl_FragDepth = gl_FragCoord.z
    int depth_repl;                     // a fragment shader that writes gl_FragDepth (DepthReplacing / DepthGreater / DepthLess)
    int alpha_out;                     // a fragment shader that can take the alpha test: it writes a float vec4 to colour 0
    uint32_t in_locs, out_locs;         // the vec4 (or per-vertex vec4) inputs and outputs it declares, by location
    int setmemo;                        // gfx_vk_exec.c stage_set: 1 its set may be memoized per stage, 3 too and also keyed on vk_atlas_version (it has atlas bindings), 2 not (it reads handles or addresses from uniform buffer memory), 0 not known yet
    int setmemo_tracks_slots;           // reflection describes all of this memo's texture and sampler slot reads
    uint64_t setmemo_tex_slots[4], setmemo_samp_slots[2];
    struct vkshader *coherent; int coherent_checked,raw_writer,cooperative;
    unsigned gmem_entries;
    int direct_sparse_store;
} vkshader_t;
vkshader_t *vk_shader(uint64_t key, int stage);   // NULL when the bundle has no such shader
void vk_shader_lead_trace(const char *event, uint64_t vertex, uint64_t fragment, uint64_t third);
VkShaderModule vk_shader_module(vkshader_t *s, uint64_t um, uint64_t im, uint32_t xo, int fd, uint32_t pm, uint32_t ou, uint32_t oi, int mi, uint32_t at);   // mi: indirect mesh/task push block carries a device address; at: the alpha test function (gfx_vk_spv_alpha.inc)
VkShaderModule vk_shader_compute_module(vkshader_t *s,uint64_t um,uint64_t im,int coherent);
void vk_shader_atlas_info(const vkshader_t *s,uint64_t active,VkSpecializationInfo *info,VkSpecializationMapEntry entries[64],uint32_t values[64]);
void vk_prewarm_stats(uint64_t *processed,uint64_t *total);
VkPipelineLayout vk_pipeline_layout(VkDescriptorSetLayout sets[5], int nsets, int mesh, int atest);   // atest: with the alpha test's reference as a push constant of the fragment stage
enum { VK_ALPHA_PUSH_OFFSET = 8 };
void vk_shaders_open(const char *path);
VkBuffer vk_support_buffer(void);
VkBuffer vk_zero_buffer(void);

// ---- replay (gfx_vk_exec.c) ----
void vk_exec_reset(void);   // per submission
void vk_pixel_history_finish(void); // bounded diagnostic; also flushable by synthetic replay
void vk_end_pass(void);     // close an open render pass

// ---- presentation (gfx_vk_present.c) ----
void vk_present_init(void);
uint64_t vk_present(const tex_t *t, double period, const int crop[4]);
