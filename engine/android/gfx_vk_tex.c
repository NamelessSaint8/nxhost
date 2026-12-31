// Android port, Vulkan backend: formats, textures, views, samplers and the texture / sampler ID tables (see gfx_vk.h).
//   A texture object's image is found by its storage: textures over the same pool, offset and description share one image (as nvn_mtl.m's storage-sharing
//   table), which is how a render target and the texture a later pass samples it through meet. A packaged texture (packaged layout, CPU-written) is filled
//   from the guest's block-linear bytes (nvn_deswizzle on the CPU into scratch memory, copied in by the upload command buffer) and filled again when the
//   dirty-page tracker saw a write to its pages; any other texture is the GPU's (render targets, images), filled only by GPU work.
//   Version 1 keeps every image in VK_IMAGE_LAYOUT_GENERAL after its first use, ordered by whole-pipeline barriers.
#include "gfx_vk.h"
#include "gfx_vk_image_usage.h"
#include "nvn_tex.h"
#include "../gfx/tex/nvn_deswizzle.h"
#include "../gfx/tex/nvn_bc.h"
#include "nvn_hmap.h"
#include <string.h>
#include <dlfcn.h>
#include <sys/mman.h>

int nvn_dirty_since_span(const void *span, const void *addr, size_t len, uint64_t stamp);
int nvn_flushed(const void *p, uint64_t n);   // hle_nvn.c: whether the CPU published [p, p + n) with nvnMemoryPoolFlushMappedRange
const void *nvn_dirty_span(const void *addr, size_t len);
void nvn_dirty_protect(const void *addr, size_t len); void nvn_dirty_release(const void *addr, size_t len); uint64_t nvn_dirty_released(void); int nvn_dirty_runs(void);
uint64_t nvn_dirty_now(void);
int nvn_sparse_pool(const void *pool);
uint64_t nvn_sparse_mapped_bytes(const void *pool, uint64_t address, uint64_t bytes);
int nvn_sparse_contiguous(const void *pool, uint64_t address, uint64_t bytes, const pool_t **physical, uint64_t *offset);
int nvn_sparse_cpu_readable(const void *pool, uint64_t address, uint64_t bytes);
uint64_t nvn_sparse_gen(void);
uint64_t nvn_sparse_copy(const void *pool, void *dst, uint64_t address, uint64_t bytes);
uint64_t nvn_sparse_copy_zeroed(const void *pool, void *dst, uint64_t address, uint64_t bytes);
int nvn_sparse_since(const void *pool, uint64_t address, uint64_t bytes, uint64_t gen, uint64_t stamp);
void nvn_sparse_protect(const void *pool, uint64_t address, uint64_t bytes);
int nvn_ft_written(const tex_t *t);   // hle_nvn.c: unflushed CPU writes since registration

// ---------------- formats ----------------
enum { K_NONE, K_FLOAT, K_INT, K_SINT };
typedef struct { VkFormat vk; uint8_t noalpha, rb, kind; } fent;
#define F(v) {v, 0, 0, K_FLOAT}
#define FX(v) {v, 1, 0, K_FLOAT}
#define U(v) {v, 0, 0, K_INT}
#define UX(v) {v, 1, 0, K_INT}
#define I(v) {v, 0, 0, K_SINT}
#define IX(v) {v, 1, 0, K_SINT}
static const fent FT[0x9D] = {
    [0x01] = F(VK_FORMAT_R8_UNORM), F(VK_FORMAT_R8_SNORM), U(VK_FORMAT_R8_UINT), I(VK_FORMAT_R8_SINT),
    [0x05] = F(VK_FORMAT_R16_SFLOAT), F(VK_FORMAT_R16_UNORM), F(VK_FORMAT_R16_SNORM), U(VK_FORMAT_R16_UINT), I(VK_FORMAT_R16_SINT),
    [0x0A] = F(VK_FORMAT_R32_SFLOAT), U(VK_FORMAT_R32_UINT), I(VK_FORMAT_R32_SINT),
    [0x0D] = F(VK_FORMAT_R8G8_UNORM), F(VK_FORMAT_R8G8_SNORM), U(VK_FORMAT_R8G8_UINT), I(VK_FORMAT_R8G8_SINT),
    [0x11] = F(VK_FORMAT_R16G16_SFLOAT), F(VK_FORMAT_R16G16_UNORM), F(VK_FORMAT_R16G16_SNORM), U(VK_FORMAT_R16G16_UINT), I(VK_FORMAT_R16G16_SINT),
    [0x16] = F(VK_FORMAT_R32G32_SFLOAT), U(VK_FORMAT_R32G32_UINT), I(VK_FORMAT_R32G32_SINT),
    // 0x19-0x24 three-component formats: not sampleable on mobile GPUs (vertex input only, see vk_vertex_format)
    [0x25] = F(VK_FORMAT_R8G8B8A8_UNORM), F(VK_FORMAT_R8G8B8A8_SNORM), U(VK_FORMAT_R8G8B8A8_UINT), I(VK_FORMAT_R8G8B8A8_SINT),
    [0x29] = F(VK_FORMAT_R16G16B16A16_SFLOAT), F(VK_FORMAT_R16G16B16A16_UNORM), F(VK_FORMAT_R16G16B16A16_SNORM), U(VK_FORMAT_R16G16B16A16_UINT), I(VK_FORMAT_R16G16B16A16_SINT),
    [0x2E] = F(VK_FORMAT_R32G32B32A32_SFLOAT), U(VK_FORMAT_R32G32B32A32_UINT), I(VK_FORMAT_R32G32B32A32_SINT),
    [0x31] = U(VK_FORMAT_S8_UINT), F(VK_FORMAT_D16_UNORM), F(VK_FORMAT_X8_D24_UNORM_PACK32), F(VK_FORMAT_D32_SFLOAT), F(VK_FORMAT_D24_UNORM_S8_UINT), F(VK_FORMAT_D32_SFLOAT_S8_UINT),
    [0x37] = FX(VK_FORMAT_R8G8B8A8_SRGB), F(VK_FORMAT_R8G8B8A8_SRGB),
    [0x39] = F(VK_FORMAT_A4B4G4R4_UNORM_PACK16), FX(VK_FORMAT_A1B5G5R5_UNORM_PACK16_KHR), F(VK_FORMAT_A1B5G5R5_UNORM_PACK16_KHR), F(VK_FORMAT_R5G6B5_UNORM_PACK16),
    [0x3D] = F(VK_FORMAT_A2B10G10R10_UNORM_PACK32), U(VK_FORMAT_A2B10G10R10_UINT_PACK32), F(VK_FORMAT_B10G11R11_UFLOAT_PACK32), F(VK_FORMAT_E5B9G9R9_UFLOAT_PACK32),
    [0x41] = F(VK_FORMAT_BC1_RGB_UNORM_BLOCK), F(VK_FORMAT_BC1_RGBA_UNORM_BLOCK), F(VK_FORMAT_BC2_UNORM_BLOCK), F(VK_FORMAT_BC3_UNORM_BLOCK),
             F(VK_FORMAT_BC1_RGB_SRGB_BLOCK), F(VK_FORMAT_BC1_RGBA_SRGB_BLOCK), F(VK_FORMAT_BC2_SRGB_BLOCK), F(VK_FORMAT_BC3_SRGB_BLOCK),
    [0x49] = F(VK_FORMAT_BC4_UNORM_BLOCK), F(VK_FORMAT_BC4_SNORM_BLOCK), F(VK_FORMAT_BC5_UNORM_BLOCK), F(VK_FORMAT_BC5_SNORM_BLOCK),
             F(VK_FORMAT_BC7_UNORM_BLOCK), F(VK_FORMAT_BC7_SRGB_BLOCK), F(VK_FORMAT_BC6H_SFLOAT_BLOCK), F(VK_FORMAT_BC6H_UFLOAT_BLOCK),
    // *_UI2F / *_I2F: integer storage read as float without normalization = Vulkan's scaled formats
    [0x51] = F(VK_FORMAT_R8_USCALED), F(VK_FORMAT_R8_SSCALED), F(VK_FORMAT_R16_USCALED), F(VK_FORMAT_R16_SSCALED), U(VK_FORMAT_R32_UINT), I(VK_FORMAT_R32_SINT),
    [0x57] = F(VK_FORMAT_R8G8_USCALED), F(VK_FORMAT_R8G8_SSCALED), F(VK_FORMAT_R16G16_USCALED), F(VK_FORMAT_R16G16_SSCALED), U(VK_FORMAT_R32G32_UINT), I(VK_FORMAT_R32G32_SINT),
    [0x63] = F(VK_FORMAT_R8G8B8A8_USCALED), F(VK_FORMAT_R8G8B8A8_SSCALED), F(VK_FORMAT_R16G16B16A16_USCALED), F(VK_FORMAT_R16G16B16A16_SSCALED), U(VK_FORMAT_R32G32B32A32_UINT), I(VK_FORMAT_R32G32B32A32_SINT),
    [0x69] = F(VK_FORMAT_A2B10G10R10_SNORM_PACK32), I(VK_FORMAT_A2B10G10R10_SINT_PACK32), F(VK_FORMAT_A2B10G10R10_USCALED_PACK32), F(VK_FORMAT_A2B10G10R10_SSCALED_PACK32),
    [0x6D] = FX(VK_FORMAT_R8G8B8A8_UNORM), FX(VK_FORMAT_R8G8B8A8_SNORM), UX(VK_FORMAT_R8G8B8A8_UINT), IX(VK_FORMAT_R8G8B8A8_SINT),
    [0x71] = FX(VK_FORMAT_R16G16B16A16_SFLOAT), FX(VK_FORMAT_R16G16B16A16_UNORM), FX(VK_FORMAT_R16G16B16A16_SNORM), UX(VK_FORMAT_R16G16B16A16_UINT), IX(VK_FORMAT_R16G16B16A16_SINT),
    [0x76] = FX(VK_FORMAT_R32G32B32A32_SFLOAT), UX(VK_FORMAT_R32G32B32A32_UINT), IX(VK_FORMAT_R32G32B32A32_SINT),
    [0x95] = F(VK_FORMAT_B5G6R5_UNORM_PACK16), FX(VK_FORMAT_A1R5G5B5_UNORM_PACK16), F(VK_FORMAT_A1R5G5B5_UNORM_PACK16), F(VK_FORMAT_R5G5B5A1_UNORM_PACK16),
    [0x99] = FX(VK_FORMAT_B8G8R8A8_UNORM), F(VK_FORMAT_B8G8R8A8_UNORM), FX(VK_FORMAT_B8G8R8A8_SRGB), F(VK_FORMAT_B8G8R8A8_SRGB),
};
static vkfmt_t g_fmt[0x9D]; static uint8_t g_fmt_done[0x9D];
static pthread_mutex_t g_fmt_mu = PTHREAD_MUTEX_INITIALIZER;
int vk_color_num(VkFormat format) {
    for (unsigned i = 0; i < sizeof FT / sizeof FT[0]; i++) if (FT[i].vk == format && FT[i].kind)
        return FT[i].kind == K_INT ? 1 : FT[i].kind == K_SINT ? 2 : 0;
    return 0;
}
const vkfmt_t *vk_fmt(int f) {
    if (f <= 0 || f >= 0x9D) return NULL;
    if (__atomic_load_n(&g_fmt_done[f], __ATOMIC_ACQUIRE)) return g_fmt[f].kind ? &g_fmt[f] : NULL;   // made already: no lock (the replay looks formats up for every texture it binds)
    pthread_mutex_lock(&g_fmt_mu);
    if (!g_fmt_done[f]) {
        vkfmt_t *o = &g_fmt[f]; memset(o, 0, sizeof *o);
        fent e = FT[f];
        if (f >= 0x79 && f <= 0x94) { int k = (f - 0x79) % 14; e = (fent){VK_FORMAT_ASTC_4x4_UNORM_BLOCK + 2 * k + (f >= 0x87), 0, 0, K_FLOAT}; }
        if (e.vk) {
            int bw, bh; o->bpb = (uint8_t)nvn_fmt_bpb(f, &bw, &bh); o->bw = (uint8_t)bw; o->bh = (uint8_t)bh;
            o->vk = e.vk;
            if (f == 0x33) {   // DEPTH24: X8_D24 where the device renders to it, else D32
                VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, VK_FORMAT_X8_D24_UNORM_PACK32, &fp);
                if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) o->vk = VK_FORMAT_D32_SFLOAT;
            }
            if (f == 0x31) {   // STENCIL8 alone: a combined format where the device has no S8 attachments
                VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, VK_FORMAT_S8_UINT, &fp);
                if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) o->vk = VK_FORMAT_D24_UNORM_S8_UINT;
            }
            o->depth = f >= 0x32 && f <= 0x36; o->stencil = f == 0x31 || f == 0x35 || f == 0x36 || (f == 0x31);
            o->compressed = o->bw > 1 || o->bh > 1;
            o->is_int = e.kind == K_INT || e.kind == K_SINT; o->is_sint = e.kind == K_SINT; o->kind = 1;
            o->swz = (VkComponentMapping){VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, e.noalpha ? VK_COMPONENT_SWIZZLE_ONE : VK_COMPONENT_SWIZZLE_IDENTITY};
            // A GPU without BC textures (Mali and the other mobile GPUs of the MediaTek / Samsung tablets, Apple GPUs before the A17 Pro): the guest's blocks
            // are decompressed at upload (engine/gfx/tex/nvn_bc.c) into the uncompressed format that stands in for them, so every BC texture becomes a plain one.
            // DM_VK_NO_BC_DECODE=1 keeps the old behaviour (the texture is dropped) - the bisect for a device that misbehaves only with this path in play
            if (!V.has_bc && !getenv("DM_VK_NO_BC_DECODE")) {
                int unpacked = nvn_bc_unpacked_format(f);
                if (unpacked && unpacked != 0x25 && unpacked != 0x37 && unpacked != 0x01 && unpacked != 0x02 && unpacked != 0x0D && unpacked != 0x0E) o->kind = 0;
                else if (unpacked) {
                    static const struct { uint8_t f, bpb; VkFormat vk; } u[] = {
                        {0x25, 4, VK_FORMAT_R8G8B8A8_UNORM}, {0x37, 4, VK_FORMAT_R8G8B8A8_SRGB},
                        {0x01, 1, VK_FORMAT_R8_UNORM}, {0x02, 1, VK_FORMAT_R8_SNORM},
                        {0x0D, 2, VK_FORMAT_R8G8_UNORM}, {0x0E, 2, VK_FORMAT_R8G8_SNORM},
                    };
                    for (size_t i = 0; i < sizeof u / sizeof *u; i++) if (u[i].f == unpacked) {
                        o->bc = (uint8_t)f; o->sbpb = (uint8_t)(o->bpb * o->bw * o->bh); o->sbw = o->bw; o->sbh = o->bh;   // the guest's block, kept for the decode
                        o->vk = u[i].vk; o->bpb = u[i].bpb; o->bw = 1; o->bh = 1; o->compressed = 0;
                        o->swz = (VkComponentMapping){VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
                    }
                }
            }
            if ((o->kind && o->compressed && o->vk >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && o->vk <= VK_FORMAT_BC7_SRGB_BLOCK && !V.has_bc) ||
                (o->kind && o->vk >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && o->vk <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK && !V.has_astc)) o->kind = 0;
        }
        __atomic_store_n(&g_fmt_done[f], 1, __ATOMIC_RELEASE);   // published once complete
    }
    pthread_mutex_unlock(&g_fmt_mu);
    return g_fmt[f].kind ? &g_fmt[f] : NULL;
}
static VkImageAspectFlags aspect_of(const vkfmt_t *f) {
    if (f->vk == VK_FORMAT_S8_UINT) return VK_IMAGE_ASPECT_STENCIL_BIT;
    if (f->depth || f->stencil) return VK_IMAGE_ASPECT_DEPTH_BIT | (f->vk == VK_FORMAT_D24_UNORM_S8_UINT || f->vk == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

// ---------------- images ----------------
static unsigned layers_of(const nvn_texdesc *d) { return d->target == 4 || d->target == 9 ? (d->depth ? d->depth : 1) : d->target == 8 ? 6 : d->target == 3 ? (d->height ? d->height : 1) : 1; }
static VkImageViewType vtype_of(int target) {
    // The NVN translator samples 1D textures as a single row of a 2D image.
    // Keep NVN's target and layer count for layout, uploads and writeback.
    switch (target) {
    case NVN_TEXTURE_TARGET_3D: return VK_IMAGE_VIEW_TYPE_3D;
    case NVN_TEXTURE_TARGET_1D_ARRAY: case 4: case 6: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case 8: return VK_IMAGE_VIEW_TYPE_CUBE; case 9: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    default: return VK_IMAGE_VIEW_TYPE_2D;
    }
}
static VkImageType image_type_of(VkImageViewType view_type) {
    switch (view_type) {
    case VK_IMAGE_VIEW_TYPE_1D: case VK_IMAGE_VIEW_TYPE_1D_ARRAY: return VK_IMAGE_TYPE_1D;
    case VK_IMAGE_VIEW_TYPE_3D: return VK_IMAGE_TYPE_3D;
    default: return VK_IMAGE_TYPE_2D;
    }
}
// storage key: textures with the same pool, offset and description share one image
typedef struct { uint64_t pool; int64_t off; nvn_texdesc d; uint64_t revision; } akey;
static nvn_hmap g_by_key = {.klen = sizeof(akey)};     // akey → vkimg_t*
static nvn_hmap g_by_serial = {.klen = sizeof(uint64_t)};  // serial → vkimg_t* (images with no storage key: no pool memory)
static pthread_mutex_t g_img_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t g_image_ownership_gen=1;
uint64_t vk_image_ownership_gen(void) { return atomic_load_explicit(&g_image_ownership_gen,memory_order_acquire); }   // gfx_vk_atlas.c vk_atlas_version
void vk_tex_note_use(vkimg_t *im){
    if(!im)return;extern uint64_t g_tex_frame;uint64_t fence=mtl_last_fence()+(vk_sub_open()?1:0);
    if(!im->touch_ns || im->used!=g_tex_frame || im->last_use!=fence){struct timespec now;clock_gettime(CLOCK_MONOTONIC,&now);im->touch_ns=(uint64_t)now.tv_sec*1000000000ull+now.tv_nsec;}
    im->used=g_tex_frame;im->last_use=fence;
}
static uint64_t g_wseq;   // order of GPU writes to images (vkimg_t.wseq): alias_check, image_superseded
void vk_tex_mark_gpu_write(vkimg_t *im){
    vk_tex_note_use(im);
    if(im)im->wseq=++g_wseq;
    if(im && !atomic_load_explicit(&im->gpu_w,memory_order_relaxed) && !atomic_exchange_explicit(&im->gpu_w,1,memory_order_acq_rel))atomic_fetch_add_explicit(&g_image_ownership_gen,1,memory_order_release);
}
static akey storage_key(const tex_t *t, const vkfmt_t *f) {
    akey k; memset(&k,0,sizeof k);k.pool=(uint64_t)(uintptr_t)t->pool;k.off=t->off;k.d=t->d;
    k.d.flags &= NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_SPARSE | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET | NVN_TEXTURE_FLAGS_MINIMAL_LAYOUT | (f->depth || f->stencil ? 0 : NVN_TEXTURE_FLAGS_IMAGE);
    // RGBA8 and its sRGB twin store the same bytes. Keep the format on each view
    // so an sRGB render target and a UNORM sampler can share the backing image.
    if (k.d.format == NVN_FORMAT_RGBA8_SRGB) k.d.format = NVN_FORMAT_RGBA8;
    return k;
}

// Keep one reference snapshot for a selected sampled 2D compressed texture.
// CPU page writes can republish this storage several times per submission.
// Compare the complete stored mip ranges, including padding, to distinguish
// an identical upload from a revision whose first few KB merely look alike.
typedef struct { VkBuffer buffer; VkDeviceSize offset; } sparse_mip_stage;
enum { SPARSE_STAGE_MIPS = 32 };
static struct {
    akey storage;
    uint64_t pool_generation, revision, fence;
    uint8_t *bytes;
    size_t size;
    sparse_mip_stage mips[SPARSE_STAGE_MIPS];
} sparse_upload_reference;

static int sparse_upload_compare(const tex_t *t, const akey *key, uint8_t *snapshot, sparse_mip_stage *staging) {
    const char *offset = getenv("DM_VK_SPARSE_UPLOAD_COMPARE");
    char *end;
    int selected = offset && *offset && strtoull(offset, &end, 0) == (uint64_t)t->off && !*end;
    if (!selected || t->d.target != NVN_TEXTURE_TARGET_2D || t->L.layers != 1 ||
        (t->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)) ||
        !t->d.levels || t->d.levels > SPARSE_STAGE_MIPS || t->L.size > 16 * 1024 * 1024) return 0;

    akey storage = *key;
    storage.revision = 0;
    const uint64_t generation = t->pool->generation;
    const uint64_t fence = mtl_last_fence() + 1;
    const char *reuse = getenv("DM_VK_SPARSE_REUSE_STAGED_MIPS");
    if (!reuse || !atoi(reuse)) staging = NULL;
    if (staging) memset(staging, 0, sizeof *staging * SPARSE_STAGE_MIPS);
    pthread_mutex_lock(&g_img_mu);
    if (sparse_upload_reference.bytes && sparse_upload_reference.size == t->L.size &&
        sparse_upload_reference.pool_generation == generation &&
        !memcmp(&sparse_upload_reference.storage, &storage, sizeof storage)) {
        const uint8_t *reference = sparse_upload_reference.bytes;
        uint32_t changed = 0;
        unsigned reused = 0;
        uint64_t changed_bytes = 0;
        uint64_t start = 0;
        for (unsigned level = 0; level < t->d.levels; level++) {
            uint64_t stop = level + 1 == t->d.levels ? t->L.size : nvn_tex_level_offset(&t->d, level + 1);
            if (stop < start || stop > t->L.size) {
                pthread_mutex_unlock(&g_img_mu);
                return 0;
            }
            if (memcmp(reference + start, snapshot + start, stop - start)) {
                changed |= UINT32_C(1) << level;
                changed_bytes += stop - start;
            } else if (staging && sparse_upload_reference.fence == fence && sparse_upload_reference.mips[level].buffer) {
                // Slot scratch stays immutable until this submission retires.
                staging[level] = sparse_upload_reference.mips[level];
                reused++;
            }
            start = stop;
        }
        DM_REPORT_LOG("[sparse upload compare] fence=%llu serial=%llu offset=%#llx previous=%llu revision=%llu levels=%u changed=%#x changed_span_bytes=%llu total_bytes=%llu reused_mips=%u",
            (unsigned long long)fence, (unsigned long long)t->serial, (unsigned long long)t->off,
            (unsigned long long)sparse_upload_reference.revision, (unsigned long long)key->revision, t->d.levels, changed,
            (unsigned long long)changed_bytes, (unsigned long long)t->L.size, reused);
    }
    if (sparse_upload_reference.bytes) munmap(sparse_upload_reference.bytes, sparse_upload_reference.size);
    sparse_upload_reference.storage = storage;
    sparse_upload_reference.pool_generation = generation;
    sparse_upload_reference.revision = key->revision;
    sparse_upload_reference.fence = fence;
    sparse_upload_reference.bytes = snapshot;
    sparse_upload_reference.size = t->L.size;
    memset(sparse_upload_reference.mips, 0, sizeof sparse_upload_reference.mips);
    pthread_mutex_unlock(&g_img_mu);
    return staging ? 2 : 1;
}

typedef struct { akey storage; uint64_t generation; } sparse_cpu_key;
typedef struct {
    sparse_cpu_key key;
    uint64_t address, bytes, gen, stamp, seen_gen, seen_stamp, revision;
    vkimg_t *images;   // versions of this exact storage, under g_img_mu
} sparse_cpu_state;
// Streamed textures can leave thousands of storage records to track.
// Index by storage and pool lifetime so an ordinary binding need not scan them.
static nvn_hmap g_sparse_cpu = {.klen = sizeof(sparse_cpu_key)};
static pthread_mutex_t g_sparse_cpu_mu=PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_sparse_cpu_revision;
extern uint64_t g_tex_gen;
// The dirty clock as the submission being replayed found it, or as the last GPU write into tracked pages left it. The CPU writes some page of some pool all the
// time, so checks against nvn_dirty_now() walked every sparse texture's pages again at each descriptor (Mario Kart World: a fifth of the replay thread); what the
// CPU writes while a submission runs is a race on the console too, and the next one sees it
uint64_t vk_dirty_now(void) {
    static _Thread_local uint64_t serial = ~0ull, gpu, now; uint64_t g = nvn_dirty_gpu_count();
    if (serial != g_exec_serial || gpu != g) { serial = g_exec_serial; gpu = g; now = nvn_dirty_now(); }
    return now;
}
uint64_t vk_sparse_cpu_epoch(void) { return nvn_sparse_gen() + vk_dirty_now(); }
static int sparse_cpu_update(sparse_cpu_state *s,uint64_t gen,uint64_t stamp) {
    int changed=0;const void *pool=(const void *)(uintptr_t)s->key.storage.pool;
    if(!s->revision || gen!=s->seen_gen || stamp!=s->seen_stamp) {
        if(!s->revision || nvn_sparse_since(pool,s->address,s->bytes,s->gen,s->stamp)) {
            const char *trace = getenv("DM_NVN_SPARSE_MAP_TRACE");
            char *after = NULL;
            uint64_t lo = trace ? strtoull(trace, &after, 0) : UINT64_MAX;
            uint64_t hi = after && *after == '-' ? strtoull(after + 1, NULL, 0) : lo;
            if ((uint64_t)s->key.storage.off >= lo && (uint64_t)s->key.storage.off <= hi) {
                int nvn_sparse_mapping_since(const void *, uint64_t, uint64_t, uint64_t);
                VKLOG("sparse image %#llx +%#llx revision %llu update %s, gen %llu to %llu, dirty stamp %llu to %llu",
                    (unsigned long long)s->key.storage.off, (unsigned long long)s->bytes, (unsigned long long)s->revision,
                    !s->revision ? "initial" : nvn_sparse_mapping_since(pool,s->address,s->bytes,s->gen) ? "mapping" : "CPU pages",
                    (unsigned long long)s->gen, (unsigned long long)gen, (unsigned long long)s->stamp, (unsigned long long)stamp);
            }
            if(!nvn_sparse_cpu_readable(pool,s->address,s->bytes))die("[RED] sparse snapshot needs CPU-readable physical storage");
            s->gen=gen;s->stamp=stamp;s->revision=++g_sparse_cpu_revision;changed=1;
            nvn_sparse_protect(pool,s->address,s->bytes);
        }
        s->seen_gen=gen;s->seen_stamp=stamp;
    }
    return changed;
}
void vk_sparse_cpu_poll(void) {
    uint64_t gen=nvn_sparse_gen(),stamp=vk_dirty_now();int changed=0;
    static _Thread_local uint64_t seen_gen, seen_stamp;
    if (gen == seen_gen && stamp == seen_stamp) return;
    pthread_mutex_lock(&g_sparse_cpu_mu);
    for (uint32_t i = 0; i < g_sparse_cpu.cap; ++i) {
        sparse_cpu_state *state = g_sparse_cpu.vals[i];
        if (state) changed |= sparse_cpu_update(state, gen, stamp);
    }
    pthread_mutex_unlock(&g_sparse_cpu_mu);
    seen_gen=gen;seen_stamp=stamp;
    if(changed)__atomic_add_fetch(&g_tex_gen,1,__ATOMIC_RELEASE);
}
static sparse_cpu_key sparse_key(const tex_t *t, const akey *key) {
    sparse_cpu_key lookup = {.generation = t->pool->generation};
    memcpy(&lookup.storage, key, sizeof *key);
    lookup.storage.revision = 0;
    return lookup;
}
static void sparse_cpu_current(const tex_t *t, akey *key) {
    sparse_cpu_key lookup = sparse_key(t, key);
    pthread_mutex_lock(&g_sparse_cpu_mu);
    sparse_cpu_state *state = nvn_hm_get(&g_sparse_cpu, &lookup);
    if (!state) {
        state = calloc(1, sizeof *state);
        if (!state) die("[RED] sparse texture state allocation failed");
        memcpy(&state->key, &lookup, sizeof lookup);
        state->address = (uintptr_t)t->mem;
        state->bytes = t->L.size;
        nvn_hm_put(&g_sparse_cpu, &lookup, state);
    }
    uint64_t gen = nvn_sparse_gen(), stamp = vk_dirty_now();
    if (sparse_cpu_update(state, gen, stamp))
        __atomic_add_fetch(&g_tex_gen, 1, __ATOMIC_RELEASE);
    key->revision = state->revision;
    pthread_mutex_unlock(&g_sparse_cpu_mu);
}
// The sRGB / UNORM twin of a format (the one reinterpretation games make of uncompressed colour targets), VK_FORMAT_UNDEFINED when it has none
static VkFormat srgb_twin(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB; case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB; case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32: return VK_FORMAT_A8B8G8R8_SRGB_PACK32; case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
    default: return VK_FORMAT_UNDEFINED;
    }
}
// DM_VK_UBWC (start-up, bits): 1, uncompressed colour images get a format list (their format and its supported alternate) instead of a free MUTABLE_FORMAT, which Adreno
// needs to keep UBWC framebuffer compression; views in another format then use the image's own (vk_tex_view). 2, depth / stencil images are made without
// MUTABLE_FORMAT and EXTENDED_USAGE (their views always take the image's own format). Unicorn Overlord on an Adreno 730: 1 cut GPU time by 35-40%
static int ubwc_mode(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_UBWC"); v = e ? atoi(e) : 0; } return v; }
static vkimg_t *img_new(const tex_t *t, const vkfmt_t *f, VkImageViewType view_type) {
    vkimg_t *im = calloc(1, sizeof *im);
    const nvn_texdesc *d = &t->d;
    im->w = d->width ? d->width : 1; im->h = d->target == 0 || d->target == 3 ? 1 : (d->height ? d->height : 1);
    im->d = d->target == 2 ? (d->depth ? d->depth : 1) : 1; im->layers = layers_of(d);
    im->levels = d->levels ? d->levels : 1; im->samples = d->samples > 1 ? d->samples : 1; im->target = d->target; im->nvn_format = d->format;
    im->fmt = f->vk; im->vtype = view_type; im->aspect = aspect_of(f);
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, f->vk, &fp);
    VkFormatProperties compatible = {0};
    // A packed RGB9E5 image can expose its words through an explicit R32UI
    // view, even when the GPU cannot bind the sampled format for storage.
    // A native compressed image may be written as uncompressed texel blocks.
    // EXTENDED_USAGE permits attachment usage supplied by that size-compatible
    // view even though the compressed sampling format cannot be attached.
    VkFormat alternate = f->compressed ? (f->bpb == 8 ? VK_FORMAT_R16G16B16A16_UINT : VK_FORMAT_R32G32B32A32_UINT) :
        f->vk == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 ? VK_FORMAT_R32_UINT : srgb_twin(f->vk);
    if (alternate) vkGetPhysicalDeviceFormatProperties(V.pd, alternate, &compatible);
    VkImageUsageFlags u = vk_texture_image_usage(fp.optimalTilingFeatures, compatible.optimalTilingFeatures,
                                                !f->compressed && im->aspect == VK_IMAGE_ASPECT_COLOR_BIT && im->samples == 1);
    if (f->compressed && (compatible.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    int extended_storage = (u & VK_IMAGE_USAGE_STORAGE_BIT) && !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL,
        VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT | (d->target == 8 || d->target == 9 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0) |
        (d->target == 2 ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT : 0) | (f->compressed ? VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT : 0),
        image_type_of(view_type), f->vk,
        {im->w, im->h, im->d}, im->levels, im->layers, (VkSampleCountFlagBits)im->samples, VK_IMAGE_TILING_OPTIMAL, u, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
    if (im->samples > 1) ci.flags &= ~(VkImageCreateFlags)VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
    VkFormat fl[2] = {f->vk, alternate}; VkImageFormatListCreateInfo fli = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, fl[1] ? 2u : 1u, fl};
    if (!f->compressed && (ubwc_mode() & (im->aspect == VK_IMAGE_ASPECT_COLOR_BIT ? 1 : 2))) {   // (a depth format has no twin: a list of itself, no MUTABLE_FORMAT)
        im->fixed_fmt = 1; im->fmt2 = fl[1]; ci.pNext = &fli;
        if (!extended_storage) ci.flags &= ~(VkImageCreateFlags)VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        if (!fl[1]) ci.flags &= ~(VkImageCreateFlags)VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    }
    im->usage = ci.usage; im->cflags = ci.flags;
    VkResult r = vkCreateImage(V.dev, &ci, NULL, &im->img);
    if (r) { VKRED_ONCE(10, "vkCreateImage failed (%d): %ux%ux%u format %#x (vk %d) target %d levels %u layers %u samples %u", r, im->w, im->h, im->d, d->format, f->vk, d->target, im->levels, im->layers, im->samples); free(im); return NULL; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(V.dev, im->img, &req);im->device_bytes=req.size;
    if ((ci.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) && im->w >= 256) { static int n; if (n++ < 16)   // UBWC check: a compressed target takes room for its metadata
        VKLOG("target %ux%u format %d%s: %llu bytes", im->w, im->h, f->vk, im->fixed_fmt ? " (format-listed)" : "", (unsigned long long)req.size); }
    VkDeviceSize moff;
    if (!(im->mem = vk_image_memory(&req, vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT), &moff, &im->sub))) {
        VKRED_ONCE(11, "image memory allocation failed (%llu bytes)", (unsigned long long)req.size); vkDestroyImage(V.dev, im->img, NULL); free(im); return NULL; }
    VKCHK(vkBindImageMemory(V.dev, im->img, im->mem, moff));
    im->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return im;
}
void vk_tex_prepare(VkCommandBuffer cb, vkimg_t *im) {
    if (im->layout == VK_IMAGE_LAYOUT_GENERAL) return;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im->img, {im->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    im->layout = VK_IMAGE_LAYOUT_GENERAL;
}
// DM_VK_TEXLOG=<n> (or "all"): how each texture's contents reached its image, one line per texture, n lines. A value set again mid-run (ctl.txt's env) starts a new
// budget, so the log can be armed just before a scene loads. Which path filled an image is the first question for a texture drawn with something other than its
// storage (Persona 4 Golden's blocks of colour, frozen for a load and other objects the next): a copy from the pool (lin-copy / lin-kept), a deswizzled upload
// (pkg-block / pkg-linear), or nothing at all (lin-declined / no-layout / no-memory), with hashes of the guest bytes, the deswizzled blocks and the texels the GPU
// gets. A texture with no upload keeps whatever its image's memory held
static int texlog_left(void) {
    static char last[24]; static int left;
    const char *e = getenv("DM_VK_TEXLOG"), *v = e ? e : "";
    if (strncmp(v, last, sizeof last - 1)) {
        strncpy(last, v, sizeof last - 1); last[sizeof last - 1] = 0;
        left = !*v ? 0 : !strcasecmp(v, "all") || atoi(v) < 0 ? -1 : atoi(v);
    }
    if (!left) return 0;
    if (left > 0) left--;
    return 1;
}
static uint64_t texhash(const void *p, size_t n) {   // FNV-1a over the first 8 KB (the start of a level, where a texture's own texels are)
    const uint8_t *b = p; uint64_t h = 0xcbf29ce484222325ull;
    if (!b) return 0;
    if (n > 8192) n = 8192;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}
// DM_VK_TEXLOG, the write side: who (if anyone) writes an image the port never fills itself. An image created by nvngfxCommandCopyBufferToTexture, through a
// storage image, as an attachment, or by a copy/clear says so once; an image that says nothing after a whole session is one nothing writes
void vk_tex_wrote(vkimg_t *im, const tex_t *t, int how, const char *detail) {
    static const char *nm[] = {"?", "wrote-attach", "wrote-image", "wrote-b2t", "wrote-t2t", "wrote-clear", "lin-writeback"};
    if (!im || how < 1 || how > 6 || (im->texlogged & (1u << how)) || !texlog_left()) return;
    im->texlogged |= 1u << how;
    const char *d = detail && detail[0] ? detail : "";
    if (t) VKLOG("[tex] %s serial %llu nvn format %#x %ux%u levels %u layers %u flags %#x %s", nm[how], (unsigned long long)t->serial, t->d.format, im->w, im->h, im->levels, im->layers, t->d.flags, d);
    else VKLOG("[tex] %s %ux%u levels %u layers %u %s", nm[how], im->w, im->h, im->levels, im->layers, d);
}
static void texlog(const char *path, vkimg_t *im, const tex_t *t, const vkfmt_t *f, const void *src, size_t srclen, const void *blocks, size_t blocklen, const void *texels, size_t texellen) {
    if ((im->texlogged & 1) || !texlog_left()) return;
    im->texlogged |= 1;
    VKLOG("[tex] %s serial %llu nvn format %#x (vk %d) target %d %ux%ux%u levels %u layers %u samples %u flags %#x stride %u block %ux%u mem %p off %+lld size %llu | src %016llx of %zu | blocks %016llx | texels %016llx | flushed %d layout %d img %p",
          path, (unsigned long long)t->serial, t->d.format, f->vk, t->d.target, im->w, im->h, im->d, im->levels, im->layers, im->samples, t->d.flags, t->d.stride,
          f->bw ? f->bw : 1, f->bh ? f->bh : 1, (const void *)t->mem, (long long)t->off, (unsigned long long)t->L.size,
          (unsigned long long)texhash(src, srclen), srclen, (unsigned long long)texhash(blocks, blocklen), (unsigned long long)texhash(texels, texellen),
          t->mem ? nvn_flushed(t->mem, t->L.size) : 0, (int)im->layout, (const void *)im->img);
}
// Upload a packaged texture from guest memory: each level and layer deswizzled into scratch memory, copied in by the upload command buffer
uint64_t g_pkg_n, g_pkg_bytes, g_pkg_ns;   // packaged texture uploads: count, bytes, CPU time (the replay's per-frame line)
typedef enum { PKG_GUEST_MEMORY, PKG_PRIVATE_SNAPSHOT } pkg_source;
static void pkg_upload_(vkimg_t *im, const tex_t *t, const vkfmt_t *f, pkg_source source, sparse_mip_stage *staging);
static void pkg_upload(vkimg_t *im, const tex_t *t, const vkfmt_t *f, pkg_source source, sparse_mip_stage *staging) {
    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    pkg_upload_(im, t, f, source, staging);
    clock_gettime(CLOCK_MONOTONIC, &b); g_pkg_ns += (uint64_t)((b.tv_sec - a.tv_sec) * 1000000000ll + (b.tv_nsec - a.tv_nsec)); g_pkg_n++; g_pkg_bytes += t->L.size;
}
static void pkg_upload_(vkimg_t *im, const tex_t *t, const vkfmt_t *f, pkg_source source, sparse_mip_stage *staging) {
    { static int n; const char *e = getenv("DM_VK_LOG_UPLOADS"); if (e && atoi(e) && n < 60) { n++;   // which packaged textures are (re-)uploaded
        VKLOG("upload: serial %llu %ux%ux%u nvn format %#x (vk %d) target %d levels %u layers %u flags %#x stride %u size %llu mem %p, tileH*100+pkg_block_h %d%s",
              (unsigned long long)t->serial, t->d.width, t->d.height, t->d.depth, t->d.format, f->vk, t->d.target, im->levels, im->layers, t->d.flags, t->d.stride, (unsigned long long)t->L.size,
              (const void *)t->mem, (int)t->L.tileH * 100 + t->d.pkg_block_h, im->packaged > 1 ? " (again)" : ""); } }
    if (im->packaged < 100) im->packaged++;
    VkCommandBuffer cb = vk_upload_cmd();
    if (im->layout != VK_IMAGE_LAYOUT_GENERAL) vk_tex_prepare(cb, im);
    if (source == PKG_GUEST_MEMORY) {
        nvn_dirty_protect(t->mem, t->L.size);
        im->pkg_stamp = nvn_dirty_now(); im->pkg_span = nvn_dirty_span(t->mem, t->L.size); im->pkg_seen = im->pkg_stamp;
        im->pkg_mem = t->mem; im->pkg_len = t->L.size; im->pkg_released = 0;
    }
    int linear = (t->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)) != 0;
    unsigned bw = f->bc ? f->sbw : f->bw ? f->bw : 1, bh = f->bc ? f->sbh : f->bh ? f->bh : 1, bpb = f->bc ? f->sbpb : f->bpb;   // the guest's blocks, which the decode changes
    if (!bpb) { VKRED_ONCE(12, "packaged texture format %#x has no block size", t->d.format); return; }
    for (unsigned lv = 0; lv < im->levels; lv++) {
        uint32_t w = im->w >> lv ? im->w >> lv : 1, h = im->h >> lv ? im->h >> lv : 1, z = im->d >> lv ? im->d >> lv : 1;
        // BC and ASTC use 2D texel blocks. A volume has one block plane
        // per Z slice; NVN's GOB layout interleaves those planes in storage.
        uint32_t bx = (w + bw - 1) / bw, by = (h + bh - 1) / bh;
        size_t pitch = (size_t)bx * bpb, slab = pitch * by * z;
        size_t dpitch = f->bc ? nvn_bc_row_bytes(f->bc, w) : pitch;
        size_t dslice = f->bc ? dpitch * by * bh : pitch * by;
        for (unsigned ly = 0; ly < im->layers; ly++) {
            VkBuffer sb;
            VkDeviceSize so;
            uint8_t *dst = NULL, *blocks = NULL;
            if (staging && staging[lv].buffer) {
                sb = staging[lv].buffer;
                so = staging[lv].offset;
            } else {
                dst = vk_scratch(f->bc ? dslice * z : slab, 16, &sb, &so);
                blocks = dst;
                if (f->bc) { VkBuffer bb; VkDeviceSize bo; blocks = vk_scratch(slab, 16, &bb, &bo); }
                if (linear) {   // linear storage: rows of the texture's stride, one level, one layer
                    size_t stride = t->d.stride ? t->d.stride : pitch;
                    for (uint32_t y = 0; y < by * z; y++) memcpy(blocks + y * pitch, t->mem + (size_t)y * stride, pitch);
                } else if (nvn_deswizzle(&t->d, lv, ly, t->mem, blocks, pitch)) { VKRED_ONCE(13, "deswizzle refused texture format %#x target %d", t->d.format, t->d.target); return; }
                if (f->bc) {
                    for (uint32_t k = 0; k < z; k++) {
                        if (nvn_bc_decode(f->bc, blocks + (size_t)k * pitch * by, pitch, w, h, dst + (size_t)k * dslice, dpitch)) {
                            VKRED_ONCE(14, "no BC decoder for texture format %#x (nvn %#x)", f->bc, t->d.format); return;
                        }
                    }
                    static uint64_t n; if (!n++ || n == 256) VKLOG("textures: this GPU has no BC formats: %llu BC texture uploads decompressed to uncompressed ones so far", (unsigned long long)n);
                }
                if (staging) staging[lv] = (sparse_mip_stage){sb, so};
            }
            VkBufferImageCopy r = {so, 0, 0, {im->aspect & VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT, lv, ly, 1}, {0, 0, 0}, {w, h, z}};
            if (f->bc) { r.bufferRowLength = (uint32_t)(dpitch / f->bpb); r.bufferImageHeight = by * bh; }
            vkCmdCopyBufferToImage(cb, sb, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
            if (lv == 0 && ly == 0 && blocks) texlog(linear ? "pkg-linear" : "pkg-block", im, t, f, t->mem, slab, blocks, slab, f->bc ? dst : NULL, f->bc ? dslice : 0);
        }
    }
}
static int packaged_tex(const tex_t *t);
static int initial_cpu_content(const tex_t *t, const vkfmt_t *f, vkimg_t *im, int sampled);
static void cpu_tex_drop_pool(const void *pool);
static int lin_copy(vkimg_t *im, const tex_t *t, const vkfmt_t *f, int sparse_backing);
static int linear_storage(const tex_t *t);
static void vk_tex_view_drop_all_mode(vkimg_t *im,int completed);
static void vk_tex_view_drop_all(vkimg_t *im);
// Images over the same memory with different descriptions (the storage key differs) are separate Vulkan images: on the Switch a texture sees what another
// one over its memory rendered, here it does not. They are linked both ways at creation (up to 8 each), and a sampled image older than an overlapping
// image's last GPU write is logged ([alias] stale read), to find what a game reinterprets
static void alias_link(vkimg_t *im) {
    for (uint32_t i = 0; i < g_by_key.cap; i++) {
        vkimg_t *o = g_by_key.vals[i]; if (!o || o == im || o->pool != im->pool || o->off >= im->off + im->size || im->off >= o->off + o->size) continue;
        if (im->novl < 8 && o->novl < 8) { im->ovl[im->novl++] = o; o->ovl[o->novl++] = im; }
    }
}
static void alias_unlink(vkimg_t *im) {
    for (int i = 0; i < im->novl; i++) { vkimg_t *o = im->ovl[i]; for (int j = 0; j < o->novl; j++) if (o->ovl[j] == im) { o->ovl[j] = o->ovl[--o->novl]; break; } }
    im->novl = 0;
}
static void alias_check(vkimg_t *im) {   // im is about to be sampled
    for (int i = 0; i < im->novl; i++) {
        vkimg_t *o = im->ovl[i]; if (o->wseq <= im->wseq || o->wseq <= im->rseen) continue;
        im->rseen = o->wseq;
        static int n; if (n++ < 200) VKLOG("[alias] stale read: %ux%u fmt %#x levels %u at %+lld..%+lld sampled, but %ux%u fmt %#x levels %u at %+lld..%+lld written over its memory later",
            im->w, im->h, im->nvn_format, im->levels, (long long)im->off, (long long)(im->off + im->size), o->w, o->h, o->nvn_format, o->levels, (long long)o->off, (long long)(o->off + o->size));
    }
}
// Another image over some of its memory was written by the GPU after it: on the Switch those texels are gone (image_drop_superseded; one only partly
// written over goes too, as evict_overlaps drops one). The 8 links see most: Ocarina of Time's per-frame targets in a CPU-less virtual pool at its
// memory peak (tn12a), 516 of the 676 MiB idle and written over later
static int image_superseded(const vkimg_t *im) {
    for (int i = 0; i < im->novl; i++) if (im->ovl[i]->wseq > im->wseq) return 1;
    return 0;
}
extern uint64_t g_tex_frame;   // presents so far, for the packaged textures' last use (vk_tex_sweep)
// Images are kept per storage key until their pool goes, so a texture the game streams into memory another texture had before gets an image of its own and the old one
// stayed: Xenoblade Chronicles 3 streams its field textures through pools that live for good, the device's GPU memory grew by about 470 MB a minute while walking (6.3 GB
// after 20 minutes) and Android's low-memory killer ended the game. A new image takes over: the images of the same pool over its memory that were not looked up in the
// last EVICT_KEEP presents go (their memory now holds another texture; one drawn again is made and filled again). Called with g_img_mu held
enum { EVICT_KEEP = 60 };
static uint64_t g_img_n, g_img_bytes, g_img_evicted;   // live images and their bytes, images evicted so far (vk_tex_sweep's line)
void vk_tex_memory_census(void){
    uint64_t gpu=0,cpu=0,other=0,old_gpu=0,over_gpu=0,family_bytes=0,family_max=0,file_pixels=0;unsigned families=0,family_images=0;vkimg_t *largest[12]={0};pthread_mutex_lock(&g_img_mu);
    for(int table=0;table<2;table++){nvn_hmap *map=table?&g_by_serial:&g_by_key;
        for(uint32_t i=0;i<map->cap;i++){vkimg_t *image=map->vals[i];if(!image)continue;if(image->file_paged){file_pixels+=image->file_bytes;continue;}
            if(image->gpu_w){gpu+=image->device_bytes;if(g_tex_frame-image->used>2)old_gpu+=image->device_bytes;if(!table && image_superseded(image))over_gpu+=image->device_bytes;}
            else if(image->packaged)cpu+=image->device_bytes;else other+=image->device_bytes;
            for(unsigned at=0;at<12;at++)if(!largest[at] || image->device_bytes>largest[at]->device_bytes){memmove(largest+at+1,largest+at,(11-at)*sizeof *largest);largest[at]=image;break;}
        }
    }
    // Measure the narrow GPU-only resolution families supported by Metal before
    // changing Vulkan backing. Count each (pool, offset, format) only once.
    for(uint32_t i=0;i<g_by_key.cap;i++){
        vkimg_t *im=g_by_key.vals[i];if(!im || im->flags!=(NVN_TEXTURE_FLAGS_COMPRESSIBLE|NVN_TEXTURE_FLAGS_IMAGE) || im->target!=NVN_TEXTURE_TARGET_2D || im->d!=1 || im->layers!=1 || im->levels!=1 || im->samples!=1)continue;
        const pool_t *pool=(const pool_t *)(uintptr_t)im->pool;if(!pool || !(pool->flags&NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) || nvn_sparse_pool(pool))continue;
        int first=1;unsigned count=0;uint64_t bytes=0,maximum=0;
        for(uint32_t j=0;j<g_by_key.cap;j++){
            vkimg_t *o=g_by_key.vals[j];if(!o || o->pool!=im->pool || o->off!=im->off || o->fmt!=im->fmt || o->flags!=im->flags || o->target!=im->target || o->d!=1 || o->layers!=1 || o->levels!=1 || o->samples!=1)continue;
            if(j<i){first=0;break;}count++;bytes+=o->device_bytes;if(o->device_bytes>maximum)maximum=o->device_bytes;
        }
        if(first && count>1){families++;family_images+=count;family_bytes+=bytes;family_max+=maximum;}
    }
    // The GPU-written images unused for >2 presents by what lies over their memory (a full scan, census only): an image written after them anywhere
    // over it (seen through the 8 ovl links or not), only older or unwritten ones, nothing; and by pool flags
    uint64_t idle_later=0,idle_linked=0,idle_older=0,idle_alone=0;unsigned idle_n=0;struct{int flags;uint64_t bytes;}by_pool[8]={{0}};
    for(uint32_t i=0;i<g_by_key.cap;i++){vkimg_t *im=g_by_key.vals[i];if(!im || im->file_paged || !im->gpu_w || g_tex_frame-im->used<=2)continue;
        int over=0,later=0,linked=0;idle_n++;
        for(uint32_t j=0;j<g_by_key.cap && !later;j++){vkimg_t *o=g_by_key.vals[j];if(!o || o==im || o->pool!=im->pool || o->off>=im->off+im->size || im->off>=o->off+o->size)continue;over=1;later=o->wseq>im->wseq;}
        for(int j=0;j<im->novl;j++)if(im->ovl[j]->wseq>im->wseq)linked=1;
        if(later)idle_later+=im->device_bytes;else if(over)idle_older+=im->device_bytes;else idle_alone+=im->device_bytes;if(linked)idle_linked+=im->device_bytes;
        int pf=im->pool?((const pool_t *)(uintptr_t)im->pool)->flags:0;for(int s=0;s<8;s++)if(!by_pool[s].bytes || by_pool[s].flags==pf){by_pool[s].flags=pf;by_pool[s].bytes+=im->device_bytes;break;}
    }
    char pools[240]="";int at=0;for(int s=0;s<8 && by_pool[s].bytes && at<(int)sizeof pools-24;s++)at+=snprintf(pools+at,sizeof pools-at," %#x %.2f",by_pool[s].flags,by_pool[s].bytes/1048576.0);
    VKLOG("texture census: %u GPU-written images unused for >2 presents: written over later %.2f MiB (%.2f through links), over only older %.2f MiB, nothing over %.2f MiB; MiB by pool flags%s",
        idle_n,idle_later/1048576.0,idle_linked/1048576.0,idle_older/1048576.0,idle_alone/1048576.0,pools);
    VKLOG("texture census: GPU-written %.2f MiB (unused for >2 presents %.2f MiB, written over later %.2f MiB), CPU-backed %.2f MiB, other %.2f MiB (image requirements, exclude slab slack)",gpu/1048576.0,old_gpu/1048576.0,over_gpu/1048576.0,cpu/1048576.0,other/1048576.0);
    if(file_pixels)VKLOG("texture census: %.2f MiB inactive GPU pixels retained in private file storage",file_pixels/1048576.0);
    VKLOG("texture census: %u GPU-only resolution families / %u images, %.2f MiB separate requirements, %.2f MiB largest-per-family (potential only)",families,family_images,family_bytes/1048576.0,family_max/1048576.0);
    for(unsigned i=0;i<12 && largest[i];i++){const vkimg_t *im=largest[i];VKLOG("texture census largest: %.2f MiB %ux%ux%u layers %u levels %u samples %u format %#x flags %#x poolflags %#x GPU-written %d",im->device_bytes/1048576.0,im->w,im->h,im->d,im->layers,im->levels,im->samples,im->nvn_format,im->flags,im->pool?((const pool_t *)(uintptr_t)im->pool)->flags:0,(int)im->gpu_w);}
    pthread_mutex_unlock(&g_img_mu);
}
static void image_file_release(vkimg_t *im);
static void sparse_image_link(sparse_cpu_state *state, vkimg_t *im, uint64_t revision) {
    im->sparse_versions = &state->images;
    im->sparse_next = state->images;
    im->sparse_revision = revision;
    if (state->images) state->images->sparse_prev = im;
    state->images = im;
}
static void sparse_image_unlink(vkimg_t *im) {
    if (!im->sparse_versions) return;
    if (im->sparse_prev) im->sparse_prev->sparse_next = im->sparse_next;
    else *im->sparse_versions = im->sparse_next;
    if (im->sparse_next) im->sparse_next->sparse_prev = im->sparse_prev;
}
static void img_drop_mode(vkimg_t *im,int completed) { void vk_keep_forget(VkImage img);vk_keep_forget(im->img);atomic_fetch_add_explicit(&g_image_ownership_gen,1,memory_order_release);image_file_release(im);vk_lrz_forget(im); if (im->lin_mem) nvn_dirty_release(im->lin_mem, im->lin_len); if (im->packaged && !im->pkg_released && im->pkg_mem) nvn_dirty_release(im->pkg_mem, im->pkg_len); g_img_n--; g_img_bytes -= im->size > 0 ? (uint64_t)im->size : 0; alias_unlink(im); sparse_image_unlink(im); vk_tex_view_drop_all_mode(im,completed); if (im->full) {if(completed)vkDestroyImageView(V.dev,im->full,NULL);else vk_defer_free_view(im->full);} if(im->img){if(completed)vk_free_completed_image(im->img,im->mem,im->sub);else if (im->sub) vk_defer_free_image_sub(im->img, im->sub); else vk_defer_free_image(im->img, im->mem);} free(im->sparse_runs); free(im); }
static void img_drop(vkimg_t *im){img_drop_mode(im,0);}
static void img_drop_completed(vkimg_t *im){img_drop_mode(im,1);}
#include "gfx_vk_image_file.inc"
static void evict_overlaps(uint64_t pool, int64_t off, int64_t size) {
    akey ks[64]; int n = 0;
    for (uint32_t i = 0; i < g_by_key.cap && n < 64; i++) {
        vkimg_t *o = g_by_key.vals[i]; if (!o || o->pool != pool || o->off >= off + size || off >= o->off + o->size || g_tex_frame - o->used < EVICT_KEEP) continue;
        memcpy(&ks[n++], g_by_key.keys + (size_t)i * g_by_key.klen, sizeof(akey));
    }
    for (int j = 0; j < n; j++) { vkimg_t *o = nvn_hm_get(&g_by_key, &ks[j]); if (!o) continue; nvn_hm_del(&g_by_key, &ks[j]); img_drop(o); g_img_evicted++; }
}
static int sparse_backings_overlap(const nvn_sparse_run *current, size_t count, const vkimg_t *previous) {
    for (size_t i = 0; i < count; i++) {
        const nvn_sparse_run *a = &current[i];
        if (!a->physical) continue;
        for (size_t j = 0; j < previous->sparse_run_count; j++) {
            const nvn_sparse_run *b = &previous->sparse_runs[j];
            if (b->physical && a->generation == b->generation &&
                a->physical < b->physical + b->bytes && b->physical < a->physical + a->bytes)
                return 1;
        }
    }
    return 0;
}
static vkimg_t *resolve_texture(const tex_t *t, int sampled, int overwrite) {
    if (!t || !t->serial || t->magic != MAGIC('T', 'E', 'X', 0)) return NULL;
    const vkfmt_t *f = vk_fmt(t->d.format);
    if (!f) { VKRED_ONCE(14, "texture format %#x has no Vulkan counterpart here (first case %ux%u target %d)", t->d.format, t->d.width, t->d.height, t->d.target); return NULL; }
    tex_t resolved;
    int sparse_backing = 0;
    if(vk_atlas_enabled() && !f->compressed && t->pool && nvn_sparse_pool(t->pool)) {
        const pool_t *physical;uint64_t offset;
        if(nvn_sparse_contiguous(t->pool,(uint64_t)(uintptr_t)t->mem,t->L.size,&physical,&offset)) {
            resolved=*t;resolved.pool=(pool_t *)physical;resolved.off=(int64_t)offset;resolved.mem=physical->mem+offset;t=&resolved;
            sparse_backing = 1;
        }
    }
    // Compatibility storage for uncompressed sparse resources. Adreno 840 has
    // no sparse depth images or sparse-image aliasing. CPU-backed versions are
    // immutable until a GPU write. A disjoint remap has new backing contents.
    // Preserve an older version while its mapped pages can still be rebound.
    int layered_2d=t->d.target==NVN_TEXTURE_TARGET_2D || t->d.target==NVN_TEXTURE_TARGET_2D_ARRAY ||
                   t->d.target==NVN_TEXTURE_TARGET_CUBEMAP || t->d.target==NVN_TEXTURE_TARGET_CUBEMAP_ARRAY;
    int color_3d=t->d.target==NVN_TEXTURE_TARGET_3D && !f->depth && !f->stencil;
    // An ordinary BC texture in a sparse pool uses the normal block-linear layout,
    // including when the game streamed the bytes directly without packaged metadata.
    // Gather its physical pages before deswizzling, as for packaged textures.
    int sparse_cpu=vk_atlas_enabled() && t->pool && nvn_sparse_pool(t->pool) && t->d.samples<=1 &&
                   (layered_2d || color_3d) && (!f->compressed || !(t->d.flags&NVN_TEXTURE_FLAGS_SPARSE));
    if (vk_atlas_candidate(t)) {Dl_info di;void *pc=__builtin_return_address(0);uint64_t caller=dladdr(pc,&di)?(uintptr_t)pc-(uintptr_t)di.dli_fbase:0;
        die("[RED] [vk] compressed sparse texture needs atlas storage: serial=%llu format=%#x target=%u size=%ux%ux%u levels=%u caller=%#llx; dense allocation refused",(unsigned long long)t->serial,t->d.format,t->d.target,t->d.width,t->d.height,t->d.depth,t->d.levels,(unsigned long long)caller);}
    if (!sparse_cpu && vk_atlas_enabled() && t->pool && nvn_sparse_pool(t->pool)) {
        Dl_info caller;void *pc=__builtin_return_address(0);if(dladdr(pc,&caller))VKLOG("sparse texture caller offset %#llx",(unsigned long long)((uintptr_t)pc-(uintptr_t)caller.dli_fbase));
        die("[RED] [vk] unsupported sparse texture: serial=%llu format=%#x flags=%#x target=%u size=%ux%ux%u levels=%u samples=%u offset=%#llx mapped=%llu/%llu layer_bytes=%llu packaged=%u", (unsigned long long)t->serial, t->d.format, t->d.flags, t->d.target, t->d.width, t->d.height, t->d.depth, t->d.levels, t->d.samples, (unsigned long long)t->off, (unsigned long long)nvn_sparse_mapped_bytes(t->pool,(uint64_t)(uintptr_t)t->mem,t->L.size), (unsigned long long)t->L.size, (unsigned long long)t->L.layer_size,t->has_layout);
    }
    if (t->d.target == NVN_TEXTURE_TARGET_BUFFER) return NULL;   // buffer textures: texel buffer views of the pool (vk_tex_view)
    akey k = storage_key(t,f);
    if (sparse_cpu) sparse_cpu_current(t, &k);
    // flags that do not change the storage's layout are not part of the key: on the Switch two textures over the same memory that differ only in them see the
    // same texels. Xenoblade Chronicles 3 renders its shadow maps and depth-stencil buffer through textures with COMPRESSIBLE and samples them through others with
    // IMAGE added; as separate images those were never written, the shadows were total and the stencil's material tags 0, and its lit scene black. IMAGE stays
    // in the key for colour formats (it gives the image storage usage), not for depth and stencil, which cannot be storage images
    int keyed = t->pool != NULL;
    pthread_mutex_lock(&g_img_mu);
    vkimg_t *im = keyed ? nvn_hm_get(&g_by_key, &k) : nvn_hm_get(&g_by_serial, &t->serial);
    int fresh = 0;
    if (!im) {
        sparse_cpu_state *sparse_state = NULL;
        if (sparse_cpu) {
            sparse_cpu_key lookup = sparse_key(t, &k);
            pthread_mutex_lock(&g_sparse_cpu_mu);
            sparse_state = nvn_hm_get(&g_sparse_cpu, &lookup);
            pthread_mutex_unlock(&g_sparse_cpu_mu);
        }
        nvn_sparse_run *runs = NULL;
        uint64_t address = (uintptr_t)t->mem;
        size_t run_count = sparse_cpu ? nvn_sparse_runs(t->pool,address,t->L.size,&runs) : 0;
        // Earlier descriptors retain their images until the current fence.
        // Retire old CPU snapshots immediately instead of keeping 60 frames of
        // full depth arrays in the ordinary overlap-eviction cache.
        uint64_t unmatched_gpu_revision = 0;
        for (vkimg_t *previous = sparse_state ? sparse_state->images : NULL, *next; previous; previous = next) {
            next = previous->sparse_next;
            akey old = k;
            old.revision = previous->sparse_revision;
            if(previous->gpu_w){
                if (run_count && run_count == previous->sparse_run_count &&
                    !memcmp(runs, previous->sparse_runs, run_count * sizeof *runs) &&
                    !nvn_sparse_since(t->pool, address, t->L.size, UINT64_MAX, previous->sparse_stamp)) {
                    nvn_hm_del(&g_by_key, &old);
                    nvn_hm_put(&g_by_key, &k, previous);
                    im = previous;
                    im->sparse_revision = k.revision;
                    static unsigned rebounds;
                    if (rebounds++ < 8) VKLOG("retained rendered sparse image at %#llx after rebind to the same physical pages",
                        (unsigned long long)t->off);
                    break;
                }
                if (sparse_backings_overlap(runs, run_count, previous)) {
                    unmatched_gpu_revision = old.revision;
                } else {
                    static unsigned replacements;
                    if (replacements++ < 12) VKLOG("sparse image at %#llx replaced all GPU-written physical pages (revision %llu to %llu)",
                        (unsigned long long)t->off, (unsigned long long)old.revision, (unsigned long long)k.revision);
                }
                continue;   // Keep the old image for work submitted against that mapping.
            }
            nvn_hm_del(&g_by_key, &old);
            img_drop(previous);
        }
        if (!im && unmatched_gpu_revision && !overwrite)
            die("[RED] remap/CPU update of GPU-written sparse storage needs physical tile coherence: serial=%llu offset=%#llx format=%#x target=%u %ux%ux%u levels=%u revision=%llu to %llu",
                (unsigned long long)t->serial,(unsigned long long)t->off,t->d.format,t->d.target,t->d.width,t->d.height,t->d.depth,t->d.levels,(unsigned long long)unmatched_gpu_revision,(unsigned long long)k.revision);
        if (im) {
            free(runs);
        } else {
            if (keyed) evict_overlaps(k.pool, t->off, (int64_t)t->L.size);
            im = img_new(t, f, vtype_of(t->d.target)); if (!im) { free(runs); pthread_mutex_unlock(&g_img_mu); return NULL; }
            im->pool = k.pool; im->off = t->off; im->size = (int64_t)t->L.size; im->flags = t->d.flags; g_img_n++; g_img_bytes += t->L.size;
            im->sparse_runs = runs; im->sparse_run_count = run_count; im->sparse_stamp = nvn_dirty_now();
            im->sparse_snapshot = sparse_cpu;
            if (sparse_state) sparse_image_link(sparse_state, im, k.revision);
            if (keyed) { alias_link(im); nvn_hm_put(&g_by_key, &k, im); } else nvn_hm_put(&g_by_serial, &t->serial, im);
            atomic_fetch_add_explicit(&g_image_ownership_gen,1,memory_order_release);
            fresh = 1;
        }
    }
    if(im->file_paged)image_file_restore(im);
    vk_tex_note_use(im);
    pthread_mutex_unlock(&g_img_mu);
    if (!vk_sub_open()) return fresh ? NULL : im;   // looked up outside a submission (present): nothing can be recorded, a new image has no contents yet
    if(sparse_cpu) {
        if(overwrite && !im->packaged){
            im->packaged=1;
            VKLOG("sparse colour target %#llx revision %llu starts with a full clear",
                (unsigned long long)t->off,(unsigned long long)k.revision);
        }
        if(!im->packaged){
            // A copy to any backing page must complete before the CPU gathers these bytes.
            for(size_t i=0;i<im->sparse_run_count;i++) {
                nvn_sparse_run run = im->sparse_runs[i];
                if(run.physical) vk_copy_texture_source((const void *)(uintptr_t)run.physical,run.bytes);
            }
            uint8_t *snapshot = mmap(NULL, t->L.size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (snapshot == MAP_FAILED) die("[RED] sparse snapshot allocation failed");
            nvn_sparse_copy_zeroed(t->pool, snapshot, (uintptr_t)t->mem, t->L.size);
            int reference = 0;
            if(f->stencil){
                // Vulkan transfers depth and stencil separately. An all-zero
                // snapshot can initialize both aspects with a single clear.
                static const uint8_t zeros[4096];
                for(uint64_t off=0;off<t->L.size;off+=sizeof zeros){
                    size_t len=t->L.size-off<sizeof zeros?t->L.size-off:sizeof zeros;
                    if(memcmp(snapshot+off,zeros,len))die("[RED] sparse stencil snapshot has nonzero texels (serial %llu, byte range %#llx+%zu)",(unsigned long long)t->serial,(unsigned long long)off,len);
                }
                VkCommandBuffer cb=vk_upload_cmd();
                vk_tex_prepare(cb,im);
                VkClearDepthStencilValue clear={0};
                VkImageSubresourceRange range={im->aspect,0,im->levels,0,im->layers};
                vkCmdClearDepthStencilImage(cb,im->img,VK_IMAGE_LAYOUT_GENERAL,&clear,1,&range);
                im->packaged=1;
            }else{
                // The sparse revision tracks guest backing pages. This private
                // anonymous copy lives only for the upload and has no guest range.
                tex_t local = *t;
                local.mem = snapshot;
                sparse_mip_stage staging[SPARSE_STAGE_MIPS];
                if (f->compressed && !f->bc) reference = sparse_upload_compare(t, &k, snapshot, staging);
                pkg_upload(im, &local, f, PKG_PRIVATE_SNAPSHOT, reference == 2 ? staging : NULL);
                if (reference == 2) {
                    pthread_mutex_lock(&g_img_mu);
                    if (sparse_upload_reference.bytes == snapshot)
                        memcpy(sparse_upload_reference.mips, staging, sizeof staging);
                    pthread_mutex_unlock(&g_img_mu);
                }
            }
            if (!reference) munmap(snapshot, t->L.size);
            // A streaming route can upload dozens of sparse snapshots per second.
            // Detailed logs issue synchronous writes on the replay thread.
            const char *log_snapshots = getenv("DM_VK_SPARSE_SNAPSHOT_LOG");
            if (log_snapshots && atoi(log_snapshots)) {
                Dl_info di;
                void *pc = __builtin_return_address(0);
                uint64_t caller = dladdr(pc, &di) ? (uintptr_t)pc - (uintptr_t)di.dli_fbase : 0;
                VKLOG("sparse %s snapshot ser=%llu revision=%llu size=%.2f MiB format=%#x flags=%#x %ux%ux%u levels=%u caller=%#llx",
                    f->depth ? "depth" : "color", (unsigned long long)t->serial, (unsigned long long)k.revision, t->L.size / 1048576.0,
                    t->d.format, t->d.flags, t->d.width, t->d.height, t->d.depth, t->d.levels, (unsigned long long)caller);
            }
        }
        return im;
    }
    if (t->mem && !sparse_backing) vk_copy_texture_source(t->mem, t->L.size);
    // A CPU stream can fill before Initialize, or after an empty first binding.
    // Render capability alone is not a GPU write. Actual GPU destinations and
    // shader-writable images keep their GPU content when neighbouring pages change.
    if (t->mem && !im->gpu_w && !packaged_tex(t)) {
        if ((!(im->usage & VK_IMAGE_USAGE_STORAGE_BIT) && nvn_ft_written(t)) || initial_cpu_content(t, f, im, sampled))
            mtl_tex_cpu_written(t);
    }
    if (t->mem && lin_copy(im, t, f, sparse_backing)) {}
    else if (im->gpu_w) {}   // a render/copy/storage write superseded CPU-backed storage
    else if (t->mem && packaged_tex(t)) {
        im->pkg_used = g_tex_frame;
        if (!im->packaged) { im->packaged = 1; pkg_upload(im, t, f, PKG_GUEST_MEMORY, NULL); }
        else {
            uint64_t now = nvn_dirty_now();
            if (now != im->pkg_seen && nvn_dirty_since_span(im->pkg_span, t->mem, t->L.size, im->pkg_stamp)) pkg_upload(im, t, f, PKG_GUEST_MEMORY, NULL);   // pages written since the upload
            im->pkg_seen = now;
        }
    } else if (t->mem && im->packaged) {   // DM_VK_UPLOAD_NOLAYOUT filled it: again when the game writes its pages
        uint64_t now = nvn_dirty_now();
        if (now != im->pkg_seen && nvn_dirty_since_span(im->pkg_span, t->mem, t->L.size, im->pkg_stamp)) pkg_upload(im, t, f, PKG_GUEST_MEMORY, NULL);
        im->pkg_seen = now;
    } else if (fresh) {   // nothing fills it: lin_copy declined a linear storage, or no layout and never CPU-written, or no guest memory
        vk_tex_prepare(vk_upload_cmd(), im);
        // DM_VK_UPLOAD_NOLAYOUT=1: a block-compressed image nothing would fill is uploaded from its storage as the game laid it out. An engine that writes
        // its own block-linear texels into the pool (no packaged layout, no packaged data, no flush: Persona 4 Golden's 386 BC7/BC3 props) has its texels
        // there; without this the image is never filled and samples whatever memory it was given
        static int nolayout; { const char *e = getenv("DM_VK_UPLOAD_NOLAYOUT"); if (e) nolayout = atoi(e); }   // read again, so a ctl.txt env line arms it mid-run
        if (nolayout && t->mem && t->d.samples <= 1 && !t->has_layout && (f->bw > 1 || f->bh > 1 || f->bc)) { pkg_upload(im, t, f, PKG_GUEST_MEMORY, NULL); im->pkg_used = g_tex_frame; }
        texlog(!t->mem ? "no-memory" : linear_storage(t) ? "lin-declined" : im->packaged ? "nolayout" : "no-layout", im, t, f, t->mem, t->L.size, NULL, 0, NULL, 0);
    }
    return im;
}
vkimg_t *vk_tex(const tex_t *t) { return resolve_texture(t, 0, 0); }
// Packaged textures give up their write protection (nvn_dirty_release; drawn again, they are uploaded and protected again) when not drawn for PKG_IDLE presents, and the
// least recently drawn ones beyond that while the protected runs, each splitting its pool's mapping, are more than PKG_RUNS (textures stay protected until the game writes them).
// Textures drawn in the last PKG_KEEP presents keep theirs (released, they would be uploaded again at once). Swept every 300 presents, with the pools whose mapping the
// protection has split most mapped again in one piece (nvn_dirty_defrag: Xenoblade Chronicles 3 went from 43,000 mappings after 25 minutes of walking, toward the kernel's
// limit of 65,530, to about 17,500)
enum { PKG_IDLE = 1800, PKG_KEEP = 60, PKG_RUNS = 8000 };   // about 60 s and 2 s at 30 fps; at most about 16,000 mappings for the protection
uint64_t g_tex_frame;
typedef struct { uint64_t used; vkimg_t *im; } pkg_age;
static int pkg_age_cmp(const void *a, const void *b) { uint64_t x = ((const pkg_age *)a)->used, y = ((const pkg_age *)b)->used; return x < y ? -1 : x > y; }
void vk_tex_sweep(void) {
    ++g_tex_frame;vk_atlas_sweep(g_tex_frame);
    if(image_file_budget()){
        pthread_mutex_lock(&g_img_mu);image_file_trim();pthread_mutex_unlock(&g_img_mu);
    }
    if (g_tex_frame % 300) return;
    uint64_t idle = 0, lru = 0, before = nvn_dirty_released();
    pthread_mutex_lock(&g_img_mu);
    pkg_age *v = NULL; size_t nv = 0, cap = 0;
    for (int m = 0; m < 2; m++) {
        nvn_hmap *h = m ? &g_by_serial : &g_by_key;
        for (uint32_t i = 0; i < h->cap; i++) {
            vkimg_t *im = h->vals[i];
            if (!im || !im->packaged || im->pkg_released || !im->pkg_mem) continue;
            if (g_tex_frame - im->pkg_used >= PKG_IDLE) { nvn_dirty_release(im->pkg_mem, im->pkg_len); im->pkg_released = 1; idle++; continue; }
            if (g_tex_frame - im->pkg_used < PKG_KEEP) continue;
            if (nv == cap) { cap = cap ? cap * 2 : 4096; pkg_age *nw = realloc(v, cap * sizeof *v); if (!nw) break; v = nw; }
            v[nv++] = (pkg_age){im->pkg_used, im};
        }
    }
    { struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0); int d = vk_compact_dirty_pools(1); clock_gettime(CLOCK_MONOTONIC, &t1); static uint64_t nd;
        if (d && (nd += d) <= 8) VKLOG("dirty-page tracking: %d pool(s) mapped again in one piece in %.1f ms (%llu so far)", d, (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6, (unsigned long long)nd); }
    int runs = nvn_dirty_runs();
    if (runs > PKG_RUNS && nv) {   // the least recently drawn first, in batches, until the runs are well under the budget
        qsort(v, nv, sizeof *v, pkg_age_cmp);
        for (size_t i = 0; i < nv && runs > PKG_RUNS * 3 / 4; ) {
            for (size_t e = i + 256; i < nv && i < e; i++) { nvn_dirty_release(v[i].im->pkg_mem, v[i].im->pkg_len); v[i].im->pkg_released = 1; lru++; }
            runs = nvn_dirty_runs();
        }
    }
    pthread_mutex_unlock(&g_img_mu);
    free(v);
    static uint64_t total; total += idle + lru;
    if (g_tex_frame % 3000 == 0) VKLOG("images: %llu live, %.0f MB of textures, %llu evicted so far (a newer texture over their memory)", (unsigned long long)g_img_n, g_img_bytes / 1048576.0, (unsigned long long)g_img_evicted);
    if ((idle || lru) && (g_tex_frame % 3000 == 0 || lru)) VKLOG("packaged textures: %llu not drawn for %d presents and %llu least recently drawn released their write protection (%llu pages; %llu so far); %d protected runs",
                    (unsigned long long)idle, PKG_IDLE, (unsigned long long)lru, (unsigned long long)(nvn_dirty_released() - before), (unsigned long long)total, runs);
}
void vk_tex_drop_pool(const void *pool) {   // the pool is finalized: its textures' images go once the GPU is done with them
    pthread_mutex_lock(&g_img_mu);
    for (uint32_t i = 0; i < g_by_key.cap; i++) {
        if (!g_by_key.vals[i]) continue;
        akey k; memcpy(&k, g_by_key.keys + (size_t)i * g_by_key.klen, sizeof k);
        if (k.pool != (uint64_t)(uintptr_t)pool) continue;
        vkimg_t *im = g_by_key.vals[i]; nvn_hm_del(&g_by_key, &k); i = (uint32_t)-1;   // the table was rehashed by the delete: rescan
        img_drop(im);
    }
    pthread_mutex_lock(&g_sparse_cpu_mu);
    for (uint32_t i = 0; i < g_sparse_cpu.cap;) {
        sparse_cpu_state *state = g_sparse_cpu.vals[i];
        if (state && state->key.storage.pool == (uintptr_t)pool) {
            nvn_hm_del(&g_sparse_cpu, &state->key);
            free(state);
        } else {
            ++i;
        }
    }
    if (!g_sparse_cpu.n) {
        free(g_sparse_cpu.keys);
        free(g_sparse_cpu.vals);
        nvn_hm_init(&g_sparse_cpu, sizeof(sparse_cpu_key));
    }
    pthread_mutex_unlock(&g_sparse_cpu_mu);
    pthread_mutex_unlock(&g_img_mu);
    cpu_tex_drop_pool(pool);
}
// Retain classification/identity for command snapshots after TextureFinalize;
// the pool owns the metadata and releases it, including retired serials.
typedef struct { tex_t t; int cpu; } cpu_tex_record;
static nvn_hmap g_cpu_records = {.klen = sizeof(uint64_t)}; static pthread_mutex_t g_cw_mu = PTHREAD_MUTEX_INITIALIZER;
static nvn_hmap g_cpu_retired = {.klen = sizeof(uint64_t)};   // only CPU classification survives Finalize: serial -> pool
static cpu_tex_record *cpu_record(const tex_t *t) {   // g_cw_mu held
    cpu_tex_record *r=nvn_hm_get(&g_cpu_records,&t->serial);
    if(!r){r=calloc(1,sizeof*r);if(!r)die("[vk] texture tracking allocation failed");r->t=*t;nvn_hm_put(&g_cpu_records,&t->serial,r);}return r;
}
void mtl_tex_init(const tex_t *t) { if(!t->serial || !t->pool || !t->mem)return;pthread_mutex_lock(&g_cw_mu);cpu_record(t);pthread_mutex_unlock(&g_cw_mu); }
void mtl_tex_release(tex_t *t) {
    pthread_mutex_lock(&g_cw_mu);cpu_tex_record *r=nvn_hm_get(&g_cpu_records,&t->serial);
    if(r){if(r->cpu)nvn_hm_put(&g_cpu_retired,&t->serial,r->t.pool);nvn_hm_del(&g_cpu_records,&t->serial);free(r);}pthread_mutex_unlock(&g_cw_mu);
}
void mtl_tex_cpu_written(const tex_t *t) {
    if(!t->serial || !t->pool || !t->mem)return;pthread_mutex_lock(&g_cw_mu);cpu_tex_record *r=nvn_hm_get(&g_cpu_records,&t->serial);
    int changed=r?!r->cpu:!nvn_hm_get(&g_cpu_retired,&t->serial);if(r)r->cpu=1;else nvn_hm_put(&g_cpu_retired,&t->serial,t->pool);pthread_mutex_unlock(&g_cw_mu);
    if(changed){extern uint64_t g_tex_gen;__atomic_add_fetch(&g_tex_gen,1,__ATOMIC_RELEASE);}
}
int vk_tex_gpu_content(const tex_t *t) {
    if(!t)return 0;uint64_t pool=(uint64_t)(uintptr_t)t->pool;int64_t off=t->off;int owned=0;
    typedef struct {uint64_t pool,serial,address,size,image_gen,map_gen;int64_t off;uint32_t incarnation;int owned;} owner_cache;
    static __thread owner_cache cache[128];static int enabled=-1;int use=__atomic_load_n(&enabled,__ATOMIC_ACQUIRE);
    if(use<0){const char *e=getenv("DM_VK_OWNERSHIP_CACHE");use=!e || atoi(e);__atomic_store_n(&enabled,use,__ATOMIC_RELEASE);}
    uint64_t image_gen=atomic_load_explicit(&g_image_ownership_gen,memory_order_acquire),map_gen=t->pool && nvn_sparse_pool(t->pool)?nvn_sparse_gen():0,serial=pool?0:t->serial,address=(uint64_t)(uintptr_t)t->mem;
    uint32_t incarnation=t->pool?t->pool->generation:0;uint64_t hash=(pool>>4)^((uint64_t)off>>12)^(t->L.size>>12)^serial;hash^=hash>>30;hash*=0xbf58476d1ce4e5b9ull;hash^=hash>>27;
    owner_cache *hit=&cache[hash&127];
    if(use && hit->image_gen==image_gen && hit->map_gen==map_gen && hit->pool==pool && hit->serial==serial && hit->incarnation==incarnation && hit->off==off && hit->size==t->L.size && hit->address==address)return hit->owned;
    uint64_t original_pool=pool;int64_t original_off=off;
    if(t->pool && nvn_sparse_pool(t->pool)){const pool_t *physical;uint64_t offset;if(nvn_sparse_contiguous(t->pool,(uint64_t)(uintptr_t)t->mem,t->L.size,&physical,&offset)){pool=(uint64_t)(uintptr_t)physical;off=(int64_t)offset;}}
    pthread_mutex_lock(&g_img_mu);
    if(pool)for(uint32_t i=0;i<g_by_key.cap && !owned;i++){vkimg_t *im=g_by_key.vals[i];if(im && im->pool==pool && im->off<off+(int64_t)t->L.size && off<im->off+im->size)owned=im->gpu_w;}
    else{vkimg_t *im=nvn_hm_get(&g_by_serial,&t->serial);owned=im && im->gpu_w;}
    pthread_mutex_unlock(&g_img_mu);
    // Capture versions before the scan. A later image change, GPU write or
    // remap invalidates the next lookup, including cached negative results.
    if(use)*hit=(owner_cache){.pool=original_pool,.serial=serial,.address=address,.size=t->L.size,.image_gen=image_gen,.map_gen=map_gen,.off=original_off,.incarnation=incarnation,.owned=owned};
    return owned;
}
int mtl_tex_gpu_owned(uint64_t serial) {
    tex_t t={.serial=serial};pthread_mutex_lock(&g_cw_mu);cpu_tex_record *r=nvn_hm_get(&g_cpu_records,&serial);if(r)t=r->t;pthread_mutex_unlock(&g_cw_mu);return vk_tex_gpu_content(&t);
}
static void cpu_tex_drop_pool(const void *pool) {
    pthread_mutex_lock(&g_cw_mu);
    for(uint32_t i=0;i<g_cpu_records.cap;) {cpu_tex_record *r=g_cpu_records.vals[i];if(r && r->t.pool==pool){uint64_t serial=r->t.serial;nvn_hm_del(&g_cpu_records,&serial);free(r);i=0;}else i++;}
    for(uint32_t i=0;i<g_cpu_retired.cap;) {if(g_cpu_retired.vals[i]==pool){uint64_t serial;memcpy(&serial,g_cpu_retired.keys+(size_t)i*8,8);nvn_hm_del(&g_cpu_retired,&serial);i=0;}else i++;}
    if(!g_cpu_records.n){free(g_cpu_records.keys);free(g_cpu_records.vals);g_cpu_records=(nvn_hmap){.klen=sizeof(uint64_t)};}
    if(!g_cpu_retired.n){free(g_cpu_retired.keys);free(g_cpu_retired.vals);g_cpu_retired=(nvn_hmap){.klen=sizeof(uint64_t)};}
    pthread_mutex_unlock(&g_cw_mu);
}
uint64_t vk_tex_tracking_count(void) { pthread_mutex_lock(&g_cw_mu);uint64_t n=g_cpu_records.n+g_cpu_retired.n;pthread_mutex_unlock(&g_cw_mu);return n; }
static int initial_cpu_content(const tex_t *t, const vkfmt_t *f, vkimg_t *im, int sampled) {
    if (!t->serial || !t->pool || !t->mem || t->has_layout || t->d.samples > 1 || t->d.target == NVN_TEXTURE_TARGET_BUFFER) return 0;
    // Next Level Games puts compressed textures, packed HDR lightmaps and their
    // R8 masks in IMAGE storage. CPU_NO_ACCESS describes the NVN mapping;
    // the host still has the pool backing. Preserve actual GPU writes below.
    int sampled_pool_data = sampled && (t->d.flags & NVN_TEXTURE_FLAGS_IMAGE) &&
        (f->compressed || f->bc || t->d.format == NVN_FORMAT_RGB9E5F || t->d.format == NVN_FORMAT_R8);
    if (t->pool->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) return 0;
    if ((t->pool->flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS) && !sampled_pool_data) return 0;
    if (t->d.flags & (NVN_TEXTURE_FLAGS_COMPRESSIBLE | NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET | NVN_TEXTURE_FLAGS_SPARSE)) return 0;
    if ((t->d.flags & NVN_TEXTURE_FLAGS_IMAGE) && !sampled_pool_data) return 0;
    if (f->depth || f->stencil || im->initial_cpu_serial == t->serial) return 0;
    // The CPU can fill LUT volumes, mipmapped RGBA8/BGRA8 textures and
    // reflection cubes in uncached block-linear storage without a flush.
    int mipmapped_rgba_cube = t->d.target == NVN_TEXTURE_TARGET_CUBEMAP && t->d.levels > 1 &&
        (t->d.format == NVN_FORMAT_RGBA8 || t->d.format == NVN_FORMAT_RGBA8_SRGB);
    int mipmapped_colour_2d = t->d.target == NVN_TEXTURE_TARGET_2D && t->d.levels > 1 &&
        (t->d.format == NVN_FORMAT_RGBA8 || t->d.format == NVN_FORMAT_RGBA8_SRGB ||
         t->d.format == NVN_FORMAT_BGRA8 || t->d.format == NVN_FORMAT_BGRA8_SRGB);
    int sampled_uncached = sampled && !t->d.flags &&
        (t->pool->flags & NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED) &&
        (t->d.target == NVN_TEXTURE_TARGET_3D || mipmapped_rgba_cube || mipmapped_colour_2d);
    int streamed = f->bc || f->compressed || sampled_pool_data || sampled_uncached || DM_GAME_TEX_DIRTY_UPLOAD;
    if (!sampled && (!streamed || (im->usage & VK_IMAGE_USAGE_STORAGE_BIT))) return 0;
    im->initial_cpu_serial = t->serial;
    // FFX publishes its RGBA menu atlases directly in block-linear pool storage.
    // Storage capability is common on colour formats. Only an actual GPU write
    // to this image or overlapping storage supersedes the guest's pixels.
    if ((!streamed && !nvn_flushed(t->mem, t->L.size)) || vk_tex_gpu_content(t)) return 0;
    const uint8_t *p=t->mem;size_t n=t->L.size;
    while(n>=8){uint64_t word;memcpy(&word,p,8);if(word)return 1;p+=8;n-=8;}while(n--)if(*p++)return 1;return 0;
}
// Linear textures (LINEAR) in a pool are their storage on the Switch: the CPU writes the pool memory and the GPU reads it (Metal's tex_linear makes them on the pool buffer).
// Hades II rasterizes its glyphs on the CPU into a 1024x1216 R8 IMAGE|LINEAR atlas (pool CPU_UNCACHED|GPU_CACHED, no flush, no WriteTexels) and decodes its Bink movies
// into linear planes: as GPU-only images of zeros all text, the title art and the movies were blank. A Vulkan image cannot be bound to the pool's memory (a dedicated
// AHardwareBuffer import, bound to its buffer), so each upload command buffer that a submission's draws need it in copies it from the pool buffer on the GPU (lin_copy).
// The packaged path (CPU upload, re-upload on written pages) is the fallback; as the only path the page faults of the CPU's writes cost Hades II about 120 a frame and
// 2 million while loading. Not LINEAR_RENDER_TARGET: the GPU draws into those, and a copy from storage would replace what it drew
static int linear_tex(const tex_t *t) { return t->pool && (t->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)) == NVN_TEXTURE_FLAGS_LINEAR; }
// lin_copy takes LINEAR_RENDER_TARGET textures too: Super Mario Bros. Wonder's CPU writes its sky's four 64x1 RGBA16F gradients straight into such textures (NVN flags 0x40)
// that nothing draws into, and as GPU-only images of zeros the sky drew diagonal bands of saturated colour over every level. What the GPU draws into one (gpu_w) stays, as for a
// cleared or copied linear texture, until the CPU writes its storage again. The packaged path (linear_tex) still leaves them out: a re-upload there would replace a drawing
static int linear_storage(const tex_t *t) { return t->pool && (t->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET)); }
static int linear_copy_region(const vkimg_t *im, const tex_t *t, const vkfmt_t *f, int sparse_backing,
                              VkBuffer *buffer, VkBufferImageCopy *region, uint64_t *length) {
    if (!f || !f->bpb || f->bw > 1 || f->bh > 1 || !t->mem || !linear_storage(t) || im->levels != 1 ||
        im->d != 1 || im->layers != 1 || im->samples > 1 || im->aspect != VK_IMAGE_ASPECT_COLOR_BIT) return 0;
    uint64_t row = (uint64_t)im->w * f->bpb;
    uint64_t stride = t->d.stride ? t->d.stride : (row + t->L.align - 1) & ~(uint64_t)(t->L.align - 1);
    if (stride < row || stride % f->bpb || stride / f->bpb > UINT32_MAX) return 0;
    uint64_t size = stride * (im->h - 1) + row;
    if (size > t->L.size) return 0;
    uint64_t address = (uintptr_t)t->mem;
    VkDeviceSize offset;
    if (sparse_backing) {
        // A verified contiguous virtual mapping authorizes this transfer from its physical pool.
        vkpool_t *pool = vk_pool_of(address, size);
        if (!pool) return 0;
        offset = address - pool->lo;
        if (offset % f->bpb) return 0;
        *buffer = vk_pool_sparse_buffer(pool);
    } else if (!vk_buf_at(address, size, buffer, &offset) || offset % f->bpb) return 0;
    *region = (VkBufferImageCopy){offset, (uint32_t)(stride / f->bpb), 0,
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {im->w, im->h, 1}};
    *length = size;
    return 1;
}

// NVN's CPU-visible linear texture occupies the same pool bytes as its pixels.
// Vulkan writes a separate image. Publish its bytes before the submission's fence
// so that CPU readers see the result of a draw, clear, or texture transfer.
void vk_tex_writeback_linear(vkimg_t *im, const tex_t *t, int from_transfer) {
    if (!t->pool || (t->pool->flags & (NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_VIRTUAL))) return;
    const char *enabled = getenv("DM_VK_LINEAR_WRITEBACK");
    if (enabled && !atoi(enabled)) return;
    VkBuffer buffer;
    VkBufferImageCopy region;
    uint64_t length;
    const vkfmt_t *fmt = vk_fmt(t->d.format);
    if (!fmt || im->fmt != (VkFormat)fmt->vk || !(im->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !linear_copy_region(im, t, fmt, 0, &buffer, &region, &length)) return;

    VkCommandBuffer cb = vk_cmd();
    VkAccessFlags wrote = from_transfer ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkPipelineStageFlags stage = from_transfer ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkMemoryBarrier written = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, wrote, VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(cb, stage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &written, 0, NULL, 0, NULL);
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
    VkBufferMemoryBarrier storage = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_READ_BIT,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, buffer, region.bufferOffset, length};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         0, 0, NULL, 1, &storage, 0, NULL);
    void vk_gpu_wrote(uint64_t, uint64_t);
    vk_gpu_wrote((uint64_t)(uintptr_t)t->mem, length);
    vk_tex_wrote(im, t, 6, NULL);
}

extern uint64_t g_up_gen;
static int lin_copy(vkimg_t *im, const tex_t *t, const vkfmt_t *f, int sparse_backing) {   // 1 = the image holds its storage as of this upload buffer
    VkBuffer b;
    VkBufferImageCopy r;
    uint64_t len;
    if (!linear_copy_region(im, t, f, sparse_backing, &b, &r, &len)) return 0;
    // the GPU wrote it (a clear, a copy, a storage write): it holds that until the CPU writes its storage again, which its pages, set read-only, tell
    // DM_VK_LIN_REFRESH=1: copy from the pool into every linear texture's image on every upload buffer, even where the GPU's own drawing would be kept
    // (below), so a texture drawn with something other than its storage gets its storage back. Read on every call: a ctl.txt env arms it mid-run
    int refresh = 0; { const char *e = getenv("DM_VK_LIN_REFRESH"); refresh = e && atoi(e); }
    if (im->gpu_w && !im->lin_mem && !refresh) { nvn_dirty_protect(t->mem, len); im->lin_stamp = nvn_dirty_now(); im->lin_span = nvn_dirty_span(t->mem, len); im->lin_mem = t->mem; im->lin_len = len; texlog("lin-gpuw", im, t, f, NULL, 0, NULL, 0, NULL, 0); return 1; }
    if (im->gpu_w && !refresh) { if (!nvn_dirty_since_span(im->lin_span, t->mem, len, im->lin_stamp)) { texlog("lin-clean", im, t, f, NULL, 0, NULL, 0, NULL, 0); return 1; } nvn_dirty_release(im->lin_mem, im->lin_len); im->lin_mem = NULL; im->gpu_w = 0;atomic_fetch_add_explicit(&g_image_ownership_gen,1,memory_order_release); im->lin_gen = 0; }
    VkCommandBuffer cb = vk_upload_cmd();
    if (im->lin_gen == g_up_gen) return 1;
    im->lin_gen = g_up_gen;
    vk_img_barrier_all(cb);   // after the reads of earlier submissions
    if (im->layout != VK_IMAGE_LAYOUT_GENERAL) vk_tex_prepare(cb, im);
    vkCmdCopyBufferToImage(cb, b, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    texlog("lin-copy", im, t, f, t->mem, len, NULL, 0, NULL, 0);
    {   // DM_VK_TEXPAINT: the linear copies too, in cyan, so a surface says whether it draws a linear texture or a block-compressed one (magenta)
        const char *pt = getenv("DM_VK_TEXPAINT");
        if (pt && (!strcasecmp(pt, "all") || strtoull(pt, NULL, 10) == t->serial) && im->aspect == VK_IMAGE_ASPECT_COLOR_BIT && im->samples == 1) {
            VkClearColorValue cyan = {{0.0f, 1.0f, 1.0f, 1.0f}};
            VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            vkCmdClearColorImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, &cyan, 1, &rg); } }
    return 1;
}
static int packaged_tex(const tex_t *t) {
    if (t->has_layout || linear_tex(t)) return 1;
    pthread_mutex_lock(&g_cw_mu);cpu_tex_record *r=nvn_hm_get(&g_cpu_records,&t->serial);int cpu=(r && r->cpu) || nvn_hm_get(&g_cpu_retired,&t->serial)!=NULL;pthread_mutex_unlock(&g_cw_mu);
    return cpu;
}

// ---------------- views ----------------
typedef struct vview { VkImageView v; VkImageViewType type; VkFormat fmt; uint32_t lv0, nlv, ly0, nly; VkComponentMapping swz; VkImageAspectFlags aspect; int attach; struct vview *next; } vview;   // attach: an attachment view (its usage differs from a sampling view's)
static nvn_hmap g_views = {.klen = sizeof(vkimg_t *)};   // vkimg_t* → vview list
static pthread_mutex_t g_view_mu = PTHREAD_MUTEX_INITIALIZER;
extern uint64_t g_tex_gen;

// A candidate's canonical D32 attachment must be usable by the upcoming
// render pass. Install the exact view in the ordinary cache before changing
// any paged pixels, so a view-creation failure still takes the original path.
static int image_file_depth_attachment(vkimg_t *im,const vkimg_t *fresh){
    pthread_mutex_lock(&g_view_mu);
    if(nvn_hm_get(&g_views,&im)){pthread_mutex_unlock(&g_view_mu);return 0;}
    VkFormatProperties properties;vkGetPhysicalDeviceFormatProperties(V.pd,VK_FORMAT_D32_SFLOAT,&properties);
    VkImageUsageFlags usage=(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)?VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT:0;
    if(!usage || (fresh->usage&usage)!=usage || (properties.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)){
        pthread_mutex_unlock(&g_view_mu);return 0;
    }
    vview *entry=calloc(1,sizeof *entry);
    if(!entry){pthread_mutex_unlock(&g_view_mu);return 0;}
    VkImageViewUsageCreateInfo uci={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,.usage=usage};
    VkImageViewCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.pNext=&uci,.image=fresh->img,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=VK_FORMAT_D32_SFLOAT,.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1}};
    VkImageView view;
    if(vkCreateImageView(V.dev,&ci,NULL,&view)!=VK_SUCCESS){free(entry);pthread_mutex_unlock(&g_view_mu);return 0;}
    *entry=(vview){.v=view,.type=VK_IMAGE_VIEW_TYPE_2D,.fmt=VK_FORMAT_D32_SFLOAT,.nlv=1,.nly=1,.aspect=VK_IMAGE_ASPECT_DEPTH_BIT,.attach=1};
    nvn_hm_put(&g_views,&im,entry);
    pthread_mutex_unlock(&g_view_mu);
    return 1;
}

// The caller proves that a pending guest depth clear covers the full bound
// target. Repeat the image/storage/view checks under the residency lock: a
// prior use (including sampling) would already have restored this file image.
// A diagnostic mode records that proof without changing image contents.
void vk_tex_clear_paged_depth(const tex_t *t,const view_t *v,float depth){
    const char *flag=getenv("DM_VK_IMAGE_CLEAR_PAGED");
    int clear=flag && !strcmp(flag,"2"), proof=flag && !strcmp(flag,"1");
    if((!clear && !proof) || !vk_sub_open() || !V.has_dynrender || !(depth>=0.0f && depth<=1.0f) || !t || !t->serial ||
       t->magic!=MAGIC('T','E','X',0) || !t->pool || nvn_sparse_pool(t->pool) || linear_storage(t) ||
       t->d.target!=NVN_TEXTURE_TARGET_2D || t->d.format!=NVN_FORMAT_DEPTH32F || t->d.levels!=1 || t->d.samples>1 ||
       (t->d.flags&NVN_TEXTURE_FLAGS_SPARSE) || (v && ((v->set_levels && (v->base_level || v->nlevels>1)) ||
       (v->set_layers && (v->min_layer || v->nlayers>1)) || (v->set_format && v->format!=NVN_FORMAT_DEPTH32F) ||
       (v->set_target && v->target!=NVN_TEXTURE_TARGET_2D) || (v->set_dsmode && v->dsmode) || v->set_swizzle)))return;
    const vkfmt_t *f=vk_fmt(t->d.format);
    if(!f || f->vk!=VK_FORMAT_D32_SFLOAT)return;
    akey key=storage_key(t,f);
    pthread_mutex_lock(&g_img_mu);
    vkimg_t *im=nvn_hm_get(&g_by_key,&key);
    if(!im || !im->file_paged || im->img || im->mem || im->sub || im->full || !im->gpu_w ||
       im->last_use>vk_fence_done() || im->w!=t->d.width || im->h!=t->d.height || im->samples!=1 ||
       im->levels!=1 || im->layers!=1 || im->d!=1 || im->fmt!=VK_FORMAT_D32_SFLOAT || im->aspect!=VK_IMAGE_ASPECT_DEPTH_BIT ||
       im->pool!=key.pool || im->off!=key.off || !im->file_bytes || im->file_bytes!=image_file_size(im) ||
       im->file_bytes>IF_STAGE){pthread_mutex_unlock(&g_img_mu);return;}
    VKLOG("GPU image full depth clear eligible: present=%llu pool=%#llx offset=%lld shape=%ux%u bytes=%llu depth=%g mode=%s",
        (unsigned long long)g_tex_frame,(unsigned long long)im->pool,(long long)im->off,im->w,im->h,
        (unsigned long long)im->file_bytes,depth,clear?"clear":"proof");
    if(!clear || image_restore_disabled){pthread_mutex_unlock(&g_img_mu);return;}
    uint64_t wait_ns=0,start=image_file_clock();
    image_restore_slot *slot=image_restore_take(&wait_ns);
    if(!slot){pthread_mutex_unlock(&g_img_mu);return;}
    vkimg_t *fresh=image_file_new_image(im);
    if(!fresh){pthread_mutex_unlock(&g_img_mu);return;}
    if(!image_file_matching_image(im,fresh) || fresh->levels!=1 || fresh->layers!=1 || fresh->samples!=1 || fresh->d!=1 ||
       fresh->vtype!=VK_IMAGE_VIEW_TYPE_2D || fresh->aspect!=VK_IMAGE_ASPECT_DEPTH_BIT || fresh->layout!=VK_IMAGE_LAYOUT_UNDEFINED ||
       !(fresh->usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !image_file_depth_attachment(im,fresh)){
        vk_free_completed_image(fresh->img,fresh->mem,fresh->sub);free(fresh);pthread_mutex_unlock(&g_img_mu);return;
    }
    image_file_clear_depth(im,fresh,slot,depth);
    vk_tex_note_use(im);
    VKLOG("GPU image full depth clear queued: present=%llu pool=%#llx offset=%lld shape=%ux%u skipped_bytes=%llu ring_wait_ms=%.3f total_ms=%.3f",
        (unsigned long long)g_tex_frame,(unsigned long long)im->pool,(long long)im->off,im->w,im->h,
        (unsigned long long)im->file_bytes,wait_ns/1e6,(image_file_clock()-start)/1e6);
    pthread_mutex_unlock(&g_img_mu);
}

static void vk_tex_view_drop_all_mode(vkimg_t *im,int completed) {
    pthread_mutex_lock(&g_view_mu);
    vview *v = nvn_hm_get(&g_views, &im); g_tex_gen++;
    while (v) { vview *n = v->next; if(completed)vkDestroyImageView(V.dev,v->v,NULL);else vk_defer_free_view(v->v); free(v); v = n; }
    nvn_hm_del(&g_views, &im);
    pthread_mutex_unlock(&g_view_mu);
}
static void vk_tex_view_drop_all(vkimg_t *im){vk_tex_view_drop_all_mode(im,0);}
static VkComponentSwizzle swz_comp(int nvn) {   // NVN swizzle enum: 0 zero 1 one 2 R 3 G 4 B 5 A
    switch (nvn) { case 0: return VK_COMPONENT_SWIZZLE_ZERO; case 1: return VK_COMPONENT_SWIZZLE_ONE; case 2: return VK_COMPONENT_SWIZZLE_R; case 3: return VK_COMPONENT_SWIZZLE_G; case 4: return VK_COMPONENT_SWIZZLE_B; default: return VK_COMPONENT_SWIZZLE_A; }
}
static VkComponentSwizzle apply(VkComponentSwizzle outer, const VkComponentMapping *inner, VkComponentSwizzle self) {   // outer picks a channel of what inner produces
    if (outer == VK_COMPONENT_SWIZZLE_IDENTITY) outer = self;
    switch (outer) {
    case VK_COMPONENT_SWIZZLE_R: return inner->r == VK_COMPONENT_SWIZZLE_IDENTITY ? VK_COMPONENT_SWIZZLE_R : inner->r;
    case VK_COMPONENT_SWIZZLE_G: return inner->g == VK_COMPONENT_SWIZZLE_IDENTITY ? VK_COMPONENT_SWIZZLE_G : inner->g;
    case VK_COMPONENT_SWIZZLE_B: return inner->b == VK_COMPONENT_SWIZZLE_IDENTITY ? VK_COMPONENT_SWIZZLE_B : inner->b;
    case VK_COMPONENT_SWIZZLE_A: return inner->a == VK_COMPONENT_SWIZZLE_IDENTITY ? VK_COMPONENT_SWIZZLE_A : inner->a;
    default: return outer;
    }
}
__thread VkFormat vk_view_fmt; __thread uint32_t vk_view_layers;
static VkImageView vk_paint_view(int arrayed, int colour);
// The translator wraps an untyped 1D fetch into rows. Expose the same texels
// through the linear texture upload path when NVN binds a buffer to that slot.
VkImageView vk_tbuf_rows_view(const tex_t *t, const view_t *v, vkimg_t **img_out) {
    const vkfmt_t *fmt = vk_fmt(t->d.format);
    uint32_t width, height, stride;
    if (!t->pool || !t->mem || t->off < 0 || !fmt || fmt->compressed || fmt->depth || fmt->stencil ||
        !nvn_tbuf_rows(t->d.width, fmt->bpb, 1, &width, &height, &stride) ||
        width > V.props.limits.maxImageDimension2D || height > V.props.limits.maxImageDimension2D)
        return VK_NULL_HANDLE;

    uint64_t bytes = (uint64_t)stride * height;
    if ((uint64_t)t->off > t->pool->size || bytes > t->pool->size - (uint64_t)t->off)
        return VK_NULL_HANDLE;

    tex_t rows = *t;
    rows.d.target = NVN_TEXTURE_TARGET_2D;
    rows.d.width = width;
    rows.d.height = height;
    rows.d.depth = rows.d.levels = rows.d.samples = 1;
    rows.d.flags = NVN_TEXTURE_FLAGS_LINEAR;
    rows.d.stride = stride;
    rows.has_layout = 0;
    rows.L.size = rows.L.layer_size = bytes;
    return vk_tex_view(&rows, v, 1, 0, 0, img_out);
}

VkImageView vk_tex_view(const tex_t *t, const view_t *vw, int dim, int arrayed, int purpose, vkimg_t **img_out) {
    int as_attachment=purpose==1 || purpose==3,storage=purpose==2;
    if(t && t->pool && nvn_sparse_pool(t->pool) && VK_LIVE_ENV("DM_NVN_SPARSE_TRACE"))
        VKLOG("sparse view ser=%llu format=%#x attachment=%d dim=%d arrayed=%d CPU-readable=%d view-layers=%u+%u set=%d view-levels=%u+%u set=%d",(unsigned long long)t->serial,t->d.format,as_attachment,dim,arrayed,nvn_sparse_cpu_readable(t->pool,(uint64_t)(uintptr_t)t->mem,t->L.size),vw?vw->min_layer:0,vw?vw->nlayers:0,vw?vw->set_layers:0,vw?vw->base_level:0,vw?vw->nlevels:0,vw?vw->set_levels:0);
    vkimg_t *im = resolve_texture(t, purpose == 0, purpose==3); if (img_out) *img_out = im;
    if (purpose == 3) purpose = 1;
    if (!im) return VK_NULL_HANDLE;
    if (storage && !(im->usage & VK_IMAGE_USAGE_STORAGE_BIT)) die("[RED] [vk] storage view of image without storage usage (format %d, nvn flags %#x)", im->fmt, t->d.flags);
    if (!purpose) {   // DM_VK_TEXPAINT=map: magenta BC7, green BC1, blue 4-byte uncompressed, yellow 1-2 byte
        const char *pt = VK_LIVE_ENV("DM_VK_TEXPAINT");
        if (pt && !strcasecmp(pt, "map")) {
            const vkfmt_t *pf = vk_fmt(t->d.format); int c = -1;
            if (pf && pf->compressed) c = pf->bpb >= 16 ? 0 : 1; else if (pf) c = pf->bpb >= 4 ? 2 : 3;
            if (c >= 0) { vk_view_fmt = VK_FORMAT_R8G8B8A8_UNORM; vk_view_layers = arrayed ? 6 : 1; return vk_paint_view(arrayed, c); }
        } }
    if (as_attachment) vk_tex_mark_gpu_write(im); else if (im->novl) alias_check(im);
    vk_watch(im, as_attachment ? "attachment" : "sampled or image");
    if (!purpose) { void vk_texdump_note(vkimg_t *im); vk_texdump_note(im); }
    const vkfmt_t *f = vk_fmt(vw && vw->set_format ? vw->format : t->d.format); if (!f) f = vk_fmt(t->d.format);
    uint32_t lv0 = vw && vw->set_levels ? vw->base_level : 0, nlv = vw && vw->set_levels ? vw->nlevels : im->levels - lv0;
    if (lv0 >= im->levels) lv0 = im->levels - 1; if (!nlv || lv0 + nlv > im->levels) nlv = im->levels - lv0;
    // a 3D image drawn into: the view's layers are depth slices of its level (the image is 2D-array compatible). Xenoblade Chronicles 3 renders its 16x16x16 colour grading
    // LUT one slice per pass through 2D views at layers 0-15; clamped to the image's one layer, every slice went to slice 0, and the graded title sky came out flat blue
    uint32_t nlay = as_attachment && im->vtype == VK_IMAGE_VIEW_TYPE_3D ? (im->d >> lv0 ? im->d >> lv0 : 1) : im->layers;
    uint32_t ly0 = vw && vw->set_layers ? vw->min_layer : 0, nly = vw && vw->set_layers ? vw->nlayers : nlay - ly0;
    if (ly0 >= nlay) ly0 = nlay - 1; if (!nly || ly0 + nly > nlay) nly = nlay - ly0;
    int target = vw && vw->set_target ? vw->target : im->target;
    VkImageViewType type = vtype_of(target);
    // what the shader declares wins over the object's target (a 2D render target sampled as an array, a cube face read as 2D)
    if (dim != 0xff && !as_attachment) {
        VkImageViewType want = dim == 0 ? (arrayed ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D) : dim == 1 ? (arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D) :
                               dim == 2 ? VK_IMAGE_VIEW_TYPE_3D : dim == 3 ? (arrayed ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE) : type;
        if (want == VK_IMAGE_VIEW_TYPE_2D && type == VK_IMAGE_VIEW_TYPE_2D_ARRAY) nly = 1;
        if ((want == VK_IMAGE_VIEW_TYPE_CUBE || want == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) &&
            (im->layers < 6 || nly % 6 || (im->vtype != VK_IMAGE_VIEW_TYPE_CUBE && im->vtype != VK_IMAGE_VIEW_TYPE_CUBE_ARRAY)))
            return VK_NULL_HANDLE;
        if (want == VK_IMAGE_VIEW_TYPE_CUBE) nly = 6;
        if ((want == VK_IMAGE_VIEW_TYPE_3D) != (im->vtype == VK_IMAGE_VIEW_TYPE_3D)) return VK_NULL_HANDLE;
        if ((want == VK_IMAGE_VIEW_TYPE_1D || want == VK_IMAGE_VIEW_TYPE_1D_ARRAY) !=
            (im->vtype == VK_IMAGE_VIEW_TYPE_1D || im->vtype == VK_IMAGE_VIEW_TYPE_1D_ARRAY)) return VK_NULL_HANDLE;
        type = want;
    }
    if (as_attachment) { type = im->layers > 1 && nly > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : (im->vtype == VK_IMAGE_VIEW_TYPE_3D ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D); nlv = 1; }
    if ((type == VK_IMAGE_VIEW_TYPE_1D || type == VK_IMAGE_VIEW_TYPE_1D_ARRAY) !=
        (im->vtype == VK_IMAGE_VIEW_TYPE_1D || im->vtype == VK_IMAGE_VIEW_TYPE_1D_ARRAY)) return VK_NULL_HANDLE;
    if (type == VK_IMAGE_VIEW_TYPE_2D || type == VK_IMAGE_VIEW_TYPE_1D || type == VK_IMAGE_VIEW_TYPE_3D) nly = 1;
    VkImageAspectFlags aspect = im->aspect;
    if (aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) && !as_attachment)
        aspect = (!f->depth || t->stencil || (vw && vw->set_dsmode && vw->dsmode == 1)) ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;   // (STENCIL8 alone may be stored combined)
    if(storage)nlv=1;
    VkComponentMapping swz = f->swz;
    if (!purpose) {
        if (t->set_swz) { VkComponentMapping o = swz; swz.r = apply(swz_comp(t->swz & 7), &o, VK_COMPONENT_SWIZZLE_R); swz.g = apply(swz_comp(t->swz >> 3 & 7), &o, VK_COMPONENT_SWIZZLE_G);
                          swz.b = apply(swz_comp(t->swz >> 6 & 7), &o, VK_COMPONENT_SWIZZLE_B); swz.a = apply(swz_comp(t->swz >> 9 & 7), &o, VK_COMPONENT_SWIZZLE_A); }
        if (vw && vw->set_swizzle) { VkComponentMapping o = swz; swz.r = apply(swz_comp(vw->swz[0]), &o, VK_COMPONENT_SWIZZLE_R); swz.g = apply(swz_comp(vw->swz[1]), &o, VK_COMPONENT_SWIZZLE_G);
                                     swz.b = apply(swz_comp(vw->swz[2]), &o, VK_COMPONENT_SWIZZLE_B); swz.a = apply(swz_comp(vw->swz[3]), &o, VK_COMPONENT_SWIZZLE_A); }
    } else swz = (VkComponentMapping){0};
    VkFormat fmt = f->vk;
    const vkfmt_t *base = vk_fmt(im->nvn_format);
    int block_view = base->compressed && !f->compressed && !f->depth && !f->stencil && f->bpb == base->bpb &&
        (im->cflags & VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT);
    if (block_view && (nlv != 1 || nly != 1)) {
        VKRED_ONCE(86, "uncompressed block view requires one mip and one layer (requested %u, %u)", nlv, nly);
        return VK_NULL_HANDLE;
    }
    if ((im->aspect & ~VK_IMAGE_ASPECT_COLOR_BIT) || (f->compressed != base->compressed && !block_view)) fmt = im->fmt;
    // DM_VK_TEXLOG: a compressed image sampled through a view of another compressed format (Vulkan allows it with BLOCK_TEXEL_VIEW_COMPATIBLE).
    // The GPU then decodes the stored blocks as that format: every 4x4 block becomes a colour of its own, which is what a confetti surface looks like
    if (!as_attachment && f->compressed && (VkFormat)f->vk != im->fmt && texlog_left()) {
        static int n; if (n++ < 40) VKLOG("[tex] compressed view in ANOTHER format: serial %llu image %d (nvn %#x) view %d (nvn %#x) %ux%u level %u",
                                          (unsigned long long)t->serial, (int)im->fmt, im->nvn_format, (int)f->vk, vw && vw->set_format ? vw->format : t->d.format,
                                          im->w, im->h, vw && vw->set_levels ? vw->base_level : 0);
    }
    if (im->fixed_fmt && fmt != im->fmt && fmt != im->fmt2) { fmt = im->fmt; static int n; if (n++ < 8) VKLOG("view format %d of a format-listed image (%d): the image's own used", f->vk, im->fmt); }
    // NVN can bind sRGB texture storage to a compute image. Vulkan storage
    // uses the compatible UNORM view of those bytes, with the sRGB view kept for sampling.
    if (storage && (fmt == VK_FORMAT_R8G8B8A8_SRGB || fmt == VK_FORMAT_B8G8R8A8_SRGB || fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32)) {
        fmt = srgb_twin(fmt);
    }
    pthread_mutex_lock(&g_view_mu);
    vview *head = nvn_hm_get(&g_views, &im);
    for (vview *v = head; v; v = v->next)
        if (v->type == type && v->fmt == fmt && v->lv0 == lv0 && v->nlv == nlv && v->ly0 == ly0 && v->nly == nly && v->aspect == aspect && v->attach == purpose && !memcmp(&v->swz, &swz, sizeof swz)) { pthread_mutex_unlock(&g_view_mu); vk_view_fmt = fmt; vk_view_layers = nly; return v->v; }
    VkImageViewUsageCreateInfo uci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, NULL, 0};
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, fmt, &fp);
    uci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (storage) {
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
            pthread_mutex_unlock(&g_view_mu);
            die("[RED] [vk] storage view format %d has no storage-image support (image format %d)", fmt, im->fmt);
        }
        uci.usage = VK_IMAGE_USAGE_STORAGE_BIT;
    }
    else if (as_attachment) {
        uci.usage = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0) | (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : 0);
        if (!uci.usage || (uci.usage & im->usage) != uci.usage) {
            pthread_mutex_unlock(&g_view_mu);
            VKRED_ONCE(87, "unsupported attachment view: image format %d, view %d, requested NVN format %#x", im->fmt, fmt, vw && vw->set_format ? vw->format : t->d.format);
            return VK_NULL_HANDLE;
        }
    }
    else if ((t->d.flags & NVN_TEXTURE_FLAGS_IMAGE) && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) uci.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &uci, 0, im->img, type, fmt, swz, {aspect, lv0, nlv, ly0, nly}};
    VkImageView view; VkResult r = vkCreateImageView(V.dev, &ci, NULL, &view);
    if (r) { pthread_mutex_unlock(&g_view_mu); VKRED_ONCE(15, "vkCreateImageView failed (%d): type %d format %d levels %u+%u layers %u+%u of image %ux%ux%u", r, type, fmt, lv0, nlv, ly0, nly, im->w, im->h, im->layers); return VK_NULL_HANDLE; }
    vview *nv = calloc(1, sizeof *nv); *nv = (vview){view, type, fmt, lv0, nlv, ly0, nly, swz, aspect, purpose, head};
    nvn_hm_put(&g_views, &im, nv);
    pthread_mutex_unlock(&g_view_mu);
    vk_view_fmt = fmt; vk_view_layers = nly;
    return view;
}

// ---------------- texture / sampler ID tables ----------------
// A registration as the replay of each submission sees it. NVN's texture pool is memory the GPU reads as it runs, and a game rewrites an ID once the work
// that used it is done; with the replay on its own thread (DM_NVN_ASYNC) a submission is replayed after the game has gone on, and Xenoblade Chronicles 3
// rewrites about 90 IDs a second with other textures: a frame replayed late drew with the next frame's textures (whole-screen garbage while the camera
// turned). So each registration keeps the number of replay jobs queued when it was made, and a job sees the newest one made before it was queued
// (nvn_jobs_queued / nvn_replaying_job, gfx/nvn/hle_nvn.c); without a replay thread that is always the newest. TREG_OLD older ones per ID, kept for IDs rewritten
enum { TREG_OLD = 3 };
typedef struct { tex_t t; view_t v; uint8_t ok, has_v; uint64_t seq; } treg_ver;
typedef struct { treg_ver cur; treg_ver *old; } treg_t;   // old: TREG_OLD earlier versions, newest first (allocated at the first rewrite)
static treg_t *g_treg; static int g_ntreg;
uint64_t g_tex_gen = 1;   // changes whenever a texture ID is registered again or views go (gfx_vk_exec.c's per-submission view cache)
void mtl_sparse_mapping_changed(void) { __atomic_add_fetch(&g_tex_gen,1,__ATOMIC_RELEASE); }
uint64_t g_samp_gen = 1;  // changes whenever a sampler ID is registered with other parameters (gfx_vk_exec.c samp_cached and the descriptor set memo)
static samp_par *g_sreg; static uint8_t *g_sreg_ok; static VkSampler *g_samp; static int g_nsreg;
static pthread_mutex_t g_rmu = PTHREAD_MUTEX_INITIALIZER;
__attribute__((weak)) uint64_t nvn_jobs_queued(void) { return 0; }
__attribute__((weak)) uint64_t nvn_replaying_job(void) { return 0; }
void mtl_reg_tex(int tid, const tex_t *t, const view_t *v) {
    if (tid < 0) return;
    uint64_t seq = nvn_jobs_queued();
    pthread_mutex_lock(&g_rmu);
    if (tid >= g_ntreg) { int n = tid + 1024; g_treg = realloc(g_treg, n * sizeof *g_treg); memset(g_treg + g_ntreg, 0, (n - g_ntreg) * sizeof *g_treg); g_ntreg = n; }
    g_tex_gen++; treg_t *r = &g_treg[tid];
    if (r->cur.ok && seq) {   // keep the one replaced for the jobs queued before this registration
        if (!r->old) r->old = calloc(TREG_OLD, sizeof *r->old);
        if (r->old) { memmove(r->old + 1, r->old, sizeof *r->old * (TREG_OLD - 1)); r->old[0] = r->cur; }
    }
    r->cur.ok = t != NULL; if (t) r->cur.t = *t; r->cur.has_v = v != NULL; if (v) r->cur.v = *v; r->cur.seq = seq;
    pthread_mutex_unlock(&g_rmu);
}
void mtl_set_tex_pool_n(int n) { (void)n; }
void mtl_reg_image(int tid, const tex_t *t, const view_t *v) {   // an image registers into the same pool index space as a texture (hle_nvn.c: image handles are pool indices;
    // Hyrule Warriors: Age of Calamity registers its compute-write images). On Vulkan it registers like a texture; a bound image's write usage is the exec layer's to handle
    mtl_reg_tex(tid, t, v);
}

static __thread treg_ver t_treg;   // the version a lookup found, copied (the table may be rewritten or grow meanwhile)
vkimg_t *vk_tex_by_id(int tid, const view_t **view_out, const tex_t **tex_out) {
    uint64_t job = nvn_replaying_job();
    pthread_mutex_lock(&g_rmu);
    const treg_ver *r = tid > 0 && tid < g_ntreg ? &g_treg[tid].cur : NULL;
    if (r && job && r->seq >= job && g_treg[tid].old)   // registered after this job was queued: the newest earlier one
        for (int k = 0; k < TREG_OLD; k++) { const treg_ver *o = &g_treg[tid].old[k]; if (!o->ok) break; r = o; if (o->seq < job) break; }
    int ok = r && r->ok; if (ok) t_treg = *r;
    pthread_mutex_unlock(&g_rmu);
    if (!ok) return NULL;
    if (view_out) *view_out = t_treg.has_v ? &t_treg.v : NULL; if (tex_out) *tex_out = &t_treg.t;
    return (vkimg_t *)1;   // presence only: the caller makes the view with vk_tex_view
}
int vk_tex_view_description(vkimg_t *im, VkImageView view, VkImageViewCreateInfo *out) {
    int found = 0; pthread_mutex_lock(&g_view_mu);
    for (vview *v = nvn_hm_get(&g_views, &im); v; v = v->next) if (v->v == view) {
        *out = (VkImageViewCreateInfo){.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image=im->img, .viewType=v->type,
            .format=v->fmt, .components=v->swz, .subresourceRange={v->aspect,v->lv0,v->nlv,v->ly0,v->nly}};
        found = 1; break;
    }
    pthread_mutex_unlock(&g_view_mu); return found;
}
// Metadata only: no views or images are created for this bounded diagnostic.
void vk_registry_dump(const char *directory) {
    char path[1152];snprintf(path,sizeof path,"%s/textures.tsv",directory);FILE *f=fopen(path,"w");
    if(f){fprintf(f,"# id serial target format flags width height depth levels samples pool offset bytes\n");
        pthread_mutex_lock(&g_rmu);int count=g_ntreg;pthread_mutex_unlock(&g_rmu);if(count>1048576)count=1048576;
        for(int id=1;id<count;id++){const tex_t *t;const view_t *v;if(!vk_tex_by_id(id,&v,&t) || !t)continue;
            fprintf(f,"%d\t%llu\t%u\t%#x\t%#x\t%u\t%u\t%u\t%u\t%u\t%p\t%lld\t%llu\n",id,(unsigned long long)t->serial,t->d.target,t->d.format,t->d.flags,t->d.width,t->d.height,t->d.depth,t->d.levels,t->d.samples,(const void*)t->pool,(long long)t->off,(unsigned long long)t->L.size);}
        fclose(f);}
    snprintf(path,sizeof path,"%s/samplers.tsv",directory);f=fopen(path,"w");if(!f)return;
    fprintf(f,"# id min mag wrapS wrapT bias lodMin lodMax anisotropy compare reduction\n");
    pthread_mutex_lock(&g_rmu);for(int id=1;id<g_nsreg && id<4096;id++)if(g_sreg_ok[id]){samp_par *p=&g_sreg[id];
        fprintf(f,"%d\t%u\t%u\t%u\t%u\t%g\t%g\t%g\t%g\t%u\t%u\n",id,p->minf,p->magf,p->ws,p->wt,p->lod_bias,p->lod_min,p->lod_max,p->aniso,p->cmp_mode,p->reduction);}
    pthread_mutex_unlock(&g_rmu);fclose(f);
}
static VkSamplerAddressMode wrap(int w) {
    switch (w) { case 1: return VK_SAMPLER_ADDRESS_MODE_REPEAT; case 6: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; case 2: case 3: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
                 case 4: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; }
}
static VkCompareOp cmp_op(int f) { return f >= 1 && f <= 8 ? (VkCompareOp)(f - 1) : VK_COMPARE_OP_ALWAYS; }   // NVN NEVER..ALWAYS = 1..8, Vulkan 0..7 in the same order
static VkSampler make_sampler(const samp_par *p) {
    VkSamplerCustomBorderColorCreateInfoEXT cb = {VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    VkSamplerReductionModeCreateInfo rd = {VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO, NULL, p->reduction == 1 ? VK_SAMPLER_REDUCTION_MODE_MIN : p->reduction == 2 ? VK_SAMPLER_REDUCTION_MODE_MAX : VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE};
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, p->reduction ? &rd : NULL};
    ci.magFilter = p->magf ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.minFilter = p->minf == 1 || p->minf == 3 || p->minf == 5 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.mipmapMode = p->minf == 4 || p->minf == 5 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = wrap(p->ws); ci.addressModeV = wrap(p->wt); ci.addressModeW = wrap(p->wr);
    ci.mipLodBias = p->lod_bias;
    ci.anisotropyEnable = p->aniso > 1.0f; ci.maxAnisotropy = p->aniso > V.max_aniso ? V.max_aniso : p->aniso;
    ci.compareEnable = p->cmp_mode == 1; ci.compareOp = cmp_op(p->cmp_func);
    ci.minLod = p->lod_min; ci.maxLod = p->minf <= 1 ? 0.25f : p->lod_max;   // no mipmap filter: level 0 only (GL's rule)
    // DM_VK_LOD0=1 (start-up): every sampler reads its view's first level only. An A/B for surfaces that are right up close and wrong from further away
    // (drawn right with it, the lower mip levels are what is wrong). Persona 5 Royal's see-through hall did not change with it (occlusion reports, mtl_sub_counter)
    { static int lod0 = -1; if (lod0 < 0) { const char *e = getenv("DM_VK_LOD0"); lod0 = e && atoi(e); } if (lod0) { ci.minLod = 0; ci.maxLod = 0.25f; ci.mipLodBias = 0; } }
    int border = ci.addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || ci.addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || ci.addressModeW == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    ci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (border) {
        const float *b = p->border;
        if (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 1) ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        else if (b[0] == 1 && b[1] == 1 && b[2] == 1 && b[3] == 1) ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        else if ((b[0] || b[1] || b[2] || b[3]) && V.has_custom_border) {
            ci.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT; memcpy(cb.customBorderColor.float32, b, 16); cb.format = VK_FORMAT_UNDEFINED;
            cb.pNext = (void *)ci.pNext; ci.pNext = &cb;
        }
    }
    VkSampler s; if (vkCreateSampler(V.dev, &ci, NULL, &s)) return VK_NULL_HANDLE;
    return s;
}
void mtl_reg_samp(int sid, const samp_par *sp) {
    if (sid < 0) return;
    pthread_mutex_lock(&g_rmu);
    if (sid >= g_nsreg) { int n = sid + 256; g_sreg = realloc(g_sreg, n * sizeof *g_sreg); g_sreg_ok = realloc(g_sreg_ok, n); g_samp = realloc(g_samp, n * sizeof *g_samp);
        memset(g_sreg_ok + g_nsreg, 0, n - g_nsreg); memset(g_samp + g_nsreg, 0, (n - g_nsreg) * sizeof *g_samp); g_nsreg = n; }
    if (!g_sreg_ok[sid] || memcmp(&g_sreg[sid], sp, sizeof *sp)) { g_sreg[sid] = *sp; g_sreg_ok[sid] = 1; g_samp[sid] = VK_NULL_HANDLE; __atomic_fetch_add(&g_samp_gen, 1, __ATOMIC_RELEASE); }   // samplers are cached by parameters below
    pthread_mutex_unlock(&g_rmu);
}
static nvn_hmap g_samp_cache = {.klen = sizeof(samp_par)};   // samp_par → VkSampler (VkSamplers are never destroyed: few distinct parameter sets)
void vk_samp_describe(int sid, char *out, size_t n) {   // the registered parameters (traces)
    pthread_mutex_lock(&g_rmu);
    if (sid > 0 && sid < g_nsreg && g_sreg_ok[sid]) { const samp_par *p = &g_sreg[sid]; snprintf(out, n, "sampler %d: wrap %d %d %d min %d mag %d lod %g..%g bias %g aniso %g cmp %d/%d red %d border %g %g %g %g", sid, p->ws, p->wt, p->wr,
        p->minf, p->magf, p->lod_min, p->lod_max, p->lod_bias, p->aniso, p->cmp_mode, p->cmp_func, p->reduction, p->border[0], p->border[1], p->border[2], p->border[3]); }
    else snprintf(out, n, "sampler %d: not registered (dummy)", sid);
    pthread_mutex_unlock(&g_rmu);
}
VkSampler vk_samp_by_id(int sid) {
    pthread_mutex_lock(&g_rmu);
    VkSampler s = VK_NULL_HANDLE;
    if (sid > 0 && sid < g_nsreg && g_sreg_ok[sid]) {
        s = g_samp[sid];
        if (!s) { s = nvn_hm_get(&g_samp_cache, &g_sreg[sid]); if (!s) { s = make_sampler(&g_sreg[sid]); if (s) nvn_hm_put(&g_samp_cache, &g_sreg[sid], s); } g_samp[sid] = s; }
    }
    pthread_mutex_unlock(&g_rmu);
    return s;
}
VkSampler vk_dummy_sampler(void) {
    static VkSampler s; if (s) return s;
    samp_par p = {0}; p.magf = 1; p.minf = 1; p.lod_max = 1000; p.aniso = 1; s = make_sampler(&p); return s;
}
VkSampler vk_dummy_compare_sampler(void) {
    static VkSampler sampler;
    if (!sampler) {
        samp_par p = {0};
        p.aniso = 1; p.cmp_mode = 1; p.cmp_func = 8;
        sampler = make_sampler(&p);
    }
    return sampler;
}
int vk_samp_parameters(VkSampler sampler, samp_par *out) {
    if (sampler == vk_dummy_sampler()) { memset(out,0,sizeof *out);out->magf=out->minf=1;out->lod_max=1000;out->aniso=1;return 1; }
    // VkSamplers in the parameter cache live for the device's lifetime.
    enum { PARAMETER_SLOTS = 64 };
    static _Thread_local struct { VkSampler sampler; samp_par parameters; } cached[PARAMETER_SLOTS];
    unsigned index = ((uintptr_t)sampler >> 4) % PARAMETER_SLOTS;
    if (sampler && cached[index].sampler == sampler) {
        *out = cached[index].parameters;
        return 1;
    }
    int found=0;pthread_mutex_lock(&g_rmu);
    for(uint32_t i=0;i<g_samp_cache.cap;i++)if(g_samp_cache.vals[i]==(void*)sampler){memcpy(out,g_samp_cache.keys+(size_t)i*g_samp_cache.klen,sizeof *out);found=1;break;}
    pthread_mutex_unlock(&g_rmu);
    if (found) cached[index] = (typeof(cached[0])){sampler, *out};
    return found;
}
VkSampler vk_samp_nearest(VkSampler sampler) {
    samp_par p;
    if (!vk_samp_parameters(sampler, &p) || p.cmp_mode == 1) return sampler;
    if (p.magf == 0 && (p.minf == 0 || p.minf == 2) && p.aniso <= 1) return sampler;
    p.magf = 0;
    p.minf = p.minf <= 1 ? 0 : 2;
    p.aniso = 1;
    pthread_mutex_lock(&g_rmu);
    VkSampler nearest = nvn_hm_get(&g_samp_cache, &p);
    if (!nearest) {
        nearest = make_sampler(&p);
        if (nearest) nvn_hm_put(&g_samp_cache, &p, nearest);
    }
    pthread_mutex_unlock(&g_rmu);
    return nearest;
}
// ---------------- dummies: what an unbound slot reads (zeros) ----------------
VkImageView vk_dummy_view(int dim, int arrayed, int ms, int storage, int numeric) {
    static _Atomic(VkImageView) cache[4][2][2][2][3]; static vkimg_t *imgs[4][2][2][3]; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    int d = dim == 0 ? 0 : dim == 2 ? 2 : dim == 3 ? 3 : 1; arrayed = !!arrayed; ms = !!ms && d == 1; storage = !!storage;
    _Atomic(VkImageView) *entry = &cache[d][arrayed][ms][storage][numeric];
    VkImageView v = atomic_load_explicit(entry, memory_order_acquire);
    if (v) return v;
    VkImageAspectFlags aspect = numeric == VK_DUMMY_DEPTH ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    pthread_mutex_lock(&mu);
    v = atomic_load_explicit(entry, memory_order_relaxed);
    if (!v) {
        VkImageViewType type = d == 0 ? (arrayed ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D) : d == 2 ? VK_IMAGE_VIEW_TYPE_3D : d == 3 ? (arrayed ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE) : (arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
        vkimg_t **pi = &imgs[d][ms][storage][numeric];
        if (!*pi) {
            tex_t t; memset(&t, 0, sizeof t); t.magic = MAGIC('T', 'E', 'X', 0); t.serial = 1;
            t.d.format = numeric == VK_DUMMY_DEPTH ? NVN_FORMAT_DEPTH16 : numeric == VK_DUMMY_UINT ? 0x27 : 0x25;
            t.d.width = t.d.height = 1; t.d.depth = d == 3 ? 12 : 6; t.d.levels = 1; t.d.samples = ms ? 4 : 0;
            t.d.target = d == 0 ? 3 : d == 2 ? 2 : d == 3 ? 9 : ms ? 6 : 4; t.d.flags = storage ? NVN_TEXTURE_FLAGS_IMAGE : 0;
            if (d == 2) t.d.depth = 1;
            *pi = img_new(&t, vk_fmt(t.d.format), type);
            VkCommandBuffer cb = vk_upload_cmd(); vk_tex_prepare(cb, *pi);
            VkImageSubresourceRange rg = {aspect, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
            if (numeric == VK_DUMMY_DEPTH) {
                VkClearDepthStencilValue z = {1.0f, 0};
                vkCmdClearDepthStencilImage(cb, (*pi)->img, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rg);
            } else if (!ms) {
                VkClearColorValue z = {{0}};
                vkCmdClearColorImage(cb, (*pi)->img, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rg);
            }
        }
        vkimg_t *im = *pi;
        uint32_t nly = type == VK_IMAGE_VIEW_TYPE_CUBE ? 6 : type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY ? 12 : arrayed ? im->layers : 1;
        VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, im->img, type, im->fmt, {0}, {aspect, 0, 1, 0, nly}};
        VKCHK(vkCreateImageView(V.dev, &ci, NULL, &v)); atomic_store_explicit(entry, v, memory_order_release);
    }
    pthread_mutex_unlock(&mu);
    return v;
}
// DM_VK_TEXPAINT=map: every sampled texture is replaced by a 1x1 colour of its family, so one frame says which family a wrong surface draws.
// (A view substitution, not a clear: vkCmdClearColorImage is not defined for a block-compressed image, so painting the pixels silently did nothing)
static VkImageView g_pv[2][4]; static vkimg_t *g_pvi[4];
static VkImageView vk_paint_view(int arrayed, int colour) {
    arrayed = !!arrayed;
    if (g_pv[arrayed][colour]) return g_pv[arrayed][colour];
    if (!g_pvi[colour]) {
        static const float col[4][4] = {{1, 0, 1, 1}, {0, 1, 0, 1}, {0, 0.25f, 1, 1}, {1, 1, 0, 1}};   // magenta, green, blue, yellow
        tex_t t; memset(&t, 0, sizeof t); t.magic = MAGIC('T', 'E', 'X', 0); t.serial = 2 + (uint64_t)colour; t.d.format = 0x25;
        t.d.width = t.d.height = 1; t.d.depth = 6; t.d.levels = 1; t.d.target = 4;
        g_pvi[colour] = img_new(&t, vk_fmt(t.d.format), vtype_of(t.d.target));
        VkCommandBuffer cb = vk_upload_cmd(); vk_tex_prepare(cb, g_pvi[colour]);
        VkClearColorValue c; memcpy(c.float32, col[colour], 16);
        VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdClearColorImage(cb, g_pvi[colour]->img, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &rg);
    }
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, g_pvi[colour]->img,
        arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0},
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, arrayed ? 6u : 1u}};
    VKCHK(vkCreateImageView(V.dev, &ci, NULL, &g_pv[arrayed][colour]));
    return g_pv[arrayed][colour];
}
VkBufferView vk_dummy_tbuf(int storage) {
    static VkBufferView v[2]; static VkBuffer b; static VkDeviceMemory m; storage = !!storage;
    if (v[storage]) return v[storage];
    if (!b) {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, 65536, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &b)); VkMemoryRequirements req; vkGetBufferMemoryRequirements(V.dev, b, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &m)); VKCHK(vkBindBufferMemory(V.dev, b, m, 0));
        void *p; VKCHK(vkMapMemory(V.dev, m, 0, VK_WHOLE_SIZE, 0, &p)); memset(p, 0, 65536);
    }
    VkBufferViewCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, NULL, 0, b, VK_FORMAT_R32_UINT, 0, 65536};
    VKCHK(vkCreateBufferView(V.dev, &ci, NULL, &v[storage]));
    return v[storage];
}
// A sampled buffer texture that starts below the device's view alignment (minTexelBufferOffsetAlignment, 64 on the Legion Y700; NVN takes any element): its bytes at an aligned
// offset, copied on the GPU in the upload buffer, so as the CPU and the earlier submissions left them. With a dummy view instead, Stellar Blade's Niagara counter reset read an empty
// list in most of a level's first frames, the GPU particles were written past their slots and drew as coloured blocks. Unreal gives draws "the rest of" a 1 MB upload buffer from
// their own first element (73 of the 100 views in four such pools were misaligned), so a view inside a copy of this submission, a whole number of alignments after its start, shares it
static void texel_aligned(vkpool_t *pl, VkDeviceSize offset, VkDeviceSize bytes, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *at) {
    enum { NC = 64 }; static struct { uint64_t pool, sub; VkDeviceSize lo, hi, o; VkBuffer b; } c[NC]; static unsigned next;
    static uint64_t views, copies, copied; uint64_t sub = mtl_last_fence() + 1;   // the submission being recorded: scratch lives as long
    views++; if (!(views & (views - 1))) VKLOG("misaligned sampled texels: %llu views, %llu copies, %.1f MB so far", (unsigned long long)views, (unsigned long long)copies, copied / 1048576.0);
    for (int i = 0; i < NC; i++) if (c[i].sub == sub && c[i].pool == pl->serial && c[i].lo <= offset && offset + bytes <= c[i].hi && (offset - c[i].lo) % align == 0) {
        *buf = c[i].b; *at = c[i].o + (offset - c[i].lo); return; }
    if (vk_gpu_wrote_open(pl->lo + offset, bytes)) VKRED_ONCE(2, "misaligned sampled texels (%llu bytes) overlap a GPU write of the same submission: they are read as they were before it", (unsigned long long)bytes);
    vk_scratch(bytes, align, buf, at);
    VkCommandBuffer cb = vk_upload_cmd(); vk_img_barrier_all(cb);   // after the writes of earlier submissions
    vkCmdCopyBuffer(cb, vk_pool_buffer(pl), *buf, 1, &(VkBufferCopy){offset, *at, bytes});
    c[next++ % NC] = (typeof(c[0])){pl->serial, sub, offset, offset + bytes, *at, *buf}; copies++; copied += bytes;
}
// a buffer texture's texel buffer view over its pool (cached by texture contents: the registered copy)
VkBufferView vk_tbuf_view(const tex_t *t, int float_view, int storage, vk_texel_copy *unaligned) {
    static nvn_hmap cache = {.klen = 24}; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    // keyed by the pool too: a pool finalized and another made at the same address has a new VkBuffer, and the old one's memory is freed once the GPU is past it. Keyed by address
    // alone, the view over the old buffer was handed out again and shaders read and wrote freed memory, which the kernel gives to newer buffers (Xenoblade Chronicles 3: the
    // allocator kept inside one of its memory pools had its tree bins overwritten during the opening movie, and malloc crashed at the next scene)
    vkpool_t *pl = t->mem ? vk_pool_of((uint64_t)(uintptr_t)t->mem, 1) : NULL;
    const vkfmt_t *f = vk_fmt(t->d.format);
    VkFormat format = f ? f->vk : VK_FORMAT_UNDEFINED;
    if (float_view && (format == VK_FORMAT_R32_UINT || format == VK_FORMAT_R32_SINT)) {
        format = VK_FORMAT_R32_SFLOAT;
        static int reported;
        if (!reported++) VKLOG("R32 float storage texel view aliases an integer buffer");
    }
    uint64_t address = (uint64_t)(uintptr_t)t->mem;
    if (!pl || !f || !t->d.width || t->d.width > V.props.limits.maxTexelBufferElements) {
        VKRED_ONCE(0, "invalid buffer texture range (format %#x, %u elements)", t->d.format, t->d.width);
        return VK_NULL_HANDLE;
    }
    VkDeviceSize bytes = (VkDeviceSize)t->d.width * f->bpb, offset = address - pl->lo;
    VkDeviceSize align = V.props.limits.minTexelBufferOffsetAlignment;
    if (bytes > pl->hi - address) return VK_NULL_HANDLE;
    if (offset % align) {
        if (!storage) {   // one view per texture and submission, so draws that bind the same textures still share a descriptor set
            enum { NV = 256 }; static struct { uint64_t mem, pool, sub; VkFormat f; uint32_t n; VkBufferView v; } c[NV];
            uint64_t sub = mtl_last_fence() + 1; unsigned i = (unsigned)((address >> 2) * 0x9E3779B1u >> 24) % NV;
            if (c[i].mem == address && c[i].pool == pl->serial && c[i].sub == sub && c[i].f == format && c[i].n == t->d.width) return c[i].v;
            VkBuffer b; VkDeviceSize o; texel_aligned(pl, offset, bytes, align, &b, &o);
            VkBufferViewCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, NULL, 0, b, format, o, bytes}; VkBufferView v;
            if (vkCreateBufferView(V.dev, &ci, NULL, &v)) return VK_NULL_HANDLE;
            vk_defer_free_buffer_view(v); c[i] = (typeof(c[0])){address, pl->serial, sub, format, t->d.width, v};
            return v;
        }
        if (!unaligned) {
            VKRED_ONCE(1, "storage buffer texture is misaligned (format %#x, %u elements)", t->d.format, t->d.width);
            return VK_NULL_HANDLE;
        }
        // Keep the original format and bounds when NVN uses a smaller alignment.
        VkBuffer scratch; VkDeviceSize scratch_offset;
        vk_scratch_texels(bytes, align, &scratch, &scratch_offset);
        VkBufferViewCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, NULL, 0, scratch, format, scratch_offset, bytes};
        VkBufferView view;
        if (vkCreateBufferView(V.dev, &ci, NULL, &view)) return VK_NULL_HANDLE;
        vk_defer_free_buffer_view(view);
        *unaligned = (vk_texel_copy){vk_pool_buffer(pl), scratch, {scratch_offset, offset, bytes}, address};
        static int reported;
        if (!reported++) VKLOG("staging misaligned storage texels (offset %#llx, device alignment %llu)",
            (unsigned long long)offset, (unsigned long long)align);
        return view;
    }
    struct { uint64_t mem, pool; uint32_t fmt, n; } k = {(uint64_t)(uintptr_t)t->mem, pl ? pl->serial : 0, (uint32_t)format, t->d.width};
    pthread_mutex_lock(&mu);
    VkBufferView v = nvn_hm_get(&cache, &k);
    if (!v) {
        VkBufferViewCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, NULL, 0, vk_pool_buffer(pl), format, offset, bytes};
        if (vkCreateBufferView(V.dev, &ci, NULL, &v)) v = VK_NULL_HANDLE; else nvn_hm_put(&cache, &k, v);
    }
    pthread_mutex_unlock(&mu);
    return v;
}
// CPU readback of texels (ReadTexels): the image copied to scratch memory by a submission of its own, waited for
void mtl_read_texels(const tex_t *t, unsigned level, unsigned layer0, const NVNcopyRegion *r, uint8_t *dst, size_t row, size_t img) {
    void mtl_sub_begin(void); uint64_t mtl_sub_commit(void); int mtl_wait(uint64_t, uint64_t);
    mtl_sub_begin();
    vkimg_t *im = vk_tex(t); const vkfmt_t *f = vk_fmt(t->d.format);
    size_t depth = r->depth ? r->depth : 1;
    if (!im || !f) { mtl_sub_commit(); for (size_t z = 0; z < depth; z++) for (int y = 0; y < r->height; y++) memset(dst + z * img + (size_t)y * row, 0, row); return; }
    unsigned bw = f->bw ? f->bw : 1, bh = f->bh ? f->bh : 1;
    size_t pitch = (size_t)((r->width + bw - 1) / bw) * f->bpb, rows = (r->height + bh - 1) / bh;
    VkBuffer sb; VkDeviceSize so; uint8_t *p = vk_scratch(pitch * rows * depth, 16, &sb, &so);
    VkCommandBuffer cb = vk_cmd(); vk_tex_prepare(cb, im); vk_img_barrier_all(cb);
    int is3d = im->d > 1;
    VkBufferImageCopy c = {so, 0, 0, {im->aspect & VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT, level, is3d ? 0 : layer0 + (uint32_t)r->zoffset, is3d ? 1 : (uint32_t)depth},
                           {r->xoffset, r->yoffset, is3d ? r->zoffset : 0}, {(uint32_t)r->width, (uint32_t)r->height, is3d ? (uint32_t)depth : 1}};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, sb, 1, &c);
    mtl_wait(mtl_sub_commit(), ~0ull);
    for (size_t z = 0; z < depth; z++) for (size_t y = 0; y < rows; y++) memcpy(dst + z * img + y * row, p + (z * rows + y) * pitch, pitch < row ? pitch : row);
}
