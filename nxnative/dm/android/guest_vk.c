// Direct guest Vulkan on Android. Both sides use AAPCS64 and the Khronos LP64
// structures. Android's Vulkan loader owns the handles and dispatches by their
// first argument. The Switch VI surface is the one platform-specific handle.
#define VK_NO_PROTOTYPES
#include <android/native_window.h>
#include <CommonCrypto/CommonDigest.h>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_android.h>
#include <vulkan/vulkan_vi.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include "hle.h"

ANativeWindow *dm_front_acquire_window(void);
void dm_fps_lock_tick(void);
extern _Atomic uint64_t dm_present_ns;
void dm_guest_overlay_presented(void) __attribute__((weak));
void dm_guest_overlay_buffer_extent(uint32_t width, uint32_t height) __attribute__((weak));
typedef struct dm_vk_image_source dm_vk_image_source;
dm_vk_image_source *dm_guest_vk_source_create(int width, int height, ANativeWindow **window) __attribute__((weak));
void dm_guest_vk_source_destroy(dm_vk_image_source *source) __attribute__((weak));
void dm_guest_vk_source_present(dm_vk_image_source *source) __attribute__((weak));

// Switch driver calls (particularly pipeline compilation) to a full host stack.
// dm_bigstack_enter preserves the argument registers. vkCmdPipelineBarrier is
// the one entry with stack arguments and packages them before the stack switch.
#define THUNK(entry, load_target) \
    __asm__(".text\n.p2align 2\n.hidden " #entry "\n.type " #entry ", %function\n" \
            #entry ":\n" load_target "\nb dm_bigstack_enter\n.size " #entry ", .-" #entry "\n");
#define LOCAL_THUNK(name) THUNK(guest_vk_entry_##name, "adrp x16, bridge_" #name "\nadd x16, x16, :lo12:bridge_" #name)
#define STORAGE(name, host) \
    static PFN_##host host_##name __attribute__((used)); \
    extern __typeof__(*(PFN_##name)0) guest_vk_entry_##name;
#define DIRECT(name) STORAGE(name, name) \
    THUNK(guest_vk_entry_##name, "adrp x16, host_" #name "\nldr x16, [x16, :lo12:host_" #name "]")
#define CUSTOM(name, host) STORAGE(name, host) \
    static __typeof__(*(PFN_##name)0) bridge_##name __attribute__((used)); LOCAL_THUNK(name)
#define STACK_ARGS(name) STORAGE(name, name)
#define CREATE(name, owner_type, info_type, handle_type) CUSTOM(name, name) \
    static VkResult bridge_##name(owner_type owner, const info_type *info, \
                                  const VkAllocationCallbacks *allocator, handle_type *out) { \
        if (allocator) return unsupported_allocator(); \
        return host_##name(owner, info, NULL, out); \
    }
#define DESTROY(name, owner_type, handle_type) CUSTOM(name, name) \
    static void bridge_##name(owner_type owner, handle_type object, const VkAllocationCallbacks *allocator) { \
        if (allocator) unsupported_allocator(); \
        host_##name(owner, object, NULL); \
    }

// The GPU driver can call a host allocator on its own worker threads, where
// guest TLS is unavailable. Only objects using the host allocator are accepted.
static VkResult unsupported_allocator(void) {
    LOG("[RED] guest Vulkan allocation callbacks require guest thread context");
    return VK_ERROR_INITIALIZATION_FAILED;
}

#include "guest_vk_commands.inc"
#undef CREATE
#undef DESTROY
#undef DIRECT
#undef CUSTOM
#undef STACK_ARGS

typedef struct {
    hle_ent entry;
    const char *host_name;
    void *slot;
    int available;
} vk_command;

#define CUSTOM(name, host) {{#name, (void *)guest_vk_entry_##name}, #host, &host_##name, 0},
#define DIRECT(name) CUSTOM(name, name)
#define STACK_ARGS(name) DIRECT(name)
#define CREATE(name, owner_type, info_type, handle_type) DIRECT(name)
#define DESTROY(name, owner_type, handle_type) DIRECT(name)
static vk_command commands[] = {
#include "guest_vk_commands.inc"
};
#undef CREATE
#undef DESTROY
#undef DIRECT
#undef CUSTOM
#undef STACK_ARGS

#include "guest_vk_maintenance.inc"
static void guest_layout_forget_swap_image(VkImage image);
#include "guest_vk_wsi.inc"

static void guest_layout_forget_device(VkDevice device);

static pthread_once_t loader_once = PTHREAD_ONCE_INIT;
static void load_commands(void) {
    // Another backend uses vk* names for its own dispatch slots. Always bind
    // through the loader's library handle, and only names in the table above.
    void *lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) die("guest Vulkan loader: %s", dlerror());
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        vk_command *c = &commands[i];
        void *fn = dlsym(lib, c->host_name);
        memcpy(c->slot, &fn, sizeof(fn));
        c->available = fn != NULL;
        if (!fn) LOG("[RED] Android Vulkan loader has no %s", c->host_name);
    }
}

static const vk_command *command(const char *name) {
    if (!name) return NULL;
    pthread_once(&loader_once, load_commands);
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
        if (commands[i].available && !strcmp(name, commands[i].entry.name)) return &commands[i];
    return NULL;
}

const hle_ent *dm_guest_vk_find(const char *name) {
    const vk_command *c = command(name);
    return c ? &c->entry : NULL;
}

static PFN_vkVoidFunction bridge_vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    const vk_command *c = command(name);
    return c && host_vkGetInstanceProcAddr(instance, c->host_name) ? (PFN_vkVoidFunction)c->entry.fn : NULL;
}

static PFN_vkVoidFunction bridge_vkGetDeviceProcAddr(VkDevice device, const char *name) {
    const vk_command *c = command(name);
    return c && host_vkGetDeviceProcAddr(device, c->host_name) ? (PFN_vkVoidFunction)c->entry.fn : NULL;
}

// Only advertise extensions with corresponding commands in the guest table.
// Enumerate the real driver's list on both passes so absence, truncation and
// device-specific support remain visible to the guest.
static VkResult extensions(VkPhysicalDevice device, uint32_t *count, VkExtensionProperties *out) {
    const uint32_t capacity = out ? *count : 0;
    VkResult result;
    uint32_t available, written = 0;
    VkExtensionProperties *list;
    do {
        available = 0;
        result = device ? host_vkEnumerateDeviceExtensionProperties(device, NULL, &available, NULL)
                        : host_vkEnumerateInstanceExtensionProperties(NULL, &available, NULL);
        if (result != VK_SUCCESS) return result;
        if (!available) { *count = 0; return VK_SUCCESS; }
        list = calloc(available, sizeof(*list));
        if (!list) return VK_ERROR_OUT_OF_HOST_MEMORY;
        result = device ? host_vkEnumerateDeviceExtensionProperties(device, NULL, &available, list)
                        : host_vkEnumerateInstanceExtensionProperties(NULL, &available, list);
        if (result != VK_SUCCESS) free(list);
    } while (result == VK_INCOMPLETE);
    if (result != VK_SUCCESS) return result;
    for (uint32_t i = 0; i < available; i++) {
        VkExtensionProperties *ext = &list[i];
        if (!device && !strcmp(ext->extensionName, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
            strcpy(ext->extensionName, VK_NN_VI_SURFACE_EXTENSION_NAME);
            ext->specVersion = VK_NN_VI_SURFACE_SPEC_VERSION;
        } else if (strcmp(ext->extensionName, device ? VK_KHR_SWAPCHAIN_EXTENSION_NAME : VK_KHR_SURFACE_EXTENSION_NAME)) {
            continue;
        }
        if (out && written == capacity) { result = VK_INCOMPLETE; break; }
        if (out) out[written] = *ext;
        written++;
    }
    free(list);
    *count = written;
    return result;
}

static VkResult bridge_vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count, VkExtensionProperties *out) {
    return layer ? VK_ERROR_LAYER_NOT_PRESENT : extensions(VK_NULL_HANDLE, count, out);
}

static VkResult bridge_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice physical, const char *layer,
                                                            uint32_t *count, VkExtensionProperties *out) {
    return layer ? VK_ERROR_LAYER_NOT_PRESENT : extensions(physical, count, out);
}

static VkResult bridge_vkCreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator, VkInstance *out) {
    if (allocator) return unsupported_allocator();
    if (info->enabledLayerCount) return VK_ERROR_LAYER_NOT_PRESENT;
    if (info->pNext || (info->pApplicationInfo && info->pApplicationInfo->pNext)) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const char *extensions[2];
    if (info->enabledExtensionCount > 2) return VK_ERROR_EXTENSION_NOT_PRESENT;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++) {
        const char *name = info->ppEnabledExtensionNames[i];
        if (!strcmp(name, VK_NN_VI_SURFACE_EXTENSION_NAME)) extensions[i] = VK_KHR_ANDROID_SURFACE_EXTENSION_NAME;
        else if (!strcmp(name, VK_KHR_SURFACE_EXTENSION_NAME)) extensions[i] = name;
        else return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    VkInstanceCreateInfo host = *info;
    host.ppEnabledExtensionNames = extensions;
#ifndef DM_RELEASE
    const char *validate = getenv("DM_VK_VALIDATE");
    const char *validation_layer = "VK_LAYER_KHRONOS_validation";
    if (validate && atoi(validate)) {
        host.enabledLayerCount = 1;
        host.ppEnabledLayerNames = &validation_layer;
    }
#endif
    VkResult result = guest_wsi_create_instance(&host, out);
    LOG("[guest-vk] create instance: %d", result);
    return result;
}

static VkResult bridge_vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                                      const VkAllocationCallbacks *allocator, VkDevice *out) {
    if (allocator) return unsupported_allocator();
    if (info->enabledLayerCount) return VK_ERROR_LAYER_NOT_PRESENT;
    if (info->pNext) return VK_ERROR_EXTENSION_NOT_PRESENT;
    for (uint32_t i = 0; i < info->enabledExtensionCount; i++)
        if (strcmp(info->ppEnabledExtensionNames[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME)) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkResult result = guest_wsi_create_device(physical, info, out);
    LOG("[guest-vk] create device: %d (present fences %s)", result,
        result == VK_SUCCESS && guest_wsi_has_present_fences(*out) ? "on" : "off");
    return result;
}

static VkResult bridge_vkEnumeratePhysicalDevices(VkInstance instance, uint32_t *count, VkPhysicalDevice *out) {
    return guest_wsi_enumerate_physical(instance, count, out);
}

static void bridge_vkDestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    if (!device) return;
    if (!guest_wsi_forget_device(device)) return;
    guest_layout_forget_device(device);
    guest_wsi_forget_maintenance_device(device);
    host_vkDestroyDevice(device, NULL);
}

static void bridge_vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    guest_wsi_forget_instance(instance);
    host_vkDestroyInstance(instance, NULL);
}

static VkResult bridge_vkCreateViSurfaceNN(VkInstance instance, const VkViSurfaceCreateInfoNN *info,
                                           const VkAllocationCallbacks *allocator, VkSurfaceKHR *out) {
    if (allocator) return unsupported_allocator();
    if (!info || info->sType != VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN || !info->window || info->flags || info->pNext)
        return VK_ERROR_INITIALIZATION_FAILED;
    ANativeWindow *window = dm_front_acquire_window();
    if (!window) return VK_ERROR_SURFACE_LOST_KHR;
    ANativeWindow *producer = NULL;
    dm_vk_image_source *source = dm_guest_vk_source_create ?
        dm_guest_vk_source_create(ANativeWindow_getWidth(window), ANativeWindow_getHeight(window), &producer) : NULL;
    VkAndroidSurfaceCreateInfoKHR host = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, .window = source ? producer : window};
    VkResult result = host_vkCreateViSurfaceNN(instance, &host, NULL, out);
    if (source) {
        if (result == VK_SUCCESS && !wsi_add_surface(*out, source)) {
            host_vkDestroySurfaceKHR(instance, *out, NULL);
            *out = VK_NULL_HANDLE;
            result = VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        if (result != VK_SUCCESS) {
            dm_guest_vk_source_destroy(source);
            LOG("[RED] guest Vulkan: persistent surface creation returned %d; using Activity window", result);
            source = NULL;
            host.window = window;
            result = host_vkCreateViSurfaceNN(instance, &host, NULL, out);
        }
    }
    // A successful vkCreateAndroidSurfaceKHR takes its own window reference.
    ANativeWindow_release(window);
    LOG("[guest-vk] create VI surface on %s: %d", source ? "persistent buffer queue" : "Activity window", result);
    return result;
}

static void bridge_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    host_vkDestroySurfaceKHR(instance, surface, NULL);
    dm_vk_image_source *source = wsi_remove_surface(surface);
    if (source) dm_guest_vk_source_destroy(source);
}

static VkResult bridge_vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                 const VkGraphicsPipelineCreateInfo *infos,
                                                 const VkAllocationCallbacks *allocator, VkPipeline *pipelines) {
    if (allocator) return unsupported_allocator();
    dm_host_work++;
    VkResult result = host_vkCreateGraphicsPipelines(device, cache, count, infos, NULL, pipelines);
    dm_host_work--;
    if (result != VK_SUCCESS) {
        LOG("[RED] guest Vulkan: vkCreateGraphicsPipelines returned %d (%u pipelines)", result, count);
        for (uint32_t i = 0; i < count; i++) {
            if (pipelines[i]) continue;
            for (uint32_t j = 0; j < infos[i].stageCount; j++) {
                const VkPipelineShaderStageCreateInfo *stage = &infos[i].pStages[j];
                LOG("[guest-vk] pipeline %u stage %#x module %p entry %s", i, stage->stage, (void *)stage->module, stage->pName);
            }
        }
    }
    return result;
}

static VkResult bridge_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *info,
                                           const VkAllocationCallbacks *allocator, VkShaderModule *out) {
    if (allocator) return unsupported_allocator();
    VkShaderModuleCreateInfo replacement = *info;
    uint32_t *words = NULL;
#ifndef DM_RELEASE
    const char *overrides = getenv("DM_GUEST_VK_SPV_DIR");
    if (overrides && *overrides && info->codeSize <= UINT32_MAX) {
        unsigned char digest[CC_SHA256_DIGEST_LENGTH];
        char hex[2 * CC_SHA256_DIGEST_LENGTH + 1], path[1024];
        CC_SHA256(info->pCode, (CC_LONG)info->codeSize, digest);
        for (size_t i = 0; i < sizeof digest; i++)
            snprintf(hex + 2 * i, 3, "%02x", digest[i]);
        int len = snprintf(path, sizeof path, "%s/%s.spv", overrides, hex);
        FILE *file = len > 0 && (size_t)len < sizeof path ? fopen(path, "rb") : NULL;
        if (file) {
            long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
            if (size >= 20 && size <= 16 * 1024 * 1024 && !(size % 4) && !fseek(file, 0, SEEK_SET))
                words = malloc((size_t)size);
            if (words && fread(words, 1, (size_t)size, file) == (size_t)size && words[0] == 0x07230203) {
                replacement.codeSize = (size_t)size;
                replacement.pCode = words;
                LOG("[guest-vk] using shader override for %s", hex);
            } else LOG("[RED] guest Vulkan: invalid shader override %s", path);
            fclose(file);
        }
    }
#endif
    VkResult result = host_vkCreateShaderModule(device, &replacement, NULL, out);
    free(words);
    if (result != VK_SUCCESS) {
        LOG("[RED] guest Vulkan: vkCreateShaderModule returned %d (%zu bytes)", result, info->codeSize);
        return result;
    }
#ifndef DM_RELEASE
    const char *dir = getenv("DM_GUEST_VK_CAPTURE");
    if (dir && *dir) {
        char path[1024];
        int len = snprintf(path, sizeof path, "%s/shader-%p.spv", dir, (void *)*out);
        if (len > 0 && (size_t)len < sizeof path) {
            FILE *file = fopen(path, "wb");
            if (file) {
                size_t written = fwrite(info->pCode, 1, info->codeSize, file);
                if (fclose(file) || written != info->codeSize) LOG("[RED] guest Vulkan: incomplete shader capture %s", path);
            }
        }
    }
#endif
    return result;
}

static VkResult bridge_vkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo *submits, VkFence fence) {
    dm_gfx_enter();
    VkResult result = wsi_submit(queue, count, submits, fence);
    dm_gfx_leave();
    return result;
}

static VkResult bridge_vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *info) {
    static _Atomic int first_present;
    dm_gfx_enter();
    VkResult result = wsi_present(queue, info);
    dm_gfx_leave();
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
        atomic_store(&dm_present_ns, now_ns());
        dm_fps_lock_tick();
        dm_guest_frame_tick();
        if (dm_guest_overlay_presented) dm_guest_overlay_presented();
        if (!atomic_exchange(&first_present, 1)) LOG("[guest-vk] first successful Android swapchain present");
    }
    return result;
}

typedef struct {
    VkCommandBuffer cmd;
    VkPipelineStageFlags src, dst;
    VkDependencyFlags flags;
    uint32_t memory_count, buffer_count, image_count;
    const VkMemoryBarrier *memory;
    const VkBufferMemoryBarrier *buffers;
    const VkImageMemoryBarrier *images;
} pipeline_barriers;

#include "guest_vk_layout.inc"
extern void emit_barriers_on_host(const pipeline_barriers *);
THUNK(emit_barriers_on_host, "adrp x16, emit_barriers\nadd x16, x16, :lo12:emit_barriers")

void guest_vk_entry_vkCmdPipelineBarrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                         VkDependencyFlags flags, uint32_t memory_count, const VkMemoryBarrier *memory,
                                         uint32_t buffer_count, const VkBufferMemoryBarrier *buffers,
                                         uint32_t image_count, const VkImageMemoryBarrier *images) {
    pipeline_barriers args = {cmd, src, dst, flags, memory_count, buffer_count, image_count, memory, buffers, images};
    emit_barriers_on_host(&args);
}
