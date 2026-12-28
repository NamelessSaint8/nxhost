// gfx_vk_memreport.inc (included by gfx_vk_core.c): DM_VK_MEMREPORT=1, read when the device is created, turns on VK_EXT_device_memory_report.
// The driver then reports every device memory event, its own internal allocations included, with the Vulkan object each belongs to. This keeps
// live and peak bytes per object type; the backend logs a summary when the live total has moved 64 MB since the last one, and each allocation
// of 16 MB or more. Ocarina of Time: driver memory charged to no process ("Lost RAM" in dumpsys meminfo) grew 1.5 GB on a walk with 158 more
// shaders, while the game's own memory stayed flat; this names what the driver spent it on.
enum { MR_TYPES = 27, MR_LOG_STEP = 64 << 20, MR_BIG = 16 << 20 };
typedef struct { pthread_mutex_t mu; nvn_hmap ids; int64_t live[MR_TYPES], peak[MR_TYPES], total, peak_total, logged; uint64_t failed; } memreport_t;
static const char *const MR_NAMES[MR_TYPES] = {"unknown", "instance", "physical device", "device", "queue", "semaphore", "command buffer", "fence",
    "device memory", "buffer", "image", "event", "query pool", "buffer view", "image view", "shader module", "pipeline cache", "pipeline layout",
    "render pass", "pipeline", "descriptor set layout", "sampler", "descriptor pool", "descriptor set", "framebuffer", "command pool", "extension object"};
static int mr_index(VkObjectType t) { return (unsigned)t < MR_TYPES - 1 ? (int)t : MR_TYPES - 1; }

// Each live id maps to its size and type index, packed in the table's pointer value (bit 5 set so it is never NULL)
static void mr_drop(memreport_t *m, uintptr_t v) { if (v) { m->live[v & 31] -= (int64_t)(v >> 6); m->total -= (int64_t)(v >> 6); } }

// Books one event; returns 1 when the live total has moved MR_LOG_STEP since the last summary (the caller then logs memreport_line)
static int memreport_event(memreport_t *m, VkDeviceMemoryReportEventTypeEXT ev, uint64_t id, VkDeviceSize size, VkObjectType type) {
    int i = mr_index(type), log = 0;
    pthread_mutex_lock(&m->mu);
    if (ev == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATE_EXT || ev == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_IMPORT_EXT) {
        mr_drop(m, (uintptr_t)nvn_hm_put(&m->ids, &id, (void *)(uintptr_t)((uint64_t)size << 6 | 32 | (unsigned)i)));   // an id reported again: the newer event wins
        m->live[i] += (int64_t)size; m->total += (int64_t)size;
        if (m->live[i] > m->peak[i]) m->peak[i] = m->live[i];
        if (m->total > m->peak_total) m->peak_total = m->total;
    } else if (ev == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_FREE_EXT || ev == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_UNIMPORT_EXT) {
        mr_drop(m, (uintptr_t)nvn_hm_del(&m->ids, &id));   // the size is only reported with the allocation
    } else if (ev == VK_DEVICE_MEMORY_REPORT_EVENT_TYPE_ALLOCATION_FAILED_EXT) m->failed++;
    if (m->total - m->logged >= MR_LOG_STEP || m->logged - m->total >= MR_LOG_STEP) { m->logged = m->total; log = 1; }
    pthread_mutex_unlock(&m->mu);
    return log;
}

// "live N MB (peak P)" overall, then each object type that has reached 1 MB; returns the line's length
static int memreport_line(memreport_t *m, char *out, size_t n) {
    pthread_mutex_lock(&m->mu);
    int k = snprintf(out, n, "driver memory: live %lld MB (peak %lld)", (long long)(m->total >> 20), (long long)(m->peak_total >> 20));
    for (int i = 0; i < MR_TYPES && k < (int)n; i++)
        if (m->peak[i] >= 1 << 20) k += snprintf(out + k, n - (size_t)k, ", %s %lld (peak %lld)", MR_NAMES[i], (long long)(m->live[i] >> 20), (long long)(m->peak[i] >> 20));
    if (m->failed && k < (int)n) k += snprintf(out + k, n - (size_t)k, "; %llu allocations failed", (unsigned long long)m->failed);
    pthread_mutex_unlock(&m->mu);
    return k < (int)n ? k : (int)n - 1;
}
