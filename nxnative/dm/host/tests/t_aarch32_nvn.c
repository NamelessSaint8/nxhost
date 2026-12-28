#include "../aarch32/aarch32_cpu.h"
#include "../aarch32/aarch32_nvn.h"
#include "nvn_obj.h"
#include "nvn_protos.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    GUEST_PAGE = 0x2000, VENEERS = 0x40000000, BUILDER = 0x2040, DEVICE = 0x2100,
    QUEUE = 0x2200, SYNC = 0x2300, COMMAND_BUFFER = 0x2400, OUTPUT = 0x2500,
    PROC_NAME = 0x2600, POOL_BUILDER = 0x2700, POOL = 0x2800, NEXT_POOL = 0x2900,
    TEXTURE_POOL = 0x2a00, SAMPLER_POOL = 0x2b00,
    TEXTURE_BUILDER = 0x2c00, TEXTURE = 0x2d00, NEXT_TEXTURE = 0x2e00,
    WINDOW_BUILDER = 0x2f00, WINDOW = 0x3000, TEXTURE_ARRAY = 0x3100, CROP_STACK = 0x3200,
    POLYGON_STATE = 0x3300, COLOR_STATE = 0x3304, CHANNEL_STATE = 0x3308, COPIED_STATE = 0x3310,
    DEPTH_STENCIL_STATE = 0x3324, BLEND_STATE = 0x3330,
    SAMPLER_BUILDER = 0x3340, SAMPLER = 0x3380,
    VERTEX_STREAM = 0x33c4, VERTEX_ATTRIB = 0x33d0,
    TEXTURE_VIEW = 0x33e0,
    SHADER_POOL = 0x3400, PROGRAM = 0x3440, SHADER_STAGES = 0x34a0, SHADER_CONTROL = 0x3500,
    REPLACEMENT_POOL = 0x3e00, REGISTERED_TEXTURE = 0x3e40, REPLACEMENT_TEXTURE = 0x3f00,
    BUFFER_BUILDER = 0x3f40, BUFFER = 0x3f80,
    COMMAND_ARRAY = 0x3d80,
    NATIVE_WINDOW_TOKEN = 0x40004000,
    STORAGE = 0x4000, NEXT_STORAGE = 0x5000, SHADER_STORAGE = 0x6000,
    REPLACEMENT_STORAGE = 0x7000, PAGE_SIZE = 0x1000,
};

struct dm_a32_cpu { uint8_t memory[0x6000]; unsigned pinned; };
static struct dm_a32_cpu *pool_cpu;
static unsigned pin_calls, unpin_calls;

void (*g_nvn_on_shader)(const uint8_t key[8], const void *control, uint64_t data, uint32_t ncode);

int dm_a32_cpu_add_hook(struct dm_a32_cpu *cpu, uint32_t address, uint32_t expected,
                       uint32_t id, int return_to_caller)
{
    (void)cpu; (void)address; (void)expected; (void)id; (void)return_to_caller;
    return -1;   // the fixture dispatches entry points directly
}

int prog_key(const prog_t *program, unsigned stage, uint8_t key[8])
{
    (void)program; (void)stage; (void)key;
    return 0;   // this fixture does not capture shaders
}

int prog_stage(const prog_t *program, unsigned stage)
{
    (void)program; (void)stage;
    return -1;
}

void nvn_ctl_lens(const void *control, uint32_t *control_size, uint32_t *code_size)
{
    *control_size = 0x880;
    memcpy(code_size, (const uint8_t *)control + 0x704, sizeof *code_size);
}

void *dm_a32_cpu_writable_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    if (address < GUEST_PAGE || address - GUEST_PAGE >= sizeof cpu->memory ||
        size > sizeof cpu->memory - (address - GUEST_PAGE)) return NULL;
    return cpu->memory + (address - GUEST_PAGE);
}

int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size)
{
    const void *memory = dm_a32_cpu_writable_span(cpu, address, size);
    if (!memory) return -1;
    memcpy(out, memory, size);
    return 0;
}

int dm_a32_cpu_write(void *cpu, uint32_t address, const void *in, size_t size)
{
    void *memory = dm_a32_cpu_writable_span(cpu, address, size);
    if (!memory) return -1;
    memcpy(memory, in, size);
    return 0;
}

static unsigned pin_bit(uint32_t address)
{
    assert(address == STORAGE || address == NEXT_STORAGE || address == SHADER_STORAGE || address == REPLACEMENT_STORAGE);
    return 1u << ((address - STORAGE) / PAGE_SIZE);
}

void *dm_a32_cpu_pin_writable_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size)
{
    assert(size == PAGE_SIZE);
    if (cpu->pinned & pin_bit(address)) return NULL;
    cpu->pinned |= pin_bit(address);
    ++pin_calls;
    return dm_a32_cpu_writable_span(cpu, address, size);
}

void dm_a32_cpu_unpin_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size)
{
    assert(size == PAGE_SIZE && (cpu->pinned & pin_bit(address)));
    cpu->pinned &= ~pin_bit(address);
    ++unpin_calls;
}

static NVNdeviceBuilder *device_builder;
static NVNqueueBuilder *queue_builder;
static NVNdevice *device;
static NVNqueue *queue;
static NVNsync *sync;
static NVNcommandBuffer *command_buffer;
static unsigned fences, flushes, finalized, device_queries;
static NVNmemoryPoolBuilder *pool_builder;
static void *native_storage;
static unsigned pool_initializes, pool_finalizes, pool_labels;
static NVNtexturePool *texture_descriptors;
static uintptr_t texture_descriptor_backing;
static NVNtexture *registered_texture, *replacement_texture;
static const NVNtexture *registered_slots[8];
static unsigned descriptor_updates, descriptor_clears, registered_texture_finalizes;
static NVNsamplerPool *sampler_descriptors;
static unsigned texture_inits, sampler_inits, texture_finalizes, sampler_finalizes;
static NVNsamplerBuilder *sampler_builder;
static NVNsampler *sampler;
static unsigned sampler_objects, sampler_registered, sampler_finalized;
static uint32_t guest_fp[64];
static NVNtextureBuilder *texture_builder;
static NVNtexture *texture, *next_texture;
static NVNmemoryPool *texture_native_pool;
static ptrdiff_t texture_native_offset;
static unsigned texture_objects, texture_finalized, compressible_pools;
static NVNwindowBuilder *window_builder;
static NVNwindow *window;
static int native_window;
static int window_live, pool_flags, window_texture_count;
static NVNnativeWindow native_window_binding;
static NVNtexture *window_textures[4];
static unsigned window_objects, window_finalized, crops, present_intervals;
static unsigned window_acquires, queue_acquires, presents, sync_waits;
static int fail_acquire;
static NVNprogram *program;
static const uint8_t *program_control;
static unsigned program_shaders, programs_finalized, program_labels, shader_flushes;
static NVNbufferBuilder *buffer_builder;
static NVNbuffer *buffer;
static NVNmemoryPool *buffer_storage;
static unsigned buffer_objects, buffer_finalizes;
static uint8_t *command_backing;
static NVNcommandHandle native_records[2];
static unsigned recorded, granted, retired_grants, control_grants, submitted, finished, command_handles_finalized;
static unsigned bound_sampler_pools, bound_texture_pools, barriers;
static unsigned queue_waits, copy_rows, copy_images, texture_copies;
static unsigned texture_blits;
static unsigned command_scissors, command_viewports, command_targets;
static unsigned color_clears, depth_clears;
static unsigned program_binds, state_binds, alpha_refs, stencil_values;
static unsigned texture_handles, texture_binds, array_draws, indexed_draws;
static unsigned uniform_binds;
static unsigned stream_binds, attribute_binds, vertex_binds;
static int recording;
static struct {
    int active, timeout;
    unsigned grants, recorded, releases, submits;
} command_ring;

static void device_get_integer(const NVNdevice *d, NVNdeviceInfo item, int *out)
{
    assert(d == NULL);
    switch (item) {
    case NVN_DEVICE_INFO_API_MAJOR_VERSION: *out = 0x12345678; ++device_queries; break;
    case NVN_DEVICE_INFO_TEXTURE_DESCRIPTOR_SIZE:
    case NVN_DEVICE_INFO_SAMPLER_DESCRIPTOR_SIZE: *out = 32; break;
    case NVN_DEVICE_INFO_MAX_TEXTURE_POOL_SIZE:
    case NVN_DEVICE_INFO_MAX_SAMPLER_POOL_SIZE: *out = 128; break;
    case NVN_DEVICE_INFO_MAX_TEXTURE_SIZE: *out = 16384; break;
    case NVN_DEVICE_INFO_MAX_TEXTURE_LEVELS: *out = 15; break;
    default: assert(0);
    }
}

static void device_builder_defaults(NVNdeviceBuilder *b) { device_builder = b; }
static void device_builder_flags(NVNdeviceBuilder *b, int flags) { assert(b == device_builder && flags == 9); }

static NVNboolean device_initialize(NVNdevice *d, const NVNdeviceBuilder *b)
{
    assert(b == device_builder);
    device = d;
    return 1;
}

static void queue_builder_device(NVNqueueBuilder *b, NVNdevice *d)
{
    assert((const void *)b != (const void *)device_builder && d == device);
    queue_builder = b;
}

static void queue_builder_defaults(NVNqueueBuilder *b) { assert(b == queue_builder); }

static NVNboolean queue_initialize(NVNqueue *q, const NVNqueueBuilder *b)
{
    assert(b == queue_builder);
    queue = q;
    return 1;
}

static NVNboolean sync_initialize(NVNsync *s, NVNdevice *d)
{
    assert(d == device);
    sync = s;
    return 1;
}

static void queue_fence(NVNqueue *q, NVNsync *s, NVNsyncCondition condition, int flags)
{
    assert(q == queue && s == sync && condition == 0 && flags == 0);
    ++fences;
}

static void queue_flush(NVNqueue *q) { assert(q == queue); ++flushes; }

static NVNboolean command_buffer_initialize(NVNcommandBuffer *c, NVNdevice *d)
{
    assert(d == device);
    command_buffer = c;
    return 1;
}

static void command_buffer_finalize(NVNcommandBuffer *c) { assert(c == command_buffer && finalized++ == 0); }
static void sync_finalize(NVNsync *s) { assert(s == sync && finalized++ == 1); }
static void queue_finalize(NVNqueue *q) { assert(q == queue && finalized++ == 2); }
static void device_finalize(NVNdevice *d) { assert(d == device && finalized++ == 3); }

static void pool_builder_defaults(NVNmemoryPoolBuilder *b) { pool_builder = b; }
static void pool_builder_device(NVNmemoryPoolBuilder *b, NVNdevice *d) { assert((!pool_builder || b == pool_builder) && d == device); }
static void pool_builder_flags(NVNmemoryPoolBuilder *b, int flags)
{
    assert(b == pool_builder && (flags == 0x22 || flags == 0xa1 || flags == 0x62 || flags == 0x61 || flags == 0xa));
    pool_flags = flags;
    if (flags == 0xa1) ++compressible_pools;
}

static void pool_builder_storage(NVNmemoryPoolBuilder *b, void *memory, size_t size)
{
    assert(b == pool_builder && (memory ? size == PAGE_SIZE : size == 0));
    assert(!memory || pool_cpu->pinned);
    native_storage = memory;
}

struct pool_contents { void *backing; int flags; };

static NVNboolean pool_initialize(NVNmemoryPool *p, const NVNmemoryPoolBuilder *b)
{
    assert(b == pool_builder && native_storage);
    const struct pool_contents contents = {native_storage, pool_flags};
    memcpy(p, &contents, sizeof contents);
    ++pool_initializes;
    return 1;
}

static NVNbufferAddress pool_buffer_address(const NVNmemoryPool *p)
{
    const void *backing;
    memcpy(&backing, p, sizeof backing);
    return (uintptr_t)backing;
}

static void *pool_map(const NVNmemoryPool *p)
{
    struct pool_contents contents;
    memcpy(&contents, p, sizeof contents);
    return contents.flags & NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS ? NULL : contents.backing;
}

static void pool_label(NVNmemoryPool *p, const char *label)
{
    assert(pool_buffer_address(p) && !strcmp(label, "test pool"));
    ++pool_labels;
}

static void pool_finalize(NVNmemoryPool *p)
{
    const uintptr_t address = pool_buffer_address(p);
    const uint32_t guest = (uint32_t)(address - (uintptr_t)pool_cpu->memory) + GUEST_PAGE;
    const unsigned bit = pin_bit(guest);
    assert(pool_cpu->pinned & bit);
    if (bit == 2 && !command_ring.active) assert(finalized == 1); // Fatal-run cleanup releases command buffers first.
    if (bit == 1 && pool_finalizes) assert(texture_finalized == 4);
    ++pool_finalizes;
}

static void pool_flush(const NVNmemoryPool *p, ptrdiff_t offset, size_t size)
{
    assert(pool_buffer_address(p) == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE, PAGE_SIZE));
    assert(offset == 0x80 && size == 0x80);
    ++shader_flushes;
}

static NVNboolean texture_pool_initialize(NVNtexturePool *p, const NVNmemoryPool *m, ptrdiff_t offset, int count)
{
    assert(offset == 0x40 && count == 126 && pool_buffer_address(m));
    texture_descriptors = p;
    texture_descriptor_backing = pool_buffer_address(m);
    ++texture_inits;
    return 1;
}

static NVNboolean sampler_pool_initialize(NVNsamplerPool *p, const NVNmemoryPool *m, ptrdiff_t offset, int count)
{
    assert(offset == 0x20 && count == 10 && pool_buffer_address(m));
    assert(!sampler_inits || p == sampler_descriptors);
    sampler_descriptors = p;
    ++sampler_inits;
    return 1;
}

static void texture_pool_finalize(NVNtexturePool *p)
{
    const uint32_t guest = (uint32_t)(texture_descriptor_backing - (uintptr_t)pool_cpu->memory) + GUEST_PAGE;
    assert(p == texture_descriptors && (pool_cpu->pinned & pin_bit(guest)));
    assert(!registered_slots[5] && !registered_slots[7]);
    ++texture_finalizes;
}

static void texture_pool_register(const NVNtexturePool *p, int index, const NVNtexture *t, const NVNtextureView *view)
{
    assert(p == texture_descriptors && (index == 5 || index == 7));
    if (!t) {
        assert(!view && registered_slots[index] == replacement_texture && (pool_cpu->pinned & 8));
        ++descriptor_clears;
    } else if (t == registered_texture) {
        assert(index == 7 && !view && !registered_slots[index] && (pool_cpu->pinned & 4));
        ++descriptor_updates;
    } else {
        assert(t == replacement_texture && (pool_cpu->pinned & 8));
        if (index == 7) {
            assert(registered_slots[index] == registered_texture && (pool_cpu->pinned & 4));
            assert(view && view->reserved[12] == 1 && view->reserved[15] == 2 && view->reserved[16] == 0);
        } else {
            assert(!view && !registered_slots[index]);
        }
        ++descriptor_updates;
    }
    registered_slots[index] = t;
}

static void sampler_pool_finalize(NVNsamplerPool *p)
{
    assert(p == sampler_descriptors && (pool_cpu->pinned & (sampler_finalizes ? 2u : 1u)));
    ++sampler_finalizes;
}

static void texture_builder_device(NVNtextureBuilder *b, NVNdevice *d)
{
    assert(d == device);
    texture_builder = b;
}

static void texture_builder_defaults(NVNtextureBuilder *b) { assert(b == texture_builder); }
static void texture_builder_target(NVNtextureBuilder *b, NVNtextureTarget target)
{
    assert(b == texture_builder && target == NVN_TEXTURE_TARGET_2D);
}
static void texture_builder_size(NVNtextureBuilder *b, int width, int height)
{
    assert(b == texture_builder && width == 8 && height == 4);
}
static void texture_builder_size_3d(NVNtextureBuilder *b, int width, int height, int depth)
{
    assert(b == texture_builder && width == 8 && height == 4 && depth == 2);
}
static void texture_builder_levels(NVNtextureBuilder *b, int levels) { assert(b == texture_builder && levels == 1); }
static void texture_builder_format(NVNtextureBuilder *b, NVNformat format)
{
    assert(b == texture_builder && format == NVN_FORMAT_RGBA8);
}
static void texture_builder_samples(NVNtextureBuilder *b, int samples)
{
    assert(b == texture_builder && samples == 4);
}
static void texture_builder_flags(NVNtextureBuilder *b, int flags) { assert(b == texture_builder && flags == 1); }
static void texture_builder_swizzle(NVNtextureBuilder *b, NVNtextureSwizzle r, NVNtextureSwizzle g,
                                    NVNtextureSwizzle blue, NVNtextureSwizzle alpha)
{
    assert(b == texture_builder && r == NVN_TEXTURE_SWIZZLE_R && g == NVN_TEXTURE_SWIZZLE_R &&
           blue == NVN_TEXTURE_SWIZZLE_R && alpha == NVN_TEXTURE_SWIZZLE_G);
}
static void texture_builder_depth_stencil(NVNtextureBuilder *b, NVNtextureDepthStencilMode mode)
{
    assert(b == texture_builder && mode == NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL);
}
static void texture_builder_layout(NVNtextureBuilder *b, const NVNpackagedTextureLayout *layout)
{
    assert(b == texture_builder);
    if (layout) assert(layout->layout[0] == 3);
}
static void texture_builder_gl_name(NVNtextureBuilder *b, uint32_t name)
{
    assert(b == texture_builder && name == 42);
}
static size_t texture_builder_storage_alignment(const NVNtextureBuilder *b) { assert(b == texture_builder); return 32; }
static size_t texture_builder_storage_size(const NVNtextureBuilder *b) { assert(b == texture_builder); return 160; }

static void texture_builder_storage(NVNtextureBuilder *b, NVNmemoryPool *pool, ptrdiff_t offset)
{
    assert(b == texture_builder && ((!pool && offset == 0) || (pool && (offset == 32 || offset == 64))));
    texture_native_pool = pool;
    texture_native_offset = offset;
}

static NVNboolean texture_initialize(NVNtexture *t, const NVNtextureBuilder *b)
{
    assert(b == texture_builder && texture_native_pool);
    const uintptr_t backing = pool_buffer_address(texture_native_pool);
    if (backing == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE, PAGE_SIZE)) {
        registered_texture = t;
        return 1;
    }
    if (command_ring.active) {
        assert(backing == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, NEXT_STORAGE, PAGE_SIZE));
        next_texture = t;
        return 1;
    }
    if (backing == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, REPLACEMENT_STORAGE, PAGE_SIZE)) {
        replacement_texture = t;
        return 1;
    }
    assert(pool_cpu->pinned & 1);
    if (texture_native_offset == 32) texture = t;
    else { assert(texture_native_offset == 64); next_texture = t; }
    ++texture_objects;
    return 1;
}

static void texture_label(NVNtexture *t, const char *label) { assert(t == texture && !strcmp(label, "test pool")); }

static void texture_finalize(NVNtexture *t)
{
    if (command_ring.active) {
        assert((t == registered_texture && (pool_cpu->pinned & 4)) ||
               (t == next_texture && (pool_cpu->pinned & 2)));
        return;
    }
    if (t == registered_texture || t == replacement_texture) {
        assert(pool_cpu->pinned & (t == registered_texture ? 4u : 8u));
        ++registered_texture_finalizes;
        return;
    }
    assert((t == texture || t == next_texture) && (pool_cpu->pinned & 1) && !window_live);
    ++texture_finalized;
}

static int texture_get_levels(const NVNtexture *t) { assert(t == texture); return 1; }
static NVNformat texture_get_format(const NVNtexture *t) { assert(t == texture); return NVN_FORMAT_RGBA8; }
static int texture_get_width(const NVNtexture *t) { assert(t == texture); return 8; }
static int texture_get_height(const NVNtexture *t) { assert(t == texture); return 4; }
static int texture_get_depth(const NVNtexture *t) { assert(t == texture); return 1; }

static void texture_view_defaults(NVNtextureView *v) { memset(v, 0, 16); }
static void texture_view_levels(NVNtextureView *v, int base, int count)
{
    assert(base == 1 && count == 2 && v->reserved[15] == 0);
    v->reserved[12] = (char)base;
    v->reserved[15] = (char)count;
}

static void window_builder_device(NVNwindowBuilder *b, NVNdevice *d)
{
    assert(d == device);
    window_builder = b;
}

static void window_builder_defaults(NVNwindowBuilder *b) { assert(b == window_builder); }

static void window_builder_native_window(NVNwindowBuilder *b, NVNnativeWindow handle)
{
    assert(b == window_builder && (!handle || handle == &native_window));
    native_window_binding = handle;
}

static void window_builder_textures(NVNwindowBuilder *b, int count, NVNtexture *const *textures)
{
    assert(b == window_builder && (count == 0 || count == 2 || count == 4));
    window_texture_count = count;
    for (int i = 0; i < count; ++i) window_textures[i] = textures[i];
}

static NVNboolean window_initialize(NVNwindow *w, const NVNwindowBuilder *b)
{
    assert(!window_live && b == window_builder && native_window_binding == &native_window && window_texture_count == 2);
    assert(window_textures[0] == texture && window_textures[1] == next_texture && texture != next_texture);
    window = w;
    window_live = 1;
    ++window_objects;
    return 1;
}

static void window_crop(NVNwindow *w, int x, int y, int width, int height)
{
    assert(w == window && window_live && x == -5 && y == 7 && width == 1280 && height == 720);
    ++crops;
}

static void window_present_interval(NVNwindow *w, int interval)
{
    assert(w == window && window_live && interval == 2);
    ++present_intervals;
}

static NVNwindowAcquireTextureResult window_acquire(NVNwindow *w, NVNsync *s, int *index)
{
    assert(w == window && window_live && (!s || s == sync));
    ++window_acquires;
    *index = fail_acquire ? 99 : 1;
    return fail_acquire ? NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_NATIVE_ERROR : NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS;
}

static NVNqueueAcquireTextureResult queue_acquire(NVNqueue *q, NVNwindow *w, int *index)
{
    assert(q == queue && w == window && window_live);
    ++queue_acquires;
    *index = 0;
    return NVN_QUEUE_ACQUIRE_TEXTURE_RESULT_SUCCESS;
}

static void queue_present(NVNqueue *q, NVNwindow *w, int index)
{
    assert(q == queue && w == window && window_live && index == 1);
    ++presents;
}

static NVNsyncWaitResult sync_wait(const NVNsync *s, uint64_t timeout)
{
    assert(s == sync && timeout == UINT64_C(0xfedcba9876543210));
    ++sync_waits;
    if (command_ring.timeout) return NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED;
    return NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED;
}

static void window_finalize(NVNwindow *w)
{
    assert(w == window && window_live && (pool_cpu->pinned & 1));
    window_live = 0;
    ++window_finalized;
}

static void store_state(void *state, uint32_t word) { memcpy(state, &word, sizeof word); }

static uint32_t state_word(const void *state)
{
    uint32_t word;
    memcpy(&word, state, sizeof word);
    return word;
}

static void polygon_defaults(NVNpolygonState *s) { store_state(s, 0x40); }
static void polygon_front_face(NVNpolygonState *s, NVNfrontFace f) { store_state(s, state_word(s) | (uint32_t)f); }
static void polygon_cull_face(NVNpolygonState *s, NVNface f) { store_state(s, state_word(s) | (uint32_t)f << 8); }
static void polygon_mode(NVNpolygonState *s, NVNpolygonMode m) { store_state(s, state_word(s) | (uint32_t)m << 16); }
static void color_defaults(NVNcolorState *s) { store_state(s, 0x20); }
static void color_alpha_test(NVNcolorState *s, NVNalphaFunc f) { store_state(s, state_word(s) | (uint32_t)f); }
static void color_blend_enable(NVNcolorState *s, int index, uint32_t enabled)
{
    assert(index == 3 && enabled == 1);
    store_state(s, state_word(s) | 0x100);
}
static void color_logic_op(NVNcolorState *s, NVNlogicOp op) { store_state(s, state_word(s) | (uint32_t)op << 20); }
static void channel_mask_defaults(NVNchannelMaskState *s) { store_state(s, 0x12340000); }
static void channel_mask(NVNchannelMaskState *s, int index, uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    assert(index == 3 && r == 0 && g == 1 && b == 0 && a == 1);
    store_state(s, state_word(s) | 0xa);
}

static uint64_t state_double_word(const void *state)
{
    uint64_t word;
    memcpy(&word, state, sizeof word);
    return word;
}

static void set_depth_stencil_bits(NVNdepthStencilState *s, uint64_t bits)
{
    assert(((uintptr_t)s & 7) == 0);
    const uint64_t word = state_double_word(s) | bits;
    memcpy(s, &word, sizeof word);
}

static void depth_stencil_defaults(NVNdepthStencilState *s)
{
    memset(s, 0, sizeof *s);
    set_depth_stencil_bits(s, UINT64_C(1) << 40);
}
static void depth_func(NVNdepthStencilState *s, NVNdepthFunc f) { set_depth_stencil_bits(s, (uint32_t)f); }
static void depth_write(NVNdepthStencilState *s, uint32_t enable) { set_depth_stencil_bits(s, enable << 8); }
static void depth_test(NVNdepthStencilState *s, uint32_t enable) { set_depth_stencil_bits(s, enable << 12); }
static void stencil_op(NVNdepthStencilState *s, NVNface face, NVNstencilOp fail, NVNstencilOp zfail, NVNstencilOp zpass)
{
    assert(face == NVN_FACE_BACK && fail == NVN_STENCIL_OP_KEEP && zfail == NVN_STENCIL_OP_REPLACE && zpass == NVN_STENCIL_OP_INVERT);
    set_depth_stencil_bits(s, UINT64_C(1) << 48);
}
static void stencil_func(NVNdepthStencilState *s, NVNface face, NVNstencilFunc func)
{
    assert(face == NVN_FACE_FRONT && func == NVN_STENCIL_FUNC_LEQUAL);
    set_depth_stencil_bits(s, UINT64_C(1) << 56);
}
static void stencil_test(NVNdepthStencilState *s, uint32_t enable) { set_depth_stencil_bits(s, enable << 16); }

static void blend_defaults(NVNblendState *s) { memset(s, 0, sizeof *s); }
static void blend_target(NVNblendState *s, int target)
{
    assert(target == 3);
    store_state(s, (uint32_t)target);
}
static void blend_func(NVNblendState *s, NVNblendFunc src_rgb, NVNblendFunc dst_rgb, NVNblendFunc src_alpha, NVNblendFunc dst_alpha)
{
    assert(src_rgb == NVN_BLEND_FUNC_ONE && dst_rgb == NVN_BLEND_FUNC_ZERO &&
           src_alpha == NVN_BLEND_FUNC_SRC_ALPHA && dst_alpha == NVN_BLEND_FUNC_DST_ALPHA);
    const uint64_t word = state_double_word(s) | UINT64_C(0xabcd00000000);
    memcpy(s, &word, sizeof word);
}
static void blend_equation(NVNblendState *s, NVNblendEquation rgb, NVNblendEquation alpha)
{
    store_state(s, state_word(s) | (uint32_t)rgb << 8 | (uint32_t)alpha << 12);
}
static void blend_advanced_mode(NVNblendState *s, NVNblendAdvancedMode mode) { (void)s; (void)mode; }
static void blend_advanced_overlap(NVNblendState *s, NVNblendAdvancedOverlap overlap) { (void)s; (void)overlap; }
static void blend_advanced_premultiplied(NVNblendState *s, uint32_t enabled) { (void)s; (void)enabled; }
static void blend_advanced_normalized(NVNblendState *s, uint32_t enabled) { (void)s; (void)enabled; }

static void sampler_builder_device(NVNsamplerBuilder *b, NVNdevice *d) { assert(d == device); sampler_builder = b; }
static void sampler_builder_defaults(NVNsamplerBuilder *b) { assert(b == sampler_builder); }
static void sampler_builder_wrap(NVNsamplerBuilder *b, NVNwrapMode s, NVNwrapMode t, NVNwrapMode r)
{
    assert(b == sampler_builder && s == NVN_WRAP_MODE_REPEAT && t == NVN_WRAP_MODE_CLAMP_TO_EDGE && r == NVN_WRAP_MODE_REPEAT);
}
static void sampler_builder_anisotropy(NVNsamplerBuilder *b, float value) { assert(b == sampler_builder && value == 8.0f); }
static void sampler_builder_bias(NVNsamplerBuilder *b, float value) { assert(b == sampler_builder && value == -0.5f); }
static void sampler_builder_clamp(NVNsamplerBuilder *b, float lo, float hi)
{
    assert(b == sampler_builder && lo == 2.0f && hi == 4.5f);
}
static void sampler_builder_filter(NVNsamplerBuilder *b, NVNminFilter min, NVNmagFilter mag)
{
    assert(b == sampler_builder && min == NVN_MIN_FILTER_NEAREST && mag == NVN_MAG_FILTER_LINEAR);
}
static void sampler_builder_compare(NVNsamplerBuilder *b, NVNcompareMode mode, NVNcompareFunc func)
{
    assert(b == sampler_builder && mode == NVN_COMPARE_MODE_COMPARE_R_TO_TEXTURE && func == NVN_COMPARE_FUNC_LESS);
}
static NVNboolean sampler_initialize(NVNsampler *s, const NVNsamplerBuilder *b)
{
    assert(b == sampler_builder && (!sampler || sampler == s));
    sampler = s;
    ++sampler_objects;
    return 1;
}
static void sampler_finalize(NVNsampler *s) { assert(s == sampler); ++sampler_finalized; }
static void sampler_register(const NVNsamplerPool *p, int id, const NVNsampler *s)
{
    assert(p == sampler_descriptors && s == sampler && id == 9);
    ++sampler_registered;
}

static void stream_defaults(NVNvertexStreamState *s) { memset(s, 0, sizeof *s); }
static void stream_stride(NVNvertexStreamState *s, ptrdiff_t stride)
{
    assert(stride == -16 && ((uintptr_t)s & 7) == 0);
    const uint64_t value = UINT64_C(0x11223344ffffffff);
    memcpy(s, &value, sizeof value);
}
static void stream_divisor(NVNvertexStreamState *s, int divisor) { assert(divisor == 4); (void)s; }
static ptrdiff_t stream_get_stride(const NVNvertexStreamState *s) { (void)s; return 16; }
static int stream_get_divisor(const NVNvertexStreamState *s) { (void)s; return 4; }
static void attrib_defaults(NVNvertexAttribState *s) { store_state(s, 0x100); }
static void attrib_format(NVNvertexAttribState *s, NVNformat format, ptrdiff_t offset)
{
    assert(format == NVN_FORMAT_RGBA8 && offset == -8);
    store_state(s, state_word(s) | 0x20);
}
static void attrib_stream(NVNvertexAttribState *s, int index)
{
    assert(index == 7);
    store_state(s, state_word(s) | (uint32_t)index);
}

static NVNboolean program_initialize(NVNprogram *p, NVNdevice *d)
{
    assert(d == device);
    program = p;
    program_control = NULL;
    return 1;
}

static NVNboolean program_set_shaders(NVNprogram *p, int count, const NVNshaderData *stages)
{
    assert(p == program && count == 1 && (pool_cpu->pinned & 4));
    assert(stages[0].data == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE + 0x80, 0x80));
    program_control = stages[0].control;
    assert(program_control != dm_a32_cpu_writable_span(pool_cpu, SHADER_CONTROL, 0x880));
    assert(program_control[0x140] == 0xa6);
    ((prog_t *)p)->sd[0] = stages[0];
    ++program_shaders;
    return 1;
}

static void program_finalize(NVNprogram *p)
{
    assert(p == program);
    if (!programs_finalized) assert(program_control[0x140] == 0xa6);
    ++programs_finalized;
}

static void program_label(NVNprogram *p, const char *label)
{
    assert(p == program && !strcmp(label, "test pool"));
    ++program_labels;
}

static void buffer_builder_defaults(NVNbufferBuilder *b) { assert(b == buffer_builder); }
static void buffer_builder_device(NVNbufferBuilder *b, NVNdevice *d) { assert(d == device); buffer_builder = b; }
static void buffer_builder_storage(NVNbufferBuilder *b, NVNmemoryPool *pool, ptrdiff_t offset, size_t length)
{
    assert(b == buffer_builder);
    if (pool) {
        assert(offset == 0x180 && length == 64);
        assert(pool_buffer_address(pool) == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE, PAGE_SIZE));
    } else {
        assert(!offset && !length);
    }
    buffer_storage = pool;
}
static NVNboolean buffer_initialize(NVNbuffer *out, const NVNbufferBuilder *b)
{
    assert(b == buffer_builder && buffer_storage && (pool_cpu->pinned & 4));
    assert(!buffer || buffer == out);
    buffer = out;
    ++buffer_objects;
    return 1;
}
static void buffer_finalize(NVNbuffer *b)
{
    assert(b == buffer && (pool_cpu->pinned & 4) && !buffer_storage);
    ++buffer_finalizes;
}

void dm_a32_nvn_grant_command_memory(NVNcommandBuffer *c, void *memory, size_t size)
{
    assert(c == command_buffer && (pool_cpu->pinned & 8) && size == 128 && !recording);
    assert(memory != dm_a32_cpu_writable_span(pool_cpu, REPLACEMENT_STORAGE, PAGE_SIZE));
    command_backing = memory;
    if (command_ring.active) ++command_ring.grants;
    else ++granted;
}

void dm_a32_nvn_release_command_memory(void *memory, size_t size)
{
    assert(size == 128 && (pool_cpu->pinned & 8));
    if (command_ring.active) {
        assert(state_double_word(memory) > UINT64_C(0xbeef123400000000));
        ++command_ring.releases;
        return;
    }
    assert((uintptr_t)memory == native_records[retired_grants]);
    assert(state_double_word(memory) == UINT64_C(0xfeed123400000000) + retired_grants);
    ++retired_grants;
}

static void command_add_control(NVNcommandBuffer *c, void *address, size_t size)
{
    assert(c == command_buffer && address == dm_a32_cpu_writable_span(pool_cpu, CROP_STACK, 16) && size == 16);
    ++control_grants;
}

static void command_begin(NVNcommandBuffer *c)
{
    assert(c == command_buffer && command_backing && !recording);
    recording = 1;
}

static void command_set_sampler_pool(NVNcommandBuffer *c, const NVNsamplerPool *p)
{
    assert(c == command_buffer && recording && p == sampler_descriptors);
    ++bound_sampler_pools;
}

static void command_set_texture_pool(NVNcommandBuffer *c, const NVNtexturePool *p)
{
    assert(c == command_buffer && recording && p == texture_descriptors);
    ++bound_texture_pools;
}

static void command_barrier(NVNcommandBuffer *c, int bits)
{
    assert(c == command_buffer && recording && bits == 0x72);
    ++barriers;
}

static void command_scissor(NVNcommandBuffer *c, int x, int y, int width, int height)
{
    assert(c == command_buffer && recording && x == -5 && y == -7 && width == 0 && height == 0);
    ++command_scissors;
}

static void command_viewport(NVNcommandBuffer *c, int x, int y, int width, int height)
{
    assert(c == command_buffer && recording && x == -5 && y == -7 && width == 1920 && height == 1080);
    ++command_viewports;
}

static void command_render_targets(NVNcommandBuffer *c, int count, const NVNtexture *const *colors,
                                   const NVNtextureView *const *views, const NVNtexture *depth,
                                   const NVNtextureView *depth_view)
{
    assert(c == command_buffer && recording && count == 2);
    assert(colors[0] == texture && !colors[1] && depth == next_texture && !depth_view);
    assert(views[0] && !views[1]);
    view_t view;
    memcpy(&view, views[0], sizeof view);
    assert(view.set_levels && view.base_level == 1 && view.nlevels == 1);
    ++command_targets;
}

static void command_clear_color(NVNcommandBuffer *c, int index, const float *color, int mask)
{
    assert(c == command_buffer && recording && index == 0 && mask == 0xf);
    assert(color[0] == 0.25f && color[1] == -0.5f && color[2] == 1.0f && color[3] == 2.0f);
    ++color_clears;
}

static void command_clear_depth(NVNcommandBuffer *c, float depth, uint32_t enable, int stencil, int mask)
{
    assert(c == command_buffer && recording && depth == 0.5f);
    assert(enable == 1 && stencil == 42 && mask == 0xff);
    ++depth_clears;
}

static void command_bind_program(NVNcommandBuffer *c, const NVNprogram *p, int stages)
{
    assert(c == command_buffer && recording && p == program && stages == 7);
    ++program_binds;
}

static void command_bind_polygon(NVNcommandBuffer *c, const NVNpolygonState *s)
{
    assert(c == command_buffer && recording &&
           state_word(s) == (0x40 | NVN_FRONT_FACE_CW | NVN_FACE_BACK << 8 | NVN_POLYGON_MODE_LINE << 16));
    ++state_binds;
}

static void command_bind_color(NVNcommandBuffer *c, const NVNcolorState *s)
{
    assert(c == command_buffer && recording && state_word(s) == (0x120 | NVN_ALPHA_FUNC_ALWAYS));
    ++state_binds;
}

static void command_bind_channel_mask(NVNcommandBuffer *c, const NVNchannelMaskState *s)
{
    assert(c == command_buffer && recording && state_word(s) == 0x1234000a);
    ++state_binds;
}

static void command_bind_depth_stencil(NVNcommandBuffer *c, const NVNdepthStencilState *s)
{
    assert(c == command_buffer && recording && state_double_word(s) == UINT64_C(0x0101010000011102));
    ++state_binds;
}

static void command_bind_blend(NVNcommandBuffer *c, const NVNblendState *s)
{
    assert(c == command_buffer && recording && state_double_word(s) == UINT64_C(0xabcd00000003));
    ++state_binds;
}

static void command_alpha_ref(NVNcommandBuffer *c, float reference)
{
    assert(c == command_buffer && recording && reference == 0.75f);
    ++alpha_refs;
}

static void command_stencil_mask(NVNcommandBuffer *c, NVNface face, int value)
{
    assert(c == command_buffer && recording && face == NVN_FACE_FRONT && value == 255);
    ++stencil_values;
}

static void command_stencil_ref(NVNcommandBuffer *c, NVNface face, int value)
{
    assert(c == command_buffer && recording && face == NVN_FACE_FRONT_AND_BACK && value == 42);
    ++stencil_values;
}

static void command_stencil_value_mask(NVNcommandBuffer *c, NVNface face, int value)
{
    assert(c == command_buffer && recording && face == NVN_FACE_BACK && value == 192);
    ++stencil_values;
}

static NVNtextureHandle device_texture_handle(const NVNdevice *d, int texture_id, int sampler_id)
{
    assert(d == device && texture_id == 7 && sampler_id == 0x1009);
    ++texture_handles;
    return (uint32_t)texture_id | (uint64_t)(uint32_t)sampler_id << 20;
}

static void command_bind_texture(NVNcommandBuffer *c, NVNshaderStage stage, int index, NVNtextureHandle handle)
{
    assert(c == command_buffer && recording && stage == NVN_SHADER_STAGE_FRAGMENT && index == 3);
    assert(handle == (7u | UINT64_C(0x1009) << 20));
    ++texture_binds;
}
static void command_bind_textures(NVNcommandBuffer *c, NVNshaderStage stage, int first, int count,
                                  const NVNtextureHandle *handles)
{
    assert(c == command_buffer && recording && stage == NVN_SHADER_STAGE_FRAGMENT && first == 3 && count == 2);
    assert(handles[0] == (7u | UINT64_C(0x1009) << 20) && handles[1] == handles[0] + 1);
    texture_binds += count;
}

static void command_bind_uniform(NVNcommandBuffer *c, NVNshaderStage stage, int index,
                                 NVNbufferAddress address, size_t size)
{
    assert(c == command_buffer && recording && stage == NVN_SHADER_STAGE_VERTEX && index == 4);
    if (uniform_binds)
        assert(!address && !size);
    else
        assert(size == 32 && address == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE + 0x200, 32));
    ++uniform_binds;
}

static void command_bind_vertex_stream(NVNcommandBuffer *c, int count, const NVNvertexStreamState *states)
{
    assert(c == command_buffer && recording && count == 2);
    assert(state_double_word(&states[0]) == 32);
    assert(state_double_word(&states[1]) == (64 | UINT64_C(1) << 32));
    ++stream_binds;
}

static void command_bind_vertex_attrib(NVNcommandBuffer *c, int count, const NVNvertexAttribState *states)
{
    assert(c == command_buffer && recording && count == 2);
    assert(state_word(&states[0]) == 0x127 && state_word(&states[1]) == 0x427);
    ++attribute_binds;
}

static void command_bind_vertex_buffer(NVNcommandBuffer *c, int index, NVNbufferAddress address, size_t size)
{
    assert(c == command_buffer && recording && index == 2 && size == 32);
    assert(address == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE + 0x280, 32));
    ++vertex_binds;
}

static void command_draw_arrays(NVNcommandBuffer *c, NVNdrawPrimitive mode, int first, int count)
{
    assert(c == command_buffer && recording && mode == NVN_DRAW_PRIMITIVE_TRIANGLES && first == 3 && count == 6);
    ++array_draws;
}

static void command_draw_elements(NVNcommandBuffer *c, NVNdrawPrimitive mode, NVNindexType type,
                                  int count, NVNbufferAddress address)
{
    assert(c == command_buffer && recording && mode == NVN_DRAW_PRIMITIVE_TRIANGLES);
    assert(type == NVN_INDEX_TYPE_UNSIGNED_SHORT && count == 3);
    assert(address == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE + 0x100, 6));
    ++indexed_draws;
}

static void command_copy_row(NVNcommandBuffer *c, ptrdiff_t stride)
{
    assert(c == command_buffer && recording && !stride);
    ++copy_rows;
}

static void command_copy_image(NVNcommandBuffer *c, ptrdiff_t stride)
{
    assert(c == command_buffer && recording && !stride);
    ++copy_images;
}

static void command_copy_texture(NVNcommandBuffer *c, NVNbufferAddress source, const NVNtexture *t,
                                 const NVNtextureView *v, const NVNcopyRegion *region, int flags)
{
    assert(c == command_buffer && recording && t == texture && !flags && v);
    assert(source == (uintptr_t)dm_a32_cpu_writable_span(pool_cpu, SHADER_STORAGE + PAGE_SIZE - 64, 64));
    assert(!region->xoffset && !region->yoffset && !region->zoffset);
    assert(region->width == 7 && region->height == 5 && region->depth == 1);
    view_t view;
    memcpy(&view, v, sizeof view);
    assert(view.set_levels && view.base_level == 1 && view.nlevels == 1);
    ++texture_copies;
}

static void command_copy_texture_to_texture(NVNcommandBuffer *c, const NVNtexture *source, const NVNtextureView *sv,
                                            const NVNcopyRegion *sr, const NVNtexture *destination,
                                            const NVNtextureView *dv, const NVNcopyRegion *dr, int flags)
{
    assert(c == command_buffer && recording && source == registered_texture && destination == next_texture);
    assert((pool_cpu->pinned & 6) == 6 && flags == (NVN_COPY_FLAGS_LINEAR_FILTER_BIT | NVN_COPY_FLAGS_ENGINE_2D_BIT));
    assert(sr->xoffset == 1 && sr->yoffset == 2 && !sr->zoffset && sr->width == 6 && sr->height == 3 && sr->depth == 1);
    assert(dr->xoffset == 2 && dr->yoffset == 1 && !dr->zoffset && dr->width == 8 && dr->height == 4 && dr->depth == 1);
    assert(texture_blits ? !sv && dv : sv && !dv);
    view_t view;
    memcpy(&view, sv ? sv : dv, sizeof view);
    assert(view.set_levels && view.base_level == 1 && view.nlevels == 1);
    ++texture_blits;
}

static NVNcommandHandle command_end(NVNcommandBuffer *c)
{
    if (command_ring.active) {
        assert(c == command_buffer && recording);
        const uint64_t marker = UINT64_C(0xbeef123400000000) + ++command_ring.recorded;
        memcpy(command_backing, &marker, sizeof marker);
        recording = 0;
        return (uintptr_t)command_backing;
    }
    assert(c == command_buffer && recording && recorded < 2);
    const uint64_t marker = UINT64_C(0xfeed123400000000) + recorded;
    memcpy(command_backing, &marker, sizeof marker);
    recording = 0;
    return native_records[recorded++] = (uintptr_t)command_backing;
}

static unsigned viewport_ranges;
static void command_viewport_array(NVNcommandBuffer *c, int first, int count, const float *ranges)
{
    assert(c && first == 1 && count == 2 && ranges[0] == 1 && ranges[7] == 8);
    ++viewport_ranges;
}

static void command_handle_finalize(NVNdevice *d, NVNcommandHandle handle)
{
    assert(d == device && handle == native_records[0]);
    assert(state_double_word((const void *)(uintptr_t)handle) == UINT64_C(0xfeed123400000000));
    ++command_handles_finalized;
}

static void queue_submit(NVNqueue *q, int count, const NVNcommandHandle *handles)
{
    assert(q == queue && (pool_cpu->pinned & 8));
    if (command_ring.active) {
        assert(count == 1);
        assert(state_double_word((const void *)(uintptr_t)handles[0]) > UINT64_C(0xbeef123400000000));
        ++command_ring.submits;
        return;
    }
    assert((!submitted && count == 2) || (submitted == 1 && count == 1));
    for (int i = 0; i < count; ++i) {
        const unsigned record = (unsigned)i + submitted;
        assert(handles[i] == native_records[record]);
        assert(state_double_word((const void *)(uintptr_t)handles[i]) == UINT64_C(0xfeed123400000000) + record);
    }
    ++submitted;
}

static void queue_finish(NVNqueue *q)
{
    assert(q == queue && (pool_cpu->pinned & 8));
    ++finished;
}

static NVNboolean queue_wait_sync(NVNqueue *q, const NVNsync *s)
{
    assert(q == queue && s == sync);
    ++queue_waits;
    return 1;
}

static void unexpected_native_call(void)
{
    abort();
}

void *dm_a32_nvn_native_proc(const char *name)
{
#define MOCK(proc, implementation) \
    if (!strcmp(name, #proc)) { NVNT_##proc typed = implementation; return (void *)typed; }
    MOCK(nvnDeviceGetInteger, device_get_integer)
    MOCK(nvnDeviceBuilderSetDefaults, device_builder_defaults)
    MOCK(nvnDeviceBuilderSetFlags, device_builder_flags)
    MOCK(nvnDeviceInitialize, device_initialize)
    MOCK(nvnDeviceGetTextureHandle, device_texture_handle)
    MOCK(nvnQueueBuilderSetDevice, queue_builder_device)
    MOCK(nvnQueueBuilderSetDefaults, queue_builder_defaults)
    MOCK(nvnQueueInitialize, queue_initialize)
    MOCK(nvnSyncInitialize, sync_initialize)
    MOCK(nvnSyncWait, sync_wait)
    MOCK(nvnQueueFenceSync, queue_fence)
    MOCK(nvnQueueWaitSync, queue_wait_sync)
    MOCK(nvnQueueFlush, queue_flush)
    MOCK(nvnCommandBufferInitialize, command_buffer_initialize)
    MOCK(nvnMemoryPoolBuilderSetDefaults, pool_builder_defaults)
    MOCK(nvnMemoryPoolBuilderSetDevice, pool_builder_device)
    MOCK(nvnMemoryPoolBuilderSetFlags, pool_builder_flags)
    MOCK(nvnMemoryPoolBuilderSetStorage, pool_builder_storage)
    MOCK(nvnMemoryPoolInitialize, pool_initialize)
    MOCK(nvnMemoryPoolSetDebugLabel, pool_label)
    MOCK(nvnMemoryPoolGetBufferAddress, pool_buffer_address)
    MOCK(nvnMemoryPoolMap, pool_map)
    MOCK(nvnMemoryPoolFinalize, pool_finalize)
    MOCK(nvnTexturePoolInitialize, texture_pool_initialize)
    MOCK(nvnTexturePoolFinalize, texture_pool_finalize)
    MOCK(nvnTexturePoolRegisterTexture, texture_pool_register)
    MOCK(nvnSamplerPoolInitialize, sampler_pool_initialize)
    MOCK(nvnSamplerPoolFinalize, sampler_pool_finalize)
    MOCK(nvnTextureBuilderSetDevice, texture_builder_device)
    MOCK(nvnTextureBuilderSetDefaults, texture_builder_defaults)
    MOCK(nvnTextureBuilderSetTarget, texture_builder_target)
    MOCK(nvnTextureBuilderSetSize2D, texture_builder_size)
    MOCK(nvnTextureBuilderSetSize3D, texture_builder_size_3d)
    MOCK(nvnTextureBuilderSetLevels, texture_builder_levels)
    MOCK(nvnTextureBuilderSetFormat, texture_builder_format)
    MOCK(nvnTextureBuilderSetSamples, texture_builder_samples)
    MOCK(nvnTextureBuilderSetFlags, texture_builder_flags)
    MOCK(nvnTextureBuilderSetSwizzle, texture_builder_swizzle)
    MOCK(nvnTextureBuilderSetDepthStencilMode, texture_builder_depth_stencil)
    MOCK(nvnTextureBuilderSetPackagedTextureLayout, texture_builder_layout)
    MOCK(nvnTextureBuilderSetGLTextureName, texture_builder_gl_name)
    MOCK(nvnTextureBuilderGetStorageAlignment, texture_builder_storage_alignment)
    MOCK(nvnTextureBuilderGetStorageSize, texture_builder_storage_size)
    MOCK(nvnTextureBuilderSetStorage, texture_builder_storage)
    MOCK(nvnTextureInitialize, texture_initialize)
    MOCK(nvnTextureSetDebugLabel, texture_label)
    MOCK(nvnTextureFinalize, texture_finalize)
    MOCK(nvnTextureGetLevels, texture_get_levels)
    MOCK(nvnTextureGetFormat, texture_get_format)
    MOCK(nvnTextureGetWidth, texture_get_width)
    MOCK(nvnTextureGetHeight, texture_get_height)
    MOCK(nvnTextureGetDepth, texture_get_depth)
    MOCK(nvnTextureViewSetDefaults, texture_view_defaults)
    MOCK(nvnTextureViewSetLevels, texture_view_levels)
    MOCK(nvnWindowBuilderSetDevice, window_builder_device)
    MOCK(nvnWindowBuilderSetDefaults, window_builder_defaults)
    MOCK(nvnWindowBuilderSetNativeWindow, window_builder_native_window)
    MOCK(nvnWindowBuilderSetTextures, window_builder_textures)
    MOCK(nvnWindowInitialize, window_initialize)
    MOCK(nvnWindowSetCrop, window_crop)
    MOCK(nvnWindowSetPresentInterval, window_present_interval)
    MOCK(nvnWindowFinalize, window_finalize)
    MOCK(nvnWindowAcquireTexture, window_acquire)
    MOCK(nvnQueueAcquireTexture, queue_acquire)
    MOCK(nvnQueuePresentTexture, queue_present)
    MOCK(nvnCommandBufferSetSamplerPool, command_set_sampler_pool)
    MOCK(nvnCommandBufferSetTexturePool, command_set_texture_pool)
    MOCK(nvnCommandBufferBarrier, command_barrier)
    MOCK(nvnCommandBufferSetScissor, command_scissor)
    MOCK(nvnCommandBufferSetViewport, command_viewport)
    MOCK(nvnCommandBufferSetRenderTargets, command_render_targets)
    MOCK(nvnCommandBufferClearColor, command_clear_color)
    MOCK(nvnCommandBufferClearDepthStencil, command_clear_depth)
    MOCK(nvnCommandBufferBindProgram, command_bind_program)
    MOCK(nvnCommandBufferBindPolygonState, command_bind_polygon)
    MOCK(nvnCommandBufferBindColorState, command_bind_color)
    MOCK(nvnCommandBufferBindChannelMaskState, command_bind_channel_mask)
    MOCK(nvnCommandBufferBindDepthStencilState, command_bind_depth_stencil)
    MOCK(nvnCommandBufferBindBlendState, command_bind_blend)
    MOCK(nvnCommandBufferSetAlphaRef, command_alpha_ref)
    MOCK(nvnCommandBufferSetStencilMask, command_stencil_mask)
    MOCK(nvnCommandBufferSetStencilRef, command_stencil_ref)
    MOCK(nvnCommandBufferSetStencilValueMask, command_stencil_value_mask)
    MOCK(nvnCommandBufferBindTexture, command_bind_texture)
    MOCK(nvnCommandBufferBindTextures, command_bind_textures)
    MOCK(nvnCommandBufferBindUniformBuffer, command_bind_uniform)
    MOCK(nvnCommandBufferBindVertexStreamState, command_bind_vertex_stream)
    MOCK(nvnCommandBufferBindVertexAttribState, command_bind_vertex_attrib)
    MOCK(nvnCommandBufferBindVertexBuffer, command_bind_vertex_buffer)
    MOCK(nvnCommandBufferDrawArrays, command_draw_arrays)
    MOCK(nvnCommandBufferDrawElements, command_draw_elements)
    MOCK(nvnCommandBufferSetCopyRowStride, command_copy_row)
    MOCK(nvnCommandBufferSetCopyImageStride, command_copy_image)
    MOCK(nvnCommandBufferCopyBufferToTexture, command_copy_texture)
    MOCK(nvnCommandBufferCopyTextureToTexture, command_copy_texture_to_texture)
    MOCK(nvnPolygonStateSetDefaults, polygon_defaults)
    MOCK(nvnPolygonStateSetFrontFace, polygon_front_face)
    MOCK(nvnPolygonStateSetCullFace, polygon_cull_face)
    MOCK(nvnPolygonStateSetPolygonMode, polygon_mode)
    MOCK(nvnColorStateSetDefaults, color_defaults)
    MOCK(nvnColorStateSetAlphaTest, color_alpha_test)
    MOCK(nvnColorStateSetBlendEnable, color_blend_enable)
    MOCK(nvnColorStateSetLogicOp, color_logic_op)
    MOCK(nvnChannelMaskStateSetDefaults, channel_mask_defaults)
    MOCK(nvnChannelMaskStateSetChannelMask, channel_mask)
    MOCK(nvnDepthStencilStateSetDefaults, depth_stencil_defaults)
    MOCK(nvnDepthStencilStateSetDepthFunc, depth_func)
    MOCK(nvnDepthStencilStateSetDepthWriteEnable, depth_write)
    MOCK(nvnDepthStencilStateSetDepthTestEnable, depth_test)
    MOCK(nvnDepthStencilStateSetStencilOp, stencil_op)
    MOCK(nvnDepthStencilStateSetStencilFunc, stencil_func)
    MOCK(nvnDepthStencilStateSetStencilTestEnable, stencil_test)
    MOCK(nvnBlendStateSetDefaults, blend_defaults)
    MOCK(nvnBlendStateSetBlendTarget, blend_target)
    MOCK(nvnBlendStateSetBlendFunc, blend_func)
    MOCK(nvnBlendStateSetBlendEquation, blend_equation)
    MOCK(nvnBlendStateSetAdvancedMode, blend_advanced_mode)
    MOCK(nvnBlendStateSetAdvancedOverlap, blend_advanced_overlap)
    MOCK(nvnBlendStateSetAdvancedPremultipliedSrc, blend_advanced_premultiplied)
    MOCK(nvnBlendStateSetAdvancedNormalizedDst, blend_advanced_normalized)
    MOCK(nvnSamplerBuilderSetDevice, sampler_builder_device)
    MOCK(nvnSamplerBuilderSetDefaults, sampler_builder_defaults)
    MOCK(nvnSamplerBuilderSetWrapMode, sampler_builder_wrap)
    MOCK(nvnSamplerBuilderSetMaxAnisotropy, sampler_builder_anisotropy)
    MOCK(nvnSamplerBuilderSetLodBias, sampler_builder_bias)
    MOCK(nvnSamplerBuilderSetLodClamp, sampler_builder_clamp)
    MOCK(nvnSamplerBuilderSetMinMagFilter, sampler_builder_filter)
    MOCK(nvnSamplerBuilderSetCompare, sampler_builder_compare)
    MOCK(nvnSamplerInitialize, sampler_initialize)
    MOCK(nvnSamplerFinalize, sampler_finalize)
    MOCK(nvnSamplerPoolRegisterSampler, sampler_register)
    MOCK(nvnVertexStreamStateSetDefaults, stream_defaults)
    MOCK(nvnVertexStreamStateSetStride, stream_stride)
    MOCK(nvnVertexStreamStateSetDivisor, stream_divisor)
    MOCK(nvnVertexStreamStateGetStride, stream_get_stride)
    MOCK(nvnVertexStreamStateGetDivisor, stream_get_divisor)
    MOCK(nvnVertexAttribStateSetDefaults, attrib_defaults)
    MOCK(nvnVertexAttribStateSetFormat, attrib_format)
    MOCK(nvnVertexAttribStateSetStreamIndex, attrib_stream)
    MOCK(nvnMemoryPoolFlushMappedRange, pool_flush)
    MOCK(nvnProgramInitialize, program_initialize)
    MOCK(nvnProgramSetShaders, program_set_shaders)
    MOCK(nvnProgramFinalize, program_finalize)
    MOCK(nvnProgramSetDebugLabel, program_label)
    MOCK(nvnBufferBuilderSetDefaults, buffer_builder_defaults)
    MOCK(nvnBufferBuilderSetDevice, buffer_builder_device)
    MOCK(nvnBufferBuilderSetStorage, buffer_builder_storage)
    MOCK(nvnBufferInitialize, buffer_initialize)
    MOCK(nvnBufferFinalize, buffer_finalize)
    MOCK(nvnCommandBufferAddControlMemory, command_add_control)
    MOCK(nvnCommandBufferBeginRecording, command_begin)
    MOCK(nvnCommandBufferEndRecording, command_end)
    MOCK(nvnCommandBufferSetViewports, command_viewport_array)
    MOCK(nvnDeviceFinalizeCommandHandle, command_handle_finalize)
    MOCK(nvnQueueSubmitCommands, queue_submit)
    MOCK(nvnQueueFinish, queue_finish)
    MOCK(nvnCommandBufferFinalize, command_buffer_finalize)
    MOCK(nvnSyncFinalize, sync_finalize)
    MOCK(nvnQueueFinalize, queue_finalize)
    MOCK(nvnDeviceFinalize, device_finalize)
#undef MOCK
    return (void *)unexpected_native_call;
}

static int dispatch(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, const char *name, uint32_t regs[16])
{
    const uint32_t entry = dm_a32_nvn_lookup(nvn, name);
    assert(entry >= VENEERS && (entry - VENEERS) / 4 < dm_a32_nvn_entry_count());
    return dm_a32_nvn_dispatch(nvn, cpu, (entry - VENEERS) / 4, regs, guest_fp);
}

static void guest_word(struct dm_a32_cpu *cpu, uint32_t address, uint32_t value)
{
    const uint8_t bytes[4] = {
        (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24),
    };
    assert(dm_a32_cpu_write(cpu, address, bytes, sizeof bytes) == 0);
}

static uint64_t record_ring_slot(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint32_t offset)
{
    uint32_t regs[16] = {COMMAND_BUFFER, REPLACEMENT_POOL, offset, 128};
    assert(dispatch(nvn, cpu, "nvnCommandBufferAddCommandMemory", regs) == 0);
    assert(dispatch(nvn, cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    assert(dispatch(nvn, cpu, "nvnCommandBufferEndRecording", regs) == 0);
    return regs[0] | (uint64_t)regs[1] << 32;
}

static int submit_ring_slot(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu, uint64_t token)
{
    guest_word(cpu, COMMAND_ARRAY, (uint32_t)token);
    guest_word(cpu, COMMAND_ARRAY + 4, (uint32_t)(token >> 32));
    uint32_t regs[16] = {QUEUE, 1, COMMAND_ARRAY};
    return dispatch(nvn, cpu, "nvnQueueSubmitCommands", regs);
}

static void fence_ring_slot(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu)
{
    uint32_t regs[16] = {QUEUE, SYNC, 0, 0};
    assert(dispatch(nvn, cpu, "nvnQueueFenceSync", regs) == 0);
    regs[0] = SYNC;
    regs[2] = 0x76543210;
    regs[3] = 0xfedcba98;
    assert(dispatch(nvn, cpu, "nvnSyncWait", regs) == 0);
    assert(regs[0] == (command_ring.timeout ? NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED :
                                             NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED));
}

static void test_texture_copy_record(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu)
{
    uint32_t regs[16] = {TEXTURE_BUILDER, DEVICE};
    assert(dispatch(nvn, cpu, "nvnTextureBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, cpu, "nvnTextureBuilderSetDefaults", regs) == 0);
    const uint32_t textures[] = {REGISTERED_TEXTURE, NEXT_TEXTURE};
    const uint32_t pools[] = {SHADER_POOL, NEXT_POOL};
    const uint32_t storage[] = {SHADER_STORAGE, NEXT_STORAGE};
    for (unsigned i = 0; i < 2; ++i) {
        regs[0] = POOL_BUILDER; regs[1] = storage[i]; regs[2] = PAGE_SIZE;
        assert(dispatch(nvn, cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
        regs[0] = pools[i]; regs[1] = POOL_BUILDER;
        assert(dispatch(nvn, cpu, "nvnMemoryPoolInitialize", regs) == 0);
        regs[0] = TEXTURE_BUILDER; regs[1] = pools[i]; regs[2] = 32;
        assert(dispatch(nvn, cpu, "nvnTextureBuilderSetStorage", regs) == 0);
        regs[0] = textures[i]; regs[1] = TEXTURE_BUILDER;
        assert(dispatch(nvn, cpu, "nvnTextureInitialize", regs) == 0 && regs[0] == 1);
    }
    const tex_t texture_state = {
        .d = {.target = NVN_TEXTURE_TARGET_2D, .format = NVN_FORMAT_RGBA8, .width = 22, .height = 12,
              .depth = 1, .levels = 2},
        .L = {.layers = 1},
    };
    memcpy(registered_texture, &texture_state, sizeof texture_state);
    memcpy(next_texture, &texture_state, sizeof texture_state);
    enum { COPY_STACK = CROP_STACK, SOURCE_REGION = CROP_STACK + 0x20, DEST_REGION = CROP_STACK + 0x40 };
    const uint32_t source_region[] = {1, 2, 0, 6, 3, 1};
    const uint32_t dest_region[] = {2, 1, 0, 8, 4, 1};
    for (unsigned i = 0; i < 6; ++i) {
        guest_word(cpu, SOURCE_REGION + 4 * i, source_region[i]);
        guest_word(cpu, DEST_REGION + 4 * i, dest_region[i]);
    }
    const view_t view = {.set_levels = 1, .base_level = 1, .nlevels = 1};
    assert(dm_a32_cpu_write(cpu, TEXTURE_VIEW, &view, sizeof view) == 0);
    guest_word(cpu, COPY_STACK, NEXT_TEXTURE);
    guest_word(cpu, COPY_STACK + 4, 0);
    guest_word(cpu, COPY_STACK + 8, DEST_REGION);
    guest_word(cpu, COPY_STACK + 12, NVN_COPY_FLAGS_LINEAR_FILTER_BIT | NVN_COPY_FLAGS_ENGINE_2D_BIT);

    const char copy[] = "nvnCommandBufferCopyTextureToTexture";
    regs[0] = COMMAND_BUFFER; regs[1] = REGISTERED_TEXTURE; regs[2] = TEXTURE_VIEW;
    regs[3] = SOURCE_REGION; regs[13] = COPY_STACK;
    assert(dispatch(nvn, cpu, copy, regs) == -1 && !texture_blits);
    regs[1] = REPLACEMENT_POOL; regs[2] = 512; regs[3] = 128;
    assert(dispatch(nvn, cpu, "nvnCommandBufferAddCommandMemory", regs) == 0);
    assert(dispatch(nvn, cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    regs[1] = REGISTERED_TEXTURE; regs[2] = TEXTURE_VIEW; regs[3] = SOURCE_REGION;
    regs[13] = 0x7ff8;
    assert(dispatch(nvn, cpu, copy, regs) == -1 && !texture_blits);
    regs[13] = COPY_STACK;
    guest_word(cpu, COPY_STACK + 8, DEST_REGION + 1);
    assert(dispatch(nvn, cpu, copy, regs) == -1 && !texture_blits);
    guest_word(cpu, COPY_STACK + 8, DEST_REGION);
    guest_word(cpu, SOURCE_REGION + 12, 11);
    assert(dispatch(nvn, cpu, copy, regs) == -1 && !texture_blits);
    guest_word(cpu, SOURCE_REGION + 12, source_region[3]);
    assert(dispatch(nvn, cpu, copy, regs) == 0 && texture_blits == 1);
    view_t other = view;
    other.set_layers = 1; other.min_layer = 1; other.nlayers = 1;   // the texture has one layer
    assert(dm_a32_cpu_write(cpu, TEXTURE_VIEW, &other, sizeof other) == 0);
    assert(dispatch(nvn, cpu, copy, regs) == -1 && texture_blits == 1);
    other = view; other.set_format = 1; other.format = NVN_FORMAT_RGBA16F;   // twice the texel size
    assert(dm_a32_cpu_write(cpu, TEXTURE_VIEW, &other, sizeof other) == 0);
    assert(dispatch(nvn, cpu, copy, regs) == -1 && texture_blits == 1);
    other.format = NVN_FORMAT_RGBA8_SRGB; other.set_layers = 1; other.nlayers = 1;
    assert(dm_a32_cpu_write(cpu, TEXTURE_VIEW, &other, sizeof other) == 0);
    regs[2] = 0;
    guest_word(cpu, COPY_STACK + 4, TEXTURE_VIEW);
    assert(dispatch(nvn, cpu, copy, regs) == 0 && texture_blits == 2);
    for (unsigned i = 0; i < 8; ++i) {
        const float value = (float)(i + 1);
        assert(dm_a32_cpu_write(cpu, SOURCE_REGION + 4 * i, &value, sizeof value) == 0);
    }
    uint32_t ranges[16] = {COMMAND_BUFFER, 15, 2, SOURCE_REGION};
    assert(dispatch(nvn, cpu, "nvnCommandBufferSetViewports", ranges) == -1 && !viewport_ranges);
    ranges[1] = 1;
    assert(dispatch(nvn, cpu, "nvnCommandBufferSetViewports", ranges) == 0 && viewport_ranges == 1);
    assert(dispatch(nvn, cpu, "nvnCommandBufferEndRecording", regs) == 0);
    const uint64_t token = regs[0] | (uint64_t)regs[1] << 32;

    for (unsigned i = 0; i < 2; ++i) {
        regs[0] = textures[i];
        assert(dispatch(nvn, cpu, "nvnTextureFinalize", regs) == 0);
        regs[0] = pools[i];
        assert(dispatch(nvn, cpu, "nvnMemoryPoolFinalize", regs) == -1);
    }
    assert(submit_ring_slot(nvn, cpu, token) == 0);
    fence_ring_slot(nvn, cpu);
    record_ring_slot(nvn, cpu, 512);
    assert(submit_ring_slot(nvn, cpu, token) == -1);
    for (unsigned i = 0; i < 2; ++i) {
        regs[0] = pools[i];
        assert(dispatch(nvn, cpu, "nvnMemoryPoolFinalize", regs) == 0);
    }
}

static void test_buffer_pool_replacement(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu)
{
    const char initialize[] = "nvnMemoryPoolInitialize";
    const char finalize[] = "nvnMemoryPoolFinalize";
    const char set_flags[] = "nvnMemoryPoolBuilderSetFlags";
    const char bind[] = "nvnCommandBufferBindVertexBuffer";
    const unsigned initial_binds = vertex_binds;
    uint32_t pool_regs[16] = {POOL_BUILDER, SHADER_STORAGE, PAGE_SIZE};
    assert(dispatch(nvn, cpu, "nvnMemoryPoolBuilderSetStorage", pool_regs) == 0);
    pool_regs[0] = SHADER_POOL; pool_regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, cpu, initialize, pool_regs) == 0 && pool_regs[0] == 1);
    pool_regs[0] = NEXT_POOL;
    assert(dispatch(nvn, cpu, initialize, pool_regs) == -1);

    uint32_t regs[16] = {COMMAND_BUFFER, REPLACEMENT_POOL, 640, 128};
    assert(dispatch(nvn, cpu, "nvnCommandBufferAddCommandMemory", regs) == 0);
    assert(dispatch(nvn, cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    guest_word(cpu, CROP_STACK, 32);
    regs[1] = 2; regs[2] = SHADER_STORAGE + 0x280; regs[3] = 0; regs[13] = CROP_STACK;
    assert(dispatch(nvn, cpu, bind, regs) == 0 && vertex_binds == initial_binds + 1);
    regs[2] = SHADER_STORAGE + PAGE_SIZE - 16;
    assert(dispatch(nvn, cpu, bind, regs) == -1 && vertex_binds == initial_binds + 1);
    assert(dispatch(nvn, cpu, "nvnCommandBufferEndRecording", regs) == 0);
    const uint64_t token = regs[0] | (uint64_t)regs[1] << 32;
    assert(submit_ring_slot(nvn, cpu, token) == 0);
    fence_ring_slot(nvn, cpu);
    record_ring_slot(nvn, cpu, 640);
    pool_regs[0] = SHADER_POOL;
    assert(dispatch(nvn, cpu, finalize, pool_regs) == 0);

    regs[0] = COMMAND_BUFFER;
    assert(dispatch(nvn, cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    regs[1] = 2; regs[2] = SHADER_STORAGE + 0x280;
    assert(dispatch(nvn, cpu, bind, regs) == -1 && vertex_binds == initial_binds + 1);
    pool_regs[0] = POOL_BUILDER;
    pool_regs[1] = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS;
    assert(dispatch(nvn, cpu, set_flags, pool_regs) == 0);
    pool_regs[0] = NEXT_POOL; pool_regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, cpu, initialize, pool_regs) == 0 && pool_regs[0] == 1);
    assert(dispatch(nvn, cpu, bind, regs) == -1 && vertex_binds == initial_binds + 1);
    pool_regs[0] = NEXT_POOL;
    assert(dispatch(nvn, cpu, finalize, pool_regs) == 0);

    pool_regs[0] = POOL_BUILDER;
    pool_regs[1] = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED;
    assert(dispatch(nvn, cpu, set_flags, pool_regs) == 0);
    pool_regs[0] = NEXT_POOL; pool_regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, cpu, initialize, pool_regs) == 0 && pool_regs[0] == 1);
    assert(dispatch(nvn, cpu, bind, regs) == 0 && vertex_binds == initial_binds + 2);
    assert(dispatch(nvn, cpu, "nvnCommandBufferEndRecording", regs) == 0);
}

static void test_command_ring(void)
{
    struct dm_a32_cpu cpu = {0};
    uint32_t veneers[1024] = {0};
    pool_cpu = &cpu;
    finalized = 0;
    command_ring.active = 1;
    struct dm_a32_nvn *nvn = dm_a32_nvn_create(VENEERS, &cpu, veneers);
    assert(nvn);

    uint32_t regs[16] = {BUILDER};
    assert(dispatch(nvn, &cpu, "nvnDeviceBuilderSetDefaults", regs) == 0);
    regs[0] = DEVICE; regs[1] = BUILDER;
    assert(dispatch(nvn, &cpu, "nvnDeviceInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnQueueBuilderSetDevice", regs) == 0);
    regs[0] = QUEUE; regs[1] = BUILDER;
    assert(dispatch(nvn, &cpu, "nvnQueueInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = SYNC; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnSyncInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = COMMAND_BUFFER;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = POOL_BUILDER;   // the device before the defaults
    pool_builder = NULL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetDefaults", regs) == 0);
    regs[1] = 0x22;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0);
    regs[1] = REPLACEMENT_STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = REPLACEMENT_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0 && regs[0] == 1);

    const uint64_t cached = record_ring_slot(nvn, &cpu, 0);
    const uint64_t submitted_token = record_ring_slot(nvn, &cpu, 0);
    assert(command_ring.releases == 0 && submit_ring_slot(nvn, &cpu, submitted_token) == 0);
    command_ring.timeout = 1;
    fence_ring_slot(nvn, &cpu);
    const uint64_t timed_out = record_ring_slot(nvn, &cpu, 0);
    assert(command_ring.releases == 0 && submit_ring_slot(nvn, &cpu, submitted_token) == 0);
    command_ring.timeout = 0;
    fence_ring_slot(nvn, &cpu);
    assert(command_ring.releases == 1 && submit_ring_slot(nvn, &cpu, submitted_token) == -1);
    const unsigned handles_finalized = command_handles_finalized;
    uint32_t handle[16] = {DEVICE, 0, (uint32_t)submitted_token, (uint32_t)(submitted_token >> 32)};
    assert(dispatch(nvn, &cpu, "nvnDeviceFinalizeCommandHandle", handle) == 0 && command_handles_finalized == handles_finalized);
    handle[3] = 0x7fffffff;
    assert(dispatch(nvn, &cpu, "nvnDeviceFinalizeCommandHandle", handle) == -1);

    const uint64_t other = record_ring_slot(nvn, &cpu, 128);
    const uint64_t overlap = record_ring_slot(nvn, &cpu, 64);
    const uint64_t replacement = record_ring_slot(nvn, &cpu, 0);
    assert(command_ring.releases == 1);
    assert(replacement != submitted_token && submit_ring_slot(nvn, &cpu, submitted_token) == -1);
    assert(submit_ring_slot(nvn, &cpu, cached) == 0);
    assert(submit_ring_slot(nvn, &cpu, timed_out) == 0);
    assert(submit_ring_slot(nvn, &cpu, other) == 0);
    assert(submit_ring_slot(nvn, &cpu, overlap) == 0);

    const unsigned previously_live = command_ring.grants - command_ring.releases;
    for (unsigned frame = 0; frame < 32; ++frame) {
        const uint64_t token = record_ring_slot(nvn, &cpu, 256 + (frame % 2) * 128);
        assert(submit_ring_slot(nvn, &cpu, token) == 0);
        fence_ring_slot(nvn, &cpu);
        assert(command_ring.grants - command_ring.releases <= previously_live + 2);
    }
    test_texture_copy_record(nvn, &cpu);
    test_buffer_pool_replacement(nvn, &cpu);
    dm_a32_nvn_destroy(nvn);
    assert(command_ring.grants == command_ring.releases && finalized == 4 && !cpu.pinned);
}

int main(void)
{
    struct dm_a32_cpu cpu = {0};
    uint32_t veneers[1024] = {0};
    pool_cpu = &cpu;
    memset(cpu.memory, 0xaa, sizeof cpu.memory);
    struct dm_a32_nvn *nvn = dm_a32_nvn_create(VENEERS, &cpu, veneers);
    assert(nvn);

    const char property[] = "nvnDeviceGetInteger";
    assert(dm_a32_cpu_write(&cpu, PROC_NAME, property, sizeof property) == 0);
    uint32_t regs[16] = {UINT32_MAX, PROC_NAME};
    assert(dispatch(nvn, &cpu, "nvnDeviceGetProcAddress", regs) == 0);
    assert(regs[0] == dm_a32_nvn_lookup(nvn, property));
    const char unsupported[] = "nvnMemoryPoolMapVirtual";
    assert(dm_a32_cpu_write(&cpu, PROC_NAME, unsupported, sizeof unsupported) == 0);
    assert(dispatch(nvn, &cpu, "nvnDeviceGetProcAddress", regs) == 0 && regs[0] == 0);

    regs[2] = OUTPUT + 1;
    regs[1] = NVN_DEVICE_INFO_API_MAJOR_VERSION;
    assert(dispatch(nvn, &cpu, property, regs) == -1 && device_queries == 0);
    regs[2] = OUTPUT;
    assert(dispatch(nvn, &cpu, property, regs) == 0 && device_queries == 1);
    const uint8_t output[] = {0xaa, 0x78, 0x56, 0x34, 0x12, 0xaa};
    assert(!memcmp(cpu.memory + OUTPUT - GUEST_PAGE - 1, output, sizeof output));

    regs[0] = BUILDER;
    assert(dispatch(nvn, &cpu, "nvnDeviceBuilderSetDefaults", regs) == 0);
    regs[1] = 9;
    assert(dispatch(nvn, &cpu, "nvnDeviceBuilderSetFlags", regs) == 0);
    regs[0] = DEVICE; regs[1] = BUILDER;
    assert(dispatch(nvn, &cpu, "nvnDeviceInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnQueueBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnQueueBuilderSetDefaults", regs) == 0);
    regs[0] = QUEUE; regs[1] = BUILDER;
    assert(dispatch(nvn, &cpu, "nvnQueueInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = SYNC; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnSyncInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = QUEUE; regs[1] = SYNC; regs[2] = 0;
    assert(dispatch(nvn, &cpu, "nvnQueueFenceSync", regs) == 0 && fences == 1);
    assert(dispatch(nvn, &cpu, "nvnQueueFlush", regs) == 0 && flushes == 1);
    regs[0] = COMMAND_BUFFER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferInitialize", regs) == 0 && regs[0] == 1);

    regs[0] = POOL_BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetDefaults", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetDevice", regs) == 0);
    regs[1] = 0x222;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == -1);
    regs[1] = 0x26;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == -1);
    regs[1] = 0x49;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == -1);
    regs[1] = 0x61;   // shader code the CPU no longer touches
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0);
    regs[1] = 0x22;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0);
    regs[1] = STORAGE; regs[2] = PAGE_SIZE - 1;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == -1);
    regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    assert(!pin_calls && !native_storage);
    regs[0] = POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0 && regs[0] == 1);
    assert(!native_storage && cpu.pinned == 1 && pool_initializes == 1);
    assert(dm_a32_cpu_write(&cpu, PROC_NAME, "test pool", sizeof "test pool") == 0);
    regs[0] = POOL; regs[1] = PROC_NAME;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolSetDebugLabel", regs) == 0 && pool_labels == 1);
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolGetBufferAddress", regs) == 0);
    assert(regs[0] == STORAGE && regs[1] == 0);
    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolMap", regs) == 0 && regs[0] == STORAGE);

    regs[0] = POOL_BUILDER; regs[1] = NEXT_STORAGE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0 && cpu.pinned == 1);
    regs[0] = NEXT_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0 && regs[0] == 1);
    assert(!native_storage && cpu.pinned == 3 && pool_initializes == 2);

    regs[0] = TEXTURE_BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetDefaults", regs) == 0);
    regs[1] = NVN_TEXTURE_TARGET_2D;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetTarget", regs) == 0);
    regs[1] = 8; regs[2] = 4;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetSize2D", regs) == 0);
    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetLevels", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetFlags", regs) == 0);
    regs[1] = NVN_FORMAT_RGBA8;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetFormat", regs) == 0);
    regs[1] = NVN_TEXTURE_SWIZZLE_R; regs[2] = NVN_TEXTURE_SWIZZLE_R; regs[3] = NVN_TEXTURE_SWIZZLE_R;
    regs[13] = CROP_STACK + 1;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetSwizzle", regs) == -1);
    guest_word(&cpu, CROP_STACK, NVN_TEXTURE_SWIZZLE_G);
    regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetSwizzle", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderGetStorageAlignment", regs) == 0 && regs[0] == 32);
    regs[0] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderGetStorageSize", regs) == 0 && regs[0] == 160);
    regs[0] = TEXTURE_BUILDER; regs[1] = POOL; regs[2] = UINT32_MAX;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == -1);
    regs[2] = 32;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0 && !texture_native_pool);

    regs[0] = TEXTURE_POOL; regs[1] = POOL; regs[2] = UINT32_MAX; regs[3] = 126;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == -1);
    regs[2] = 0x40; regs[3] = UINT32_MAX;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == -1);
    regs[3] = 127;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == -1 && texture_inits == 0);
    regs[3] = 126;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == 0 && regs[0] == 1 && texture_inits == 1);
    regs[0] = SAMPLER_POOL; regs[2] = 0x20; regs[3] = 10;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolInitialize", regs) == 0 && regs[0] == 1 && sampler_inits == 1);

    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 0);
    regs[0] = TEXTURE_POOL;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolFinalize", regs) == 0 && texture_finalizes == 1);
    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 0);
    regs[0] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolFinalize", regs) == 0 && sampler_finalizes == 1);
    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0);
    assert(pool_finalizes == 1 && cpu.pinned == 2 && unpin_calls == 1);
    regs[0] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolInitialize", regs) == -1 && sampler_inits == 1);
    regs[1] = NEXT_POOL;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolInitialize", regs) == 0 && sampler_inits == 2);

    regs[0] = POOL_BUILDER; regs[1] = 0xa1;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0 && compressible_pools == 1);
    regs[1] = STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0 && pool_initializes == 3);
    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolMap", regs) == 0 && regs[0] == 0);
    regs[0] = TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == -1 && texture_objects == 0);

    regs[0] = TEXTURE_BUILDER; regs[1] = POOL; regs[2] = PAGE_SIZE - 32;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0);
    regs[0] = TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == -1 && texture_objects == 0);
    regs[0] = TEXTURE_BUILDER; regs[1] = POOL; regs[2] = 32;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0 && !texture_native_pool);
    regs[0] = TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0 && regs[0] == 1);
    assert(texture_objects == 1 && !texture_native_pool);
    const struct { const char *name; uint32_t expected; } texture_queries[] = {
        {"nvnTextureGetLevels", 1}, {"nvnTextureGetFormat", NVN_FORMAT_RGBA8},
        {"nvnTextureGetWidth", 8}, {"nvnTextureGetHeight", 4}, {"nvnTextureGetDepth", 1},
    };
    for (unsigned i = 0; i < sizeof texture_queries / sizeof texture_queries[0]; ++i) {
        regs[0] = TEXTURE;
        assert(dispatch(nvn, &cpu, texture_queries[i].name, regs) == 0 && regs[0] == texture_queries[i].expected);
    }
    regs[0] = TEXTURE_VIEW;
    assert(dispatch(nvn, &cpu, "nvnTextureViewSetDefaults", regs) == 0);
    regs[1] = UINT32_MAX; regs[2] = 2;
    assert(dispatch(nvn, &cpu, "nvnTextureViewSetLevels", regs) == -1);
    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnTextureViewSetLevels", regs) == 0);
    const uint8_t *view = cpu.memory + TEXTURE_VIEW - GUEST_PAGE;
    assert(view[12] == 1 && view[15] == 2 && view[16] == 0xaa);
    regs[0] = TEXTURE; regs[1] = PROC_NAME;
    assert(dispatch(nvn, &cpu, "nvnTextureSetDebugLabel", regs) == 0);
    regs[0] = POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 1);
    regs[0] = TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTextureFinalize", regs) == 0 && texture_finalized == 1);
    assert(dispatch(nvn, &cpu, "nvnTextureGetLevels", regs) == -1);
    regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0 && texture_objects == 2);

    regs[0] = TEXTURE_BUILDER; regs[1] = POOL; regs[2] = 64;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0);
    regs[0] = NEXT_TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0 && texture_objects == 3);

    dm_a32_nvn_set_window(nvn, NATIVE_WINDOW_TOKEN, &native_window);
    regs[0] = WINDOW_BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetDefaults", regs) == 0);
    regs[1] = NATIVE_WINDOW_TOKEN + 1;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetNativeWindow", regs) == -1);
    regs[1] = NATIVE_WINDOW_TOKEN;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetNativeWindow", regs) == 0);
    const uint8_t texture_array[8] = {0x00, 0x2d, 0x00, 0x00, 0x00, 0x2e, 0x00, 0x00};
    assert(dm_a32_cpu_write(&cpu, TEXTURE_ARRAY, texture_array, sizeof texture_array) == 0);
    regs[1] = 5; regs[2] = TEXTURE_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetTextures", regs) == -1);
    regs[1] = 2; regs[2] = TEXTURE_ARRAY + 1;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetTextures", regs) == -1);
    regs[2] = TEXTURE_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetTextures", regs) == 0 && !window_texture_count);
    regs[0] = NEXT_TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTextureFinalize", regs) == 0 && texture_finalized == 2);
    regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0 && texture_objects == 4);
    regs[0] = WINDOW; regs[1] = WINDOW_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnWindowInitialize", regs) == -1 && !window_objects);
    regs[0] = WINDOW_BUILDER; regs[1] = 2;
    assert(dispatch(nvn, &cpu, "nvnWindowBuilderSetTextures", regs) == 0);
    regs[0] = WINDOW; regs[1] = WINDOW_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnWindowInitialize", regs) == 0 && regs[0] == 1 && window_objects == 1);
    assert(!native_window_binding && !window_texture_count && !window_textures[0] && !window_textures[1]);
    regs[0] = TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTextureFinalize", regs) == -1 && texture_finalized == 2);

    const uint8_t stack_height[4] = {0xd0, 0x02, 0x00, 0x00};
    assert(dm_a32_cpu_write(&cpu, CROP_STACK, stack_height, sizeof stack_height) == 0);
    regs[0] = WINDOW; regs[1] = UINT32_MAX - 4; regs[2] = 7; regs[3] = 1280; regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnWindowSetCrop", regs) == 0 && crops == 1);
    regs[1] = 2;
    assert(dispatch(nvn, &cpu, "nvnWindowSetPresentInterval", regs) == 0 && present_intervals == 1);
    regs[1] = SYNC; regs[2] = CROP_STACK + 1;
    assert(dispatch(nvn, &cpu, "nvnWindowAcquireTexture", regs) == -1 && !window_acquires);
    regs[1] = DEVICE; regs[2] = CROP_STACK + 16;
    assert(dispatch(nvn, &cpu, "nvnWindowAcquireTexture", regs) == -1 && !window_acquires);
    regs[1] = SYNC;
    assert(dispatch(nvn, &cpu, "nvnWindowAcquireTexture", regs) == 0 && !regs[0] && window_acquires == 1);
    assert(state_word(cpu.memory + CROP_STACK + 16 - GUEST_PAGE) == 1);
    fail_acquire = 1;
    regs[0] = WINDOW; regs[1] = 0;
    assert(dispatch(nvn, &cpu, "nvnWindowAcquireTexture", regs) == 0 && regs[0] == 1 && window_acquires == 2);
    assert(state_word(cpu.memory + CROP_STACK + 16 - GUEST_PAGE) == 1);
    fail_acquire = 0;
    regs[0] = QUEUE; regs[1] = WINDOW;
    assert(dispatch(nvn, &cpu, "nvnQueueAcquireTexture", regs) == 0 && !regs[0] && queue_acquires == 1);
    assert(state_word(cpu.memory + CROP_STACK + 16 - GUEST_PAGE) == 0);
    regs[0] = QUEUE; regs[2] = 2;
    assert(dispatch(nvn, &cpu, "nvnQueuePresentTexture", regs) == -1 && !presents);
    regs[2] = 1;
    assert(dispatch(nvn, &cpu, "nvnQueuePresentTexture", regs) == 0 && presents == 1);
    regs[0] = SYNC; regs[1] = 5; regs[2] = 0x76543210; regs[3] = 0xfedcba98;
    assert(dispatch(nvn, &cpu, "nvnSyncWait", regs) == 0 &&
           regs[0] == NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED && sync_waits == 1);
    regs[0] = WINDOW;
    assert(dispatch(nvn, &cpu, "nvnWindowFinalize", regs) == 0 && window_finalized == 1);
    regs[1] = WINDOW_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnWindowInitialize", regs) == 0 && window_objects == 2);

    regs[0] = POLYGON_STATE;
    assert(dispatch(nvn, &cpu, "nvnPolygonStateSetDefaults", regs) == 0);
    regs[1] = NVN_FRONT_FACE_CW;
    assert(dispatch(nvn, &cpu, "nvnPolygonStateSetFrontFace", regs) == 0);
    regs[1] = NVN_FACE_BACK;
    assert(dispatch(nvn, &cpu, "nvnPolygonStateSetCullFace", regs) == 0);
    const uint32_t polygon = state_word(cpu.memory + POLYGON_STATE - GUEST_PAGE);
    assert(polygon == (0x40 | NVN_FRONT_FACE_CW | NVN_FACE_BACK << 8));
    assert(dm_a32_cpu_write(&cpu, COPIED_STATE, &polygon, sizeof polygon) == 0);
    regs[0] = COPIED_STATE; regs[1] = NVN_POLYGON_MODE_LINE;
    assert(dispatch(nvn, &cpu, "nvnPolygonStateSetPolygonMode", regs) == 0);
    assert(state_word(cpu.memory + POLYGON_STATE - GUEST_PAGE) == polygon);
    assert(state_word(cpu.memory + COPIED_STATE - GUEST_PAGE) == (polygon | NVN_POLYGON_MODE_LINE << 16));

    regs[0] = COLOR_STATE;
    assert(dispatch(nvn, &cpu, "nvnColorStateSetDefaults", regs) == 0);
    regs[1] = NVN_ALPHA_FUNC_ALWAYS;
    assert(dispatch(nvn, &cpu, "nvnColorStateSetAlphaTest", regs) == 0);
    regs[1] = 3; regs[2] = 1;
    assert(dispatch(nvn, &cpu, "nvnColorStateSetBlendEnable", regs) == 0);
    assert(state_word(cpu.memory + COLOR_STATE - GUEST_PAGE) == (0x120 | NVN_ALPHA_FUNC_ALWAYS));

    regs[0] = CHANNEL_STATE;
    assert(dispatch(nvn, &cpu, "nvnChannelMaskStateSetDefaults", regs) == 0);
    regs[1] = 3; regs[2] = 0; regs[3] = 1;
    regs[13] = UINT32_MAX - 3;
    assert(dispatch(nvn, &cpu, "nvnChannelMaskStateSetChannelMask", regs) == -1);
    assert(state_word(cpu.memory + CHANNEL_STATE - GUEST_PAGE) == 0x12340000);
    const uint8_t channel_stack[8] = {0, 0, 0, 0, 1, 0, 0, 0};
    assert(dm_a32_cpu_write(&cpu, CROP_STACK, channel_stack, sizeof channel_stack) == 0);
    regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnChannelMaskStateSetChannelMask", regs) == 0);
    assert(state_word(cpu.memory + CHANNEL_STATE - GUEST_PAGE) == 0x1234000a);
    assert(cpu.memory[CHANNEL_STATE - GUEST_PAGE + 4] == 0xaa);

    regs[0] = DEPTH_STENCIL_STATE;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetDefaults", regs) == 0);
    regs[1] = NVN_DEPTH_FUNC_LESS;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetDepthFunc", regs) == 0);
    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetDepthWriteEnable", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetDepthTestEnable", regs) == 0);
    regs[1] = NVN_FACE_BACK; regs[2] = NVN_STENCIL_OP_KEEP; regs[3] = NVN_STENCIL_OP_REPLACE;
    regs[13] = CROP_STACK + 1;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetStencilOp", regs) == -1);
    const uint8_t stencil_stack[4] = {NVN_STENCIL_OP_INVERT, 0, 0, 0};
    assert(dm_a32_cpu_write(&cpu, CROP_STACK, stencil_stack, sizeof stencil_stack) == 0);
    regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetStencilOp", regs) == 0);
    regs[1] = NVN_FACE_FRONT; regs[2] = NVN_STENCIL_FUNC_LEQUAL;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetStencilFunc", regs) == 0);
    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnDepthStencilStateSetStencilTestEnable", regs) == 0);
    assert(state_double_word(cpu.memory + DEPTH_STENCIL_STATE - GUEST_PAGE) == UINT64_C(0x0101010000011102));
    assert(cpu.memory[DEPTH_STENCIL_STATE - GUEST_PAGE + 8] == 0xaa);

    regs[0] = BLEND_STATE;
    assert(dispatch(nvn, &cpu, "nvnBlendStateSetDefaults", regs) == 0);
    regs[1] = 3;
    assert(dispatch(nvn, &cpu, "nvnBlendStateSetBlendTarget", regs) == 0);
    regs[1] = NVN_BLEND_FUNC_ONE; regs[2] = NVN_BLEND_FUNC_ZERO; regs[3] = NVN_BLEND_FUNC_SRC_ALPHA;
    const uint8_t blend_stack[4] = {NVN_BLEND_FUNC_DST_ALPHA, 0, 0, 0};
    assert(dm_a32_cpu_write(&cpu, CROP_STACK, blend_stack, sizeof blend_stack) == 0);
    regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnBlendStateSetBlendFunc", regs) == 0);
    assert(state_double_word(cpu.memory + BLEND_STATE - GUEST_PAGE) == UINT64_C(0xabcd00000003));
    assert(cpu.memory[BLEND_STATE - GUEST_PAGE + 8] == 0xaa);

    regs[0] = SAMPLER_BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetDefaults", regs) == 0);
    regs[1] = NVN_WRAP_MODE_REPEAT; regs[2] = NVN_WRAP_MODE_CLAMP_TO_EDGE; regs[3] = NVN_WRAP_MODE_REPEAT;
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetWrapMode", regs) == 0);
    guest_fp[0] = 0x41000000; // 8.0 in s0, with an unrelated integer value in r1.
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetMaxAnisotropy", regs) == 0);
    guest_fp[0] = 0xbf000000; // -0.5
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetLodBias", regs) == 0);
    guest_fp[0] = 0x40000000; guest_fp[1] = 0x7fc00000; // 2.0, NaN
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetLodClamp", regs) == -1);
    guest_fp[1] = 0x40900000; // 4.5
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetLodClamp", regs) == 0);
    regs[1] = NVN_MIN_FILTER_NEAREST; regs[2] = NVN_MAG_FILTER_LINEAR;
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetMinMagFilter", regs) == 0);
    regs[1] = NVN_COMPARE_MODE_COMPARE_R_TO_TEXTURE; regs[2] = NVN_COMPARE_FUNC_LESS;
    assert(dispatch(nvn, &cpu, "nvnSamplerBuilderSetCompare", regs) == 0);
    regs[0] = SAMPLER; regs[1] = SAMPLER_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnSamplerInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = SAMPLER_POOL; regs[1] = 10; regs[2] = SAMPLER;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolRegisterSampler", regs) == -1);
    regs[1] = 9;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolRegisterSampler", regs) == 0 && sampler_registered == 1);
    regs[0] = SAMPLER;
    assert(dispatch(nvn, &cpu, "nvnSamplerFinalize", regs) == 0 && sampler_finalized == 1);
    regs[0] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolRegisterSampler", regs) == -1);
    regs[0] = SAMPLER; regs[1] = SAMPLER_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnSamplerInitialize", regs) == 0 && sampler_objects == 2);

    regs[0] = VERTEX_STREAM;
    assert(dispatch(nvn, &cpu, "nvnVertexStreamStateSetDefaults", regs) == 0);
    regs[1] = UINT32_MAX - 15;
    assert(dispatch(nvn, &cpu, "nvnVertexStreamStateSetStride", regs) == 0);
    assert(state_double_word(cpu.memory + VERTEX_STREAM - GUEST_PAGE) == UINT64_C(0x11223344ffffffff));
    assert(cpu.memory[VERTEX_STREAM - GUEST_PAGE + 8] == 0xaa);
    regs[0] = VERTEX_ATTRIB;
    assert(dispatch(nvn, &cpu, "nvnVertexAttribStateSetDefaults", regs) == 0);
    regs[1] = NVN_FORMAT_RGBA8; regs[2] = UINT32_MAX - 7;
    assert(dispatch(nvn, &cpu, "nvnVertexAttribStateSetFormat", regs) == 0);
    regs[1] = 7;
    assert(dispatch(nvn, &cpu, "nvnVertexAttribStateSetStreamIndex", regs) == 0);
    assert(state_word(cpu.memory + VERTEX_ATTRIB - GUEST_PAGE) == 0x127);
    assert(cpu.memory[VERTEX_ATTRIB - GUEST_PAGE + 4] == 0xaa);

    regs[0] = POOL_BUILDER; regs[1] = 0x62;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0);
    regs[1] = SHADER_STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = SHADER_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0 && pool_initializes == 4);
    regs[0] = SHADER_POOL; regs[1] = PAGE_SIZE - 0x10; regs[2] = 0x80;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFlushMappedRange", regs) == -1 && !shader_flushes);
    regs[1] = 0x80;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFlushMappedRange", regs) == 0 && shader_flushes == 1);

    memset(dm_a32_cpu_writable_span(&cpu, SHADER_STORAGE + 0x80, 0x80), 0, 0x80);
    memset(dm_a32_cpu_writable_span(&cpu, SHADER_CONTROL, 0x880), 0, 0x880);
    guest_word(&cpu, SHADER_STORAGE + 0x80, 0x12345678);
    guest_word(&cpu, SHADER_CONTROL, 0x98761234);
    guest_word(&cpu, SHADER_CONTROL + 4, 1);
    guest_word(&cpu, SHADER_CONTROL + 0x20, 0x880);
    guest_word(&cpu, SHADER_CONTROL + 0x140, 0xa6);
    guest_word(&cpu, SHADER_CONTROL + 0x704, 0x80);
    guest_word(&cpu, SHADER_STAGES, SHADER_STORAGE + 0x80);
    guest_word(&cpu, SHADER_STAGES + 4, 0);
    guest_word(&cpu, SHADER_STAGES + 8, SHADER_CONTROL);
    guest_word(&cpu, SHADER_STAGES + 12, 0);
    regs[0] = PROGRAM; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnProgramInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = PROGRAM; regs[1] = 1; regs[2] = SHADER_STAGES;
    assert(dispatch(nvn, &cpu, "nvnProgramSetShaders", regs) == 0 && regs[0] == 1 && program_shaders == 1);
    regs[0] = PROGRAM; regs[1] = PROC_NAME;
    assert(dispatch(nvn, &cpu, "nvnProgramSetDebugLabel", regs) == 0 && program_labels == 1);
    guest_word(&cpu, SHADER_CONTROL, 0);
    guest_word(&cpu, SHADER_CONTROL + 0x140, 0);
    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnProgramSetShaders", regs) == -1 && program_shaders == 1);
    assert(program_control[0x140] == 0xa6);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0 && pool_finalizes == 2);
    assert(!(cpu.pinned & 4));
    const void *copied_shader = (const void *)(uintptr_t)((const prog_t *)program)->sd[0].data;
    assert(copied_shader != dm_a32_cpu_writable_span(&cpu, SHADER_STORAGE + 0x80, 0x80));
    assert(state_word(copied_shader) == 0x12345678);
    regs[0] = PROGRAM;
    assert(dispatch(nvn, &cpu, "nvnProgramFinalize", regs) == 0 && programs_finalized == 1);

    regs[0] = POOL_BUILDER; regs[1] = 0x22;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetFlags", regs) == 0);
    regs[1] = SHADER_STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = SHADER_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0);
    regs[0] = POOL_BUILDER; regs[1] = REPLACEMENT_STORAGE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = REPLACEMENT_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0);

    regs[0] = TEXTURE_POOL; regs[1] = NEXT_POOL; regs[2] = 0x40; regs[3] = 126;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == 0);
    regs[0] = TEXTURE_BUILDER; regs[1] = SHADER_POOL; regs[2] = 32;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0);
    regs[0] = REGISTERED_TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0);
    regs[0] = TEXTURE_BUILDER; regs[1] = REPLACEMENT_POOL; regs[2] = 32;
    assert(dispatch(nvn, &cpu, "nvnTextureBuilderSetStorage", regs) == 0);
    regs[0] = REPLACEMENT_TEXTURE; regs[1] = TEXTURE_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnTextureInitialize", regs) == 0);

    regs[0] = TEXTURE_POOL; regs[1] = 126; regs[2] = REGISTERED_TEXTURE; regs[3] = 0;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == -1 && !descriptor_updates);
    regs[1] = 7;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == 0 && descriptor_updates == 1);
    regs[0] = REGISTERED_TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTextureFinalize", regs) == 0 && registered_texture_finalizes == 1);
    regs[0] = TEXTURE_POOL; regs[2] = REPLACEMENT_TEXTURE; regs[3] = TEXTURE_VIEW + 1;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == -1 && descriptor_updates == 1);
    regs[3] = TEXTURE_VIEW;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == 0 && descriptor_updates == 2);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0 && pool_finalizes == 3);

    regs[0] = TEXTURE_POOL; regs[2] = 0; regs[3] = 0;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == 0 && descriptor_clears == 1);
    regs[1] = 5; regs[2] = REPLACEMENT_TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolRegisterTexture", regs) == 0 && descriptor_updates == 3);
    regs[0] = REPLACEMENT_TEXTURE;
    assert(dispatch(nvn, &cpu, "nvnTextureFinalize", regs) == 0 && registered_texture_finalizes == 2);
    // The slot that still names the finalized texture goes with its memory.
    regs[0] = REPLACEMENT_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0 && pool_finalizes == 4 && descriptor_clears == 2);
    regs[0] = TEXTURE_POOL;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolFinalize", regs) == 0 && descriptor_clears == 2);

    regs[0] = POOL_BUILDER; regs[1] = SHADER_STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = SHADER_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0);
    regs[0] = BUFFER_BUILDER; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetDevice", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetDefaults", regs) == 0);
    regs[1] = SHADER_POOL; regs[2] = UINT32_MAX; regs[3] = 64;
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetStorage", regs) == -1);
    regs[2] = PAGE_SIZE - 32;
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetStorage", regs) == -1);
    regs[2] = 0x180;
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetStorage", regs) == 0 && !buffer_storage);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0 && pool_finalizes == 5);
    regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0);
    regs[0] = BUFFER; regs[1] = BUFFER_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnBufferInitialize", regs) == -1 && buffer_objects == 0);
    regs[0] = BUFFER_BUILDER; regs[1] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnBufferBuilderSetStorage", regs) == 0 && !buffer_storage);
    regs[0] = BUFFER; regs[1] = BUFFER_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnBufferInitialize", regs) == 0 && regs[0] == 1 && !buffer_storage);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 5);
    regs[0] = BUFFER;
    assert(dispatch(nvn, &cpu, "nvnBufferFinalize", regs) == 0 && buffer_finalizes == 1);
    assert(dispatch(nvn, &cpu, "nvnBufferInitialize", regs) == 0 && buffer_objects == 2);

    regs[0] = POOL_BUILDER; regs[1] = REPLACEMENT_STORAGE; regs[2] = PAGE_SIZE;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolBuilderSetStorage", regs) == 0);
    regs[0] = REPLACEMENT_POOL; regs[1] = POOL_BUILDER;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolInitialize", regs) == 0);
    regs[0] = TEXTURE_POOL; regs[1] = REPLACEMENT_POOL; regs[2] = 0x40; regs[3] = 126;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolInitialize", regs) == 0 && texture_inits == 3);
    regs[0] = PROGRAM; regs[1] = DEVICE;
    assert(dispatch(nvn, &cpu, "nvnProgramInitialize", regs) == 0 && regs[0] == 1);
    regs[0] = COMMAND_BUFFER;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBeginRecording", regs) == -1);
    regs[1] = REPLACEMENT_POOL; regs[2] = PAGE_SIZE - 32; regs[3] = 128;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferAddCommandMemory", regs) == -1 && !granted);
    regs[2] = 0;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferAddCommandMemory", regs) == 0 && granted == 1);
    regs[1] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetSamplerPool", regs) == -1 && !bound_sampler_pools);
    regs[1] = CROP_STACK; regs[2] = 16;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferAddControlMemory", regs) == 0 && control_grants == 1);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    regs[1] = UINT32_MAX;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferWaitSync", regs) == -1);
    regs[1] = SYNC;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferWaitSync", regs) == 0);
    regs[1] = TEXTURE_POOL;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetTexturePool", regs) == 0 && bound_texture_pools == 1);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetTexturePool", regs) == 0 && bound_texture_pools == 2);
    regs[1] = 0x72;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBarrier", regs) == 0 && barriers == 1);
    const char debug_label[] = "upload";
    assert(dm_a32_cpu_write(&cpu, PROC_NAME, debug_label, sizeof debug_label) == 0);
    regs[2] = UINT32_MAX;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferPushDebugGroupDynamic", regs) == -1);
    regs[2] = PROC_NAME;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferPushDebugGroupDynamic", regs) == 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferPopDebugGroup", regs) == 0);
    guest_word(&cpu, CROP_STACK, 1080);
    regs[1] = UINT32_MAX - 4; regs[2] = UINT32_MAX - 6; regs[3] = 1920;
    regs[13] = CROP_STACK + 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetViewport", regs) == -1 && !command_viewports);
    regs[13] = CROP_STACK;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetViewport", regs) == 0 && command_viewports == 1);
    regs[3] = UINT32_MAX;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetScissor", regs) == -1 && !command_scissors);
    regs[3] = 0;
    guest_word(&cpu, CROP_STACK, 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetScissor", regs) == 0 && command_scissors == 1);

    regs[1] = 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetCopyRowStride", regs) == -1 && !copy_rows);
    regs[1] = 0;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetCopyRowStride", regs) == 0 && copy_rows == 1);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetCopyImageStride", regs) == 0 && copy_images == 1);

    regs[1] = PROGRAM; regs[2] = 0x80;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindProgram", regs) == -1 && !program_binds);
    regs[2] = 7;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindProgram", regs) == 0 && program_binds == 1);
    regs[0] = PROGRAM; regs[1] = 0; regs[2] = 0;
    assert(dispatch(nvn, &cpu, "nvnProgramSetShaders", regs) == -1);
    assert(dispatch(nvn, &cpu, "nvnProgramFinalize", regs) == -1 && programs_finalized == 1);

    regs[0] = COMMAND_BUFFER; regs[1] = COPIED_STATE + 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindPolygonState", regs) == -1 && !state_binds);
    regs[1] = COPIED_STATE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindPolygonState", regs) == 0 && state_binds == 1);
    regs[1] = COLOR_STATE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindColorState", regs) == 0 && state_binds == 2);
    regs[1] = CHANNEL_STATE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindChannelMaskState", regs) == 0 && state_binds == 3);
    regs[1] = DEPTH_STENCIL_STATE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindDepthStencilState", regs) == 0 && state_binds == 4);
    regs[1] = BLEND_STATE;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindBlendState", regs) == 0 && state_binds == 5);
    guest_fp[0] = 0x7fc00000;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetAlphaRef", regs) == -1 && !alpha_refs);
    guest_fp[0] = 0x3f400000;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetAlphaRef", regs) == 0 && alpha_refs == 1);
    regs[1] = NVN_FACE_FRONT; regs[2] = 0x100;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetStencilMask", regs) == -1 && !stencil_values);
    regs[2] = 0xff;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetStencilMask", regs) == 0 && stencil_values == 1);
    regs[1] = NVN_FACE_FRONT_AND_BACK; regs[2] = 42;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetStencilRef", regs) == 0 && stencil_values == 2);
    regs[1] = NVN_FACE_BACK; regs[2] = 192;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetStencilValueMask", regs) == 0 && stencil_values == 3);

    const tex_t copy_target = {
        .d = {.target = NVN_TEXTURE_TARGET_2D, .format = NVN_FORMAT_RGBA_DXT5,
              .width = 14, .height = 10, .depth = 1, .levels = 2},
        .L = {.layers = 1},
    };
    memcpy(texture, &copy_target, sizeof copy_target);
    enum { COPY_ARGS = CROP_STACK + 0x40, COPY_REGION = CROP_STACK + 0x70, COPY_VIEW = CROP_STACK + 0x90 };
    const view_t copy_view = {.set_levels = 1, .base_level = 1, .nlevels = 1};
    assert(dm_a32_cpu_write(&cpu, COPY_VIEW, &copy_view, sizeof copy_view) == 0);
    guest_word(&cpu, COPY_ARGS, TEXTURE);
    guest_word(&cpu, COPY_ARGS + 4, COPY_VIEW);
    guest_word(&cpu, COPY_ARGS + 8, COPY_REGION);
    guest_word(&cpu, COPY_ARGS + 12, 0);
    guest_word(&cpu, COPY_REGION, 0);
    guest_word(&cpu, COPY_REGION + 4, 0);
    guest_word(&cpu, COPY_REGION + 8, 0);
    guest_word(&cpu, COPY_REGION + 12, 7);
    guest_word(&cpu, COPY_REGION + 16, 5);
    guest_word(&cpu, COPY_REGION + 20, 1);
    regs[13] = COPY_ARGS;
    regs[2] = SHADER_STORAGE + PAGE_SIZE - 64; regs[3] = 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferCopyBufferToTexture", regs) == -1 && !texture_copies);
    regs[2]++; regs[3] = 0;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferCopyBufferToTexture", regs) == -1 && !texture_copies);
    regs[2]--;
    guest_word(&cpu, COPY_REGION + 12, 8);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferCopyBufferToTexture", regs) == -1 && !texture_copies);
    guest_word(&cpu, COPY_REGION + 12, 7);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferCopyBufferToTexture", regs) == 0 && texture_copies == 1);
    enum { TARGET_ARGS = CROP_STACK + 0xa0, COLOR_TARGETS = CROP_STACK + 0xb0, COLOR_VIEWS = CROP_STACK + 0xc0 };
    guest_word(&cpu, TARGET_ARGS, NEXT_TEXTURE);
    guest_word(&cpu, TARGET_ARGS + 4, 0);
    guest_word(&cpu, COLOR_TARGETS, TEXTURE);
    guest_word(&cpu, COLOR_TARGETS + 4, 0);
    guest_word(&cpu, COLOR_VIEWS, COPY_VIEW);
    guest_word(&cpu, COLOR_VIEWS + 4, 0);
    regs[13] = TARGET_ARGS;
    regs[1] = 9; regs[2] = COLOR_TARGETS; regs[3] = COLOR_VIEWS;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetRenderTargets", regs) == -1 && !command_targets);
    regs[1] = 2;
    guest_word(&cpu, COLOR_VIEWS + 4, COPY_VIEW);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetRenderTargets", regs) == -1 && !command_targets);
    guest_word(&cpu, COLOR_VIEWS + 4, 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetRenderTargets", regs) == 0 && command_targets == 1);

    enum { CLEAR_COLOR_DATA = CROP_STACK + 0xd0 };
    guest_word(&cpu, CLEAR_COLOR_DATA, 0x3e800000);
    guest_word(&cpu, CLEAR_COLOR_DATA + 4, 0xbf000000);
    guest_word(&cpu, CLEAR_COLOR_DATA + 8, 0x3f800000);
    guest_word(&cpu, CLEAR_COLOR_DATA + 12, 0x40000000);
    regs[1] = 0; regs[2] = CLEAR_COLOR_DATA; regs[3] = 0x10;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferClearColor", regs) == -1 && !color_clears);
    regs[3] = 0xf;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferClearColor", regs) == 0 && color_clears == 1);
    regs[1] = 0xffff0001; regs[2] = 42; regs[3] = 0xff;
    guest_fp[0] = 0x40000000;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferClearDepthStencil", regs) == -1 && !depth_clears);
    guest_fp[0] = 0x3f000000;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferClearDepthStencil", regs) == 0 && depth_clears == 1);

    enum { DRAW_ARGS = CROP_STACK + 0xf0 };
    regs[0] = DEVICE; regs[1] = 7; regs[2] = 0x1009;
    assert(dispatch(nvn, &cpu, "nvnDeviceGetTextureHandle", regs) == 0 && texture_handles == 1 && regs[1] == 1);
    guest_word(&cpu, DRAW_ARGS, regs[0]);
    guest_word(&cpu, DRAW_ARGS + 4, regs[1]);
    regs[0] = COMMAND_BUFFER; regs[1] = NVN_SHADER_STAGE_FRAGMENT; regs[2] = 3;
    regs[13] = DRAW_ARGS + 4;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindTexture", regs) == -1 && !texture_binds);
    regs[13] = DRAW_ARGS;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindTexture", regs) == 0 && texture_binds == 1);
    regs[1] = NVN_DRAW_PRIMITIVE_TRIANGLES; regs[2] = 3; regs[3] = 6;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferDrawArrays", regs) == 0 && array_draws == 1);
    regs[2] = NVN_INDEX_TYPE_UNSIGNED_SHORT; regs[3] = 3;
    guest_word(&cpu, DRAW_ARGS, SHADER_STORAGE + PAGE_SIZE - 4);
    guest_word(&cpu, DRAW_ARGS + 4, 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferDrawElements", regs) == -1 && !indexed_draws);
    guest_word(&cpu, DRAW_ARGS, SHADER_STORAGE + 0x100);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferDrawElements", regs) == 0 && indexed_draws == 1);
    regs[1] = NVN_SHADER_STAGE_VERTEX; regs[2] = 4;
    guest_word(&cpu, DRAW_ARGS, SHADER_STORAGE + 0x200);
    guest_word(&cpu, DRAW_ARGS + 4, 1);
    guest_word(&cpu, DRAW_ARGS + 8, 32);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindUniformBuffer", regs) == -1 && !uniform_binds);
    guest_word(&cpu, DRAW_ARGS + 4, 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindUniformBuffer", regs) == 0 && uniform_binds == 1);
    guest_word(&cpu, DRAW_ARGS + 8, 0);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindUniformBuffer", regs) == 0 && uniform_binds == 2);
    enum { STREAM_ARRAY = CROP_STACK + 0x44, ATTRIB_ARRAY = CROP_STACK + 0x54 };
    guest_word(&cpu, STREAM_ARRAY, 32);
    guest_word(&cpu, STREAM_ARRAY + 4, 0);
    guest_word(&cpu, STREAM_ARRAY + 8, 64);
    guest_word(&cpu, STREAM_ARRAY + 12, 1);
    guest_word(&cpu, ATTRIB_ARRAY, 0x127);
    guest_word(&cpu, ATTRIB_ARRAY + 4, 0x427);
    regs[1] = 17; regs[2] = STREAM_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexStreamState", regs) == -1 && !stream_binds);
    regs[1] = 2;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexStreamState", regs) == 0 && stream_binds == 1);
    regs[2] = ATTRIB_ARRAY + 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexAttribState", regs) == -1 && !attribute_binds);
    regs[2] = ATTRIB_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexAttribState", regs) == 0 && attribute_binds == 1);
    regs[13] = DRAW_ARGS;
    guest_word(&cpu, DRAW_ARGS, 32);
    regs[2] = SHADER_STORAGE + 0x280; regs[3] = 1;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexBuffer", regs) == -1 && !vertex_binds);
    regs[3] = 0;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBindVertexBuffer", regs) == 0 && vertex_binds == 1);

    regs[0] = BUFFER;
    assert(dispatch(nvn, &cpu, "nvnBufferFinalize", regs) == 0 && buffer_finalizes == 2);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 5);

    regs[0] = COMMAND_BUFFER;
    regs[1] = REPLACEMENT_POOL; regs[2] = 128;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferAddCommandMemory", regs) == -1 && granted == 1);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferEndRecording", regs) == 0 && recorded == 1);
    const uint32_t first_low = regs[0], first_high = regs[1];
    assert((first_low | (uint64_t)first_high << 32) != native_records[0]);
    guest_word(&cpu, COMMAND_ARRAY, first_low);
    guest_word(&cpu, COMMAND_ARRAY + 4, first_high);
    regs[0] = TEXTURE_POOL;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolFinalize", regs) == -1 && texture_finalizes == 2);
    regs[0] = COMMAND_BUFFER; regs[1] = REPLACEMENT_POOL; regs[2] = 128; regs[3] = 128;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferAddCommandMemory", regs) == 0 && granted == 2);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferBeginRecording", regs) == 0);
    regs[1] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferSetSamplerPool", regs) == 0 && bound_sampler_pools == 1);
    assert(dispatch(nvn, &cpu, "nvnCommandBufferEndRecording", regs) == 0 && recorded == 2);
    guest_word(&cpu, COMMAND_ARRAY + 8, regs[0]);
    guest_word(&cpu, COMMAND_ARRAY + 12, regs[1]);
    regs[0] = SAMPLER_POOL;
    assert(dispatch(nvn, &cpu, "nvnSamplerPoolFinalize", regs) == -1 && sampler_finalizes == 1);
    regs[0] = QUEUE; regs[1] = SYNC;
    assert(dispatch(nvn, &cpu, "nvnQueueWaitSync", regs) == 0 && regs[0] == 1 && queue_waits == 1);
    regs[0] = QUEUE; regs[1] = 2; regs[2] = COMMAND_ARRAY + 4;
    assert(dispatch(nvn, &cpu, "nvnQueueSubmitCommands", regs) == -1 && !submitted);
    regs[2] = COMMAND_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnQueueSubmitCommands", regs) == 0 && submitted == 1);
    regs[0] = DEVICE; regs[2] = first_low; regs[3] = first_high;
    assert(dispatch(nvn, &cpu, "nvnDeviceFinalizeCommandHandle", regs) == 0 && command_handles_finalized == 1);
    regs[0] = PROGRAM;
    assert(dispatch(nvn, &cpu, "nvnProgramFinalize", regs) == 0 && programs_finalized == 2);
    regs[0] = TEXTURE_POOL;
    assert(dispatch(nvn, &cpu, "nvnTexturePoolFinalize", regs) == 0 && texture_finalizes == 3);
    regs[0] = SHADER_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == 0 && pool_finalizes == 6);
    regs[0] = COMMAND_BUFFER;
    assert(dispatch(nvn, &cpu, "nvnCommandBufferFinalize", regs) == 0);
    regs[0] = REPLACEMENT_POOL;
    assert(dispatch(nvn, &cpu, "nvnMemoryPoolFinalize", regs) == -1 && pool_finalizes == 6);
    regs[0] = QUEUE; regs[1] = 2; regs[2] = COMMAND_ARRAY;
    assert(dispatch(nvn, &cpu, "nvnQueueSubmitCommands", regs) == -1 && submitted == 1);
    regs[1] = 1; regs[2] = COMMAND_ARRAY + 8;
    assert(dispatch(nvn, &cpu, "nvnQueueSubmitCommands", regs) == 0 && submitted == 2);
    assert(dispatch(nvn, &cpu, "nvnQueueFinish", regs) == 0 && finished == 1);
    assert(dispatch(nvn, &cpu, "nvnQueueSubmitCommands", regs) == -1 && submitted == 2);
    assert(cpu.memory[REPLACEMENT_STORAGE - GUEST_PAGE] == 0xaa);

    // Both builders reused one guest stack slot. Only the integer query wrote guest bytes.
    for (unsigned i = BUILDER - GUEST_PAGE; i < OUTPUT - GUEST_PAGE; ++i)
        assert(cpu.memory[i] == 0xaa);
    dm_a32_nvn_destroy(nvn);
    assert(finalized == 4 && pool_finalizes == 9 && pin_calls == 9 && unpin_calls == 9 && !cpu.pinned);
    assert(texture_finalizes == 3 && sampler_finalizes == 2 && texture_finalized == 4);
    assert(window_finalized == 2);
    assert(sampler_finalized == 2);
    assert(buffer_finalizes == 2);
    assert(finished == 1);
    assert(retired_grants == 2);
    test_command_ring();
    return 0;
}
