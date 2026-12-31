// Android port, Vulkan backend: device, memory pools, submissions, completion (see gfx_vk.h).
//   Memory pools: NVN gives the GPU the game's own memory (GPU address = CPU address). Each pool's pages are replaced by an AHardwareBuffer mapped at the same
//   address (its dma-buf mmapped MAP_FIXED, contents copied over), and the same AHardwareBuffer is imported as a VkBuffer: the game's pointer is GPU memory,
//   CPU-cached and coherent on Adreno (measured: probes/vkzc.c). A pool the allocator refuses keeps its anonymous pages and gets a GPU copy refreshed before
//   every submission (vk_pools_sync), correct but slow, reported once.
//   Submissions: a ring of slots, each with a command pool (upload + main command buffers), descriptor pools, scratch memory and objects freed once the GPU has
//   passed it. A submission signals a timeline semaphore with its fence; a completion thread waits for it and then applies what the CPU may see of its work
//   (event writes, counter reports), as nvn_mtl.m does in its completion handler.
#define _GNU_SOURCE
#include "gfx_vk.h"
#include "nvn_hmap.h"
#include "nvn_dirty.h"
#include "nvn_timestamp.h"
#include "dmsh_abi.h"
#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define VK_DEF(f) PFN_##f f;
VK_FNS(VK_DEF) VK_DEV_FNS(VK_DEF)
static PFN_vkGetInstanceProcAddr p_vkGetInstanceProcAddr;
vkdev_t V;
static uint64_t g_cache_revision, g_cache_saved_revision, g_cache_hits;
static size_t g_cache_last_size;
#include "gfx_vk_memreport.inc"
static memreport_t g_mr = {.mu = PTHREAD_MUTEX_INITIALIZER, .ids = {.klen = sizeof(uint64_t)}};
static VKAPI_ATTR void VKAPI_CALL memreport_cb(const VkDeviceMemoryReportCallbackDataEXT *d, void *user) {
    (void)user; char line[640];
    if (d->size >= MR_BIG || d->type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATION_FAILED_EXT)
        VKLOG("%sdriver memory event %d: %llu MB, %s %#llx, heap %u", d->type == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATION_FAILED_EXT ? "[RED] " : "", (int)d->type,
              (unsigned long long)(d->size >> 20), MR_NAMES[mr_index(d->objectType)], (unsigned long long)d->objectHandle, d->heapIndex);
    if (memreport_event(&g_mr, d->type, d->memoryObjectId, d->size, d->objectType) && memreport_line(&g_mr, line, sizeof line) > 0) VKLOG("%s", line);
}
static int g_cache_save_trace, g_pace_skip_compile, g_pace_track_compile;
static uint64_t g_submit_hitch_ns;
pthread_mutex_t g_vk_queue_mu = PTHREAD_MUTEX_INITIALIZER;   // VkQueue access is externally synchronized: submissions and presents
// vkQueuePresentKHR's queue: a second queue of V.q's family when it has one, so the present thread calls it without g_vk_queue_mu; V.q otherwise, or with
// DM_VK_PRESENT_QUEUE=0 (start-up, A/B). Android's queueBuffer waits there for the fence of the buffer queued before ("Throttling EGL Production", which a
// Vulkan swapchain gets too), and the replay's vkQueueSubmit waited behind it on the lock. Stellar Blade's first fight on the Adreno 840 (atrace, 6 s): the
// game presents twice a scene, the second queueBuffer sleeps up to 24 ms (p95 20.6) for the first one's blit, and the RHI thread sleeps 17% of the time
// until the present thread wakes it ([submit hitch] queue_lock_ms 8.8 ms a scene, the driver's own vkQueueSubmit 0.06 ms). On its own queue the lock
// wait is 0.00 ms and the same 30 s of that fight draw 27.6 and 27.9 scenes a second against 24.7 and 26.3 on one queue (two runs each, same picture)
VkQueue g_vk_present_q;

static uint64_t vk_monotonic_ns(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
}

uint32_t vk_mem_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) {
    for (uint32_t i = 0; i < V.mem.memoryTypeCount; i++)
        if ((bits >> i & 1) && (V.mem.memoryTypes[i].propertyFlags & want) == want && !(V.mem.memoryTypes[i].propertyFlags & avoid)) return i;
    for (uint32_t i = 0; i < V.mem.memoryTypeCount; i++) if ((bits >> i & 1) && (V.mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static int has_ext(const VkExtensionProperties *e, uint32_t n, const char *name) { for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, name)) return 1; return 0; }
static int is_on(const char *const *on, uint32_t n, const char *name) { for (uint32_t i = 0; i < n; i++) if (!strcmp(on[i], name)) return 1; return 0; }
// a feature struct as vk_init queries it (sType, pNext, then VkBool32s; the largest, descriptor indexing, has 20); featx: its VkBool32s, all off if it is not chained
typedef struct { VkBaseOutStructure h; VkBool32 b[24]; } featx_t;
static VkBool32 *featx(featx_t *x, uint32_t n, VkStructureType s) { static VkBool32 off[24]; for (uint32_t i = 0; i < n; i++) if (x[i].h.sType == s) return x[i].b; return off; }   // (off: only 0 is written to it)

static void completion_start(void);
static void slots_init(void);
static PFN_vkGetDeviceFaultInfoEXT g_device_fault_info;
_Thread_local uint64_t g_vk_validation_shader;
static void vk_report_failed_submit(VkResult result) {
    if (result == VK_ERROR_DEVICE_LOST && g_device_fault_info) {
        VkDeviceFaultCountsEXT count = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        VkResult status = g_device_fault_info(V.dev, &count, NULL);
        if (status == VK_SUCCESS) {
            VkDeviceFaultAddressInfoEXT address[32];
            if (count.addressInfoCount > 32) count.addressInfoCount = 32;
            VkDeviceFaultInfoEXT info = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT, .pAddressInfos = address};
            status = g_device_fault_info(V.dev, &count, &info);
            if (status == VK_SUCCESS || status == VK_INCOMPLETE) {
                VKLOG("device fault: %s", info.description);
                for (uint32_t i = 0; i < count.addressInfoCount && i < 32; i++)
                    VKLOG("device fault address: type %d, %#llx, precision %llu", address[i].addressType,
                        (unsigned long long)address[i].reportedAddress, (unsigned long long)address[i].addressPrecision);
            }
        }
        if (status < 0) VKLOG("device fault details unavailable (%d)", status);
    }
    void vk_crumbs_report(void);
    vk_crumbs_report();
}
static VKAPI_ATTR VkBool32 VKAPI_CALL vk_validation_msg(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *d, void *u) {
    (void)type; (void)u;   // each distinct message ID logged its first 3 times
    enum { NID = 512 }; static int32_t ids[NID]; static uint8_t cnt[NID]; static int nid; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mu); int k = 0; for (; k < nid; k++) if (ids[k] == d->messageIdNumber) break;
    if (k == nid && nid < NID) ids[nid++] = d->messageIdNumber;
    int show = k < NID && cnt[k] < 3; if (k < NID && cnt[k] < 255) cnt[k]++; pthread_mutex_unlock(&mu);
    if (show) {
        if (g_vk_validation_shader) VKLOG("validation shader %016llx", (unsigned long long)g_vk_validation_shader);
        VKLOG("[RED] validation %s: %s", sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error" : "warning", d->pMessage);
    }
    return VK_FALSE;
}

void vk_init(void) {
    static int done; if (done) return; done = 1;
    const char *cache_trace = getenv("DM_VK_PCACHE_SAVE_TRACE");
    const char *skip_compile = getenv("DM_VK_PACE_SKIP_COMPILE");
    const char *pace_trace = getenv("DM_VK_PACE_TRACE");
    g_cache_save_trace = cache_trace && atoi(cache_trace);
    g_pace_skip_compile = skip_compile && atoi(skip_compile);
    g_pace_track_compile = g_pace_skip_compile || (pace_trace && *pace_trace);
    const char *submit_hitch = getenv("DM_VK_SUBMIT_HITCH_MS");
    int hitch_ms = submit_hitch ? atoi(submit_hitch) : 0;
    g_submit_hitch_ns = hitch_ms > 0 ? (uint64_t)hitch_ms * 1000000 : 0;
    void *lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) die("[vk] libvulkan.so: %s", dlerror());
    p_vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    vkCreateInstance = (PFN_vkCreateInstance)p_vkGetInstanceProcAddr(NULL, "vkCreateInstance");
    const char *iext[] = {"VK_KHR_surface", "VK_KHR_android_surface", "VK_EXT_debug_utils", VK_EXT_LAYER_SETTINGS_EXTENSION_NAME};
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "dmhost", 1, "nxnative", 1, VK_API_VERSION_1_3};
    // DM_VK_VALIDATE=1: Khronos's validation layer, which the APK carries only when built with it (mkapk.py --extra-so); its messages go to the log
    int validate = getenv("DM_VK_VALIDATE") && atoi(getenv("DM_VK_VALIDATE"));
    const char *debug_driver_opt = getenv("DM_VK_DEBUG_DRIVER");
    int debug_driver = debug_driver_opt && atoi(debug_driver_opt);
    const char *gpuav_opt = getenv("DM_VK_VALIDATE_GPU");
    int gpuav = validate && gpuav_opt ? atoi(gpuav_opt) : 0;
    const char *layers[] = {"VK_LAYER_KHRONOS_validation"};
    const VkBool32 enabled = VK_TRUE;
    VkLayerSettingEXT setting[] = {
        {layers[0], "gpuav_enable", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &enabled},
        {layers[0], "gpuav_safe_mode", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &enabled},
    };
    VkLayerSettingsCreateInfoEXT settings = {VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT, NULL, gpuav > 1 ? 2u : 1u, setting};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, gpuav ? &settings : NULL, 0, &app,
        validate ? 1u : 0u, layers, gpuav ? 4u : (validate || debug_driver) ? 3u : 2u, iext};
    VkResult ir = vkCreateInstance(&ici, NULL, &V.inst);
    if (ir && gpuav) {
        VKLOG("[RED] GPU-assisted validation unavailable (%d): retrying with core validation", ir);
        gpuav = 0; ici.pNext = NULL; ici.enabledExtensionCount = 3;
        ir = vkCreateInstance(&ici, NULL, &V.inst);
    }
    if (ir && validate) { VKLOG("[RED] validation layer not available (%d): running without it", ir); validate = 0; ici.enabledLayerCount = 0; ici.enabledExtensionCount = debug_driver ? 3u : 2u; ir = vkCreateInstance(&ici, NULL, &V.inst); }
    if (ir && debug_driver) { debug_driver = 0; ici.enabledExtensionCount = 2; ir = vkCreateInstance(&ici, NULL, &V.inst); }
    VKCHK(ir);
    if (validate || debug_driver) {
        PFN_vkCreateDebugUtilsMessengerEXT mk = (PFN_vkCreateDebugUtilsMessengerEXT)p_vkGetInstanceProcAddr(V.inst, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = {VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, NULL, 0,
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, vk_validation_msg, NULL};
        VkDebugUtilsMessengerEXT m;
        if (mk && !mk(V.inst, &mi, NULL, &m)) {
            if (validate) VKLOG("validation layer on%s", gpuav ? " (GPU-assisted requested)" : "");
            else VKLOG("Vulkan driver messages enabled");
        }
    }
#define VK_LOADI(f) f = (PFN_##f)p_vkGetInstanceProcAddr(V.inst, #f);
    VK_FNS(VK_LOADI)
    uint32_t n = 1; VKCHK(vkEnumeratePhysicalDevices(V.inst, &n, &V.pd)); if (!n) die("[vk] no GPU");
    vkGetPhysicalDeviceProperties(V.pd, &V.props); vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mem);
    VkPhysicalDeviceSubgroupProperties subgroup = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 subgroup_props = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext=&subgroup};
    vkGetPhysicalDeviceProperties2(V.pd, &subgroup_props);
    VKLOG("physical subgroup size %u (translated NVIDIA warps are 32 lanes)", subgroup.subgroupSize);
    uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &qn, NULL);
    VkQueueFamilyProperties qp[16]; if (qn > 16) qn = 16; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &qn, qp);
    V.qf = 0; while (V.qf < qn && (qp[V.qf].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) != (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) V.qf++;
    if (V.qf == qn) die("[vk] no graphics + compute queue");
    const char *present_queue = getenv("DM_VK_PRESENT_QUEUE");
    uint32_t queues = qp[V.qf].queueCount > 1 && !(present_queue && !atoi(present_queue)) ? 2 : 1;   // (g_vk_present_q)
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, NULL);
    VkExtensionProperties *ex = calloc(ne, sizeof *ex); vkEnumerateDeviceExtensionProperties(V.pd, NULL, &ne, ex);
    const char *want[] = {"VK_KHR_swapchain", "VK_ANDROID_external_memory_android_hardware_buffer", "VK_EXT_queue_family_foreign", "VK_EXT_custom_border_color",
                          "VK_EXT_robustness2", "VK_EXT_depth_clip_control", "VK_EXT_provoking_vertex", "VK_EXT_index_type_uint8", "VK_EXT_transform_feedback",
                          "VK_GOOGLE_display_timing", "VK_EXT_mesh_shader", "VK_KHR_cooperative_matrix"};
    const char *on[64]; uint32_t non = 0;
    for (unsigned i = 0; i < sizeof want / sizeof *want; i++) if (has_ext(ex, ne, want[i])) on[non++] = want[i]; else VKLOG("device has no %s", want[i]);
    if (vk_npu_mode_requested() &&
        has_ext(ex, ne, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) &&
        has_ext(ex, ne, VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME)) {
        on[non++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
        on[non++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
        V.has_npu_dma = 1;
    }
    if (getenv("DM_VK_CRUMBS") && has_ext(ex, ne, VK_EXT_DEVICE_FAULT_EXTENSION_NAME))
        on[non++] = VK_EXT_DEVICE_FAULT_EXTENSION_NAME;
    if(has_ext(ex,ne,"VK_KHR_pipeline_library") && has_ext(ex,ne,"VK_EXT_graphics_pipeline_library")){on[non++]="VK_KHR_pipeline_library";on[non++]="VK_EXT_graphics_pipeline_library";}
    // A Vulkan 1.1 or 1.2 device (Legion Y700 2023, Adreno 730: its stock driver reports 1.1) has what the replay uses from 1.2 / 1.3 as extensions: they are enabled
    // when present, so the features chained below and the functions loaded by their KHR names are valid there. A 1.3 device needs none of them
    int v12 = V.props.apiVersion >= VK_API_VERSION_1_2, v13 = V.props.apiVersion >= VK_API_VERSION_1_3; uint32_t npromo = 0;
    static const char *promo12[] = {"VK_KHR_create_renderpass2", "VK_KHR_imageless_framebuffer", "VK_KHR_image_format_list", "VK_KHR_depth_stencil_resolve", "VK_KHR_timeline_semaphore",
        "VK_KHR_shader_float16_int8", "VK_KHR_8bit_storage", "VK_EXT_descriptor_indexing", "VK_EXT_scalar_block_layout", "VK_KHR_uniform_buffer_standard_layout",
        "VK_KHR_shader_float_controls", "VK_KHR_spirv_1_4", "VK_KHR_vulkan_memory_model", "VK_KHR_separate_depth_stencil_layouts", "VK_EXT_host_query_reset",
        "VK_KHR_sampler_mirror_clamp_to_edge", "VK_KHR_draw_indirect_count", "VK_KHR_buffer_device_address", "VK_EXT_shader_viewport_index_layer", "VK_EXT_sampler_filter_minmax",
        "VK_KHR_shader_subgroup_extended_types", "VK_KHR_shader_atomic_int64", "VK_KHR_driver_properties"};
    static const char *promo13[] = {"VK_EXT_image_robustness", "VK_KHR_dynamic_rendering", "VK_KHR_synchronization2", "VK_EXT_shader_demote_to_helper_invocation",
        "VK_EXT_subgroup_size_control", "VK_KHR_copy_commands2", "VK_KHR_maintenance4", "VK_KHR_format_feature_flags2", "VK_EXT_extended_dynamic_state",
        "VK_KHR_zero_initialize_workgroup_memory", "VK_KHR_shader_terminate_invocation", "VK_EXT_inline_uniform_block", "VK_EXT_pipeline_creation_cache_control",
        "VK_EXT_texel_buffer_alignment", "VK_EXT_4444_formats", "VK_KHR_shader_integer_dot_product", "VK_EXT_private_data"};
    for (unsigned i = 0; !v12 && i < sizeof promo12 / sizeof *promo12 && non < 64; i++) if (has_ext(ex, ne, promo12[i])) { on[non++] = promo12[i]; npromo++; }
    for (unsigned i = 0; !v13 && i < sizeof promo13 / sizeof *promo13 && non < 64; i++) if (has_ext(ex, ne, promo13[i])) { on[non++] = promo13[i]; npromo++; }
    V.has_cache_feedback = v13;
    if (!v13 && has_ext(ex, ne, "VK_EXT_pipeline_creation_feedback") && non < 64) {
        on[non++] = "VK_EXT_pipeline_creation_feedback"; V.has_cache_feedback = 1;
    }
    // features: what the replay uses when the device has it. VkPhysicalDeviceVulkan11/12/13Features are valid only on a 1.2 / 1.3 device (a 1.1 driver ignores
    // them and nothing would be enabled); below that, the same features come through Vulkan 1.1's own structs and those of the extensions enabled above (xf)
    static const struct { const char *ext; VkStructureType s; } XF[] = {   // ext NULL: Vulkan 1.1 core, VkPhysicalDeviceVulkan11Features's members
        {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES}, {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES},
        {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES}, {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES},
        {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES}, {NULL, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES},
        {"VK_KHR_imageless_framebuffer", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES}, {"VK_KHR_timeline_semaphore", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES},
        {"VK_KHR_shader_float16_int8", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES}, {"VK_KHR_8bit_storage", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES},
        {"VK_EXT_descriptor_indexing", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES}, {"VK_EXT_scalar_block_layout", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES},
        {"VK_KHR_uniform_buffer_standard_layout", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES}, {"VK_KHR_vulkan_memory_model", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES},
        {"VK_KHR_separate_depth_stencil_layouts", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES}, {"VK_EXT_host_query_reset", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES},
        {"VK_KHR_buffer_device_address", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES}, {"VK_KHR_shader_subgroup_extended_types", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES},
        {"VK_KHR_shader_atomic_int64", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES},   // (mirror clamp, indirect count, minmax, viewport layer: the extension is the feature)
        {"VK_KHR_dynamic_rendering", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES}, {"VK_KHR_synchronization2", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES},
        {"VK_EXT_shader_demote_to_helper_invocation", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES}, {"VK_EXT_subgroup_size_control", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES},
        {"VK_KHR_maintenance4", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES}, {"VK_KHR_zero_initialize_workgroup_memory", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ZERO_INITIALIZE_WORKGROUP_MEMORY_FEATURES},
        {"VK_KHR_shader_terminate_invocation", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES}, {"VK_EXT_inline_uniform_block", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES},
        {"VK_EXT_pipeline_creation_cache_control", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES}, {"VK_KHR_shader_integer_dot_product", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES},
        {"VK_EXT_private_data", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES},
        {"VK_EXT_4444_formats", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_4444_FORMATS_FEATURES_EXT},
        {VK_EXT_DEVICE_FAULT_EXTENSION_NAME, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT},
        {"VK_EXT_graphics_pipeline_library",VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT},
        {"VK_KHR_cooperative_matrix",VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR}};   // (VK_EXT_image_robustness: robustImageAccess stays off, as on 1.3)
    uint32_t nxf = sizeof XF / sizeof *XF; featx_t xf[sizeof XF / sizeof *XF]; memset(xf, 0, sizeof xf); VkBaseOutStructure *xs = NULL;
    for (int i = (int)nxf - 1; i >= 0; i--) if (XF[i].ext ? is_on(on, non, XF[i].ext) : !v12) { xf[i].h.sType = XF[i].s; xf[i].h.pNext = xs; xs = &xf[i].h; }
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, xs};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, v13 ? (void *)&f13 : xs};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceMeshShaderFeaturesEXT fm = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
    if (has_ext(ex, ne, "VK_EXT_mesh_shader")) {
        fm.pNext = v12 ? (void *)&f11 : xs;
        V.mesh.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
        VkPhysicalDeviceProperties2 mp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &V.mesh};
        vkGetPhysicalDeviceProperties2(V.pd, &mp);
    }
    VkPhysicalDeviceFeatures2 ff = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, fm.pNext ? (void *)&fm : v12 ? (void *)&f11 : xs};
    vkGetPhysicalDeviceFeatures2(V.pd, &ff);
    V.has_task = fm.taskShader; V.has_mesh = fm.meshShader;
    const char *gpl=getenv("DM_VK_GPL");V.has_gpl=featx(xf,nxf,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT)[0] && gpl && atoi(gpl);
    VKLOG("fragment pipeline libraries: %s (DM_VK_GPL opt-in)",V.has_gpl?"enabled":"off");
    fm.multiviewMeshShader = fm.primitiveFragmentShadingRateMeshShader = fm.meshShaderQueries = 0;
    if (!(v12 ? f12.timelineSemaphore : featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES)[0]))
        die("[vk] the device has no timeline semaphores (Vulkan 1.2 or VK_KHR_timeline_semaphore): every submission signals one");
    // dynamic rendering is 1.3 or its extension with the feature on; a loaded pointer does not tell, since the loader hands out a trampoline for core functions the driver lacks
    V.has_dynrender = v13 ? f13.dynamicRendering : featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES)[0];
    // imageless framebuffers need render pass 2 (gfx_vk_exec.c rp_get): core in 1.2, else its extension
    V.has_imageless = v12 ? f12.imagelessFramebuffer : featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES)[0] && is_on(on, non, "VK_KHR_create_renderpass2");
    if (!V.has_imageless && !V.has_dynrender) die("[vk] the device has neither dynamic rendering nor imageless framebuffers with render pass 2: passes cannot be begun");
    if (!v13) VKLOG("Vulkan %u.%u device: %u extensions enabled for the features promoted to 1.2 / 1.3; dynamic rendering %s", VK_API_VERSION_MAJOR(V.props.apiVersion),
                    VK_API_VERSION_MINOR(V.props.apiVersion), npromo, V.has_dynrender ? "yes" : "no (render pass objects only)");
    VkPhysicalDeviceCustomBorderColorFeaturesEXT fcb = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
    VkPhysicalDeviceRobustness2FeaturesEXT fr2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT, &fcb};
    VkPhysicalDeviceDepthClipControlFeaturesEXT fdc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT, &fr2};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT fu8 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, &fdc};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT fxf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT, &fu8};
    VkPhysicalDeviceFeatures2 fx = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &fxf};
    vkGetPhysicalDeviceFeatures2(V.pd, &fx);
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR shading = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR};
    const char *coarse = getenv("DM_VK_COARSE_FRAGMENT");
    if (coarse && atoi(coarse)) {
        if (v12 && non < 64 && has_ext(ex, ne, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME)) {
            VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &shading};
            vkGetPhysicalDeviceFeatures2(V.pd, &query);
            shading.primitiveFragmentShadingRate = shading.attachmentFragmentShadingRate = VK_FALSE;
            V.has_coarse_fragment = shading.pipelineFragmentShadingRate;
            if (V.has_coarse_fragment) on[non++] = VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME;
        }
        VKLOG("2x2 fragment shading for raw vertex materials: %s", V.has_coarse_fragment ? "enabled" : "unavailable");
    }
    // transform feedback (NVN BeginTransformFeedback; gfx_vk_exec.c xfb_*): Xenoblade Chronicles 3 captures particle state with it
    V.has_xfb = fxf.transformFeedback && has_ext(ex, ne, "VK_EXT_transform_feedback"); fxf.geometryStreams = 0;
    const char *robust_opt = getenv("DM_VK_ROBUST");
    int robust = robust_opt && atoi(robust_opt);
    fr2.robustBufferAccess2 &= robust;
    fr2.robustImageAccess2 &= robust;
    V.has_custom_border = fcb.customBorderColors && has_ext(ex, ne, "VK_EXT_custom_border_color");
    V.has_robust2 = fr2.nullDescriptor && has_ext(ex, ne, "VK_EXT_robustness2");
    V.robust_storage_bounds = V.has_robust2 && fr2.robustBufferAccess2;
    { const char *e=getenv("DM_VK_SHADOW_POOL");
      V.has_shadow_pool=e && atoi(e) && v12 && f12.shaderSampledImageArrayNonUniformIndexing &&
          ff.features.shaderSampledImageArrayDynamicIndexing && V.has_robust2 &&
          V.props.limits.maxPerStageDescriptorSampledImages>=512 && V.props.limits.maxPerStageDescriptorSamplers>=512; }
    V.has_depth_clip_ctl = fdc.depthClipControl && has_ext(ex, ne, "VK_EXT_depth_clip_control");
    V.has_dtiming = has_ext(ex, ne, "VK_GOOGLE_display_timing");   // frame pacing on the display (gfx_vk_present.c pace_*)
    V.has_bc = ff.features.textureCompressionBC; V.has_astc = ff.features.textureCompressionASTC_LDR; V.has_gs = ff.features.geometryShader;
    V.has_tess = ff.features.tessellationShader;
    V.has_indirect_count=v12 && f12.drawIndirectCount && ff.features.multiDrawIndirect;
    V.has_precise_occ=ff.features.occlusionQueryPrecise;
    V.max_aniso = V.props.limits.maxSamplerAnisotropy;
    // enable: everything the shaders may use that the device has
    VkPhysicalDeviceFeatures en = ff.features; en.robustBufferAccess &= robust; en.shaderFloat64 = 0;
    V.has_npu_storage = en.shaderStorageImageExtendedFormats;
    if (robust) VKLOG("robust buffer access %u, robustness2 buffers/images %u/%u",
        en.robustBufferAccess, fr2.robustBufferAccess2, fr2.robustImageAccess2);
    f12.bufferDeviceAddressCaptureReplay = 0; f12.bufferDeviceAddressMultiDevice = 0;
    V.has_bda=v12?f12.bufferDeviceAddress:featx(xf,nxf,VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES)[0];
    featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES)[1] = featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES)[2] = 0;   // (its extension's: the same two)
    f13.robustImageAccess &= robust;
    VkBool32 *fault = featx(xf, nxf, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT);
    fault[1] = VK_FALSE;   // The textual report and address ranges suffice.
    fcb.pNext = NULL; fr2.pNext = V.has_custom_border ? (void *)&fcb : NULL; fdc.pNext = V.has_robust2 ? (void *)&fr2 : (V.has_custom_border ? (void *)&fcb : NULL);
    fu8.pNext = V.has_depth_clip_ctl ? (void *)&fdc : fdc.pNext;
    fxf.pNext = &fu8;
    VkBaseOutStructure *t = ff.pNext; while (t->pNext) t = t->pNext;   // the queried chain (core / promoted features), then the extensions'
    t->pNext = V.has_xfb ? (VkBaseOutStructure *)&fxf : (VkBaseOutStructure *)&fu8;
    if (V.has_coarse_fragment) {
        shading.pNext = t->pNext;
        t->pNext = (VkBaseOutStructure *)&shading;
    }
    VkPhysicalDeviceFeatures2 enf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, ff.pNext, en};
    // DM_VK_MEMREPORT=1: the driver reports its device memory events, internal ones included (gfx_vk_memreport.inc)
    VkPhysicalDeviceDeviceMemoryReportFeaturesEXT mrf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_MEMORY_REPORT_FEATURES_EXT};
    VkDeviceDeviceMemoryReportCreateInfoEXT mrc = {VK_STRUCTURE_TYPE_DEVICE_DEVICE_MEMORY_REPORT_CREATE_INFO_EXT, &mrf, 0, memreport_cb, NULL};
    const char *mr_opt = getenv("DM_VK_MEMREPORT");
    if (mr_opt && atoi(mr_opt)) {
        if (non < 64 && has_ext(ex, ne, VK_EXT_DEVICE_MEMORY_REPORT_EXTENSION_NAME)) {
            VkPhysicalDeviceFeatures2 query = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &mrf};
            vkGetPhysicalDeviceFeatures2(V.pd, &query);
        }
        if (mrf.deviceMemoryReport) { on[non++] = VK_EXT_DEVICE_MEMORY_REPORT_EXTENSION_NAME; mrf.pNext = &enf; }
        VKLOG("driver memory report: %s", mrf.deviceMemoryReport ? "on (a summary every 64 MB, each allocation of 16 MB or more)" : "[RED] the device has no VK_EXT_device_memory_report");
    }
    float prio[2] = {1, 1};
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, V.qf, queues, prio};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, mrf.deviceMemoryReport ? (void *)&mrc : (void *)&enf, 0, 1, &qci, 0, NULL, non, on, NULL};
    VKCHK(vkCreateDevice(V.pd, &dci, NULL, &V.dev));
    vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)p_vkGetInstanceProcAddr(V.inst, "vkGetDeviceProcAddr");
    if (fault[0]) g_device_fault_info = (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(V.dev, "vkGetDeviceFaultInfoEXT");
#define VK_LOADD(f) f = (PFN_##f)vkGetDeviceProcAddr(V.dev, #f); if (!f) f = (PFN_##f)vkGetDeviceProcAddr(V.dev, #f "KHR"); if (!f) f = (PFN_##f)p_vkGetInstanceProcAddr(V.inst, #f);   // a promoted function by its extension's name (Vulkan 1.1 / 1.2 devices)
    VK_DEV_FNS(VK_LOADD)
    vkGetDeviceQueue(V.dev, V.qf, 0, &V.q); vkGetDeviceQueue(V.dev, V.qf, queues - 1, &g_vk_present_q);
    VKLOG("presents on %s", g_vk_present_q != V.q ? "a queue of their own" : "the replay's queue");
    // FastRPC's select-based vendor listener requires low file descriptors.
    // Initialize the opted-in NPU model before allocating the guest's GPU pools.
    vk_npu_prewarm();
    VkPipelineCacheCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    char path[1024]; const char *root = getenv("DM_ROOT"); void *data = NULL; size_t dn = 0;
    if (root && !getenv("DM_VK_NOPCACHE")) { snprintf(path, sizeof path, "%s/vk_pipeline_cache.bin", root); FILE *f = fopen(path, "rb");   // DM_VK_NOPCACHE=1: start empty
        if (f) { fseek(f, 0, SEEK_END); dn = (size_t)ftell(f); fseek(f, 0, SEEK_SET); data = malloc(dn); if (fread(data, 1, dn, f) != dn) dn = 0; fclose(f); } }
    pci.initialDataSize = dn; pci.pInitialData = data;
    if (vkCreatePipelineCache(V.dev, &pci, NULL, &V.pcache)) { pci.initialDataSize = 0; pci.pInitialData = NULL; VKCHK(vkCreatePipelineCache(V.dev, &pci, NULL, &V.pcache)); }
    else g_cache_last_size = dn;   // an accepted on-disk cache is already saved at revision zero
    free(data); free(ex);
    VKLOG("%s, Vulkan %u.%u, driver %#x; BC %s, ASTC %s, geometry shaders %s, nullDescriptor %s, custom border colours %s, depth clip control %s, transform feedback %s; pipeline cache %zu bytes; creation feedback %s",
          V.props.deviceName, VK_API_VERSION_MAJOR(V.props.apiVersion), VK_API_VERSION_MINOR(V.props.apiVersion), V.props.driverVersion,
          V.has_bc ? "yes" : "no", V.has_astc ? "yes" : "no", V.has_gs ? "yes" : "no", V.has_robust2 ? "yes" : "no", V.has_custom_border ? "yes" : "no", V.has_depth_clip_ctl ? "yes" : "no", V.has_xfb ? "yes" : "no", dn, V.has_cache_feedback ? "yes" : "no");
    slots_init();
    completion_start();
}
static int g_cache_saving;
void vk_pipeline_cache_save(void) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    const char *root = getenv("DM_ROOT"); if (!root || !V.pcache) return;
    pthread_mutex_lock(&mu);
    uint64_t revision=__atomic_load_n(&g_cache_revision,__ATOMIC_RELAXED);
    uint64_t begin = g_cache_save_trace ? vk_monotonic_ns() : 0;
    size_t n = 0; if (vkGetPipelineCacheData(V.dev, V.pcache, &n, NULL) || !n || (n == g_cache_last_size && revision == g_cache_saved_revision)) { pthread_mutex_unlock(&mu); return; }
    uint64_t size_end = begin ? vk_monotonic_ns() : 0;
    void *d = malloc(n); if (!d || vkGetPipelineCacheData(V.dev, V.pcache, &n, d)) { free(d);pthread_mutex_unlock(&mu);return; }
    uint64_t copy_end = begin ? vk_monotonic_ns() : 0;
    char path[1024], tmp[1100]; snprintf(path, sizeof path, "%s/vk_pipeline_cache.bin", root); snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int saved = 0;
    FILE *f = fopen(tmp, "wb"); if (f) { int ok=fwrite(d,1,n,f)==n;if(fclose(f))ok=0;
        if(ok && !rename(tmp,path)){g_cache_last_size=n;g_cache_saved_revision=revision;saved=1;VKLOG("pipeline cache saved: %zu bytes",n);} }
    free(d);pthread_mutex_unlock(&mu);
    uint64_t write_end = begin ? vk_monotonic_ns() : 0;
    vk_compiler_memory_release();vk_memory_census_request();
    if (begin) VKLOG("pipeline cache snapshot revision=%llu bytes=%zu saved=%d begin_ns=%llu size_end_ns=%llu copy_end_ns=%llu write_end_ns=%llu end_ns=%llu",
        (unsigned long long)revision, n, saved, (unsigned long long)begin, (unsigned long long)size_end,
        (unsigned long long)copy_end, (unsigned long long)write_end, (unsigned long long)vk_monotonic_ns());
}
static void *pipeline_cache_writer(void *arg) {
    (void)arg;pthread_setname_np(pthread_self(),"vk cache save");vk_pipeline_cache_save();__atomic_store_n(&g_cache_saving,0,__ATOMIC_RELEASE);return NULL;
}
void vk_pipeline_cache_schedule(void) {
    const char *defer = getenv("DM_VK_PCACHE_DEFER");
    if ((defer && atoi(defer)) || !getenv("DM_ROOT") || __atomic_exchange_n(&g_cache_saving,1,__ATOMIC_ACQ_REL))return;
    pthread_t thread;pthread_attr_t attributes;pthread_attr_init(&attributes);pthread_attr_setdetachstate(&attributes,PTHREAD_CREATE_DETACHED);
    if(pthread_create(&thread,&attributes,pipeline_cache_writer,NULL))__atomic_store_n(&g_cache_saving,0,__ATOMIC_RELEASE);
    pthread_attr_destroy(&attributes);
}
void vk_pipeline_cache_compiled(const VkPipelineCreationFeedback *feedback) {
    // Loading can compile hundreds of materials before the first 1800 presents.
    // A valid application-cache hit needs no new disk snapshot. Invalid or
    // unavailable feedback remains a conservative miss, including older GPUs.
    if (feedback && (feedback->flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) &&
        (feedback->flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT)) {
        __atomic_add_fetch(&g_cache_hits, 1, __ATOMIC_RELAXED); return;
    }
    // Persist completed work during loading too, without waiting for exit.
    if(__atomic_add_fetch(&g_cache_revision,1,__ATOMIC_RELAXED)%50==0)vk_pipeline_cache_schedule();
}
void vk_pipeline_cache_feedback_stats(uint64_t *hits, uint64_t *unconfirmed) {
    *hits = __atomic_load_n(&g_cache_hits, __ATOMIC_RELAXED);
    *unconfirmed = __atomic_load_n(&g_cache_revision, __ATOMIC_RELAXED);
}

// ---------------- memory pools ----------------
// The active index can grow; individual records keep stable addresses for
// thread-local binding caches. Recycle retired records up to the high-water
// count instead of imposing a fixed pool limit or moving records on realloc.
typedef struct pool_node { vkpool_t pool; struct pool_node *next; } pool_node;
static vkpool_t **g_pool; static int g_npool, g_pool_capacity;
static pool_node *g_pool_free;
static pthread_rwlock_t g_pool_mu = PTHREAD_RWLOCK_INITIALIZER;
typedef struct linear_alias { const void *owner; vkpool_t *backing; struct linear_alias *next; } linear_alias;
static linear_alias *g_linear_aliases;
static uint32_t g_pool_gen;   // bumped under the write lock when a pool is added or removed: vk_pool_of's per-thread cache holds while it is unchanged
static void occ_pool_removed(uint64_t serial);
static void pool_publish(vkpool_t *p) {   // caller holds the write lock; index sorted by starting address
    int lo=0,hi=g_npool;
    while(lo<hi){int mid=lo+(hi-lo)/2;if(g_pool[mid]->lo<=p->lo)lo=mid+1;else hi=mid;}
    memmove(g_pool+lo+1,g_pool+lo,(size_t)(g_npool-lo)*sizeof *g_pool);g_pool[lo]=p;g_npool++;
    __atomic_fetch_add(&g_pool_gen,1,__ATOMIC_RELEASE);
}
static int pool_has_gpu_access(const vkpool_t *p) {
    return (p->flags & 0x38) != NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS ||
           __atomic_load_n(&p->linear_gpu_aliases, __ATOMIC_ACQUIRE);
}

// A whole-pool NVN virtual mapping borrows the physical address. Keep one
// Vulkan allocation for those bytes and track which virtual pools can use it.
void vk_pool_linear_alias(const void *owner, const void *mem, uint64_t size) {
    uint64_t base = (uintptr_t)mem;
    pthread_rwlock_wrlock(&g_pool_mu);
    for (const linear_alias *alias = g_linear_aliases; alias; alias = alias->next) {
        if (alias->owner != owner) continue;
        pthread_rwlock_unlock(&g_pool_mu);
        return;
    }
    for (int i = 0; i < g_npool; i++) {
        vkpool_t *p = g_pool[i];
        if (p->lo != base || p->hi - base != size || (p->flags & 0x38) != NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) continue;
        linear_alias *alias = malloc(sizeof *alias);
        if (!alias) die("[RED] linear virtual pool alias allocation failed");
        *alias = (linear_alias){owner, p, g_linear_aliases};
        g_linear_aliases = alias;
        __atomic_add_fetch(&p->linear_gpu_aliases, 1, __ATOMIC_RELEASE);
        __atomic_fetch_add(&g_pool_gen, 1, __ATOMIC_RELEASE);
        VKLOG("linear virtual pool %p: GPU access to %.2f MiB at %p", owner, size / 1048576.0, mem);
        break;
    }
    pthread_rwlock_unlock(&g_pool_mu);
}

static void pool_drop_linear_aliases(const void *owner, const vkpool_t *backing) {
    for (linear_alias **link = &g_linear_aliases; *link;) {
        linear_alias *alias = *link;
        if (alias->owner != owner && alias->backing != backing) {
            link = &alias->next;
            continue;
        }
        __atomic_sub_fetch(&alias->backing->linear_gpu_aliases, 1, __ATOMIC_RELEASE);
        *link = alias->next;
        free(alias);
        __atomic_fetch_add(&g_pool_gen, 1, __ATOMIC_RELEASE);
    }
}
static int recv_fds(int sock, int *fds, int max) {
    char data[4096], ctl[CMSG_SPACE(sizeof(int) * 16)]; struct iovec iov = {data, sizeof data};
    struct msghdr m = {0}; m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_control = ctl; m.msg_controllen = sizeof ctl;
    if (recvmsg(sock, &m, 0) < 0) return -1;
    int n = 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
            for (size_t i = 0; i < (c->cmsg_len - CMSG_LEN(0)) / sizeof(int) && n < max; i++) fds[n++] = ((int *)CMSG_DATA(c))[i];
    return n;
}
static const VkBufferUsageFlags POOL_USAGE0 = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT |
    VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
    VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
#define POOL_USAGE (POOL_USAGE0 | (V.has_xfb ? VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT : 0) | (V.has_bda ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0))
typedef struct { uint8_t *address, *staging; int fd, replaced; } pool_mapping;
static int pool_replace_mapping(void *context, size_t offset, size_t size, int read_only) {
    pool_mapping *m = context;
    uint8_t *address = m->address + offset;
    memcpy(m->staging + offset, address, size);
    void *mapped_at = (void *)nvn_vm_address(address);
    if (mmap(mapped_at, size, read_only ? PROT_READ : PROT_READ | PROT_WRITE,
             MAP_SHARED | MAP_FIXED, m->fd, (off_t)offset) != mapped_at) return -1;
    m->replaced = 1;
    return 0;
}
// Zero copy: the pages of [mem, mem+size) become an AHardwareBuffer's, imported as a VkBuffer. 0 on success
static int pool_zero_copy(vkpool_t *p, uint8_t *mem, uint64_t size, int tracked) {
    AHardwareBuffer_Desc d = {(uint32_t)size, 1, 1, AHARDWAREBUFFER_FORMAT_BLOB,
        AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER, 0, 0, 0};
    if (size > 0xffffffffull) return -1;
    AHardwareBuffer *ahb; if (AHardwareBuffer_allocate(&d, &ahb)) return -11;
    int sv[2]; if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv)) { AHardwareBuffer_release(ahb); return -12; }
    int fds[16], nfd = -1;
    if (!AHardwareBuffer_sendHandleToUnixSocket(ahb, sv[0])) nfd = recv_fds(sv[1], fds, 16);
    close(sv[0]); close(sv[1]);
    if (nfd < 1) { AHardwareBuffer_release(ahb); return -13; }
    // copy the pool's current contents into the buffer through a temporary mapping, then put the buffer's pages at the pool's address.
    // This map is the part a Samsung driver refuses: on the SM-X230 (Mali-G615, Android 16) every usage combination allocates and locks, and a
    // raw mmap of the gralloc fd fails with EACCES for all of them, so that device's pools are copied instead (see gfx_vk_pool_refresh's cost)
    uint8_t *tmp = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fds[0], 0);
    if (tmp == MAP_FAILED) { int e = errno; for (int i = 0; i < nfd; i++) close(fds[i]); AHardwareBuffer_release(ahb);
                             static int said; if (!said++) VKLOG("zero-copy: the buffer allocates but does not map (errno %d)", e); return -14; }
    int result = 0;
    VkAndroidHardwareBufferPropertiesANDROID ap = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    VkExternalMemoryBufferCreateInfo eb = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &eb, 0, size, POOL_USAGE, VK_SHARING_MODE_EXCLUSIVE};
    if (vkGetAndroidHardwareBufferPropertiesANDROID(V.dev, ahb, &ap)) { result = -16; goto finish; }
    if (vkCreateBuffer(V.dev, &bi, NULL, &p->buf)) { result = -17; goto finish; }
    VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, VK_NULL_HANDLE, p->buf};   // the driver requires a dedicated allocation for an imported AHardwareBuffer
    VkMemoryAllocateFlagsInfo address_flags={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,&ded,V.has_bda?VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT:0};
    VkImportAndroidHardwareBufferInfoANDROID imp = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, &address_flags, ahb};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp, ap.allocationSize, vk_mem_type(ap.memoryTypeBits, 0, 0)};
    if (vk_memory_allocate(V.dev, &ai, NULL, &p->mem)) { result = -18; goto drop_buffer; }
    if (vkBindBufferMemory(V.dev, p->buf, p->mem, 0)) { result = -19; goto drop_memory; }
    pool_mapping mapping = {mem, tmp, fds[0], 0};
    int mapped = tracked ? nvn_dirty_replace_mapping(mem, size, pool_replace_mapping, &mapping) :
                           pool_replace_mapping(&mapping, 0, size, 0);
    if (mapping.replaced) p->cpu_file = 0;
    if (mapped) { result = -15; goto drop_memory; }
    p->ahb = ahb; p->zero_copy = 1;
    goto finish;
drop_memory:
    vkDestroyBuffer(V.dev, p->buf, NULL);
    vk_memory_free(V.dev, p->mem, NULL);
    p->buf = VK_NULL_HANDLE;
    p->mem = VK_NULL_HANDLE;
drop_buffer:
    if (p->buf) vkDestroyBuffer(V.dev, p->buf, NULL);
    p->buf = VK_NULL_HANDLE;
finish:
    munmap(tmp, size);
    for (int i = 0; i < nfd; i++) close(fds[i]);
    if (result) AHardwareBuffer_release(ahb);
    return result;
}
// Remap the selected part of a tracked pool onto its existing DMA buffer, in
// one piece per backing chunk. Compaction restores the original permissions.
static int vk_pool_remap_part_ro(void *mem, size_t pool_size, size_t offset, size_t len) {
    int rc = 0, changed = 0; uint64_t done = 0;
    uint64_t begin = (uintptr_t)mem + offset, end = begin + len;
    pthread_rwlock_rdlock(&g_pool_mu);
    for (int i = 0; i < g_npool && !rc; i++) {
        vkpool_t *p = g_pool[i];
        if (p->base != (uint64_t)(uintptr_t)mem || p->end - p->base != pool_size || p->hi <= begin || p->lo >= end) continue;
        uint64_t lo = p->lo > begin ? p->lo : begin;
        uint64_t hi = p->hi < end ? p->hi : end;
        if (!p->zero_copy) { if (!p->shadow && !p->lazy && (p->flags&0x38)!=NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS) { rc = -1; break; } done += hi - lo; continue; }   // copied/CPU-only pools already retain their original mappings
        int sv[2], fds[16], nfd = -1; if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv)) { rc = -1; break; }
        if (!AHardwareBuffer_sendHandleToUnixSocket(p->ahb, sv[0])) nfd = recv_fds(sv[1], fds, 16);
        close(sv[0]); close(sv[1]);
        void *at = (void *)nvn_vm_address((void *)(uintptr_t)lo);
        rc = nfd >= 1 && mmap(at, hi - lo, PROT_READ, MAP_SHARED | MAP_FIXED, fds[0], (off_t)(lo - p->lo)) == at ? 0 : -1;
        for (int k = 0; k < nfd; k++) close(fds[k]);
        if (!rc) { done += hi - lo; changed = 1; }
    }
    pthread_rwlock_unlock(&g_pool_mu);
    // CPU-only and copied pools already keep their original mappings. Treating
    // a range of only those pools as remapped would dirty its writable pages.
    if (!rc && done == len) return changed ? NVN_DIRTY_REMAP_COMPLETE : NVN_DIRTY_REMAP_ALREADY_COMPACT;
    return changed ? NVN_DIRTY_REMAP_PARTIAL : NVN_DIRTY_REMAP_UNCHANGED;
}
int vk_pool_remap_ro(void *mem, size_t len) { return vk_pool_remap_part_ro(mem, len, 0, len); }
static void pool_copy_back(vkpool_t *p) {   // the pages go back to anonymous memory with the buffer's contents (the game may reuse the memory)
    uint64_t size = p->hi - p->lo; uint8_t *mem = (uint8_t *)(uintptr_t)p->lo;
    // Restore one page-aligned chunk at a time. A whole-pool save duplicated up
    // to ZC_CHUNK bytes during Finalize; allocation failure silently lost data.
    size_t page=(size_t)getpagesize(),chunk=(65536+page-1)/page*page;
    uint8_t *save=malloc(chunk);if(!save)die("[RED] zero-copy pool restore scratch allocation failed");
    for(uint64_t off=0;off<size;off+=chunk){size_t n=size-off<chunk?(size_t)(size-off):chunk;memcpy(save,mem+off,n);
        void *at=(void *)nvn_vm_address(mem+off);
        if(mmap(at,n,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0)!=at)die("[RED] zero-copy pool restore mapping failed: %d",errno);
        memcpy(mem+off,save,n);
    }free(save);
}
// Pools over ZC_CHUNK are made of chunks of at most that size, each a pool entry with an AHardwareBuffer of its own: the Adreno 830's gralloc allocator service
// (vendor.qti.hardware.display.allocator-service, snapalloc) aborts on a BLOB of 812 MB ("ubsan: mul-overflow" in SnapConstraintManager::AlignmentToAlignedConstraints),
// and the whole Android UI restarts with it; 400 MB ones work (13 Sentinels: Aegis Rim's 0x32c00000-byte pool). A range across two chunks has no buffer (vk_pool_of)
#define ZC_CHUNK 0x10000000ull
#include "gfx_vk_cpu_file.inc"
static void pool_add_one(const void *mem, uint64_t size, uint64_t base, uint64_t end,int flags);
// DM_VK_ZEROCOPY_MAX_MB=<n>: pools bigger than n MB are copied, not zero-copy, and kept whole (a copied pool takes no hardware buffer, so no chunks). The Legion Y700
// 2023's gralloc aborts the process (no error returned) allocating a hardware buffer for Unicorn Overlord's 860 MB pool, while its pools up to 250 MB are fine
static int zc_over(uint64_t size) { static uint64_t m = 1; if (m == 1) { const char *e = getenv("DM_VK_ZEROCOPY_MAX_MB"); m = e && atoi(e) > 0 ? (uint64_t)atoi(e) << 20 : 0; } return m && size > m; }
static _Atomic int g_shadow_pools;
static int pool_make_buffer(vkpool_t *p,int tracked){
    const void *mem=(void *)(uintptr_t)p->lo;uint64_t size=p->hi-p->lo,base=p->base,end=p->end;
    int zc = ((uintptr_t)mem & 0xfff) || (size & 0xfff) ? -3 : getenv("DM_VK_NO_ZEROCOPY") ? -4 : zc_over(end - base) ? -5 : pool_zero_copy(p, (uint8_t *)mem, size, tracked);
    if (zc) {
        // -3 unaligned / -4 DM_VK_NO_ZEROCOPY / -5 over the DM_VK_ZEROCOPY_MAX_MB budget, else from pool_zero_copy:
        // -11 AHardwareBuffer_allocate, -12 socketpair, -13 send/receive of its handle, -14 mapping it to fill, -15 mapping it over the pool,
        // -16 buffer properties, -17 vkCreateBuffer, -18 vkAllocateMemory, -19 vkBindBufferMemory
        static int said; if (!said++) VKLOG("[RED] memory pool %p +%#llx could not be zero-copy (%d): a GPU copy is refreshed before each submission (slow)", mem, (unsigned long long)size, zc);
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, POOL_USAGE, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &p->buf));
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(V.dev, p->buf, &req);
        VkMemoryAllocateFlagsInfo address_flags={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,NULL,V.has_bda?VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT:0};
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &address_flags, req.size,
            vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &p->mem)); VKCHK(vkBindBufferMemory(V.dev, p->buf, p->mem, 0));
        void *m; VKCHK(vkMapMemory(V.dev, p->mem, 0, VK_WHOLE_SIZE, 0, &m)); p->shadow = m;
    }
    return zc;
}
static void pool_materialize_locked_mode(vkpool_t *p,int sparse){
    if (p->lazy || ((p->linear_gpu_aliases || sparse) && !p->buf)) {
            // Preserve protection and write generations while putting the
            // same bytes in the GPU buffer's host mapping.
            int copied=pool_make_buffer(p,1);
            if(p->zero_copy)p->cpu_file=0;
            __atomic_store_n(&p->lazy,0,__ATOMIC_RELEASE);__atomic_fetch_add(&g_pool_gen,1,__ATOMIC_RELEASE);
            VKLOG("cached pool GPU buffer created at first binding: %.2f MiB (%s)",(p->hi-p->lo)/1048576.0,copied?"copied":"zero-copy");
        }
}
static void pool_materialize_locked(vkpool_t *p) { pool_materialize_locked_mode(p,0); }
void vk_pool_add_flags(const void *mem,uint64_t size,int flags) {
    vk_init();
    if (!size) return;
    uint64_t a = (uint64_t)(uintptr_t)mem,c=(flags&0x38)==NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS || ((a|size)&0xfff) || zc_over(size)?size:ZC_CHUNK;
    for (uint64_t o = 0; o < size; o += c) pool_add_one((const uint8_t *)mem + o,size-o<c?size-o:c,a,a+size,flags);
    if (size > c) VKLOG("memory pool %p +%#llx: %llu chunks of at most %#llx", mem, (unsigned long long)size, (unsigned long long)((size + c - 1) / c), c);
}
void mtl_pool_add(const void *mem,uint64_t size){vk_pool_add_flags(mem,size,0);}
static void pool_add_one(const void *mem, uint64_t size, uint64_t base, uint64_t end,int flags) {
    pthread_rwlock_wrlock(&g_pool_mu);
    if (g_npool == g_pool_capacity) {
        if(g_pool_capacity > INT32_MAX/2)die("[RED] memory pool registry capacity overflow");
        int capacity = g_pool_capacity ? g_pool_capacity * 2 : 256;
        vkpool_t **index = realloc(g_pool, (size_t)capacity * sizeof *index);
        if(!index)die("[RED] memory pool registry allocation failed");
        g_pool = index; g_pool_capacity = capacity;
    }
    pool_node *node = g_pool_free;
    if(node)g_pool_free=node->next;else node=malloc(sizeof *node);
    if(!node)die("[RED] memory pool record allocation failed");
    vkpool_t *p = &node->pool; memset(p, 0, sizeof *p);
    p->lo = (uint64_t)(uintptr_t)mem; p->hi = p->lo + size; p->base = base; p->end = end; { static uint64_t ser; p->serial = ++ser; }
    p->flags=flags;
    // A later overlapping registration must see the same eager-buffer
    // behavior as before this option, rather than remapping underneath a
    // previously deferred source pool.
    for(int i=0;i<g_npool;i++)if(p->lo<g_pool[i]->hi && g_pool[i]->lo<p->hi && g_pool[i]->lazy)pool_materialize_locked(g_pool[i]);
    // Physical pools with GPU_NO_ACCESS hold canonical CPU bytes. Their GPU
    // mappings are consumed by the sparse image path, not a direct VkBuffer.
    // Importing them eagerly touched every unused page and allocated gralloc
    // backing even though direct GPU buffer access is forbidden by the flags.
    if((flags&0x38)==NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS){p->cpu_file=pool_cpu_file((void *)mem,size);pool_publish(p);pthread_rwlock_unlock(&g_pool_mu);return;}
    const char *lazy=getenv("DM_VK_LAZY_CACHED_POOLS"),*all=getenv("DM_VK_LAZY_POOLS");int disjoint=1;
    int mode=flags&0x38,cpumode=flags&7;
    int defer_all=all && atoi(all) && (mode==NVN_MEMORY_POOL_FLAGS_GPU_CACHED || mode==NVN_MEMORY_POOL_FLAGS_GPU_UNCACHED) && (cpumode==1 || cpumode==2 || cpumode==4);
    if(defer_all || (lazy && atoi(lazy) && (flags&0x3f)==(NVN_MEMORY_POOL_FLAGS_CPU_CACHED|NVN_MEMORY_POOL_FLAGS_GPU_CACHED))){
        for(int i=0;i<g_npool;i++)if(p->lo<g_pool[i]->hi && g_pool[i]->lo<p->hi){disjoint=0;break;}
        if(disjoint){if(cpumode==NVN_MEMORY_POOL_FLAGS_CPU_CACHED)p->cpu_file=pool_cpu_file((void *)mem,size);p->lazy=1;pool_publish(p);pthread_rwlock_unlock(&g_pool_mu);return;}
    }
    int zc = pool_make_buffer(p,0);
    pool_publish(p);
    pthread_rwlock_unlock(&g_pool_mu);
    static uint64_t zc_bytes, cp_bytes; if (zc) cp_bytes += size; else zc_bytes += size;
    static int nlog; if (nlog++ < 24) VKLOG("memory pool %p +%#llx: %s (zero-copy %.1f MB, copied %.1f MB)", mem, (unsigned long long)size, zc ? "copied" : "zero-copy", zc_bytes / 1048576.0, cp_bytes / 1048576.0);
}
void mtl_pool_del(const void *mem) {
    for (;;) {   // every chunk of the pool
        pthread_rwlock_wrlock(&g_pool_mu);
        int i = 0; while (i < g_npool && g_pool[i]->base != (uint64_t)(uintptr_t)mem) i++;
        if (i == g_npool) { pthread_rwlock_unlock(&g_pool_mu); return; }
        pool_node *node = (pool_node *)g_pool[i]; vkpool_t p = node->pool;
        pool_drop_linear_aliases(NULL, &node->pool);
        g_npool--;memmove(g_pool+i,g_pool+i+1,(size_t)(g_npool-i)*sizeof *g_pool);node->next = g_pool_free; g_pool_free = node;
        __atomic_fetch_add(&g_pool_gen, 1, __ATOMIC_RELEASE);
        pthread_rwlock_unlock(&g_pool_mu);
        occ_pool_removed(p.serial);
        if (p.zero_copy) pool_copy_back(&p);
        vk_defer_free_buffer(p.buf, p.mem);   // the AHardwareBuffer goes with the imported memory's last reference
        if (p.ahb) AHardwareBuffer_release(p.ahb);
    }
}
static vkpool_t *pool_of(uint64_t addr, uint64_t len, int report_sparse, int report_chunks) {
    if(len>UINT64_MAX-addr)return NULL;
    // the last pools this thread found, while none was added or removed: the replay looks up every buffer binding of every draw, and the read lock alone was ~6% of it
    static __thread struct { uint32_t gen; vkpool_t *p[4]; } c;   // gen: g_pool_gen + 1 (0: empty)
    uint32_t g = __atomic_load_n(&g_pool_gen, __ATOMIC_ACQUIRE) + 1;
    if (c.gen == g) for (int i = 0; i < 4; i++) { vkpool_t *p = c.p[i]; if (p && addr >= p->lo && addr + len <= p->hi) return p; }
    vkpool_t *r = NULL; int across = 0;
    pthread_rwlock_rdlock(&g_pool_mu);
    // Most bindings are disjoint ranges: binary search on a cache miss. Keep
    // the full fallback for overlapping pools and ranges crossing pool chunks.
    int lo=0,hi=g_npool;
    while(lo<hi){int mid=lo+(hi-lo)/2;if(g_pool[mid]->lo<=addr)lo=mid+1;else hi=mid;}
    if(lo && addr+len<=g_pool[lo-1]->hi)r=g_pool[lo-1];
    if(!r)for (int i = 0; i < g_npool; i++) if (addr >= g_pool[i]->lo && addr + len <= g_pool[i]->hi) { r = g_pool[i]; break; }
                                       else if (addr >= g_pool[i]->lo && addr < g_pool[i]->hi && addr + len <= g_pool[i]->end) across = 1;
    pthread_rwlock_unlock(&g_pool_mu);
    if (r) { if (c.gen != g) { memset(&c, 0, sizeof c); c.gen = g; } memmove(&c.p[1], &c.p[0], 3 * sizeof *c.p); c.p[0] = r; }
    if (!r && across && report_chunks) { static uint64_t n; uint64_t k = ++n; if (!(k & (k - 1))) LOG("[RED] [vk] %llu ranges across two chunks of a memory pool (ZC_CHUNK; this one %#llx +%#llx): no buffer for them", (unsigned long long)k, (unsigned long long)addr, (unsigned long long)len); }
    if (!r && report_sparse && vk_atlas_enabled()) { int nvn_sparse_owns_address(uint64_t); if(nvn_sparse_owns_address(addr))die("[RED] [vk] sparse virtual buffer access is not supported by the atlas sampling path"); }
    return r;
}
vkpool_t *vk_pool_of(uint64_t addr, uint64_t len) { return pool_of(addr, len, 1, 1); }
uint32_t vk_pool_gen(void) { return __atomic_load_n(&g_pool_gen, __ATOMIC_ACQUIRE); }   // pools added or removed (gfx_vk_exec.c's descriptor set memo: vk_pool_of's results hold while it is unchanged)
vkpool_t *vk_pool_of_buffer(VkBuffer buffer){
    vkpool_t *found=NULL;pthread_rwlock_rdlock(&g_pool_mu);
    for(int i=0;i<g_npool;i++)if(g_pool[i]->buf==buffer){found=g_pool[i];break;}
    pthread_rwlock_unlock(&g_pool_mu);return found;
}
void vk_pool_memory_census(void){
    struct {int flags;uint64_t bytes,gpu,unused,count;} groups[64]={0};unsigned count=0;uint64_t file_bytes=0,copied_used=0,copied_unused=0;
    pthread_rwlock_rdlock(&g_pool_mu);
    for(int i=0;i<g_npool;i++){vkpool_t *pool=g_pool[i];if(pool->cpu_file)file_bytes+=pool->hi-pool->lo;unsigned at=0;while(at<count && groups[at].flags!=pool->flags)at++;
        if(at==count){if(count==64)continue;groups[count++].flags=pool->flags;}
        groups[at].bytes+=pool->hi-pool->lo;if(pool->buf){groups[at].gpu+=pool->hi-pool->lo;if(!__atomic_load_n(&pool->gpu_used,__ATOMIC_RELAXED))groups[at].unused+=pool->hi-pool->lo;}groups[at].count++;
        if(pool->shadow){if(__atomic_load_n(&pool->gpu_used,__ATOMIC_RELAXED))copied_used+=pool->hi-pool->lo;else copied_unused+=pool->hi-pool->lo;}
    }pthread_rwlock_unlock(&g_pool_mu);
    VKLOG("pool census: %.2f MiB canonical CPU storage uses private file backing",file_bytes/1048576.0);
    VKLOG("copied pool census: %.2f MiB used by GPU bindings, %.2f MiB never bound",copied_used/1048576.0,copied_unused/1048576.0);
    for(unsigned i=0;i<count;i++)VKLOG("pool census: flags %#x, registered %.2f MiB, direct GPU buffer %.2f MiB (never bound %.2f MiB), %llu ranges",groups[i].flags,groups[i].bytes/1048576.0,groups[i].gpu/1048576.0,groups[i].unused/1048576.0,(unsigned long long)groups[i].count);
}
static void pool_use_locked_mode(vkpool_t *p,int sparse){
    if (!pool_has_gpu_access(p) && !sparse) die("[RED] [vk] direct GPU buffer access to a GPU_NO_ACCESS pool");
    pool_materialize_locked_mode(p,sparse);
    if(!p->buf)die("[RED] [vk] direct GPU buffer access to a GPU_NO_ACCESS pool");
    if(p->shadow && !__atomic_load_n(&p->gpu_used,__ATOMIC_ACQUIRE)){
        if(!p->gpu_used){
            // No earlier GPU work can reference an unbound buffer. Publish
            // canonical bytes at its first binding without draining unrelated
            // submissions. Mark it synced so this first submission's GPU
            // writes also return to canonical storage on completion.
            uint8_t *lo=(void *)(uintptr_t)p->lo;size_t size=(size_t)(p->hi-p->lo);uint64_t stamp=nvn_dirty_now();
            p->span=nvn_dirty_span(lo,size);if(p->span)nvn_dirty_protect(lo,size);
            memcpy(p->shadow,lo,size);p->synced=1;p->stamp0=p->stamp=stamp;g_shadow_pools=1;
            __atomic_store_n(&p->gpu_used,1,__ATOMIC_RELEASE);
        }
    }
    __atomic_store_n(&p->gpu_used,1,__ATOMIC_RELAXED);
}
static void pool_use_locked(vkpool_t *p) { pool_use_locked_mode(p,0); }
static VkBuffer pool_buffer(vkpool_t *p,int sparse){
    if (!pool_has_gpu_access(p) && !sparse) die("[RED] [vk] direct GPU buffer access to a GPU_NO_ACCESS pool");
    if(__atomic_load_n(&p->lazy,__ATOMIC_ACQUIRE) || !p->buf || (p->shadow && !__atomic_load_n(&p->gpu_used,__ATOMIC_ACQUIRE))){
        pthread_rwlock_wrlock(&g_pool_mu);pool_use_locked_mode(p,sparse);pthread_rwlock_unlock(&g_pool_mu);
    }
    if(!p->buf)die("[RED] [vk] direct GPU buffer access to a GPU_NO_ACCESS pool");
    __atomic_store_n(&p->gpu_used,1,__ATOMIC_RELAXED);return p->buf;
}
VkBuffer vk_pool_buffer(vkpool_t *p) { return pool_buffer(p,0); }
// The physical pool has no direct NVN GPU address. A verified virtual
// mapping can still expose its backing bytes to the GPU.
VkBuffer vk_pool_sparse_buffer(vkpool_t *p) { return pool_buffer(p,(p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL)!=0); }
int vk_buf_at(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off) {
    vkpool_t *p = vk_pool_of(addr, len ? len : 1);
    if (!p) return 0;
    *buf = vk_pool_buffer(p); *off = addr - p->lo; return 1;
}
int vk_indirect_buf_at(uint64_t addr, uint64_t len, VkBuffer *buf, VkDeviceSize *off) {
    vkpool_t *pool = pool_of(addr, len, 0, 1);
    if (pool) {
        *buf = vk_pool_buffer(pool);
        *off = addr - pool->lo;
        return 1;
    }
    if (vk_atlas_enabled()) {
        int nvn_sparse_resolve_address(uint64_t address, uint64_t bytes, uint64_t *physical_address);
        uint64_t physical;
        int mapped = nvn_sparse_resolve_address(addr, len, &physical);
        if (mapped < 0) die("[RED] indirect buffer %#llx +%llu crosses a sparse hole or physical buffer boundary",
                            (unsigned long long)addr, (unsigned long long)len);
        if (mapped && (pool = pool_of(physical, len, 0, 1))) {
            *buf = vk_pool_sparse_buffer(pool);
            *off = physical - pool->lo;
            return 1;
        }
    }
    return 0;
}
int mtl_addr(uint64_t addr, uint64_t len, void **buf, uint64_t *off) {
    vkpool_t *p = vk_pool_of(addr, len ? len : 1);
    if (!p) return 0;
    if (buf) *buf = (void *)(uintptr_t)p->lo; if (off) *off = addr - p->lo; return 1;
}
void mtl_alias_drop_pool(const void *pool) {
    void vk_tex_drop_pool(const void *);
    pthread_rwlock_wrlock(&g_pool_mu);
    pool_drop_linear_aliases(pool, NULL);
    pthread_rwlock_unlock(&g_pool_mu);
    vk_atlas_drop_pool(pool);
    vk_tex_drop_pool(pool);
}
// The NVN flags of the pool at mem (hle_nvn.c, after mtl_pool_add): a copied pool the CPU maps uncached (CPU_UNCACHED, 0x2) is one the game writes and the GPU reads;
// the game reads GPU results from cached memory, so such a pool is not copied back after each submission
void vk_pool_set_flags(const void *mem, int flags) {
    pthread_rwlock_rdlock(&g_pool_mu);
    for (int i = 0; i < g_npool; i++) if (g_pool[i]->base == (uint64_t)(uintptr_t)mem) g_pool[i]->flags = flags;   // (every chunk of it)
    pthread_rwlock_unlock(&g_pool_mu);
}
static uint64_t g_sync_bytes, g_sync_full;   // copied pools: bytes copied by the incremental sync, full copies
// Copied pools: the guest's bytes into the GPU copy. The first sync copies the whole pool; later ones copy only the 64 KB blocks with pages the CPU wrote since the last
// sync (nvn_dirty's write-protect tracking: a block is protected again before it is copied, so a write during the copy is caught by the next sync). An 860 MB
// pool copied whole at every submission (Unicorn Overlord on a Legion Y700 2023) ran at a few frames a second
void vk_pools_sync(VkCommandBuffer cb) {
    (void)cb;
    enum { BLK = 64 << 10 };
    pthread_rwlock_rdlock(&g_pool_mu);
    for (int i = 0; i < g_npool; i++) {
        vkpool_t *p = g_pool[i]; if (!p->shadow || !__atomic_load_n(&p->gpu_used,__ATOMIC_ACQUIRE)) continue;
        uint8_t *lo = (uint8_t *)(uintptr_t)p->lo; uint64_t size = p->hi - p->lo, st = nvn_dirty_now();
        if (!p->span && (p->span = nvn_dirty_span(lo, size))) p->synced = 0;   // tracked only now (nvnMemoryPoolInitialize registers the range after the pool): copied whole once more, protected
        if (!p->synced || !p->span) {   // untracked: every sync copies all of it, as before
            if (p->span) nvn_dirty_protect(lo, size);
            memcpy(p->shadow, lo, size); g_sync_bytes += size; g_sync_full++; p->synced = 1; p->stamp0 = p->stamp = st; continue; }
        // judged against the sync before the last: a write whose fault took its generation before the last sync's stamp but stored it after that sync looked
        // at its block would otherwise never count (its page is writable from then on, and clean by every later stamp). A dirty block is copied twice
        for (uint64_t off = 0; off < size; off += BLK) {
            uint64_t n = size - off < BLK ? size - off : BLK;
            if (!nvn_dirty_since_span(p->span, lo + off, n, p->stamp0)) continue;
            nvn_dirty_protect(lo + off, n); memcpy(p->shadow + off, lo + off, n); g_sync_bytes += n;
        }
        p->stamp0 = p->stamp; p->stamp = st;
    }
    pthread_rwlock_unlock(&g_pool_mu);
    static uint64_t n, last; if (++n % 600 == 0) { VKLOG("copied pools: %.1f MB synced in the last 600 submissions (%.2f MB each), %llu full copies so far", (g_sync_bytes - last) / 1048576.0, (g_sync_bytes - last) / 600.0 / 1048576.0, (unsigned long long)g_sync_full); last = g_sync_bytes; }
}
// Copied pools after a submission: what the GPU wrote, back into the guest's pages. A pool never synced yet is left alone (its copy holds nothing of the game's).
// A CPU-uncached pool (vk_pool_set_flags) takes back only the ranges the submission's GPU writes covered (sub_gpu_wrote):
// copying 860 MB back after every submission held Unicorn Overlord to a few frames a second
struct vksub; static void pools_copy_back(const struct vksub *s);

// ---------------- submission slots ----------------
// Games with many short submissions can fill six slots while the GPU and completion thread are still retiring earlier work.
enum { DEFAULT_SUBMISSION_SLOTS = 6, MAX_SUBMISSION_SLOTS = 24 };
static int submission_slots(void) {
    static int count;
    if (!count) {
        const char *option = getenv("DM_VK_INFLIGHT");
        count = DEFAULT_SUBMISSION_SLOTS;
        if (option) {
            char *end;
            long value = strtol(option, &end, 10);
            if (end == option || *end || value < 1 || value > MAX_SUBMISSION_SLOTS)
                die("[RED] DM_VK_INFLIGHT must be between 1 and %d", MAX_SUBMISSION_SLOTS);
            count = (int)value;
        }
        VKLOG("submission slots: %d", count);
    }
    return count;
}
#define MAIN_CBS 32   // (allocated as used: DM_VK_PASS_SPLIT cuts inside passes as well)
// GPU time: a timestamp at the start and end of each submission's main command buffer (one queue: their sum is the time the GPU was busy)
static VkQueryPool g_tsq; uint64_t g_gpu_ns;
// Timestamp counters (ReportCounter TIMESTAMP): each writes a GPU timestamp where it is in the command stream (CQ per slot), and at completion it gets the guest
// clock now less how long before the submission's end the GPU passed it. They used to all get the completion time of their submission: a game timing its GPU
// work between two counters read 0 when both were in one submission and the gap between completions (our CPU replay included) when not. Xenoblade Chronicles 3
// sizes its frame by that time (dynamic resolution): its main pass went between 960x544 and 776x440 every few frames while the camera turned; with GPU times
// the size holds steady
enum { CQ = 64 };
static VkQueryPool g_cq;
#define SCRATCH_BLOCK (8u << 20)
enum scratch_kind { SCRATCH_HOST, SCRATCH_DEVICE, SCRATCH_TEXELS };
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; VkDeviceSize size, used;unsigned idle; enum scratch_kind kind;int touched; } scratch_blk;
static uint64_t g_scratch_live,g_scratch_peak,g_scratch_released;
void vk_scratch_stats(uint64_t *live,uint64_t *peak,uint64_t *released){*live=__atomic_load_n(&g_scratch_live,__ATOMIC_RELAXED);*peak=__atomic_load_n(&g_scratch_peak,__ATOMIC_RELAXED);*released=__atomic_load_n(&g_scratch_released,__ATOMIC_RELAXED);}
static VkDeviceSize scratch_block_size(void){static VkDeviceSize size;if(!size){const char *e=getenv("DM_VK_SCRATCH_MB");size=e && atoi(e)>0?(VkDeviceSize)atoi(e)<<20:SCRATCH_BLOCK;}return size;}
typedef struct { int kind; void *a; void *b; } dfree_t;   // 0 buffer+memory, 1 image+memory, 2 view
typedef struct occ_epoch occ_epoch;
typedef struct { int kind; volatile uint32_t *val; uint32_t mode, v; uint64_t addr; uint32_t type; int q; occ_epoch *occ; uint64_t ticket, pool_serial; } post_op;
struct vksub {
    VkCommandPool pool; VkCommandBuffer up, main; int up_used;
    VkCommandBuffer isos[MAIN_CBS], ordered[MAIN_CBS];
    int niso_alloc, niso_used, nregular_used, in_iso;
    uint64_t iso_retired,iso_uses[MAIN_CBS],iso_last_fence[MAIN_CBS];
    uint64_t iso_first_frame[MAIN_CBS],iso_last_frame[MAIN_CBS];
    VkCommandBuffer mains[MAIN_CBS]; int nmain_alloc, nmain_used, cb_err;
    VkCommandBuffer ups[MAIN_CBS]; int nup_alloc, nup_used; int nmain_sent;   // upload command buffers in order (one per part sent early), main buffers already submitted   // the submission's main command buffers in order (vk_cmd_split); main = the one being recorded
    int timestamp_started_early;
    uint64_t compile_wait_ns;
    uint64_t trace_begin_ns, trace_first_submit_ns;
    uint64_t hitch_begin, hitch_lock, hitch_compact, hitch_recycle, hitch_replay, hitch_mp_calls, hitch_mp_ns, hitch_cpu;
    uint64_t fence;   // the fence this slot last committed with (0 = never)
    int ncq;          // timestamp counter queries used in this submission (g_cq)
    VkQueryPool oq; uint32_t noq,occ_highwater;int occ_ready;
    scratch_blk *blk; int nblk, capblk;
    VkDescriptorPool *dp; int ndp, capdp, dp_cur;
    uint32_t dp_used[9], dp_sets; int dp_counted; int no_ts;   // what pool dp_cur has given out (vk_alloc_set)
    dfree_t *df; int ndf, capdf;
    post_op *post; int npost, cappost;
    struct { uint64_t lo, hi; } gw[64]; int ngw;   // GPU writes into pool memory in this submission (sub_gpu_wrote), for pools_copy_back: nearby ones merged, and once full each joins the nearest
    VkDescriptorBufferInfo gmem_map; uint32_t gmem_gen; uint64_t gmem_mapping;
    unsigned gmem_count; int gmem_valid,gmem_coherent;
    nvn_sparse_gpu_range *gmem_sparse_writes;
    size_t ngmem_sparse_writes, capgmem_sparse_writes;
    const uint32_t **gmem_logs; unsigned ngmem_logs, capgmem_logs;
};
enum { GW_SUB = 64 };
static uint64_t g_cb_bytes, g_cb_ns; static int g_cb_full;   // pools_copy_back's totals (its line every 300 submissions)
static vksub_t g_slot[MAX_SUBMISSION_SLOTS]; static int g_cur = -1; uint64_t g_cmd_gen;   // g_cmd_gen: main command buffers begun (gfx_vk_exec.c bind cache)
static void pools_copy_back(const struct vksub *s) {
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    // DM_VK_COPYBACK_RANGES=1: a copied pool takes back only what this submission's GPU work touched - a pool with a recorded write comes back whole,
    // a pool without one not at all. Whole pools were the SM-X230's 525 MB and 514 ms before every submission (frame 583 ms, GPU 1.5 ms); the pools the
    // submission does write are few and small. Whole and not the recorded ranges, so that a write inside a touched pool that no layer reported
    // (sub_gpu_wrote) still reaches the guest. 0 (the default): every copied pool in full, as before
    static int ranges = -1; if (ranges < 0) { const char *e = getenv("DM_VK_COPYBACK_RANGES"); ranges = e && atoi(e); }
    uint64_t copied = 0; int full = 0;
    pthread_rwlock_rdlock(&g_pool_mu);
    for (int i = 0; i < g_npool; i++) { vkpool_t *p = g_pool[i]; if (!p->shadow || !p->synced) continue;
        int cached = !(p->flags & 0x2);
        if (cached && !ranges) { memcpy((void *)(uintptr_t)p->lo, p->shadow, p->hi - p->lo); copied += p->hi - p->lo; full++; continue; }
        int touched = 0;
        for (int k = 0; k < s->ngw && !touched; k++) touched = s->gw[k].lo < p->hi && p->lo < s->gw[k].hi;
        if (cached && ranges) {   // whole, if this submission wrote any of it
            if (!touched) continue;
            memcpy((void *)(uintptr_t)p->lo, p->shadow, p->hi - p->lo); copied += p->hi - p->lo; full++; continue;
        }
        // a CPU-uncached pool: only the recorded ranges (Unicorn Overlord copied 860 MB back after every submission otherwise)
        for (int k = 0; k < s->ngw; k++) { uint64_t lo = s->gw[k].lo > p->lo ? s->gw[k].lo : p->lo, hi = s->gw[k].hi < p->hi ? s->gw[k].hi : p->hi;
            if (lo < hi) { memcpy((void *)(uintptr_t)lo, p->shadow + (lo - p->lo), hi - lo); copied += hi - lo; } } }
    pthread_rwlock_unlock(&g_pool_mu);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    static uint64_t n, pb, pns, pf;
    g_cb_bytes += copied; g_cb_ns += (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec)); g_cb_full += full;
    if (++n % 300 == 0) { double n2 = 300.0;
        VKLOG("copied pools: back-copied %.1f MB and %.1f ms per submission (%s), %llu whole pools written by the GPU", (g_cb_bytes - pb) / 1048576.0 / n2, (g_cb_ns - pns) / 1e6 / n2,
              ranges ? "pools the GPU wrote" : "every copied pool", (unsigned long long)(g_cb_full - pf));
        pb = g_cb_bytes; pns = g_cb_ns; pf = g_cb_full; }
}
static VkCommandBuffer g_slot_main_cb(void) { return g_slot[g_cur].main; }
// DM_VK_PASS_TIMES=1: a timestamp before and after every render pass (the replay's per-frame line then lists the passes that cost the most GPU time)
enum { PASSQ = 128 };   // passes timed per submission
static VkQueryPool g_pq;
typedef struct { uint32_t w, h, fmt, draws, fidx, scissor_divisor; uint64_t compute, first[3], sequence; } pass_meta;   // fidx: legacy positional bucket; first/sequence retain actual shader identity
enum { FPASSQ = 512 }; static int g_fpass;   // passes of the frame so far
static unsigned g_pass_stride, g_pass_phase = 1;
static int g_pass_selected, g_pass_steps;
void vk_pass_frame(void) {
    g_fpass = 0;
    if (g_pq) {   // Rotate the sampled positions independently of periodic passes, such as cubemap refreshes.
        g_pass_phase ^= g_pass_phase << 13;
        g_pass_phase ^= g_pass_phase >> 17;
        g_pass_phase ^= g_pass_phase << 5;
    }
}
static pass_meta g_pmeta[MAX_SUBMISSION_SLOTS][PASSQ]; static int g_npass[MAX_SUBMISSION_SLOTS];
static double g_pacc[FPASSQ]; static uint32_t g_pcnt[FPASSQ]; static pass_meta g_plast[FPASSQ]; static int g_pmax;   // by the pass's place in its frame (the completion thread adds)
static uint64_t g_pass_seen, g_pass_read;
static pthread_mutex_t g_pass_stats_mu=PTHREAD_MUTEX_INITIALIZER;
#include "gfx_vk_pass_keys.inc"
static void step_ts(int end, uint32_t w, uint32_t h, uint32_t fmt, uint32_t draws, uint64_t compute, uint32_t scissor_divisor) {
    if (!g_pass_stride || g_cur < 0) return;
    int *n = &g_npass[g_cur], ordinal = g_fpass;
    if (end) { g_fpass++; g_pass_steps++; }
    else g_pass_selected = *n < PASSQ && (unsigned)ordinal % g_pass_stride == g_pass_phase % g_pass_stride;
    if (!g_pass_selected) return;
    vkCmdWriteTimestamp(g_slot_main_cb(), end ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_pq, (uint32_t)(g_cur * PASSQ * 2 + *n * 2 + end));
    if (end) { pass_meta *m=&g_pmeta[g_cur][*n];*m=(pass_meta){.w=w,.h=h,.fmt=fmt,.draws=draws,.fidx=(uint32_t)(ordinal < FPASSQ - 1 ? ordinal : FPASSQ - 1),.compute=compute,.scissor_divisor=scissor_divisor};
        if(!compute){memcpy(m->first,g_pass_first,sizeof m->first);m->sequence=g_pass_sequence;}(*n)++; g_pass_selected = 0; }
}
void vk_pass_ts(int end, uint32_t w, uint32_t h, uint32_t fmt, uint32_t draws, uint32_t scissor_divisor) {
    step_ts(end,w,h,fmt,draws,0,scissor_divisor);
    if (!end && g_pass_selected) { memset(g_pass_first, 0, sizeof g_pass_first); memset(g_pass_previous, 0, sizeof g_pass_previous); g_pass_sequence = 0; }
}
void vk_compute_ts(int end, uint64_t key, uint32_t x, uint32_t y, uint32_t z) { step_ts(end,x,y,z,0,key,0); }
void vk_pass_report(void) {   // the most expensive passes since the last report, then the counters start again
    if (!g_pq) return;
    pthread_mutex_lock(&g_pass_stats_mu);
    if (!g_pass_seen) { pthread_mutex_unlock(&g_pass_stats_mu); return; }
    VKLOG("pass timing coverage: %llu sampled of %llu steps", (unsigned long long)g_pass_read, (unsigned long long)g_pass_seen);
    g_pass_read = g_pass_seen = 0;
    static int idx[FPASSQ]; int m = g_pmax; for (int i = 0; i < m; i++) idx[i] = i;
    for (int i = 0; i < m; i++) for (int j = i + 1; j < m; j++) if (g_pcnt[idx[j]] && (!g_pcnt[idx[i]] || g_pacc[idx[j]] / g_pcnt[idx[j]] > g_pacc[idx[i]] / g_pcnt[idx[i]])) { int t = idx[i]; idx[i] = idx[j]; idx[j] = t; }
    double tot = 0; for (int i = 0; i < m; i++) if (g_pcnt[i]) tot += g_pacc[i] / g_pcnt[i];
    char b[2000]; int o = snprintf(b, sizeof b, "steps by GPU time (%d positions, %.2f ms summed position averages):", m, tot);
    for (int i = 0; i < m && i < 16 && o < (int)sizeof b - 130; i++) { int k = idx[i]; if (!g_pcnt[k]) continue;
        if(g_plast[k].compute)o+=snprintf(b+o,sizeof b-(size_t)o," #%d CS %016llx %.2f ms (%ux%ux%u groups);",k,(unsigned long long)g_plast[k].compute,g_pacc[k]/g_pcnt[k],g_plast[k].w,g_plast[k].h,g_plast[k].fmt);
        else o += snprintf(b + o, sizeof b - (size_t)o, " #%d %.2f ms (%ux%u fmt %u, %u draws over %u px wide);", k, g_pacc[k] / g_pcnt[k], g_plast[k].w, g_plast[k].h, g_plast[k].fmt, g_plast[k].draws & 0xffff, g_plast[k].draws >> 16); }
    { extern uint64_t g_nvn_discards[2]; static uint64_t pd0, pd1; o += snprintf(b + o, sizeof b - (size_t)o, " discards since: colour %llu, depth %llu", (unsigned long long)(g_nvn_discards[0] - pd0), (unsigned long long)(g_nvn_discards[1] - pd1)); pd0 = g_nvn_discards[0]; pd1 = g_nvn_discards[1]; }
    VKLOG("%s", b);
    pass_keys_report();
    memset(g_pacc, 0, sizeof g_pacc); memset(g_pcnt, 0, sizeof g_pcnt); g_pmax = 0;
    pthread_mutex_unlock(&g_pass_stats_mu);
}
// one submission at a time: the game's (hle_nvn.c holds its own lock around them) and the backend's own (texel readback, present)
static pthread_mutex_t g_sub_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_fence;   // fence of the last commit
static VkSemaphore g_timeline;
static pthread_mutex_t g_done_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_done_cv = PTHREAD_COND_INITIALIZER;
static uint64_t g_done;
static void slots_init(void) {
    VkSemaphoreTypeCreateInfo ti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, 0};
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ti};
    VKCHK(vkCreateSemaphore(V.dev, &si, NULL, &g_timeline));
    const int slots = submission_slots();
    VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 2 * slots};
    if (V.props.limits.timestampComputeAndGraphics && vkCreateQueryPool(V.dev, &qi, NULL, &g_tsq)) g_tsq = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo cqi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, slots * CQ};
    if (!g_tsq || vkCreateQueryPool(V.dev, &cqi, NULL, &g_cq)) g_cq = VK_NULL_HANDLE;
    { const char *e = getenv("DM_VK_PASS_TIMES"); if (e && atoi(e)) { VkQueryPoolCreateInfo pq = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, slots * PASSQ * 2}; if (vkCreateQueryPool(V.dev, &pq, NULL, &g_pq)) g_pq = VK_NULL_HANDLE; } }
    for (int i = 0; i < slots; i++) {
        // not TRANSIENT, and reset by command buffer (see slot_recycle)
        VkCommandPoolCreateInfo ci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, V.qf};
        VKCHK(vkCreateCommandPool(V.dev, &ci, NULL, &g_slot[i].pool));
        VkCommandBuffer cb[2]; VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g_slot[i].pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2};
        VKCHK(vkAllocateCommandBuffers(V.dev, &ai, cb)); g_slot[i].up = g_slot[i].ups[0] = cb[0]; g_slot[i].main = g_slot[i].mains[0] = cb[1]; g_slot[i].nmain_alloc = 1; g_slot[i].nup_alloc = 1;
    }
}
uint64_t vk_fence_done(void) { return __atomic_load_n(&g_done, __ATOMIC_ACQUIRE); }   // written under g_done_mu (for the waiters) with a release store
static void report_fence_wait(const char *phase, uint64_t fence, uint64_t begin) {
    if (!begin) return;
    uint64_t end = vk_monotonic_ns();
    if (end - begin >= g_submit_hitch_ns)
        DM_REPORT_LOG("[fence wait] phase=%s fence=%llu tid=%d begin_ns=%llu end_ns=%llu ms=%.3f",
            phase, (unsigned long long)fence, (int)gettid(), (unsigned long long)begin,
            (unsigned long long)end, (end - begin) / 1e6);
}
static void wait_fence(uint64_t f) {
    if (!f) return;
    VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &g_timeline, &f};
    uint64_t start = g_submit_hitch_ns ? vk_monotonic_ns() : 0;
    vkWaitSemaphores(V.dev, &wi, UINT64_MAX);
    report_fence_wait("timeline", f, start);
}
// The slot's command buffers are reset on the completion thread once its submission is done (completion_main), not when the replay begins them again: an
// implicit reset at vkBeginCommandBuffer took 7% of Xenoblade Chronicles 3's replay thread at a submission's start and more at every part (its battles
// replay ~3,000 draws a frame on a thread that is the frame's limit). The slot is then taken only after the completion thread has passed it (mtl_wait, g_done)
// rather than as soon as the GPU has. DM_VK_X_NOPRERESET=1 (start-up): reset as they are begun
static int g_prereset = -1;
int mtl_wait(uint64_t fence, uint64_t timeout_ns);
int g_x_ring;   // DM_VK_X_RING (read in x_read, gfx_vk_exec.c)
static void slot_recycle(vksub_t *s) {   // the GPU has passed this slot's last submission: free what it held, rewind its allocators
    if (g_prereset < 0) { const char *e = getenv("DM_VK_X_NOPRERESET"); g_prereset = !(e && atoi(e)); }
    if (g_prereset || s->oq) mtl_wait(s->fence, ~0ull); else wait_fence(s->fence);
    for (int i = 0; i < s->ndf; i++) {
        dfree_t *d = &s->df[i];
        if (d->kind == 0) { vkDestroyBuffer(V.dev, (VkBuffer)d->a, NULL); if (d->b) vk_memory_free(V.dev, (VkDeviceMemory)d->b, NULL); }
        else if (d->kind == 1) { vkDestroyImage(V.dev, (VkImage)d->a, NULL); if (d->b) vk_memory_free(V.dev, (VkDeviceMemory)d->b, NULL); }
        else if (d->kind == 4) { void img_sub_free_(void *); vkDestroyImage(V.dev, (VkImage)d->a, NULL); img_sub_free_(d->b); }
        else if (d->kind == 2) vkDestroyImageView(V.dev, (VkImageView)d->a, NULL);
        else if (d->kind == 3) vkDestroyBufferView(V.dev, (VkBufferView)d->a, NULL);
    }
    s->ndf = 0;
    int kept=0;unsigned idle_small=0;uint64_t reclaimed=0;VkDeviceSize base=scratch_block_size();
    for(int i=0;i<s->nblk;i++){
        scratch_blk b=s->blk[i];if(b.touched)b.idle=0;else if(b.idle<3)b.idle++;
        int release=b.idle>=3 && (b.size>base || idle_small>=2);
        if(release){if(b.p)vkUnmapMemory(V.dev,b.m);vkDestroyBuffer(V.dev,b.b,NULL);vk_memory_free(V.dev,b.m,NULL);reclaimed+=b.size;}
        else{if(!b.touched && b.size<=base)idle_small++;b.used=0;b.touched=0;s->blk[kept++]=b;}
    }
    s->nblk=kept;if(reclaimed){__atomic_sub_fetch(&g_scratch_live,reclaimed,__ATOMIC_RELAXED);__atomic_add_fetch(&g_scratch_released,reclaimed,__ATOMIC_RELAXED);
        if(reclaimed>=(32u<<20))VKLOG("scratch cache: released %.2f MiB after completed idle submissions",reclaimed/1048576.0);}
    for (int i = 0; i < s->ndp; i++) vkResetDescriptorPool(V.dev, s->dp[i], 0);
    s->dp_cur = 0; s->dp_counted = -1;
    // The pool is not reset: each command buffer is reset as it is begun again (the pool allows it). A reset of the transient pool made Adreno's driver free the
    // command memory and map it again as the next submission grew (ioctl, mmap and munmap): in Xenoblade Chronicles 3's battles the submission's start took 21%
    // of the replay thread, now 9%, and frames went from about 42 to 38 ms
}
static vksub_t *cur(void) { if (g_cur < 0) die("[vk] no open submission"); return &g_slot[g_cur]; }
int vk_sub_open(void) { return g_cur >= 0; }
// A host pipeline wait can inflate the GPU span only after its first timestamp was submitted.
uint64_t vk_pace_compile_start(void) {
    return g_pace_track_compile && g_cur >= 0 && cur()->timestamp_started_early ? vk_monotonic_ns() : 0;
}
void vk_pace_compile_end(uint64_t start) { cur()->compile_wait_ns += vk_monotonic_ns() - start; }
// A long submission is recorded into several command buffers, submitted together in order: Adreno's driver refuses a command buffer past some size at
// vkEndCommandBuffer (VK_ERROR_OUT_OF_HOST_MEMORY), which NEO's handheld frames reached at about the 712th draw. The caller has ended the render pass.
#include "gfx_vk_isolate_primary.inc"
void vk_cmd_split(void) {
    vksub_t *s = cur(); if (s->nmain_used == MAIN_CBS || s->nup_used == MAIN_CBS) return;
    if (vkEndCommandBuffer(s->main) < 0) { s->cb_err = 1; static int n; if (n++ < 3) VKLOG("[RED] a part of a long submission was refused at its end (part %d)", s->nmain_used); }
    // what is recorded so far goes to the GPU now, as a submission of its own (with its uploads first): Adreno refuses a single submission past about
    // 700 draws (NEO's handheld frames: VK_ERROR_OUT_OF_HOST_MEMORY at vkEndCommandBuffer whatever the draws were, and in one command buffer or several)
    const char *se = getenv("DM_VK_SUBMIT_SPLIT"); int send = !(se && !atoi(se));   // on unless DM_VK_SUBMIT_SPLIT=0
    if (send && !s->cb_err) {
        VkCommandBuffer cbs[1 + MAIN_CBS]; uint32_t n = 0;
        if (s->up_used) { vk_img_barrier_all(s->up); if (vkEndCommandBuffer(s->up) < 0) s->cb_err = 1; cbs[n++] = s->up; }
        for (int i=s->nmain_sent;i<s->nmain_used;i++) cbs[n++] = s->ordered[i];
        if (!s->cb_err) {
            VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, n, cbs, 0, NULL};
            pthread_mutex_lock(&g_vk_queue_mu);
            if (s->trace_begin_ns && !s->trace_first_submit_ns) s->trace_first_submit_ns = vk_monotonic_ns();
            VkResult r = vkQueueSubmit(V.q, 1, &si, VK_NULL_HANDLE); pthread_mutex_unlock(&g_vk_queue_mu);
            if (r) { vk_report_failed_submit(r); die("[vk] vkQueueSubmit (part): %d (device lost?)", r); }
            { static int n; if (n++ < 3) VKLOG("a long submission: part %d sent early", s->nmain_used); }
            s->timestamp_started_early = g_tsq != VK_NULL_HANDLE;
            s->nmain_sent = s->nmain_used;
            if (s->up_used) {   // the next part records its uploads into a fresh upload buffer
                if (s->nup_used == s->nup_alloc) { VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, s->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
                    VKCHK(vkAllocateCommandBuffers(V.dev, &ai, &s->ups[s->nup_alloc])); s->nup_alloc++; }
                s->up = s->ups[s->nup_used++]; s->up_used = 0;
            }
        }
    }
    isolate_begin_part(s,0);
}   // outside a submission nothing may be recorded (present, a pool finalized between frames)
VkCommandBuffer vk_cmd(void) { return cur()->main; }
void vk_cmd_sync_host(void) {   // caller has ended its pass and landed deferred buffer writes
    vksub_t *s=cur();if(s->cb_err)die("[RED] cannot read indirect arguments from a refused command buffer");
    VkMemoryBarrier barrier={VK_STRUCTURE_TYPE_MEMORY_BARRIER,NULL,VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(s->main,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,NULL,0,NULL);
    VKCHK(vkEndCommandBuffer(s->main));
    if(s->up_used){vk_img_barrier_all(s->up);VKCHK(vkEndCommandBuffer(s->up));}
    VkCommandBuffer buffers[MAIN_CBS+1];uint32_t count=0;if(s->up_used)buffers[count++]=s->up;
    for(int i=s->nmain_sent;i<s->nmain_used;i++)buffers[count++]=s->ordered[i];
    VkSubmitInfo submit={VK_STRUCTURE_TYPE_SUBMIT_INFO,NULL,0,NULL,NULL,count,buffers};
    // Wait for this submission's fence (it covers all earlier work on the queue) outside the queue lock, so the present and image-file
    // threads can submit meanwhile; DM_VK_HOST_SYNC=idle (start-up, A/B) holds the lock through vkQueueWaitIdle as before. Taken from
    // OoT's private benchmark host (OOT_FENCE_SYNC_HOST), where this sync runs once a frame or more
    static int idle=-1;static VkFence fence;
    if(idle<0){const char *e=getenv("DM_VK_HOST_SYNC");idle=e && !strcmp(e,"idle");
        if(!idle){VkFenceCreateInfo ci={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VKCHK(vkCreateFence(V.dev,&ci,NULL,&fence));}}
    if(fence)VKCHK(vkResetFences(V.dev,1,&fence));
    uint64_t wait_begin = g_submit_hitch_ns ? vk_monotonic_ns() : 0;
    pthread_mutex_lock(&g_vk_queue_mu);
    uint64_t queue_locked = wait_begin ? vk_monotonic_ns() : 0;
    if (s->trace_begin_ns && !s->trace_first_submit_ns) s->trace_first_submit_ns = vk_monotonic_ns();
    VkResult result=vkQueueSubmit(V.q,1,&submit,fence);
    uint64_t submitted = wait_begin ? vk_monotonic_ns() : 0;
    if(idle && result==VK_SUCCESS)result=vkQueueWaitIdle(V.q);pthread_mutex_unlock(&g_vk_queue_mu);
    if(!idle && result==VK_SUCCESS)result=vkWaitForFences(V.dev,1,&fence,VK_TRUE,UINT64_MAX);
    if (wait_begin) {
        uint64_t end = vk_monotonic_ns();
        if (end - wait_begin >= g_submit_hitch_ns)
            DM_REPORT_LOG("[replay host wait] fence=%llu tid=%d begin_ns=%llu end_ns=%llu queue_ms=%.3f submit_ms=%.3f wait_ms=%.3f",
                (unsigned long long)(g_fence + 1), (int)gettid(), (unsigned long long)wait_begin, (unsigned long long)end,
                (queue_locked - wait_begin) / 1e6, (submitted - queue_locked) / 1e6, (end - submitted) / 1e6);
    }
    if(result!=VK_SUCCESS){vk_report_failed_submit(result);die("[vk] host synchronization failed: %d",result);}
    s->timestamp_started_early = g_tsq != VK_NULL_HANDLE;
    // Reuse the completed current command buffers, so repeated indirect spill
    // dispatches do not consume the finite list of early-submission parts.
    VKCHK(vkResetCommandBuffer(s->main,0));if(s->up_used)VKCHK(vkResetCommandBuffer(s->up,0));
    s->nmain_sent=s->nmain_used-1;s->up_used=0;
    VkCommandBufferBeginInfo begin={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,NULL,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VKCHK(vkBeginCommandBuffer(s->main,&begin));g_cmd_gen++;
}
int vk_cmd_parts_left(void) { vksub_t *s = cur(); return MAIN_CBS - (s->nmain_used > s->nup_used ? s->nmain_used : s->nup_used); }   // parts vk_cmd_split can still begin (gfx_vk_exec.c pass splits)
uint64_t g_up_gen;   // upload command buffers begun (gfx_vk_tex.c lin_copy: once per upload buffer)
VkCommandBuffer vk_upload_cmd(void) {
    vksub_t *s = cur();
    if (!s->up_used) { VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT}; VKCHK(vkBeginCommandBuffer(s->up, &bi)); s->up_used = 1; g_up_gen++;
        // after the draws of earlier submissions: an upload rewrites a texture they may still sample when two pictures are in flight (DM_NVN_SYNC_LAG)
        vk_img_barrier_all(s->up); }
    return s->up;
}
static scratch_blk *scratch_take(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off, enum scratch_kind kind) {
    vksub_t *s = cur(); if (!align) align = 16;
    VkDeviceSize blk = kind == SCRATCH_TEXELS ? (64u << 10) : scratch_block_size();
    int gpu_only = kind != SCRATCH_HOST;
    for (int i = 0; i < s->nblk; i++) {
        scratch_blk *b = &s->blk[i]; VkDeviceSize o = (b->used + align - 1) & ~(align - 1);
        if (b->kind != kind) continue;
        // A tiny uniform must not keep an otherwise idle loading-sized buffer
        // alive. Ordinary requests use the bounded base-sized blocks instead.
        if(n<=blk && b->size>blk)continue;
        if (o + n <= b->size) { b->used = o + n; b->touched = 1; *buf = b->b; *off = o; return b; }
    }
    if (s->nblk == s->capblk) { s->capblk = s->capblk ? 2 * s->capblk : 8; s->blk = realloc(s->blk, s->capblk * sizeof *s->blk); }
    scratch_blk *b = &s->blk[s->nblk++]; memset(b, 0, sizeof *b);
    b->kind = kind;
    b->size = n > blk ? (n + 0xffff) & ~0xffffull : blk;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, b->size, POOL_USAGE, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &b->b));
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(V.dev, b->b, &req);
    VkMemoryAllocateFlagsInfo address_flags={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,NULL,V.has_bda?VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT:0};
    VkMemoryPropertyFlags required = gpu_only ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT :
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t memory_type = vk_mem_type(req.memoryTypeBits, required, 0);
    if (gpu_only && memory_type == UINT32_MAX) memory_type = vk_mem_type(req.memoryTypeBits, 0, 0);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &address_flags, req.size, memory_type};
    VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &b->m)); VKCHK(vkBindBufferMemory(V.dev, b->b, b->m, 0));
    if (!gpu_only) { void *m; VKCHK(vkMapMemory(V.dev, b->m, 0, VK_WHOLE_SIZE, 0, &m)); b->p = m; }
    uint64_t live=__atomic_add_fetch(&g_scratch_live,b->size,__ATOMIC_RELAXED),peak=__atomic_load_n(&g_scratch_peak,__ATOMIC_RELAXED);
    while(peak<live && !__atomic_compare_exchange_n(&g_scratch_peak,&peak,live,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)){}
    b->used = n; b->touched = 1; *buf = b->b; *off = 0; return b;
}
void *vk_scratch(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off) {
    scratch_blk *b = scratch_take(n, align, buf, off, SCRATCH_HOST);
    return b->p + *off;
}
void vk_scratch_gpu(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off) {
    scratch_take(n, align, buf, off, SCRATCH_DEVICE);
}
void vk_scratch_texels(VkDeviceSize n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off) {
    scratch_take(n, align, buf, off, SCRATCH_TEXELS);
}
void vk_scratch_gpu_rewind(void) {
    vksub_t *s = cur();
    for (int i = 0; i < s->nblk; i++) if (s->blk[i].kind == SCRATCH_DEVICE) s->blk[i].used = 0;
}
const void *vk_scratch_read(VkBuffer buf, VkDeviceSize off, VkDeviceSize n) {
    vksub_t *s = cur();
    for (int i = 0; i < s->nblk; i++) {
        const scratch_blk *b = &s->blk[i];
        if (b->p && b->b == buf && off <= b->used && n <= b->used - off) return b->p + off;
    }
    return NULL;
}
static void df_add(int kind, void *a, void *b) {
    if (g_cur < 0) {   // outside a submission (a pool finalized between frames): after everything submitted so far
        wait_fence(g_fence);
        if (kind == 0) { vkDestroyBuffer(V.dev, (VkBuffer)a, NULL); if (b) vk_memory_free(V.dev, (VkDeviceMemory)b, NULL); }
        else if (kind == 1) { vkDestroyImage(V.dev, (VkImage)a, NULL); if (b) vk_memory_free(V.dev, (VkDeviceMemory)b, NULL); }
        else if (kind == 4) { void img_sub_free_(void *); vkDestroyImage(V.dev, (VkImage)a, NULL); img_sub_free_(b); }
        else if (kind == 2) vkDestroyImageView(V.dev, (VkImageView)a, NULL);
        else vkDestroyBufferView(V.dev, (VkBufferView)a, NULL);
        return;
    }
    vksub_t *s = cur(); if (s->ndf == s->capdf) { s->capdf = s->capdf ? 2 * s->capdf : 64; s->df = realloc(s->df, s->capdf * sizeof *s->df); }
    s->df[s->ndf++] = (dfree_t){kind, a, b};
}
void vk_deferred_memory_stats(uint64_t *ready,uint64_t *pending,uint64_t *objects){
    *ready=*pending=*objects=0;uint64_t done=vk_fence_done();
    for(int slot=0;slot<submission_slots();slot++){vksub_t *s=&g_slot[slot];
        for(int i=0;i<s->ndf;i++){dfree_t *d=&s->df[i];(*objects)++;
            if((d->kind==0 || d->kind==1) && d->b){uint64_t bytes=vk_memory_size((VkDeviceMemory)d->b);
                if(slot!=g_cur && s->fence<=done)*ready+=bytes;else *pending+=bytes;}
        }
    }
}
// Image memory. Small images share blocks: each allocation the driver makes is a mapping of the process (Adreno maps them all), and a game with thousands of textures
// ran towards the kernel's per-process mapping limit (Xenoblade Chronicles 3: about 9,400 driver mappings in its first area, 2,216 of them 172 KB). Images up to
// IMG_SLOT_MAX take a slot of a block (64 slots, 2 MB to IMG_BLOCK bytes), in size classes 2^(k/2) x 4 KB apart (a slot is at most 41% larger than the image); larger ones, or
// ones that need more than 4 KB alignment, get memory of their own
enum { IMG_CLASSES = 18, IMG_BLOCK = 32 << 20 };
#define IMG_SLOT_MAX ((VkDeviceSize)2 << 20)
typedef struct imgblk { VkDeviceMemory m; uint32_t type, cls, nslot, nfree; uint64_t bits[128]; struct imgblk *next; } imgblk;   // bits: 1 = slot free
typedef struct { imgblk *b; uint32_t slot, pages; } imgsub;   // pages: a run of 4 KB pages (gfx_vk_image_pages.inc), not a slot
static imgblk *g_imgblk[IMG_CLASSES]; static pthread_mutex_t g_imgblk_mu = PTHREAD_MUTEX_INITIALIZER;
static VkDeviceSize img_class_size(int c) { return (c & 1 ? 6144ull : 4096ull) << (c >> 1); }   // 4K, 6K, 8K, 12K, 16K, 24K, ... 2M
#include "gfx_vk_image_pages.inc"
void vk_image_heap_stats(uint64_t *reserved,uint64_t *occupied,uint64_t *empty){
    *reserved=*occupied=*empty=0;pthread_mutex_lock(&g_imgblk_mu);
    for(int c=0;c<IMG_CLASSES;c++)for(imgblk *b=g_imgblk[c];b;b=b->next){uint64_t size=img_class_size(c);*reserved+=size*b->nslot;*occupied+=size*(b->nslot-b->nfree);if(b->nfree==b->nslot)*empty+=size*b->nslot;}
    for(imgblk *b=image_page_blocks;b;b=b->next){*reserved+=(uint64_t)b->nslot*IMAGE_PAGE_BYTES;*occupied+=(uint64_t)(b->nslot-b->nfree)*IMAGE_PAGE_BYTES;}
    pthread_mutex_unlock(&g_imgblk_mu);
}
VkDeviceMemory vk_image_memory(const VkMemoryRequirements *req, uint32_t type, VkDeviceSize *off, void **sub) {
    *off = 0; *sub = NULL;
    int c = 0; while (c < IMG_CLASSES && img_class_size(c) < req->size) c++;
    if (c == IMG_CLASSES || req->size > IMG_SLOT_MAX || req->alignment > 4096) {   // memory of its own
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req->size, type}; VkDeviceMemory m;
        return vk_memory_allocate(V.dev, &ai, NULL, &m) ? VK_NULL_HANDLE : m;
    }
    if (image_pages_enabled()) return image_page_memory(req, type, off, sub);
    pthread_mutex_lock(&g_imgblk_mu);
    uint32_t next_slots=4;imgblk *b = g_imgblk[c];
    while(b && (b->type!=type || !b->nfree)){if(b->type==type && b->nslot*2>next_slots)next_slots=b->nslot*2;b=b->next;}
    if (!b) {
        // Start small for a lightly populated size class; grow only when its
        // previous blocks fill. Sixty-four slots up front reserved tens of MB
        // for classes with only one or two live render targets.
        b = calloc(1, sizeof *b); b->type = type; b->cls = (uint32_t)c; VkDeviceSize bs = img_class_size(c) * next_slots; if (bs < (2 << 20)) bs = 2 << 20; if (bs > IMG_BLOCK) bs = IMG_BLOCK; b->nslot = (uint32_t)(bs / img_class_size(c));
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, (VkDeviceSize)b->nslot * img_class_size(c), type};
        if (vk_memory_allocate(V.dev, &ai, NULL, &b->m)) { pthread_mutex_unlock(&g_imgblk_mu); free(b); return VK_NULL_HANDLE; }
        for (uint32_t i = 0; i < b->nslot; i++) b->bits[i >> 6] |= 1ull << (i & 63);
        b->nfree = b->nslot; b->next = g_imgblk[c]; g_imgblk[c] = b;
    }
    uint32_t i = 0; while (!b->bits[i >> 6]) i += 64; i += (uint32_t)__builtin_ctzll(b->bits[i >> 6]);
    b->bits[i >> 6] &= ~(1ull << (i & 63)); b->nfree--;
    pthread_mutex_unlock(&g_imgblk_mu);
    imgsub *s = malloc(sizeof *s); s->b = b; s->slot = i; s->pages = 0; *sub = s; *off = (VkDeviceSize)i * img_class_size(c);
    return b->m;
}
static void img_sub_free(imgsub *s) {   // called only after the last GPU use has completed
    if (s->pages) { image_page_free(s); return; }
    pthread_mutex_lock(&g_imgblk_mu);imgblk *block=s->b;block->bits[s->slot>>6]|=1ull<<(s->slot&63);block->nfree++;
    if(block->nfree==block->nslot){
        int spare=0;for(imgblk *b=g_imgblk[block->cls];b;b=b->next)if(b!=block && b->type==block->type && b->nfree==b->nslot){spare=1;break;}
        if(spare){imgblk **at=&g_imgblk[block->cls];while(*at!=block)at=&(*at)->next;*at=block->next;vk_memory_free(V.dev,block->m,NULL);free(block);}
    }
    pthread_mutex_unlock(&g_imgblk_mu);free(s);
}
void vk_defer_free_buffer(VkBuffer b, VkDeviceMemory m) { df_add(0, (void *)b, (void *)m); }
void vk_defer_free_image_sub(VkImage i, void *sub) { df_add(4, (void *)i, sub); }
void img_sub_free_(void *s) { img_sub_free((imgsub *)s); }
void vk_free_completed_image(VkImage i,VkDeviceMemory m,void *sub){vkDestroyImage(V.dev,i,NULL);if(sub)img_sub_free((imgsub*)sub);else if(m)vk_memory_free(V.dev,m,NULL);}
void vk_defer_free_image(VkImage i, VkDeviceMemory m) { df_add(1, (void *)i, (void *)m); }
void vk_defer_free_view(VkImageView v) { df_add(2, (void *)v, NULL); }
void vk_defer_free_buffer_view(VkBufferView v) { df_add(3, (void *)v, NULL); }
// Descriptor pools: the allocator counts what each set takes and moves to a new pool before any count runs out. Adreno's driver does not refuse an
// allocation past a pool's sizes: it succeeds and the submission then fails as a whole at vkEndCommandBuffer (VK_ERROR_OUT_OF_HOST_MEMORY; NEO's
// handheld frames with 32-slot texture arrays crossed the old 8192 combined-sampler limit at about the 712th draw).
// Sampled images and samplers: a shadow texture-pool draw's set takes 256 of each (gfx_vk_shadow_pool.inc), so at 1024 a pool held 4 of them and slots
// keep their pools: Ocarina of Time's walk with 158 more shaders (64 of them shadow-pool) grew descriptor pools 66 MB -> 3,004 MB, 64 MB a pool on Adreno 840
// (DM_VK_MEMREPORT, tn34a); at 16384 a pool holds 64
enum { DP_SETS = 4096 };
static uint64_t g_descriptor_pools;
uint64_t vk_descriptor_pool_count(void){return __atomic_load_n(&g_descriptor_pools,__ATOMIC_RELAXED);}
static const uint32_t DP_CAP[9] = {[VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC] = 16384, [VK_DESCRIPTOR_TYPE_SAMPLER] = 16384, [VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER] = 65536, [VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE] = 16384,
    [VK_DESCRIPTOR_TYPE_STORAGE_IMAGE] = 2048, [VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER] = 4096, [VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER] = 2048,
    [VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER] = 32768, [VK_DESCRIPTOR_TYPE_STORAGE_BUFFER] = 4096};
static nvn_hmap g_dsl_need = {.klen = sizeof(VkDescriptorSetLayout)}; static pthread_mutex_t g_dsl_mu = PTHREAD_MUTEX_INITIALIZER;
void vk_dsl_register(VkDescriptorSetLayout l, const VkDescriptorSetLayoutBinding *b, uint32_t n) {   // what one set of this layout takes, by type
    uint32_t *need = calloc(9, sizeof *need);
    for (uint32_t i = 0; i < n; i++) if ((uint32_t)b[i].descriptorType < 9) need[b[i].descriptorType] += b[i].descriptorCount;
    pthread_mutex_lock(&g_dsl_mu); nvn_hm_put(&g_dsl_need, &l, need); pthread_mutex_unlock(&g_dsl_mu);
}
VkDescriptorSet vk_alloc_set(VkDescriptorSetLayout l) {
    vksub_t *s = cur();
    pthread_mutex_lock(&g_dsl_mu); const uint32_t *need = nvn_hm_get(&g_dsl_need, &l); pthread_mutex_unlock(&g_dsl_mu);
    for (;;) {
        if (s->dp_cur == s->ndp) {
            VkDescriptorPoolSize sz[9]; uint32_t nz = 0;
            for (int t = 0; t < 9; t++) if (DP_CAP[t]) sz[nz++] = (VkDescriptorPoolSize){(VkDescriptorType)t, DP_CAP[t]};
            VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, DP_SETS, nz, sz};
            if (s->ndp == s->capdp) { s->capdp = s->capdp ? 2 * s->capdp : 4; s->dp = realloc(s->dp, s->capdp * sizeof *s->dp); }
            VKCHK(vkCreateDescriptorPool(V.dev, &pi, NULL, &s->dp[s->ndp++]));
            __atomic_add_fetch(&g_descriptor_pools,1,__ATOMIC_RELAXED);
        }
        if (s->dp_cur != s->dp_counted) { memset(s->dp_used, 0, sizeof s->dp_used); s->dp_sets = 0; s->dp_counted = s->dp_cur; }
        int fits = s->dp_sets < DP_SETS;
        if (need) for (int t = 0; t < 9 && fits; t++) if (need[t] && s->dp_used[t] + need[t] > DP_CAP[t]) fits = 0;
        if (!fits) { s->dp_cur++; continue; }
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, s->dp[s->dp_cur], 1, &l};
        VkDescriptorSet set; VkResult r = vkAllocateDescriptorSets(V.dev, &ai, &set);
        if (r == VK_SUCCESS) { s->dp_sets++; if (need) for (int t = 0; t < 9; t++) s->dp_used[t] += need[t]; return set; }
        if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) die("[vk] vkAllocateDescriptorSets: %d", r);
        s->dp_cur++;
    }
}

// ---------------- submissions: begin, CPU-visible effects, commit ----------------
static void post(post_op o) { vksub_t *s = cur(); if (s->npost == s->cappost) { s->cappost = s->cappost ? 2 * s->cappost : 64; s->post = realloc(s->post, s->cappost * sizeof *s->post); } s->post[s->npost++] = o; }
#include "gfx_vk_occlusion.inc"
void mtl_init(void) { vk_init(); }

// The Metal backend warms the device and the shader map here, before the first submission and outside the graphics gate (nvn_mtl.h); the Vulkan
// backend's equivalent is the device itself, so it comes up before the gate rather than inside it. vk_init is idempotent -- submit_begin calls it too.
void mtl_prepare(void) { vk_init(); }

static unsigned vk_process_map_count(void) {
    FILE *maps = fopen("/proc/self/maps", "re");
    if (!maps) return 0;
    unsigned count = 0;
    char buffer[8192];
    size_t bytes;
    while ((bytes = fread(buffer, 1, sizeof buffer, maps)) != 0)
        for (size_t i = 0; i < bytes; ++i) count += buffer[i] == '\n';
    if (ferror(maps)) count = 0;
    fclose(maps);
    return count;
}

typedef struct { uint64_t at, calls; unsigned count; } vk_map_sample;
static pthread_once_t g_map_census_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_map_census_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_map_census_cv = PTHREAD_COND_INITIALIZER;
static int g_map_census_ready, g_map_census_pending, g_map_census_trace;
static unsigned long g_map_census_floor;
static uint64_t g_map_census_calls, g_map_census_valid_after;
static vk_map_sample g_map_sample;

static void *vk_map_census_main(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "dm map census");
    // The replay thread may be pinned to a single fast core. Let the census
    // run on the process's normal CPU set so it can run alongside replay.
    cpu_set_t allowed;
    if (!sched_getaffinity(getpid(), sizeof allowed, &allowed))
        sched_setaffinity(0, sizeof allowed, &allowed);
    for (;;) {
        pthread_mutex_lock(&g_map_census_mu);
        while (!g_map_census_pending) pthread_cond_wait(&g_map_census_cv, &g_map_census_mu);
        uint64_t calls = g_map_census_calls;
        int tracing = g_map_census_trace;
        unsigned long floor = g_map_census_floor;
        pthread_mutex_unlock(&g_map_census_mu);

        uint64_t start = vk_monotonic_ns();
        unsigned count = vk_process_map_count();
        uint64_t end = vk_monotonic_ns();
        pthread_mutex_lock(&g_map_census_mu);
        int accepted = start >= g_map_census_valid_after;
        if (accepted) g_map_sample = (vk_map_sample){start, calls, count};
        g_map_census_pending = 0;
        pthread_mutex_unlock(&g_map_census_mu);
        if (accepted && tracing)
            DM_REPORT_LOG("[dirty-maps] time_ns=%llu maps=%u floor=%lu census_ms=%.3f defer=%d",
                (unsigned long long)end, count, floor, (end - start) / 1e6, count && count < floor);
    }
    return NULL;
}

static void vk_map_census_start(void) {
    pthread_t thread;
    if (!pthread_create(&thread, NULL, vk_map_census_main, NULL)) {
        pthread_detach(thread);
        g_map_census_ready = 1;
    }
}

static void vk_map_census_request(uint64_t after_compaction, int tracing, unsigned long floor) {
    pthread_mutex_lock(&g_map_census_mu);
    if (after_compaction) {
        if (after_compaction > g_map_census_valid_after) g_map_census_valid_after = after_compaction;
        g_map_sample.at = 0;
    }
    if (!g_map_census_pending) {
        uint64_t calls, pages, ns;
        nvn_dirty_mp_stats(&calls, &pages, &ns);
        if (!g_map_sample.at || calls - g_map_sample.calls >= 4096 ||
            vk_monotonic_ns() - g_map_sample.at >= 250000000) {
            g_map_census_calls = calls;
            g_map_census_trace = tracing;
            g_map_census_floor = floor;
            g_map_census_pending = 1;
            pthread_cond_signal(&g_map_census_cv);
        }
    }
    pthread_mutex_unlock(&g_map_census_mu);
}

static int vk_compact_run(void) {
    return nvn_dirty_sliced() ? nvn_dirty_defrag_slice(vk_pool_remap_part_ro) : nvn_dirty_defrag(vk_pool_remap_ro);
}
static void vk_compact_report(int at_present, unsigned maps, int remapped, uint64_t begin, uint64_t end) {
    if (remapped || end - begin >= 1000000)
        DM_REPORT_LOG("[dirty-compact] phase=%s begin_ns=%llu end_ns=%llu maps=%u ranges=%d duration_ms=%.3f",
            at_present ? "present" : "submit", (unsigned long long)begin, (unsigned long long)end,
            maps, remapped, (end - begin) / 1e6);
}
int vk_compact_dirty_pools(int at_present) {
    const char *trace = getenv("DM_VK_DIRTY_COMPACT_TRACE");
    const char *floor_setting = getenv("DM_VK_DIRTY_MAP_FLOOR");
    int tracing = trace ? atoi(trace) : 0;
    unsigned long floor = floor_setting ? strtoul(floor_setting, NULL, 10) : 0;
    // Keep this opt-in and leave room for mappings made outside dirty tracking.
    if (floor > 24576) floor = 0;
    if (!floor && tracing != 1) {
        if (!tracing) return vk_compact_run();
        uint64_t begin = vk_monotonic_ns();
        int remapped = vk_compact_run();
        vk_compact_report(at_present, 0, remapped, begin, vk_monotonic_ns());
        return remapped;
    }

    pthread_once(&g_map_census_once, vk_map_census_start);
    if (!g_map_census_ready) return vk_compact_run();

    pthread_mutex_lock(&g_map_census_mu);
    uint64_t calls, pages, ns;
    nvn_dirty_mp_stats(&calls, &pages, &ns);
    vk_map_sample sample = g_map_sample;
    pthread_mutex_unlock(&g_map_census_mu);

    // A protection change can split a mapping at each end. Reuse a recent
    // census only while those changes still leave space below the floor. If the
    // worker falls behind, keep running maintenance on the regular cadence.
    uint64_t age = vk_monotonic_ns() - sample.at, new_calls = calls - sample.calls;
    int defer = sample.count && age < 750000000 && sample.count < floor && new_calls < (floor - sample.count) / 2;
    if (defer) {
        vk_map_census_request(0, tracing, floor);
        return 0;
    }

    uint64_t begin = vk_monotonic_ns();
    int remapped = vk_compact_run();
    uint64_t end = vk_monotonic_ns();
    // A maps read and the remap contend for the process mapping lock. Submit
    // new requests after compaction and discard any older in-flight samples.
    vk_map_census_request(remapped ? end : 0, tracing, floor);
    if (tracing) vk_compact_report(at_present, sample.count, remapped, begin, end);
    return remapped;
}

// DM_VK_X_PRESENT_SERIAL=<bits> (live, experiments on the order of the presenting thread's replay, the GPU and the game's other threads; the thread that last
// presented is the presenting thread). Ocarina of Time on the Y700 at three slots showed distant objects missing or moved for one frame in 34 of 559 recorded
// frames, and 0 of 1,815 at two slots (where every submission waits for the one two before it), at 54-58 ms a frame instead of 42.
// 1: its first submission after a present waits for the GPU to finish what was committed before that present (the wait OoT's host sync makes anyway, taken first).
//    Not the cure by itself: with 20 ms slept before each present (DM_TEST_PRESENT_LAG=1,20: the GPU idle when the frame starts) 46 of 989 frames were still bad.
// 2: each of its submissions waits for the GPU to finish the one it committed before (two slots' order for that thread alone).
// 4: a fence wait on any other thread also lasts until the presenting thread has presented the frame it is replaying (150 ms at most): the game's update
//    thread then writes nothing while that frame is replayed. Tells a game thread's write during the replay from a GPU write the replay reads too early
int g_x_present_serial; static uint64_t g_ps_fence; static pid_t g_ps_tid; static volatile int g_ps_busy;
void vk_present_serial_mark(void) { g_ps_busy = 0; if (g_x_present_serial) { g_ps_tid = gettid(); if (g_x_present_serial & 1) g_ps_fence = g_fence; } }
void mtl_sub_begin(void) {
    vk_init(); g_exec_serial++;
    if (g_ps_tid == gettid()) { uint64_t f = g_ps_fence; g_ps_fence = 0; g_ps_busy = g_x_present_serial & 4; wait_fence(f); }
    uint64_t hitch = g_submit_hitch_ns ? vk_monotonic_ns() : 0;
    pthread_mutex_lock(&g_sub_lock);
    uint64_t locked = hitch ? vk_monotonic_ns() : 0;
    // DM_VK_FENCE_TRACE=1: monotonic stage times from recording to CPU-visible completion.
    static int trace = -1;
    if (trace < 0) { const char *e = getenv("DM_VK_FENCE_TRACE"); trace = e && atoi(e); }
    uint64_t begin = trace ? vk_monotonic_ns() : 0;
    // A loading frame can protect tens of thousands of texture ranges before
    // another present. dma-buf VMAs do not merge after mprotect, so maintenance
    // must follow protection work, rather than wait for 300 presented frames.
    static uint64_t maintained;uint64_t calls,pages,ns;nvn_dirty_mp_stats(&calls,&pages,&ns);
    if (calls - maintained >= (nvn_dirty_sliced() ? 256u : 1024u)) {
        maintained = calls;
        int merged = vk_compact_dirty_pools(0);
        if (merged && !nvn_dirty_sliced()) VKLOG("dirty-page tracking: compacted %d pool mappings during submission", merged);
    }
    // the next slot of the ring (g_cur is -1 between submissions, so it cannot say where the ring is: every submission took slot 0 and waited in slot_recycle
    // for the one before to finish on the GPU, which kept the replay of a frame from overlapping the GPU work of the last)
    // DM_VK_X_RING=m (live, a measurement): only the first m slots are used, so how often a slot comes back can be changed in one session without the memory
    // or the start-up of another slot count
    static int next; g_cur=next;{int n=submission_slots();if(g_x_ring>1&&g_x_ring<n)n=g_x_ring;next=(next+1)%n;}vksub_t *s=&g_slot[g_cur];
    s->trace_begin_ns = begin; s->trace_first_submit_ns = 0;
    if (hitch) {
        s->hitch_begin = hitch;
        s->hitch_lock = locked;
        s->hitch_compact = vk_monotonic_ns();
        s->hitch_mp_calls = calls;
        s->hitch_mp_ns = ns;
    }
    slot_recycle(s);
    if (hitch) s->hitch_recycle = vk_monotonic_ns();
    s->iso_retired=s->fence; s->niso_used=0; s->nregular_used=1; s->in_iso=0;
    vk_memory_census();   // replay-thread snapshot: no concurrent image uploads
    s->npost = 0; s->up_used = 0; s->ngw = 0; s->gmem_valid=0; s->ngmem_logs=0;
    s->timestamp_started_early = 0; s->compile_wait_ns = 0;
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    s->main = s->ordered[0] = s->mains[0]; s->nmain_used = 1; s->cb_err = 0; s->up = s->ups[0]; s->nup_used = 1; s->nmain_sent = 0;
    VKCHK(vkBeginCommandBuffer(s->main, &bi)); g_cmd_gen++;
    // copied pools: what the game wrote before submitting goes into the GPU copy before any part of the submission can reach the GPU (DM_VK_CB_DRAWS sends
    // parts early; synced at the commit, those parts read the copy as the last submission left it), and only once no earlier submission still reads it
    pthread_rwlock_rdlock(&g_pool_mu); int shadow = 0; for (int i = 0; i < g_npool; i++) shadow |= g_pool[i]->shadow && __atomic_load_n(&g_pool[i]->gpu_used,__ATOMIC_ACQUIRE); pthread_rwlock_unlock(&g_pool_mu);
    g_shadow_pools = shadow;
    if (shadow) { mtl_wait(g_fence, ~0ull); vk_pools_sync(NULL); }   // (after the completion thread's copy-back of the last submission, not only its GPU work)
    if (g_tsq) { vkCmdResetQueryPool(s->main, g_tsq, 2 * (uint32_t)g_cur, 2); vkCmdWriteTimestamp(s->main, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_tsq, 2 * (uint32_t)g_cur); }
    if (g_cq) vkCmdResetQueryPool(s->main, g_cq, (uint32_t)g_cur * CQ, CQ);
    s->ncq = 0;
    occ_sub_begin(s);
    g_npass[g_cur] = g_pass_selected = g_pass_steps = 0;
    if (g_pq) {
        const char *e = getenv("DM_VK_PASS_STRIDE");
        int stride = e ? atoi(e) : 1;
        g_pass_stride = stride > 0 ? (unsigned)stride : 0;
        if (g_pass_stride) vkCmdResetQueryPool(s->main, g_pq, (uint32_t)(g_cur * PASSQ * 2), PASSQ * 2);
    }
    vk_exec_reset();
    if (hitch) {
        struct timespec cpu;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
        s->hitch_cpu = (uint64_t)cpu.tv_sec * 1000000000ull + cpu.tv_nsec;
        s->hitch_replay = vk_monotonic_ns();
    }
}
void mtl_sub_event(volatile uint32_t *val, uint32_t mode, uint32_t v) { post((post_op){.kind=1,.val=val,.mode=mode,.v=v,.q=-1}); }
void mtl_sub_counter(uint64_t addr, uint32_t type) {
    vksub_t *s = cur(); int q = -1;
    if (g_cq && (type == 0 || type == 0x10) && s->ncq < CQ) { q = g_cur * CQ + s->ncq++; vkCmdWriteTimestamp(vk_cmd(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_cq, (uint32_t)q); }
    post_op op={.kind=2,.addr=addr,.type=type,.q=q};
    if(vk_occ_enabled()){
        op.ticket=occ_register(addr,type,&op.pool_serial);
        if(type==NVN_COUNTER_TYPE_SAMPLES_PASSED)op.occ=occ_retain(g_occ_current);
    }
    post(op);
}
static VkMemoryBarrier2 full_barrier(void) {
    return (VkMemoryBarrier2){VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                              VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
}
void vk_img_barrier_all(VkCommandBuffer cb) {
    VkMemoryBarrier b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0, NULL, 0, NULL);
}
void vk_gpu_wrote(uint64_t a, uint64_t n);
typedef struct { uint64_t lo, hi, fence; } texture_source_copy;
enum { TEXTURE_SOURCE_COPIES = 256 };
static texture_source_copy g_texture_source_copies[TEXTURE_SOURCE_COPIES];
static unsigned g_texture_source_copy_count;

static void texture_source_record(uint64_t dst, uint64_t size) {
    uint64_t finished = vk_fence_done(), hi = dst + size;
    unsigned kept = 0;
    for (unsigned i = 0; i < g_texture_source_copy_count; i++) {
        texture_source_copy copy = g_texture_source_copies[i];
        if (copy.fence <= finished) continue;
        if (copy.fence == g_fence + 1 && dst <= copy.hi && copy.lo <= hi) {
            if (copy.lo < dst) dst = copy.lo;
            if (copy.hi > hi) hi = copy.hi;
            continue;
        }
        g_texture_source_copies[kept++] = copy;
    }
    if (kept == TEXTURE_SOURCE_COPIES) {
        // Keep every pending destination covered even when there are many
        // disjoint ranges. A subsequent overlapping read can retire the union.
        for (unsigned i = 0; i < kept; i++) {
            texture_source_copy copy = g_texture_source_copies[i];
            if (copy.lo < dst) dst = copy.lo;
            if (copy.hi > hi) hi = copy.hi;
        }
        kept = 0;
    }
    g_texture_source_copies[kept++] = (texture_source_copy){dst, hi, g_fence + 1};
    g_texture_source_copy_count = kept;
}

void vk_copy_texture_source(const void *address, uint64_t size) {
    if (!g_texture_source_copy_count || !address || !size) return;
    uint64_t lo = (uintptr_t)address, hi = lo + size, finished = vk_fence_done();
    for (unsigned i = 0; i < g_texture_source_copy_count; i++) {
        texture_source_copy copy = g_texture_source_copies[i];
        if (copy.fence <= finished || lo >= copy.hi || hi <= copy.lo) continue;
        // CPU deswizzle needs completed bytes. Linear Vulkan uploads use a
        // command buffer submitted before the current main buffer, so they
        // also need the preceding buffer copies sent first.
        vk_end_pass_land();
        vk_cmd_sync_host();
        pools_copy_back(cur());
        g_texture_source_copy_count = 0;
        static unsigned reports;
        if (reports++ < 12) VKLOG("ordered texture upload after a buffer copy: %#llx +%llu",
            (unsigned long long)lo, (unsigned long long)size);
        break;
    }
}

typedef struct {
    uint64_t base, end, address, length;
    int mapping;
} copy_pool_range;

static int copy_pool_range_at(uint64_t addr, uint64_t size, copy_pool_range *range) {
    vkpool_t *p = pool_of(addr, size, 0, 0);
    if (!p) p = pool_of(addr, 1, 0, 0);
    int mapped = 0;
    if (!p && vk_atlas_enabled()) {
        int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
        uint64_t physical;
        mapped = nvn_sparse_address_prefix(addr, &size, &physical);
        if (mapped < 0 || !size) return 0;
        if (mapped == 2) {
            *range = (copy_pool_range){.length = size, .mapping = mapped};
            return 1;
        }
        if (mapped == 1) {
            addr = physical;
            p = pool_of(addr, size, 0, 0);
            if (!p) p = pool_of(addr, 1, 0, 0);
        }
    }
    if (!p || size > p->end - addr ||
        (mapped ? !(p->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) : !pool_has_gpu_access(p))) return 0;
    *range = (copy_pool_range){p->base, p->end, addr, size, mapped};
    return 1;
}

static vkpool_t *copy_pool_chunk(uint64_t addr, uint64_t size, copy_pool_range range) {
    vkpool_t *p = pool_of(addr, size, 1, 0);
    if (!p) p = pool_of(addr, 1, 1, 0);
    if (p && p->base == range.base && p->end == range.end) return p;
    pthread_rwlock_rdlock(&g_pool_mu);
    p = NULL;
    for (int i = 0; i < g_npool; i++) {
        vkpool_t *candidate = g_pool[i];
        if (candidate->base == range.base && candidate->end == range.end &&
            candidate->lo <= addr && addr < candidate->hi) {
            p = candidate;
            break;
        }
    }
    pthread_rwlock_unlock(&g_pool_mu);
    return p;
}

void mtl_sub_copy(uint64_t src, uint64_t dst, uint64_t n) {
    if (!n) return;
    copy_pool_range source, destination;
    if (!copy_pool_range_at(src, n, &source) || !copy_pool_range_at(dst, n, &destination)) {
        VKRED_ONCE(1, "buffer copy outside the memory pools (%#llx → %#llx, %llu bytes)", (unsigned long long)src, (unsigned long long)dst, (unsigned long long)n);
        return;
    }
    vk_end_pass_land();
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    // Split on both virtual mappings and the Vulkan backing-buffer boundaries.
    // Unmapped source bytes are zero and unmapped destinations discard writes.
    uint64_t source_start = 0, destination_start = 0;
    for (uint64_t done = 0; done < n;) {
        if (done - source_start == source.length) {
            source_start = done;
            if (!copy_pool_range_at(src + done, n - done, &source))
                die("[RED] [vk] buffer copy source has invalid sparse backing at %#llx", (unsigned long long)(src + done));
        }
        if (done - destination_start == destination.length) {
            destination_start = done;
            if (!copy_pool_range_at(dst + done, n - done, &destination))
                die("[RED] [vk] buffer copy destination has invalid sparse backing at %#llx", (unsigned long long)(dst + done));
        }
        uint64_t from = source.address + done - source_start;
        uint64_t to = destination.address + done - destination_start;
        uint64_t size = source.length - (done - source_start);
        uint64_t writable = destination.length - (done - destination_start);
        if (size > writable) size = writable;
        if (destination.mapping == 2) { done += size; continue; }
        vkpool_t *dp = copy_pool_chunk(to, size, destination);
        if (!dp) die("[RED] [vk] buffer copy's destination pool changed during replay");
        if (size > dp->hi - to) size = dp->hi - to;
        VkBuffer db = destination.mapping ? vk_pool_sparse_buffer(dp) : vk_pool_buffer(dp);
        if (source.mapping == 2) {
            if (((to - dp->lo) | size) & 3) die("[RED] [vk] unaligned buffer fill from an unmapped source");
            vkCmdFillBuffer(cb, db, to - dp->lo, size, 0);
        } else {
            vkpool_t *sp = copy_pool_chunk(from, size, source);
            if (!sp) die("[RED] [vk] buffer copy's source pool changed during replay");
            if (size > sp->hi - from) size = sp->hi - from;
            VkBuffer sb = source.mapping ? vk_pool_sparse_buffer(sp) : vk_pool_buffer(sp);
            if (sb != db || from != to) {
                VkBufferCopy region = {from - sp->lo, to - dp->lo, size};
                vkCmdCopyBuffer(cb, sb, db, 1, &region);
            }
        }
        vk_gpu_wrote(to, size);
        nvn_dirty_gpu_written((const void *)(uintptr_t)to, size);
        texture_source_record(to, size);
        done += size;
    }
    vk_img_barrier_all(cb);
}
void mtl_sub_fill(uint64_t dst, uint64_t n, uint32_t value) {
    VkBuffer db; VkDeviceSize dof;
    if (!n) return;
    if (!vk_buf_at(dst, n, &db, &dof)) { VKRED_ONCE(2, "buffer fill outside the memory pools"); return; }
    vk_end_pass_land();
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    vkCmdFillBuffer(cb, db, dof, n & ~3ull, value);
    vk_img_barrier_all(cb); vk_gpu_wrote(dst, n);
}
// an inline uniform update (UpdateUniformBuffer): the bytes are taken at record time, copied in GPU order from scratch memory
// Inline uniform updates (UpdateUniformBuffer) are deferred instead of ending the render pass (as nvn_mtl.m's ubd_*): a copy cannot run inside a pass, and
// ending it stores every attachment and loads it again in the next pass, which on a tiler is a round trip of the whole tile memory per update (Unity updates
// before nearly every draw: NEO had about 145 passes for 148 draws a frame). NVN applies the update in command order, so a draw after it whose uniform
// binding overlaps it reads a shadow: memory with the deferred updates applied in order (vk_ubd_shadow). The real copies are made in order when a pass
// ends anyway, and at the end of the submission (vk_ubd_land), so later passes, copies, dispatches and the CPU see them as before.
typedef struct { uint64_t lo, hi; VkBuffer sb; VkDeviceSize so; const uint8_t *p; } ubd_t;
enum { UBD_MAX = 512 };
static ubd_t g_ubd[UBD_MAX]; static int g_nubd; uint64_t g_ubd_gen = 1, g_ubd_landed, g_ubd_shadows, g_ubd_bytes, g_ns_submit, g_ubd_superseded;
void vk_end_pass_land(void);
void vk_sub_update(uint64_t dst, const void *data, uint64_t n) {
    VkBuffer db, sb; VkDeviceSize dof, so;
    if (!n) return;
    if (!vk_buf_at(dst, n, &db, &dof)) { VKRED_ONCE(3, "uniform update outside the memory pools"); return; }
    // an update of exactly the range of a deferred one supersedes it: the older one goes (Unity rewrites the same few constant buffers before every draw,
    // so the list keeps about one entry per buffer region, which keeps the landing to a few copies and the shadows cheap to build)
    for (int i = g_nubd - 1; i >= 0; i--) if (g_ubd[i].lo == dst && g_ubd[i].hi == dst + n) { memmove(&g_ubd[i], &g_ubd[i + 1], sizeof *g_ubd * (size_t)(g_nubd - i - 1)); g_nubd--; g_ubd_superseded++; break; }
    if (g_nubd == UBD_MAX) vk_end_pass_land();   // too many distinct ranges: they land now
    uint8_t *p = vk_scratch(n, 4, &sb, &so); memcpy(p, data, n);
    g_ubd[g_nubd++] = (ubd_t){dst, dst + n, sb, so, p}; g_ubd_gen++;
}
// the draw bisection (gfx_vk_exec.c draw_allowed): the outcome of this submission
extern int g_bis_on, g_bis_lo, g_bis_hi, g_bis_trace, g_bis_var; void vk_bisect_reset_count(void);
static void vk_bisect_result(int ok) {
    static int done, draws_seen; extern uint32_t g_sub_ops[64]; int nd = (int)(g_sub_ops[25] + g_sub_ops[26]);
    if (done) {   // the found draw: one change per submission, then the draw is no longer traced
        if (g_bis_trace >= 0) {
            static const char *what[] = {"as recorded", "depth bias values 0", "no depth bias", "dummy textures", "vertex offset 0", "zero vertex buffer", "in a new pass", "skipped alone (the rest drawn)", "without their fragment shader", "with zero uniform buffers", "with their quad draws skipped", "with all but their quad draws skipped"};
            VKLOG("bisection: draws from %d on %s: %s", g_bis_trace, what[g_bis_var], ok ? "ACCEPTED" : "refused");
            if (++g_bis_var > 11) { g_bis_trace = -1; g_bis_var = 0; }
        }
        vk_bisect_reset_count(); return; }
    if (!g_bis_on) { if (!ok) { g_bis_on = 1; g_bis_lo = 0; g_bis_hi = nd + 1; draws_seen = nd; VKLOG("bisecting the refused submission's %d draws", nd); } vk_bisect_reset_count(); return; }
    int mid = (g_bis_lo + g_bis_hi) / 2;
    if (ok) g_bis_lo = mid; else g_bis_hi = mid;
    if (g_bis_hi - g_bis_lo <= 1) { done = 1; g_bis_on = 0; g_bis_trace = g_bis_lo; VKLOG("bisection: draw %d of %d is the first the driver refuses (traced in the next submission)", g_bis_lo, draws_seen); }
    vk_bisect_reset_count();
}
void vk_ubd_land_drop(void) { g_nubd = 0; g_ubd_gen++; }
// Landed updates still in flight: their copies are queued but the GPU may not have run them, so memory may not hold them yet; a shadow built on the
// CPU (vk_ubd_read) applies them over memory until their submission completes. Without this a shadow mixed the newest update with the frame before's
// memory (shadows detached from moving characters, far pedestrians flickering).
typedef struct { uint64_t lo, hi, fence; const uint8_t *data; } ubd_infl_t;   // data: the update's bytes in its submission's scratch memory, which is not reused before that submission completes
static ubd_infl_t *g_infl; static int g_ninfl, g_capinfl;
static void infl_prune(void) {
    uint64_t done = vk_fence_done(); int o = 0;
    for (int i = 0; i < g_ninfl; i++) if (g_infl[i].fence > done) g_infl[o++] = g_infl[i];
    g_ninfl = o;
}
static void sub_gpu_wrote(uint64_t a, uint64_t n), big_wrote(uint64_t a, uint64_t n); extern uint64_t g_snap_gen;
void vk_ubd_land(VkCommandBuffer cb) {   // outside a render pass
    if (!g_nubd) return;
    infl_prune();
    for (int i = 0; i < g_nubd; i++) {
        if (g_ninfl == g_capinfl) { g_capinfl = g_capinfl ? 2 * g_capinfl : 256; g_infl = realloc(g_infl, sizeof *g_infl * (size_t)g_capinfl); }
        // (the bytes used to be copied into the heap here: a malloc, memcpy and free of up to 64 KB per update, for bytes the scratch memory keeps anyway)
        g_infl[g_ninfl++] = (ubd_infl_t){g_ubd[i].lo, g_ubd[i].hi, g_fence + 1, g_ubd[i].p};   // the fence of the submission being recorded
    }
    vk_img_barrier_all(cb);
    for (int i = 0; i < g_nubd; i++) { VkBuffer db; VkDeviceSize dof; if (vk_buf_at(g_ubd[i].lo, g_ubd[i].hi - g_ubd[i].lo, &db, &dof)) {
        VkBufferCopy r = {g_ubd[i].so, dof, g_ubd[i].hi - g_ubd[i].lo}; vkCmdCopyBuffer(cb, g_ubd[i].sb, db, 1, &r); sub_gpu_wrote(g_ubd[i].lo, g_ubd[i].hi - g_ubd[i].lo); } }
    vk_img_barrier_all(cb);
    g_ubd_landed += (uint64_t)g_nubd; g_nubd = 0; g_ubd_gen++;
}
int vk_ubd_overlaps(uint64_t a, uint64_t n) { for (int i = 0; i < g_nubd; i++) if (g_ubd[i].lo < a + n && a < g_ubd[i].hi) return 1; return 0; }
// GPU writes to pool memory (buffer copies and fills, texture → buffer copies, storage buffers of dispatches) whose submission may not have completed:
// until it has, a CPU read of that memory (vk_ubd_read: a shadow, a handle in a uniform buffer) may see the bytes from before them or after them
uint64_t g_ubd_racy;
uint64_t g_vk_sparse_write_epoch;
static void sub_gpu_wrote(uint64_t a, uint64_t n) {   // into the open submission's list (pools_copy_back)
    g_snap_gen++; big_wrote(a, n); if (g_cur < 0 || !n) return;
    vksub_t *s = &g_slot[g_cur]; uint64_t lo = a, hi = a + n, bd = ~0ull; int best = -1;
    for (int k = 0; k < s->ngw; k++) { uint64_t d = lo > s->gw[k].hi ? lo - s->gw[k].hi : s->gw[k].lo > hi ? s->gw[k].lo - hi : 0; if (d < bd) { bd = d; best = k; } }
    if (best >= 0 && (bd <= 65536 || s->ngw == GW_SUB)) { if (lo < s->gw[best].lo) s->gw[best].lo = lo; if (hi > s->gw[best].hi) s->gw[best].hi = hi; }
    else { s->gw[s->ngw].lo = lo; s->gw[s->ngw].hi = hi; s->ngw++; }
}
#include "gfx_vk_gmem.inc"
uint64_t g_snap_gen;   // GPU writes recorded so far: a copy vk_ubd_shadow or vk_mem_snap made before one is not what a later draw reads
// The ranges each submission writes, in order and merged: one list per submission in flight and one for the submission being recorded. It was one list of 1,024 for all. With two of
// Mario Kart World's pictures in flight (DM_NVN_SYNC_LAG) a crowded scene had more, every range then counted as pending, no binding got its copy (vk_ubd_shadow, vk_mem_snap), and
// the GPU read what the game had written for the next picture: HUD icons in each other's places, black drivers
typedef struct { uint64_t lo, hi; } gw_range;
static struct { uint64_t fence; gw_range *r; int n, cap; } g_gws[MAX_SUBMISSION_SLOTS + 1];
static int gws_first(const gw_range *r, int n, uint64_t a) { int lo = 0, hi = n; while (lo < hi) { int mid = (lo + hi) / 2; if (r[mid].hi < a) lo = mid + 1; else hi = mid; } return lo; }   // the first range that ends at or after a
static int gws_hit(int k, uint64_t a, uint64_t n) { const gw_range *r = g_gws[k].r; int c = g_gws[k].n, i = gws_first(r, c, a + 1); return i < c && r[i].lo < a + n; }
static int gws_add(uint64_t f, uint64_t a, uint64_t n) {   // 0: the submission's ranges cover it already
    typeof(&g_gws[0]) s = &g_gws[f % (MAX_SUBMISSION_SLOTS + 1)]; if (s->fence != f) { s->fence = f; s->n = 0; }   // (that list's submission is done: its slot has been taken again)
    uint64_t lo = a, hi = a + n; int i = gws_first(s->r, s->n, lo), j = i;
    if (i < s->n && s->r[i].lo <= lo && hi <= s->r[i].hi) return 0;
    while (j < s->n && s->r[j].lo <= hi) { if (s->r[j].lo < lo) lo = s->r[j].lo; if (s->r[j].hi > hi) hi = s->r[j].hi; j++; }
    if (j == i && s->n == s->cap) { s->cap = s->cap ? 2 * s->cap : 256; if (!(s->r = realloc(s->r, sizeof *s->r * (size_t)s->cap))) die("[RED] pending GPU write list allocation failed"); }
    memmove(s->r + i + 1, s->r + j, sizeof *s->r * (size_t)(s->n - j)); s->r[i] = (gw_range){lo, hi}; s->n += 1 - (j - i); return 1;
}
void vk_gpu_wrote(uint64_t a, uint64_t n) {
    g_vk_sparse_write_epoch++; g_snap_gen++; big_wrote(a, n);
    if (n && gws_add(g_fence + 1, a, n)) sub_gpu_wrote(a, n);
}
int vk_sub_gpu_wrote_any(uint64_t a, uint64_t n) {   // DM_VK_X_RACEWATCH=2: did the open submission's own GPU work (copies, fills, deferred uniform updates, dispatches) write at or near this range
    if (g_cur < 0) return 0;
    const vksub_t *s = &g_slot[g_cur]; for (int k = 0; k < s->ngw; k++) if (s->gw[k].lo < a + n && a < s->gw[k].hi) return 1;
    return 0;
}
int vk_gpu_wrote_open(uint64_t a, uint64_t n) { int k = (int)((g_fence + 1) % (MAX_SUBMISSION_SLOTS + 1)); return n && g_gws[k].fence == g_fence + 1 && gws_hit(k, a, n); }
int vk_gpu_pending(uint64_t a, uint64_t n) {
    uint64_t done = vk_fence_done(); if (!n) return 0;
    for (int k = 0; k <= MAX_SUBMISSION_SLOTS; k++) if (g_gws[k].fence > done && gws_hit(k, a, n)) return 1;
    return 0;
}
// Memory the GPU uses in place (zero-copy, not a copied shadow), readable by the CPU, under no other pool or GPU alias, and with no GPU write to it
// outstanding: what the CPU reads there is what a GPU copy at this point of the command stream would read. Lets the compact shadow pool skip a GPU
// copy and host wait (gfx_vk_shadow_pool.inc); OoT's forest took ~19 + ~10 ms a frame in those waits
static int pool_cpu_exact(const vkpool_t *p, uint64_t a, uint64_t n, int sparse) {
    const uint64_t end = a + n; int ok;
    pthread_rwlock_rdlock(&g_pool_mu);
    ok = p->zero_copy && !p->shadow && (p->flags & 7) != NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS &&
      !(p->flags & (NVN_MEMORY_POOL_FLAGS_VIRTUAL | (sparse ? 0 : NVN_MEMORY_POOL_FLAGS_PHYSICAL)))
      && !__atomic_load_n(&p->linear_gpu_aliases, __ATOMIC_ACQUIRE) && a >= p->lo && end >= a && end <= p->hi;
    // (no other pool over the range. top[i]: the highest end among pools 0..i, which start in order, so the pools near the range are enough. DM_VK_UBO_SNAP asks per
    // binding, and Mario Kart World adds pools all the time: an answer kept per pool was worked out again over thousands of pools, 11% of the replay thread)
    static _Thread_local struct { uint64_t *top; int cap; uint32_t gen; } t; uint32_t gen = __atomic_load_n(&g_pool_gen, __ATOMIC_ACQUIRE);
    if (ok) {
        if (!t.top || t.gen != gen) { if (t.cap < g_npool) { t.cap = g_npool * 2; free(t.top); t.top = malloc(sizeof *t.top * (size_t)t.cap); if (!t.top) die("[RED] pool index allocation failed"); }
            uint64_t m = 0; for (int i = 0; i < g_npool; i++) { if (g_pool[i]->hi > m) m = g_pool[i]->hi; t.top[i] = m; } t.gen = gen; }
        int lo = 0, hi = g_npool; while (lo < hi) { int mid = (lo + hi) / 2; if (g_pool[mid]->lo < end) lo = mid + 1; else hi = mid; }
        for (int i = lo - 1; ok && i >= 0 && t.top[i] > a; i--) if (g_pool[i] != p && a < g_pool[i]->hi) ok = 0;
    }
    pthread_rwlock_unlock(&g_pool_mu);
    return ok && !vk_gpu_pending(a, n);
}
int vk_pool_cpu_exact(const vkpool_t *p, uint64_t a, uint64_t n) { return pool_cpu_exact(p, a, n, 0); }
int vk_pool_sparse_cpu_exact(const vkpool_t *p, uint64_t a, uint64_t n) { return pool_cpu_exact(p, a, n, 1); }
// what a GPU read of [a, a + n) sees at this point of the command stream, into dst (memory, then the deferred updates in order)
void vk_ubd_read(uint64_t a, uint64_t n, uint8_t *dst) {
    if (vk_gpu_pending(a, n)) { static int k; g_ubd_racy++; if (k < 20) { k++; int cov = 0; for (int i = 0; i < g_nubd; i++) if (g_ubd[i].lo <= a && a + n <= g_ubd[i].hi) cov = 1;
        VKLOG("[RED] a CPU read of %#llx +%llu (%s) overlaps a GPU write not known to be complete", (unsigned long long)a, (unsigned long long)n, cov ? "covered by a deferred update" : "partly from memory"); } }
    memcpy(dst, (const void *)(uintptr_t)a, n);
    if (g_ninfl) { uint64_t done = vk_fence_done();
        for (int i = 0; i < g_ninfl; i++) { if (g_infl[i].fence <= done) continue; uint64_t lo = g_infl[i].lo > a ? g_infl[i].lo : a, hi = g_infl[i].hi < a + n ? g_infl[i].hi : a + n;
            if (lo < hi) memcpy(dst + (lo - a), g_infl[i].data + (lo - g_infl[i].lo), hi - lo); } }
    for (int i = 0; i < g_nubd; i++) { uint64_t lo = g_ubd[i].lo > a ? g_ubd[i].lo : a, hi = g_ubd[i].hi < a + n ? g_ubd[i].hi : a + n;
        if (lo < hi) memcpy(dst + (lo - a), g_ubd[i].p + (lo - g_ubd[i].lo), hi - lo); }
}
// vk_ubd_read(a, n) would give memory as it is: no deferred or in-flight update lies over the range
int vk_ubd_plain(uint64_t a, uint64_t n) {
    if (vk_ubd_overlaps(a, n)) return 0;
    if (g_ninfl) { uint64_t done = vk_fence_done(); for (int i = 0; i < g_ninfl; i++) if (g_infl[i].fence > done && g_infl[i].lo < a + n && a < g_infl[i].hi) return 0; }
    return 1;
}
// a uniform binding [a, a + n) that deferred updates overlap: its shadow (0 when none overlaps). Shadows are kept per (address, size) until the next update.
// DM_VK_UBO_SNAP=1 (live, an experiment): a binding no deferred update touches gets a shadow too, its memory as it is when the draw is replayed (inside the game's
// submit call), when the CPU reads there what the GPU would (vk_pool_cpu_exact); the GPU otherwise reads a zero-copy pool when it gets to the draw. Ocarina of Time
// rewrites per-object constant and instance memory in place while the submit call that draws from it is still being replayed (DM_VK_X_RACEWATCH: 18,935 of
// 1,119,301 constant ranges, 3,055 of 177,575 storage ranges at six slots). The copies did NOT clear its forest's black bands (15 of 192 sampled frames with them,
// 9-14 without): the depth pre-pass and the colour pass of a terrain patch are replayed some milliseconds apart and still get different placements. What clears
// them is three submission slots (its android.tsv). Kept for a pipeline that replays a whole frame before the game's update thread wakes
int g_ubo_snap;
int vk_ubd_shadow(uint64_t a, uint64_t n, VkBuffer *buf, VkDeviceSize *off, int unaligned) {
    int upd = g_nubd && vk_ubd_overlaps(a, n);
    if (!upd && !g_ubo_snap && !unaligned) return 0;
    const uint64_t snap = g_ubo_snap ? g_snap_gen : 0;
    enum { NC = 1024 }; static struct { uint64_t a, n, gen, sub, snap; VkBuffer b; VkDeviceSize o; } c[NC];   // (sub: scratch lives for one submission, and the generation moves with updates alone)
    unsigned k = (unsigned)((a ^ n * 0x9E3779B97F4A7C15ull) >> 6) % NC;
    extern int g_x_noshc; if (c[k].a == a && c[k].n == n && c[k].gen == g_ubd_gen && c[k].sub == g_fence && c[k].snap == snap && !g_x_noshc) { *buf = c[k].b; *off = c[k].o; return 1; }
    if (!upd) { const vkpool_t *p = vk_pool_of(a, n); if (!p || !vk_pool_cpu_exact(p, a, n)) return 0; }   // memory the GPU wrote or will write: read on the GPU, as before
    uint8_t *d = vk_scratch(n, V.props.limits.minUniformBufferOffsetAlignment, buf, off); vk_ubd_read(a, n, d); g_ubd_bytes += n;
    c[k].a = a; c[k].n = n; c[k].gen = g_ubd_gen; c[k].sub = g_fence; c[k].snap = snap; c[k].b = *buf; c[k].o = *off; g_ubd_shadows++;
    return 1;
}
// DM_VK_UBO_SNAP=1 for memory a graphics stage only reads through a storage buffer (gfx_vk_exec.c RK_SBUF): the same copy, made when the draw is replayed
// (Ocarina of Time's instanced foliage reads its instances there, stage 0 registers 0, 10, 11). Up to SNAP_MAX bytes; 0: bind the pool as before
#include "gfx_vk_bigsnap.inc"
int vk_mem_snap(uint64_t a, uint64_t n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off) {
    enum { NC = 1024, SNAP_MAX = 256 << 10 }; static struct { uint64_t a, n, sub, snap; VkBuffer b; VkDeviceSize o; } c[NC];
    if (g_big_snap && n > SNAP_MAX) return big_snap(a, n, buf, off);
    if (!g_ubo_snap || !n || n > SNAP_MAX) return 0;
    unsigned k = (unsigned)((a ^ n * 0x9E3779B97F4A7C15ull) >> 8) % NC;
    if (c[k].a == a && c[k].n == n && c[k].sub == g_fence && c[k].snap == g_snap_gen) { *buf = c[k].b; *off = c[k].o; return 1; }
    const vkpool_t *p = vk_pool_of(a, n); if (!p || !vk_pool_cpu_exact(p, a, n)) return 0;
    memcpy(vk_scratch(n, align, buf, off), (const void *)(uintptr_t)a, n); g_ubd_bytes += n;
    c[k].a = a; c[k].n = n; c[k].sub = g_fence; c[k].snap = g_snap_gen; c[k].b = *buf; c[k].o = *off;
    return 1;
}
void mtl_sub_index(const uint64_t *h, int n) { (void)h; (void)n; }
void mtl_exec_rest(const uint64_t *h, int n) { (void)n; if (!h) g_exec_serial++; }

// completion: a queue of committed submissions, each with its CPU-visible effects
typedef struct cpend { uint64_t fence, frame, trace_begin_ns, trace_first_submit_ns, trace_last_submit_ns; post_op *ops; int n; int slot, rslot; VkQueryPool oq;uint32_t noq;int npass, pass_steps; pass_meta pmeta[PASSQ]; struct cpend *next; } cpend;
static cpend *g_ch, *g_ct; static pthread_mutex_t g_cmu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_ccv = PTHREAD_COND_INITIALIZER;
uint64_t guest_ns(void);
// Under DM_NVN_SYNC_LAG a game reads a picture's timestamps while the GPU still works on it: a start from this picture with an end from an older one (Mario Kart World then took
// the GPU for idle and raised its resolution ten times a second). Its lagged wait therefore hands them over itself, whole pictures at a time, before it returns
static struct { uint64_t fence, addr, rec[2]; } g_held[512]; static int g_nheld; static _Atomic int g_hold_ts; static pthread_mutex_t g_held_mu = PTHREAD_MUTEX_INITIALIZER;
void mtl_hold_timestamps(int on, uint64_t upto) {   // the reports up to fence `upto` reach the game's memory now; on: later ones are kept until the next call
    pthread_mutex_lock(&g_held_mu); int k = 0;
    for (int i = 0; i < g_nheld; i++) if (g_held[i].fence <= upto) memcpy((void *)(uintptr_t)g_held[i].addr, g_held[i].rec, 16); else g_held[k++] = g_held[i];
    g_nheld = k; g_hold_ts = on; pthread_mutex_unlock(&g_held_mu);
}
void mtl_held_timestamps_in(uint64_t a, uint64_t n) {   // the reports kept for [a, a + n) reach it now: the game finishes its queue, or gives the memory back
    pthread_mutex_lock(&g_held_mu); int k = 0;
    for (int i = 0; i < g_nheld; i++) if (g_held[i].addr - a < n) memcpy((void *)(uintptr_t)g_held[i].addr, g_held[i].rec, 16); else g_held[k++] = g_held[i];
    g_nheld = k; pthread_mutex_unlock(&g_held_mu);
}
static int hold_timestamp(uint64_t fence, uint64_t addr, const uint64_t rec[2]) {
    if (!g_hold_ts) return 0;
    if (g_nheld && (g_nheld == 512 || fence > g_held[0].fence + 64)) mtl_hold_timestamps(0, ~0ull);   // several pictures without a lagged wait: the thread that made them has stopped
    pthread_mutex_lock(&g_held_mu); int held = g_hold_ts;
    if (held) { g_held[g_nheld].fence = fence; g_held[g_nheld].addr = addr; memcpy(g_held[g_nheld++].rec, rec, 16); }
    pthread_mutex_unlock(&g_held_mu); return held;
}
static uint64_t gpu_ticks(void) { uint64_t g = guest_ns(); if (!g) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); g = (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; } return nvn_timestamp_from_ns(g); }
// GPU time per NVN frame (the sum of its submissions' timestamp spans), for the timing line's GPU column: the frame a submission belongs to is the one being replayed
static uint64_t g_cur_frame, g_frame_gpu[64], g_frame_gpu_of[64];
static uint64_t g_frame_compile_overlap[64];
void mtl_set_frame(uint64_t f) { __atomic_store_n(&g_cur_frame, f, __ATOMIC_RELAXED); }
static int gpu_frame_ns(uint64_t frame, uint64_t *ns) {
    const unsigned slot = frame % 64;
    if (__atomic_load_n(&g_frame_gpu_of[slot], __ATOMIC_ACQUIRE) != frame + 1) return 0;
    *ns = __atomic_load_n(&g_frame_gpu[slot], __ATOMIC_ACQUIRE);
    return __atomic_load_n(&g_frame_gpu_of[slot], __ATOMIC_ACQUIRE) == frame + 1;
}
double mtl_gpu_ms(uint64_t frame) {
    uint64_t ns;
    return gpu_frame_ns(frame, &ns) ? ns / 1e6 : -1;
}
static double gpu_ms_recent(int skip_compile, vk_pace_gpu_sample *sample) {
    uint64_t f = __atomic_load_n(&g_cur_frame, __ATOMIC_RELAXED);
    vk_pace_gpu_sample estimate = {0};
    for (uint64_t k = 2; k < 8 && k <= f; k++) {
        uint64_t frame = f - k, ns;
        if (!gpu_frame_ns(frame, &ns)) continue;
        if (!skip_compile && !sample) return ns / 1e6;
        int overlap = __atomic_load_n(&g_frame_compile_overlap[frame % 64], __ATOMIC_ACQUIRE) == frame + 1;
        if (!estimate.raw_frame_plus_one) {
            estimate.raw_frame_plus_one = estimate.selected_frame_plus_one = frame + 1;
            estimate.raw_ns = estimate.selected_ns = ns;
            estimate.raw_compile_overlap = overlap;
        }
        if (skip_compile && overlap) { estimate.skipped++; continue; }
        estimate.selected_frame_plus_one = frame + 1;
        estimate.selected_ns = ns;
        break;
    }
    if (sample) *sample = estimate;
    // If every recent sample is tagged, keep the raw estimate instead of assuming an idle GPU.
    if (estimate.selected_frame_plus_one) return estimate.selected_ns / 1e6;
    return -1;
}
double vk_gpu_ms_recent(void) { return gpu_ms_recent(0, NULL); }
double vk_pace_gpu_ms(vk_pace_gpu_sample *sample) { return gpu_ms_recent(g_pace_skip_compile, sample); }
static void *completion_main(void *a) {
    (void)a; pthread_setname_np(pthread_self(), "dm-vk-complete");
    for (;;) {
        pthread_mutex_lock(&g_cmu);
        while (!g_ch) pthread_cond_wait(&g_ccv, &g_cmu);
        cpend *c = g_ch; pthread_mutex_unlock(&g_cmu);
        { VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &g_timeline, &c->fence};   // the chip hangs, the driver is about to repair it (gfx_vk_keep.inc)
          void vk_keep_stalled(uint64_t fence); if (vkWaitSemaphores(V.dev, &wi, 200000000ull) == VK_TIMEOUT) vk_keep_stalled(c->fence); }
        wait_fence(c->fence);
        uint64_t wait_return = c->trace_begin_ns ? vk_monotonic_ns() : 0;
        { void vk_racewatch_done(uint64_t fence); vk_racewatch_done(c->fence); }
        if (g_shadow_pools && c->rslot >= 0) pools_copy_back(&g_slot[c->rslot]);
        if (g_tsq && c->slot >= 0) { uint64_t t[2]; if (vkGetQueryPoolResults(V.dev, g_tsq, 2 * (uint32_t)c->slot, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0])
            { uint64_t ns = (uint64_t)((double)(t[1] - t[0]) * V.props.limits.timestampPeriod); g_gpu_ns += ns; int k = (int)(c->frame % 64);
              if (__atomic_load_n(&g_frame_gpu_of[k], __ATOMIC_RELAXED) == c->frame + 1) {
                  __atomic_fetch_add(&g_frame_gpu[k], ns, __ATOMIC_RELEASE);
              } else {
                  // A reader must be able to distinguish new data from a frame 64 slots older.
                  __atomic_store_n(&g_frame_gpu_of[k], 0, __ATOMIC_RELAXED);
                  __atomic_store_n(&g_frame_gpu[k], ns, __ATOMIC_RELEASE);
                  __atomic_store_n(&g_frame_gpu_of[k], c->frame + 1, __ATOMIC_RELEASE);
              } } }
        if (g_pq && c->slot >= 0 && c->pass_steps) {   // this submission's passes
            int np = c->npass; uint64_t t[PASSQ * 2];
            int ready = np && vkGetQueryPoolResults(V.dev, g_pq, (uint32_t)(c->slot * PASSQ * 2), (uint32_t)np * 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
            pthread_mutex_lock(&g_pass_stats_mu);
            g_pass_seen += (unsigned)c->pass_steps;
            if (ready) {
                for (int i = 0; i < np; i++) if (t[2 * i + 1] > t[2 * i]) { int f = (int)c->pmeta[i].fidx; double ms=(double)(t[2 * i + 1] - t[2 * i]) * V.props.limits.timestampPeriod / 1e6;
                    g_pass_read++;g_pacc[f] += ms;g_pcnt[f]++;g_plast[f] = c->pmeta[i];if (f + 1 > g_pmax) g_pmax = f + 1;pass_keys_add(&c->pmeta[i],ms); }
            }
            pthread_mutex_unlock(&g_pass_stats_mu);
        }
        uint64_t now = gpu_ticks(), tend = 0;
        if (g_tsq && c->slot >= 0) { uint64_t t[2]; if (vkGetQueryPoolResults(V.dev, g_tsq, 2 * (uint32_t)c->slot, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) tend = t[1]; }
        uint64_t *oq=occ_results(c->oq,c->noq,c->slot>=0);
        for (int i = 0; i < c->n; i++) {
            post_op *o = &c->ops[i];
            if (o->kind == 1) { if (o->mode == 1) *o->val += o->v; else *o->val = o->v; continue; }
            if(o->kind==3){
                if(oq && oq[2*(unsigned)o->q+1]){
                    o->occ->samples+=oq[2*(unsigned)o->q];
                    if(o->v){uint32_t args[2];memcpy(args,(const void *)(uintptr_t)o->addr,8);
                        if(args[0]>o->mode || (args[0] && args[1]>UINT32_MAX-(args[0]-1)))o->occ->completed_bad=1;}
                }else o->occ->completed_bad=1;
                occ_release(o->occ);continue;
            }
            if(o->kind==4){o->occ->completed_bad=1;occ_release(o->occ);continue;}
            uint64_t ts = now, tq;
            if (o->q >= 0 && tend && vkGetQueryPoolResults(V.dev, g_cq, (uint32_t)o->q, 1, 8, &tq, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && tq <= tend) {
                uint64_t back = nvn_timestamp_from_ns((uint64_t)((double)(tend - tq) * V.props.limits.timestampPeriod)); if (back < now) ts = now - back; }
            // A timestamp report puts 0 in the counter field (the time goes in the second), as the hardware does: the conditional-clear tests compare it
            // (gfx_vk_exec.c render_cond), and a game can use the report as a fence -- write a token into that field, report, then poll for 0 (Skyrim's
            // job list does; the host wrote the timestamp there instead, so the fence never cleared). Other counter types keep their own values
            int known=o->type==NVN_COUNTER_TYPE_TIMESTAMP || o->type==0x10 ||
                (o->type==NVN_COUNTER_TYPE_SAMPLES_PASSED && o->occ && !o->occ->completed_bad);
            uint64_t rec[2]={o->type==NVN_COUNTER_TYPE_SAMPLES_PASSED?(known?o->occ->samples:(1u<<20)):0,ts};
            if(o->ticket)occ_publish(o,rec,known);
            else if(!((o->type==NVN_COUNTER_TYPE_TIMESTAMP || o->type==0x10) && hold_timestamp(c->fence,o->addr,rec)))memcpy((void *)(uintptr_t)o->addr,rec,sizeof rec);
            occ_release(o->occ);
        }
        free(oq);
        pthread_mutex_lock(&g_cmu); g_ch = c->next; if (!g_ch) g_ct = NULL; pthread_mutex_unlock(&g_cmu);
        if (g_prereset > 0 && c->rslot >= 0) { vksub_t *s = &g_slot[c->rslot];   // its command buffers reset here (slot_recycle); the slot is not taken before g_done passes this fence
            if (s->fence == c->fence) { for (int i=0;i<s->niso_alloc;i++) vkResetCommandBuffer(s->isos[i],0); for (int i = 0; i < s->nmain_alloc; i++) vkResetCommandBuffer(s->mains[i], 0); for (int i = 0; i < s->nup_alloc; i++) vkResetCommandBuffer(s->ups[i], 0); } }
        pthread_mutex_lock(&g_done_mu);
        if (c->fence > g_done) __atomic_store_n(&g_done, c->fence, __ATOMIC_RELEASE);
        uint64_t published = wait_return ? vk_monotonic_ns() : 0;
        pthread_cond_broadcast(&g_done_cv); pthread_mutex_unlock(&g_done_mu);
        if (wait_return) VKLOG("fence trace: frame %llu fence %llu begin %.3f first submit %.3f last submit %.3f GPU wait returned %.3f NVN published %.3f (monotonic ms)",
            (unsigned long long)c->frame, (unsigned long long)c->fence, c->trace_begin_ns / 1e6, c->trace_first_submit_ns / 1e6, c->trace_last_submit_ns / 1e6, wait_return / 1e6, published / 1e6);
        free(c->ops); free(c);
    }
    return NULL;
}
static void completion_start(void) { pthread_t t; if (pthread_create(&t, NULL, completion_main, NULL)) die("[vk] completion thread"); pthread_detach(t); }
uint64_t mtl_sub_commit(void) {
    vksub_t *s = cur();
    uint64_t hitch_commit = g_submit_hitch_ns ? vk_monotonic_ns() : 0;
    vk_end_pass_land();
    if (g_tsq) vkCmdWriteTimestamp(s->main, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_tsq, 2 * (uint32_t)g_cur + 1);
    VkResult er = vkEndCommandBuffer(s->main); if (s->cb_err && er >= 0) er = VK_ERROR_OUT_OF_HOST_MEMORY;
    if (er < 0) {   // the driver refused something recorded in it: logged with what the submission held, then it is dropped and the game goes on
        extern uint32_t g_sub_ops[64]; char ops[600]; int o = 0;
        for (int i = 0; i < 64 && o < (int)sizeof ops - 16; i++) if (g_sub_ops[i]) o += snprintf(ops + o, sizeof ops - (size_t)o, " %d:%u", i, g_sub_ops[i]);
        static int n; if (n++ < 3) VKLOG("[RED] vkEndCommandBuffer failed (%d): submission dropped; record ops (op:count)%s", er, ops);
        vk_bisect_result(0);
        if (s->nmain_sent) {   // parts already sent may still run: nothing more is submitted (the submission below only signals its fence)
            s->nmain_sent = s->nmain_used; s->up_used = 0; s->cb_err = 0; s->no_ts = 1; vk_ubd_land_drop();
        } else {
            vkResetCommandPool(V.dev, s->pool, 0); VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            s->main = s->ordered[0] = s->mains[0]; s->nmain_used = 1; s->cb_err = 0; s->no_ts = 1;   // no timestamps: the slot's queries still hold an older submission's
            if (s->nup_used > 1) { s->up = s->ups[0]; s->nup_used = 1; }
            VKCHK(vkBeginCommandBuffer(s->main, &bi)); g_cmd_gen++; s->up_used = 0; vk_ubd_land_drop();
            VKCHK(vkEndCommandBuffer(s->main));
        }
    }
    else vk_bisect_result(1);
    { extern uint32_t g_sub_ops[64]; memset(g_sub_ops, 0, sizeof g_sub_ops); }
    if (s->up_used) { vk_img_barrier_all(s->up); VKCHK(vkEndCommandBuffer(s->up)); }
    uint64_t f = ++g_fence;
    if ((g_x_present_serial & 2) && g_ps_tid == gettid()) g_ps_fence = f;   // DM_VK_X_PRESENT_SERIAL & 2: this thread's next submission waits for this one
    { void vk_racewatch_commit(uint64_t fence); vk_racewatch_commit(f); }
    VkCommandBuffer cbs[1 + MAIN_CBS]; uint32_t ncb = 0; if (s->up_used) cbs[ncb++] = s->up; for (int i = s->nmain_sent; i < s->nmain_used; i++) cbs[ncb++] = s->ordered[i];
    VkTimelineSemaphoreSubmitInfo ts = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, NULL, 0, NULL, 1, &f};
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &ts, 0, NULL, NULL, ncb, cbs, 1, &g_timeline};
    struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
    pthread_mutex_lock(&g_vk_queue_mu);
    uint64_t last_submit = (s->trace_begin_ns || hitch_commit) ? vk_monotonic_ns() : 0;
    VkResult r = vkQueueSubmit(V.q, 1, &si, VK_NULL_HANDLE); pthread_mutex_unlock(&g_vk_queue_mu);
    clock_gettime(CLOCK_MONOTONIC, &t1); g_ns_submit += (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec));
    if (hitch_commit) {
        uint64_t queued = (uint64_t)t1.tv_sec * 1000000000ull + (uint64_t)t1.tv_nsec;
        if (queued - s->hitch_begin >= g_submit_hitch_ns) {
            uint64_t queue = (uint64_t)t0.tv_sec * 1000000000ull + (uint64_t)t0.tv_nsec;
            uint64_t calls, pages, ns;
            nvn_dirty_mp_stats(&calls, &pages, &ns);
            DM_REPORT_LOG("[submit hitch] fence=%llu begin_ns=%llu end_ns=%llu lock_ms=%.3f compact_ms=%.3f recycle_ms=%.3f setup_ms=%.3f replay_ms=%.3f finish_ms=%.3f queue_lock_ms=%.3f driver_ms=%.3f mprotect_calls=%llu mprotect_ms=%.3f tid=%d",
                (unsigned long long)f, (unsigned long long)s->hitch_begin, (unsigned long long)queued,
                (s->hitch_lock - s->hitch_begin) / 1e6, (s->hitch_compact - s->hitch_lock) / 1e6,
                (s->hitch_recycle - s->hitch_compact) / 1e6, (s->hitch_replay - s->hitch_recycle) / 1e6,
                (hitch_commit - s->hitch_replay) / 1e6, (queue - hitch_commit) / 1e6, (last_submit - queue) / 1e6,
                (queued - last_submit) / 1e6, (unsigned long long)(calls - s->hitch_mp_calls), (ns - s->hitch_mp_ns) / 1e6, (int)gettid());
            struct timespec cpu;
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
            uint64_t cpu_ns = (uint64_t)cpu.tv_sec * 1000000000ull + cpu.tv_nsec - s->hitch_cpu;
            void vk_replay_hitch_report(uint64_t fence, uint64_t cpu);
            vk_replay_hitch_report(f, cpu_ns);
        }
    }
    if (r) { vk_report_failed_submit(r); die("[vk] vkQueueSubmit: %d (device lost?)", r); }
    for (int i=0;i<s->niso_used;i++) s->iso_last_fence[i]=f;
    s->fence = f;
    cpend *c = calloc(1, sizeof *c); c->fence = f; c->frame = __atomic_load_n(&g_cur_frame, __ATOMIC_RELAXED); c->n = s->npost; c->rslot = g_cur; c->slot = s->no_ts ? -1 : g_cur; s->no_ts = 0;
    c->trace_begin_ns = s->trace_begin_ns;
    c->trace_first_submit_ns = s->trace_first_submit_ns ? s->trace_first_submit_ns : last_submit;
    c->trace_last_submit_ns = last_submit;
    // Publish the tag before the completion thread can publish this submission's timestamps.
    if (c->slot >= 0 && s->compile_wait_ns >= 4000000)
        __atomic_store_n(&g_frame_compile_overlap[c->frame % 64], c->frame + 1, __ATOMIC_RELEASE);
    c->oq=s->oq;c->noq=s->noq;
    c->pass_steps = g_pass_steps;
    c->npass = g_npass[g_cur]; memcpy(c->pmeta, g_pmeta[g_cur], sizeof(pass_meta) * (size_t)c->npass);
    if (s->npost) { c->ops = malloc(s->npost * sizeof *c->ops); memcpy(c->ops, s->post, s->npost * sizeof *c->ops); }
    pthread_mutex_lock(&g_cmu);
    if (g_ct) g_ct->next = c; else g_ch = c; g_ct = c; pthread_cond_signal(&g_ccv); pthread_mutex_unlock(&g_cmu);
    s->npost = 0; g_cur = -1;
    pthread_mutex_unlock(&g_sub_lock);
    return f;
}
uint64_t mtl_last_fence(void) { return g_fence; }
int mtl_wait(uint64_t fence, uint64_t timeout_ns) {
    uint64_t start = g_submit_hitch_ns ? vk_monotonic_ns() : 0;
    struct timespec dl; clock_gettime(CLOCK_REALTIME, &dl);
    uint64_t ns = (uint64_t)dl.tv_nsec + (timeout_ns > 3600ull * 1000000000ull ? 3600ull * 1000000000ull : timeout_ns);
    dl.tv_sec += (time_t)(ns / 1000000000ull); dl.tv_nsec = (long)(ns % 1000000000ull);
    pthread_mutex_lock(&g_done_mu);
    while (g_done < fence) if (pthread_cond_timedwait(&g_done_cv, &g_done_mu, &dl)) break;
    int ok = g_done >= fence; pthread_mutex_unlock(&g_done_mu);
    report_fence_wait("published", fence, start);
    if (g_ps_busy && g_ps_tid != gettid()) for (int i = 0; i < 300 && g_ps_busy; i++) usleep(500);   // DM_VK_X_PRESENT_SERIAL & 4 (mtl_sub_begin)
    return ok;
}
void mtl_finish(void) { mtl_wait(g_fence, ~0ull); }
void mtl_drain(void) { mtl_finish(); vk_pipeline_cache_save(); }
