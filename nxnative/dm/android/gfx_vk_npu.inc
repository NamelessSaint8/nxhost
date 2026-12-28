// Optional RGB9E5 -> QuickSRNetSmall 2x -> linear R11G11B10 reconstruction.
// The dispatch selector validates the images and shader ABI before entering here.
#include <dirent.h>
#include <limits.h>
#include <sys/select.h>
#include "gfx_vk_npu_spv.inc"
#include "npu/npu_infer.h"

enum { NPU_INPUT_PIXELS = 854 * 480, NPU_MODEL_PIXELS = 1708 * 960, NPU_OUTPUT_PIXELS = 1920 * 1080 };

typedef struct {
    NpuInfer *(*init)(const char *, const char *, const char *, int, char *, size_t);
    void *(*input_data)(NpuInfer *), *(*output_data)(NpuInfer *);
    size_t (*input_size)(NpuInfer *), (*output_size)(NpuInfer *);
    int (*input_width)(NpuInfer *), (*input_height)(NpuInfer *);
    int (*output_width)(NpuInfer *), (*output_height)(NpuInfer *);
    int (*input_type)(NpuInfer *), (*output_type)(NpuInfer *);
    int (*input_layout)(NpuInfer *), (*output_layout)(NpuInfer *);
    int (*input_fd)(NpuInfer *), (*output_fd)(NpuInfer *);
    int (*run)(NpuInfer *, char *, size_t);
    void (*destroy)(NpuInfer *);
} vk_npu_api;

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *map;
    VkDeviceSize bytes;
} vk_npu_buffer;

typedef struct {
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline;
    VkDescriptorSet set;
} vk_npu_compute;

static struct {
    int state, direct;
    void *plugin;
    vk_npu_api api;
    NpuInfer *session;
    VkSampler sampler;
    VkDescriptorPool pool;
    vk_npu_compute unpack, pack;
    vk_npu_buffer input, output;
    uint64_t runs;
} g_npu;
static int g_npu_early_init;

static void npu_drop_buffer(vk_npu_buffer *b) {
    if (b->map) vkUnmapMemory(V.dev, b->memory);
    if (b->buffer) vkDestroyBuffer(V.dev, b->buffer, NULL);
    if (b->memory) vkFreeMemory(V.dev, b->memory, NULL);
    memset(b, 0, sizeof *b);
}

static void npu_drop_compute(vk_npu_compute *c) {
    if (c->pipeline) vkDestroyPipeline(V.dev, c->pipeline, NULL);
    if (c->pipeline_layout) {
        PFN_vkDestroyPipelineLayout destroy = (PFN_vkDestroyPipelineLayout)vkGetDeviceProcAddr(V.dev, "vkDestroyPipelineLayout");
        destroy(V.dev, c->pipeline_layout, NULL);
    }
    if (c->set_layout) {
        PFN_vkDestroyDescriptorSetLayout destroy = (PFN_vkDestroyDescriptorSetLayout)vkGetDeviceProcAddr(V.dev, "vkDestroyDescriptorSetLayout");
        destroy(V.dev, c->set_layout, NULL);
    }
    memset(c, 0, sizeof *c);
}

// Called only before dispatch or after vk_cmd_sync_host completed all recorded
// accesses. The normal host retains the initialized resources for its lifetime.
static void npu_disable(void) {
    if (g_npu.pool) {
        PFN_vkDestroyDescriptorPool destroy = (PFN_vkDestroyDescriptorPool)vkGetDeviceProcAddr(V.dev, "vkDestroyDescriptorPool");
        destroy(V.dev, g_npu.pool, NULL);
        g_npu.pool = VK_NULL_HANDLE;
    }
    npu_drop_compute(&g_npu.unpack);
    npu_drop_compute(&g_npu.pack);
    if (g_npu.sampler) {
        PFN_vkDestroySampler destroy = (PFN_vkDestroySampler)vkGetDeviceProcAddr(V.dev, "vkDestroySampler");
        destroy(V.dev, g_npu.sampler, NULL);
        g_npu.sampler = VK_NULL_HANDLE;
    }
    npu_drop_buffer(&g_npu.input);
    npu_drop_buffer(&g_npu.output);
    if (g_npu.session) g_npu.api.destroy(g_npu.session);
    if (g_npu.plugin) dlclose(g_npu.plugin);
    memset(&g_npu, 0, sizeof g_npu);
    g_npu.state = -1;
}

static int npu_make_compute(vk_npu_compute *c, VkDescriptorType first, VkDescriptorType second,
                            const uint32_t *code, size_t bytes) {
    VkDescriptorSetLayoutBinding bindings[] = {
        {.binding = 0, .descriptorType = first, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = second, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
    };
    VkDescriptorSetLayoutCreateInfo layout = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = bindings
    };
    VkResult r;
    if ((r = vkCreateDescriptorSetLayout(V.dev, &layout, NULL, &c->set_layout)) != VK_SUCCESS) goto fail;
    VkPipelineLayoutCreateInfo pipeline_layout = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &c->set_layout
    };
    if ((r = vkCreatePipelineLayout(V.dev, &pipeline_layout, NULL, &c->pipeline_layout)) != VK_SUCCESS) goto fail;
    VkDescriptorSetAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = g_npu.pool, .descriptorSetCount = 1, .pSetLayouts = &c->set_layout
    };
    if ((r = vkAllocateDescriptorSets(V.dev, &allocate, &c->set)) != VK_SUCCESS) goto fail;
    VkShaderModuleCreateInfo shader = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code
    };
    VkShaderModule module;
    if ((r = vkCreateShaderModule(V.dev, &shader, NULL, &module)) != VK_SUCCESS) goto fail;
    VkComputePipelineCreateInfo pipeline = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
        .layout = c->pipeline_layout
    };
    r = vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &pipeline, NULL, &c->pipeline);
    vkDestroyShaderModule(V.dev, module, NULL);
    if (r == VK_SUCCESS) return 1;
fail:
    VKLOG("NPU conversion pipeline initialization failed: %d", r);
    return 0;
}

static int npu_staging_buffer(vk_npu_buffer *b, VkDeviceSize bytes) {
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = bytes, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
    };
    VkResult r;
    if ((r = vkCreateBuffer(V.dev, &ci, NULL, &b->buffer)) != VK_SUCCESS) goto fail;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(V.dev, b->buffer, &req);
    VkMemoryPropertyFlags required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = vk_mem_type(req.memoryTypeBits, required | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0);
    if (type == UINT32_MAX) type = vk_mem_type(req.memoryTypeBits, required, 0);
    if (type == UINT32_MAX) { r = VK_ERROR_FEATURE_NOT_PRESENT; goto fail; }
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = type
    };
    if ((r = vkAllocateMemory(V.dev, &ai, NULL, &b->memory)) != VK_SUCCESS ||
        (r = vkBindBufferMemory(V.dev, b->buffer, b->memory, 0)) != VK_SUCCESS ||
        (r = vkMapMemory(V.dev, b->memory, 0, VK_WHOLE_SIZE, 0, &b->map)) != VK_SUCCESS) goto fail;
    b->bytes = bytes;
    return 1;
fail:
    VKLOG("NPU staging buffer allocation failed: %d", r);
    npu_drop_buffer(b);
    return 0;
}

static int npu_external_buffers(int *dedicated) {
    if (!V.has_npu_dma || !vkGetPhysicalDeviceExternalBufferProperties || !vkGetBufferMemoryRequirements2) {
        VKLOG("NPU direct DMA-BUF unavailable: extensions=%d external_properties=%d memory_requirements2=%d",
              !!V.has_npu_dma, !!vkGetPhysicalDeviceExternalBufferProperties, !!vkGetBufferMemoryRequirements2);
        return 0;
    }
    VkPhysicalDeviceExternalBufferInfo info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT
    };
    VkExternalBufferProperties props = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    vkGetPhysicalDeviceExternalBufferProperties(V.pd, &info, &props);
    VkExternalMemoryProperties p = props.externalMemoryProperties;
    *dedicated = !!(p.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT);
    int supported = (p.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) &&
                    (p.compatibleHandleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);
    if (!supported) VKLOG("NPU direct DMA-BUF unavailable: storage-buffer features=%#x compatible_handles=%#x",
                          p.externalMemoryFeatures, p.compatibleHandleTypes);
    return supported;
}

// RPCMEM normally maps the DMA-BUF at byte zero. Reject a suballocation;
// the tensor offset and fd allocation size must agree with the Vulkan import.
static int npu_allocation(const char *tensor, void *pointer, size_t bytes, int fd, VkDeviceSize *allocation) {
    struct stat status;
    if (!pointer || fd < 0) {
        VKLOG("NPU direct DMA-BUF %s rejected: missing tensor %s", tensor, !pointer ? "mapping" : "fd");
        return 0;
    }
    if (fstat(fd, &status)) {
        VKLOG("NPU direct DMA-BUF %s rejected: fstat errno=%d", tensor, errno);
        return 0;
    }
    if (status.st_size <= 0 || (uint64_t)status.st_size < bytes) {
        VKLOG("NPU direct DMA-BUF %s rejected: fd size=%lld tensor size=%zu", tensor, (long long)status.st_size, bytes);
        return 0;
    }
    *allocation = (VkDeviceSize)status.st_size;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps) {
        VKLOG("NPU direct DMA-BUF %s rejected: maps unavailable errno=%d", tensor, errno);
        return 0;
    }
    unsigned long long start, end, offset;
    char line[1024];
    int found = 0, verified = 0;
    uintptr_t address = (uintptr_t)pointer;
    while (fgets(line, sizeof line, maps)) {
        if (sscanf(line, "%llx-%llx %*4s %llx", &start, &end, &offset) == 3 &&
            address >= start && address < end) {
            found = 1;
            verified = !offset && address == start && end - address >= bytes;
            if (!verified) VKLOG("NPU direct DMA-BUF %s rejected: map offset_zero=%d tensor_at_base=%d span_sufficient=%d",
                                 tensor, !offset, address == start, end - address >= bytes);
            break;
        }
    }
    fclose(maps);
    if (!found) VKLOG("NPU direct DMA-BUF %s rejected: tensor mapping not found", tensor);
    return verified;
}

static int npu_import_buffer(const char *tensor, vk_npu_buffer *b, void *pointer, size_t bytes, int fd, int dedicated) {
    VkDeviceSize allocation;
    if (!npu_allocation(tensor, pointer, bytes, fd, &allocation)) return 0;
    PFN_vkGetMemoryFdPropertiesKHR get_fd_properties =
        (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(V.dev, "vkGetMemoryFdPropertiesKHR");
    if (!get_fd_properties) {
        VKLOG("NPU direct DMA-BUF %s rejected: vkGetMemoryFdPropertiesKHR unavailable", tensor);
        return 0;
    }
    VkMemoryFdPropertiesKHR fd_props = {.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
    VkResult r = get_fd_properties(V.dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &fd_props);
    if (r != VK_SUCCESS) {
        VKLOG("NPU direct DMA-BUF %s rejected: vkGetMemoryFdPropertiesKHR result=%d", tensor, r);
        return 0;
    }
    VkExternalMemoryBufferCreateInfo external = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT
    };
    VkBufferCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &external,
        .size = bytes, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
    };
    r = vkCreateBuffer(V.dev, &ci, NULL, &b->buffer);
    if (r != VK_SUCCESS) {
        VKLOG("NPU direct DMA-BUF %s rejected: vkCreateBuffer result=%d", tensor, r);
        return 0;
    }
    VkMemoryDedicatedRequirements dedicated_req = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 requirements = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicated_req};
    VkBufferMemoryRequirementsInfo2 memory_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = b->buffer};
    vkGetBufferMemoryRequirements2(V.dev, &memory_info, &requirements);
    VkMemoryRequirements req = requirements.memoryRequirements;
    uint32_t bits = req.memoryTypeBits & fd_props.memoryTypeBits;
    dedicated = dedicated || dedicated_req.requiresDedicatedAllocation;
    if (!bits) {
        VKLOG("NPU direct DMA-BUF %s rejected: memory type masks fd=%#x buffer=%#x", tensor, fd_props.memoryTypeBits, req.memoryTypeBits);
        goto fail;
    }
    if (allocation < req.size || (dedicated && allocation != req.size)) {
        VKLOG("NPU direct DMA-BUF %s rejected: allocation=%llu required=%llu dedicated=%d",
              tensor, (unsigned long long)allocation, (unsigned long long)req.size, dedicated);
        goto fail;
    }
    uint32_t type = vk_mem_type(bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (type == UINT32_MAX) type = vk_mem_type(bits, 0, 0);
    if (type == UINT32_MAX) {
        VKLOG("NPU direct DMA-BUF %s rejected: no compatible memory type for mask=%#x", tensor, bits);
        goto fail;
    }
    int owned_fd = dup(fd);
    if (owned_fd < 0) {
        VKLOG("NPU direct DMA-BUF %s rejected: dup errno=%d", tensor, errno);
        goto fail;
    }
    VkMemoryDedicatedAllocateInfo dedicated_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = b->buffer
    };
    VkImportMemoryFdInfoKHR import = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .pNext = dedicated ? &dedicated_info : NULL,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, .fd = owned_fd
    };
    VkMemoryAllocateInfo ai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &import,
        .allocationSize = allocation, .memoryTypeIndex = type
    };
    r = vkAllocateMemory(V.dev, &ai, NULL, &b->memory);
    if (r != VK_SUCCESS) {
        VKLOG("NPU direct DMA-BUF %s rejected: vkAllocateMemory result=%d", tensor, r);
        close(owned_fd);
        goto fail;
    }
    // Successful import transfers ownership of the duplicate, not the QNN fd.
    r = vkBindBufferMemory(V.dev, b->buffer, b->memory, 0);
    if (r != VK_SUCCESS) {
        VKLOG("NPU direct DMA-BUF %s rejected: vkBindBufferMemory result=%d", tensor, r);
        goto fail;
    }
    b->bytes = bytes;
    return 1;
fail:
    npu_drop_buffer(b);
    return 0;
}

static const char *npu_env(const char *name, const char *alias) {
    const char *value = getenv(name);
    if (!value || !*value) value = getenv(alias);
    return value && *value ? value : NULL;
}

static int npu_init_bridge(void) {
    if (g_npu.state) return g_npu.state > 0;
    g_npu.state = -1;
    const char *model = npu_env("DM_VK_NPU_MODEL", "DM_NPU_MODEL");
    const char *directory = npu_env("DM_VK_NPU_LIBDIR", "DM_NPU_LIBRARY_DIR");
    const char *plugin = getenv("DM_VK_NPU_LIB");
    if (!model || !*model) return 0;
    if (!g_npu_early_init) {
        VKLOG("NPU reconstruction unavailable: early FastRPC prewarm did not run");
        return 0;
    }
    if (!directory) {
        VKLOG("NPU reconstruction unavailable: no runtime library directory");
        return 0;
    }
    VkFormatProperties format;
    vkGetPhysicalDeviceFormatProperties(V.pd, VK_FORMAT_B10G11R11_UFLOAT_PACK32, &format);
    if (!V.has_npu_storage || !(format.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
        VKLOG("NPU reconstruction unavailable: packed float storage images unsupported");
        return 0;
    }
    g_npu.plugin = dlopen(plugin && *plugin ? plugin : "libdmnpu.so", RTLD_NOW | RTLD_LOCAL);
    if (!g_npu.plugin) {
        VKLOG("NPU reconstruction unavailable: %s", dlerror());
        return 0;
    }
#define NPU_LOAD(field) do { \
        *(void **)(&g_npu.api.field) = dlsym(g_npu.plugin, "npu_" #field); \
        if (!g_npu.api.field) { VKLOG("NPU plugin missing npu_%s", #field); goto fail; } \
    } while (0)
    NPU_LOAD(init); NPU_LOAD(input_data); NPU_LOAD(output_data); NPU_LOAD(input_size); NPU_LOAD(output_size);
    NPU_LOAD(input_width); NPU_LOAD(input_height); NPU_LOAD(output_width); NPU_LOAD(output_height);
    NPU_LOAD(input_type); NPU_LOAD(output_type); NPU_LOAD(input_layout); NPU_LOAD(output_layout);
    NPU_LOAD(input_fd); NPU_LOAD(output_fd); NPU_LOAD(run); NPU_LOAD(destroy);
#undef NPU_LOAD

    // The Vulkan buffer requirements can exceed the exact tensor size. QNN
    // still receives the logical model size with this larger backing.
    setenv("NPU_SHARED_PAD_BYTES", "65536", 0);
    char error[1024] = {0};
    const char *performance = getenv("DM_VK_NPU_PERFORMANCE");
    g_npu.session = g_npu.api.init(model, directory, performance && *performance ? performance : "burst", 1, error, sizeof error);
    if (!g_npu.session) {
        VKLOG("NPU reconstruction unavailable: %s", error);
        goto fail;
    }
    NpuInfer *npu = g_npu.session;
    int type = g_npu.api.input_type(npu);
    size_t channels = type == NPU_TYPE_UINT8 ? 1 : 4;
    size_t input_bytes = NPU_INPUT_PIXELS * 3u * channels;
    size_t output_bytes = NPU_MODEL_PIXELS * 3u * channels;
    if ((type != NPU_TYPE_UINT8 && type != NPU_TYPE_FLOAT32) ||
        type != g_npu.api.output_type(npu) ||
        g_npu.api.input_layout(npu) != NPU_LAYOUT_NHWC || g_npu.api.output_layout(npu) != NPU_LAYOUT_NHWC ||
        g_npu.api.input_width(npu) != 854 || g_npu.api.input_height(npu) != 480 ||
        g_npu.api.output_width(npu) != 1708 || g_npu.api.output_height(npu) != 960 ||
        g_npu.api.input_size(npu) != input_bytes || g_npu.api.output_size(npu) != output_bytes ||
        !g_npu.api.input_data(npu) || !g_npu.api.output_data(npu)) {
        VKLOG("NPU reconstruction unavailable: model tensor layout or dimensions do not match");
        goto fail;
    }
    int dedicated = 0;
    const char *copy = getenv("DM_VK_NPU_COPY");
    if (copy && atoi(copy)) VKLOG("NPU direct DMA-BUF bypassed: staged transfers requested");
    if (!(copy && atoi(copy)) && npu_external_buffers(&dedicated) &&
        npu_import_buffer("input", &g_npu.input, g_npu.api.input_data(npu), input_bytes, g_npu.api.input_fd(npu), dedicated) &&
        npu_import_buffer("output", &g_npu.output, g_npu.api.output_data(npu), output_bytes, g_npu.api.output_fd(npu), dedicated)) {
        g_npu.direct = 1;
    } else {
        npu_drop_buffer(&g_npu.input);
        npu_drop_buffer(&g_npu.output);
        if (!npu_staging_buffer(&g_npu.input, input_bytes) || !npu_staging_buffer(&g_npu.output, output_bytes)) goto fail;
    }
    VkSamplerCreateInfo sampler = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
    };
    if (vkCreateSampler(V.dev, &sampler, NULL, &g_npu.sampler) != VK_SUCCESS) goto fail;
    VkDescriptorPoolSize pool_sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}
    };
    VkDescriptorPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 2, .poolSizeCount = 3, .pPoolSizes = pool_sizes
    };
    if (vkCreateDescriptorPool(V.dev, &pool, NULL, &g_npu.pool) != VK_SUCCESS) goto fail;
    if (!npu_make_compute(&g_npu.unpack, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            type == NPU_TYPE_UINT8 ? vk_npu_u8_input_spv : vk_npu_f32_input_spv,
            type == NPU_TYPE_UINT8 ? sizeof vk_npu_u8_input_spv : sizeof vk_npu_f32_input_spv) ||
        !npu_make_compute(&g_npu.pack, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            type == NPU_TYPE_UINT8 ? vk_npu_u8_output_spv : vk_npu_f32_output_spv,
            type == NPU_TYPE_UINT8 ? sizeof vk_npu_u8_output_spv : sizeof vk_npu_f32_output_spv)) goto fail;
    g_npu.state = 1;
    VKLOG("NPU reconstruction ready: %s NHWC, %s, model %s", type == NPU_TYPE_UINT8 ? "uint8" : "float32",
          g_npu.direct ? "direct DMA-BUF" : "staged tensor transfers", model);
    return 1;
fail:
    npu_disable();
    VKLOG("NPU reconstruction disabled; retaining original dispatch");
    return 0;
}

static int npu_fd_summary(const char *phase) {
    DIR *dir = opendir("/proc/self/fd");
    if (!dir) return -1;
    int count = 0, highest = -1;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        char *end;
        long fd = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end || fd < 0 || fd > INT_MAX) continue;
        count++;
        if (fd > highest) highest = (int)fd;
    }
    closedir(dir);
    VKLOG("NPU %s: open fd count=%d, highest fd=%d", phase, count, highest);
    return highest;
}

int vk_npu_mode_requested(void) {
    const char *mode = getenv("DM_OOT_UPSCALE");
    return mode && (!strcmp(mode, "npu") || !strcmp(mode, "cycle") || !strcmp(mode, "auto"));
}

// Initialize FastRPC before the guest's texture and memory allocations fill the
// descriptor table. Some vendor FastRPC paths use a select() fd_set and cannot
// represent descriptors at or above FD_SETSIZE. Executing once here also forces
// the lazy HTP graph preparation and shared-memory registration onto low fds.
void vk_npu_prewarm(void) {
    if (!vk_npu_mode_requested() ||
        !npu_env("DM_VK_NPU_MODEL", "DM_NPU_MODEL") || g_npu.state) return;
    int highest = npu_fd_summary("prewarm begin");
    if (highest < 0 || highest >= FD_SETSIZE - 2) {
        VKLOG("NPU prewarm refused: unable to establish low FastRPC descriptor range (FD_SETSIZE=%d)", FD_SETSIZE);
        g_npu.state = -1;
        return;
    }
    g_npu_early_init = 1;
    int ready = npu_init_bridge();
    g_npu_early_init = 0;
    if (!ready) return;
    NpuInfer *npu = g_npu.session;
    memset(g_npu.api.input_data(npu), 0, g_npu.api.input_size(npu));
    char error[1024] = {0};
    if (g_npu.api.run(npu, error, sizeof error)) {
        VKLOG("NPU prewarm failed; restoring original dispatch: %s", error);
        npu_disable();
        return;
    }
    int input_fd = g_npu.api.input_fd(npu), output_fd = g_npu.api.output_fd(npu);
    highest = npu_fd_summary("prewarm end");
    if (highest < 0 || highest >= FD_SETSIZE || input_fd >= FD_SETSIZE || output_fd >= FD_SETSIZE) {
        VKLOG("NPU prewarm refused: FastRPC descriptors outside select range, restoring original dispatch");
        npu_disable();
        return;
    }
    VKLOG("NPU prewarm complete: RPC tensor fds input=%d output=%d", input_fd, output_fd);
}

static void npu_external_ownership(VkCommandBuffer cb, const vk_npu_buffer *b, int acquire, VkAccessFlags access) {
    VkBufferMemoryBarrier barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = acquire ? 0 : access, .dstAccessMask = acquire ? access : 0,
        .srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_EXTERNAL : V.qf,
        .dstQueueFamilyIndex = acquire ? V.qf : VK_QUEUE_FAMILY_EXTERNAL,
        .buffer = b->buffer, .size = VK_WHOLE_SIZE
    };
    vkCmdPipelineBarrier(cb, acquire ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         acquire ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 1, &barrier, 0, NULL);
}

static void npu_record_compute(VkCommandBuffer cb, const vk_npu_compute *c, uint32_t pixels) {
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, c->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, c->pipeline_layout, 0, 1, &c->set, 0, NULL);
    vkCmdDispatch(cb, (pixels / 4 + 127) / 128, 1, 1);
}

// The input wait retains guest queue order without publishing the NVN fence.
// A failed inference leaves the destination untouched and the caller can still
// record the original dispatch into the resumed command buffer.
static int vk_npu_dispatch(VkImageView input, VkImageView output) {
    if (!input || !output || !npu_init_bridge()) return 0;
    static int async_pack = -1;
    if (async_pack < 0) {
        const char *mode = getenv("DM_VK_NPU_ASYNC_PACK");
        async_pack = mode && atoi(mode);
        VKLOG("NPU output submission: %s", async_pack ? "ordered with guest work" : "synchronous");
    }
    VkDescriptorImageInfo source = {g_npu.sampler, input, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo destination = {VK_NULL_HANDLE, output, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo input_info = {g_npu.input.buffer, 0, g_npu.input.bytes};
    VkDescriptorBufferInfo output_info = {g_npu.output.buffer, 0, g_npu.output.bytes};
    VkWriteDescriptorSet descriptors[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_npu.unpack.set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &source},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_npu.unpack.set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &input_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_npu.pack.set, .dstBinding = 0,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &output_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_npu.pack.set, .dstBinding = 1,
         .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &destination}
    };
    // The preceding input always completed before the preceding inference.
    // Its descriptor set is safe to update even if the preceding output pack
    // is still recorded or executing in another submission slot.
    vkUpdateDescriptorSets(V.dev, 2, descriptors, 0, NULL);
    uint64_t begin = tnow();
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    if (g_npu.direct) npu_external_ownership(cb, &g_npu.input, 1, VK_ACCESS_SHADER_WRITE_BIT);
    npu_record_compute(cb, &g_npu.unpack, NPU_INPUT_PIXELS);
    if (g_npu.direct) npu_external_ownership(cb, &g_npu.input, 0, VK_ACCESS_SHADER_WRITE_BIT);
    vk_cmd_sync_host();
    uint64_t input_done = tnow();

    // This fence covers all earlier work on the same Vulkan queue, including
    // any asynchronous output pack from a previous inference. Both the old
    // output descriptor set and the shared tensor are now safe to reuse. The
    // failure path can also free them now, without invalidating queued work.
    vkUpdateDescriptorSets(V.dev, 2, descriptors + 2, 0, NULL);
    NpuInfer *npu = g_npu.session;
    if (!g_npu.direct) memcpy(g_npu.api.input_data(npu), g_npu.input.map, g_npu.input.bytes);
    uint64_t inference_begin = tnow();
    char error[1024] = {0};
    if (g_npu.api.run(npu, error, sizeof error)) {
        VKLOG("NPU inference failed; trying reconstruction fallback: %s", error);
        npu_disable();
        return 0;
    }
    uint64_t inference_done = tnow();
    if (!g_npu.direct) memcpy(g_npu.output.map, g_npu.api.output_data(npu), g_npu.output.bytes);
    uint64_t output_begin = tnow();

    cb = vk_cmd();
    if (g_npu.direct) npu_external_ownership(cb, &g_npu.output, 1, VK_ACCESS_SHADER_READ_BIT);
    else {
        VkMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT
        };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &barrier, 0, NULL, 0, NULL);
    }
    vk_img_barrier_all(cb);
    npu_record_compute(cb, &g_npu.pack, NPU_OUTPUT_PIXELS);
    if (g_npu.direct) npu_external_ownership(cb, &g_npu.output, 0, VK_ACCESS_SHADER_READ_BIT);
    vk_img_barrier_all(cb);
    // In ordered mode, the normal guest submission owns this recorded output
    // and its external-memory release; the next input wait completes them
    // before QNN can overwrite the tensor. Synchronous mode supplies a
    // controlled comparison with the standalone reconstruction benchmark.
    if (!async_pack) vk_cmd_sync_host();
    uint64_t end = tnow();
    g_npu.runs++;
    const char *timing = getenv("DM_VK_NPU_TIMING");
    if ((timing && atoi(timing)) || g_npu.runs <= 3 || g_npu.runs % 120 == 0)
        VKLOG("NPU present=%llu runs=%llu direct=%d async_pack=%d input_wait_ms=%.3f copy_in_ms=%.3f inference_ms=%.3f copy_out_ms=%.3f output_wait_ms=%.3f total_ms=%.3f",
            (unsigned long long)g_tex_frame, (unsigned long long)g_npu.runs, g_npu.direct, async_pack,
            (input_done - begin) / 1e6, (inference_begin - input_done) / 1e6, (inference_done - inference_begin) / 1e6,
            (output_begin - inference_done) / 1e6, (end - output_begin) / 1e6, (end - begin) / 1e6);
    return 1;
}
