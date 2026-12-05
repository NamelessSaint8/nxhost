// A guest may suballocate linear transfer images from the same mapped heap
// as its staging buffers. Android can expose disjoint image and buffer
// memory types with identical property flags. Back single-level transfer
// images with buffers so the staging arena is compatible with both.
typedef struct guest_staging_image {
    VkDevice device;
    VkBuffer buffer;
    VkDeviceSize row_pitch;
    VkDeviceSize size;
    struct guest_staging_image *next;
} guest_staging_image;

enum { STAGING_BUCKETS = 256 };
static pthread_mutex_t staging_lock = PTHREAD_MUTEX_INITIALIZER;
static guest_staging_image *staging_images[STAGING_BUCKETS];
static pthread_once_t staging_once = PTHREAD_ONCE_INIT;
static int staging_enabled;

typedef struct staging_memory_map {
    VkDevice device;
    uint32_t count;
    uint32_t types[VK_MAX_MEMORY_TYPES];
    struct staging_memory_map *next;
} staging_memory_map;

static staging_memory_map *staging_memory_maps;

static void staging_configure(void) {
    const char *value = getenv("DM_GUEST_VK_STAGING_BUFFERS");
    staging_enabled = value && atoi(value);
}

static int staging_buffers_enabled(void) {
    pthread_once(&staging_once, staging_configure);
    return staging_enabled;
}

static VkResult staging_init_memory(VkDevice device, VkPhysicalDevice physical) {
    if (!staging_buffers_enabled()) return VK_SUCCESS;
    VkBuffer probe;
    const VkBufferCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    };
    VkResult result = host_vkCreateBuffer(device, &create, NULL, &probe);
    if (result != VK_SUCCESS) return result;
    VkMemoryRequirements requirements;
    host_vkGetBufferMemoryRequirements(device, probe, &requirements);
    host_vkDestroyBuffer(device, probe, NULL);
    VkPhysicalDeviceMemoryProperties properties;
    host_vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    staging_memory_map *map = calloc(1, sizeof(*map));
    if (!map) return VK_ERROR_OUT_OF_HOST_MEMORY;
    map->device = device;
    map->count = properties.memoryTypeCount;
    for (uint32_t i = 0; i < map->count; i++) {
        map->types[i] = i;
        const VkMemoryType *guest = &properties.memoryTypes[i];
        const VkMemoryPropertyFlags cached = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        if ((guest->propertyFlags & cached) != cached || (guest->propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ||
            (requirements.memoryTypeBits & (1u << i))) continue;
        for (uint32_t j = 0; j < map->count; j++) {
            const VkMemoryType *host = &properties.memoryTypes[j];
            if ((requirements.memoryTypeBits & (1u << j)) && host->heapIndex == guest->heapIndex &&
                host->propertyFlags == (guest->propertyFlags | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                map->types[i] = j;
                LOG("[guest-vk] staging memory type %u maps to compatible host type %u", i, j);
                break;
            }
        }
    }
    pthread_mutex_lock(&staging_lock);
    map->next = staging_memory_maps;
    staging_memory_maps = map;
    pthread_mutex_unlock(&staging_lock);
    return VK_SUCCESS;
}

static staging_memory_map *staging_find_memory(VkDevice device) {
    staging_memory_map *map = staging_memory_maps;
    while (map && map->device != device) map = map->next;
    return map;
}

static uint32_t staging_memory_type(VkDevice device, uint32_t type) {
    if (!staging_buffers_enabled()) return type;
    pthread_mutex_lock(&staging_lock);
    staging_memory_map *map = staging_find_memory(device);
    if (map && type < map->count) type = map->types[type];
    pthread_mutex_unlock(&staging_lock);
    return type;
}

static void staging_memory_requirements(VkDevice device, VkMemoryRequirements *requirements) {
    if (!staging_buffers_enabled()) return;
    uint32_t native = requirements->memoryTypeBits;
    uint32_t guest = native;
    pthread_mutex_lock(&staging_lock);
    staging_memory_map *map = staging_find_memory(device);
    for (uint32_t i = 0; map && i < map->count; i++) {
        if (native & (1u << map->types[i])) guest |= 1u << i;
        else guest &= ~(1u << i);
    }
    pthread_mutex_unlock(&staging_lock);
    requirements->memoryTypeBits = guest;
}

static size_t staging_bucket(VkImage image) {
    return ((uintptr_t)image >> 5) & (STAGING_BUCKETS - 1);
}

static guest_staging_image *staging_find(VkImage image) {
    if (!staging_buffers_enabled()) return NULL;
    pthread_mutex_lock(&staging_lock);
    guest_staging_image *s = staging_images[staging_bucket(image)];
    while (s && (VkImage)s != image) s = s->next;
    pthread_mutex_unlock(&staging_lock);
    return s;
}

static int staging_matches(const VkImageCreateInfo *info) {
    return staging_buffers_enabled() && info->tiling == VK_IMAGE_TILING_LINEAR &&
           info->imageType == VK_IMAGE_TYPE_2D && info->format == VK_FORMAT_R8G8B8A8_UNORM &&
           info->mipLevels == 1 && info->arrayLayers == 1 && info->samples == VK_SAMPLE_COUNT_1_BIT &&
           info->initialLayout == VK_IMAGE_LAYOUT_PREINITIALIZED &&
           info->usage == (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
           info->sharingMode == VK_SHARING_MODE_EXCLUSIVE && !info->pNext &&
           !(info->flags & ~VK_IMAGE_CREATE_ALIAS_BIT);
}

static VkResult staging_create(VkDevice device, const VkImageCreateInfo *info, VkImage *out) {
    guest_staging_image *s = calloc(1, sizeof(*s));
    if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->device = device;
    s->row_pitch = ((VkDeviceSize)info->extent.width * 4 + 63) & ~(VkDeviceSize)63;
    s->size = s->row_pitch * info->extent.height;
    const VkBufferCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = s->size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkResult result = host_vkCreateBuffer(device, &create, NULL, &s->buffer);
    if (result != VK_SUCCESS) { free(s); return result; }
    VkImage image = (VkImage)s;
    size_t bucket = staging_bucket(image);
    pthread_mutex_lock(&staging_lock);
    s->next = staging_images[bucket];
    staging_images[bucket] = s;
    pthread_mutex_unlock(&staging_lock);
    static _Atomic int logged;
    if (!atomic_exchange(&logged, 1)) LOG("[guest-vk] backing linear transfer images with staging buffers");
    *out = image;
    return VK_SUCCESS;
}

static int staging_destroy(VkImage image) {
    if (!staging_buffers_enabled()) return 0;
    pthread_mutex_lock(&staging_lock);
    guest_staging_image **at = &staging_images[staging_bucket(image)];
    while (*at && (VkImage)*at != image) at = &(*at)->next;
    guest_staging_image *s = *at;
    if (s) *at = s->next;
    pthread_mutex_unlock(&staging_lock);
    if (!s) return 0;
    host_vkDestroyBuffer(s->device, s->buffer, NULL);
    free(s);
    return 1;
}

static void staging_forget_device(VkDevice device) {
    if (!staging_buffers_enabled()) return;
    pthread_mutex_lock(&staging_lock);
    staging_memory_map **map = &staging_memory_maps;
    while (*map && (*map)->device != device) map = &(*map)->next;
    if (*map) {
        staging_memory_map *removed = *map;
        *map = removed->next;
        free(removed);
    }
    for (size_t i = 0; i < STAGING_BUCKETS; i++) {
        guest_staging_image **at = &staging_images[i];
        while (*at) {
            guest_staging_image *s = *at;
            if (s->device != device) { at = &s->next; continue; }
            *at = s->next;
            host_vkDestroyBuffer(s->device, s->buffer, NULL);
            free(s);
        }
    }
    pthread_mutex_unlock(&staging_lock);
}

static VkDeviceSize staging_offset(const guest_staging_image *s, VkOffset3D offset) {
    return (VkDeviceSize)offset.y * s->row_pitch + (VkDeviceSize)offset.x * 4;
}

static void staging_copy_rows(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, VkDeviceSize src_offset,
                              VkDeviceSize dst_offset, VkDeviceSize src_pitch, VkDeviceSize dst_pitch,
                              VkExtent3D extent) {
    VkDeviceSize row = (VkDeviceSize)extent.width * 4;
    if (row == src_pitch && row == dst_pitch) {
        const VkBufferCopy region = {src_offset, dst_offset, row * extent.height};
        host_vkCmdCopyBuffer(cmd, src, dst, 1, &region);
        return;
    }
    VkBufferCopy regions[32];
    for (uint32_t y = 0; y < extent.height;) {
        uint32_t count = extent.height - y;
        if (count > 32) count = 32;
        for (uint32_t i = 0; i < count; i++, y++)
            regions[i] = (VkBufferCopy){src_offset + y * src_pitch, dst_offset + y * dst_pitch, row};
        host_vkCmdCopyBuffer(cmd, src, dst, count, regions);
    }
}

static void staging_copy_images(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout,
                                VkImage dst, VkImageLayout dst_layout, uint32_t count, const VkImageCopy *regions,
                                const guest_staging_image *from, const guest_staging_image *to) {
    if (from && to) {
        for (uint32_t i = 0; i < count; i++)
            staging_copy_rows(cmd, from->buffer, to->buffer, staging_offset(from, regions[i].srcOffset),
                              staging_offset(to, regions[i].dstOffset), from->row_pitch, to->row_pitch,
                              regions[i].extent);
        return;
    }
    VkBufferImageCopy storage[8];
    VkBufferImageCopy *copies = count <= sizeof(storage) / sizeof(*storage) ?
        storage : malloc((size_t)count * sizeof(*copies));
    if (!copies) die("guest Vulkan: out of memory translating a staging copy");
    for (uint32_t i = 0; i < count; i++) {
        const VkImageCopy *r = &regions[i];
        copies[i] = (VkBufferImageCopy){
            .bufferOffset = staging_offset(from ? from : to, from ? r->srcOffset : r->dstOffset),
            .bufferRowLength = (uint32_t)((from ? from : to)->row_pitch / 4),
            .imageSubresource = from ? r->dstSubresource : r->srcSubresource,
            .imageOffset = from ? r->dstOffset : r->srcOffset, .imageExtent = r->extent,
        };
    }
    if (from) host_vkCmdCopyBufferToImage(cmd, from->buffer, dst, dst_layout, count, copies);
    else host_vkCmdCopyImageToBuffer(cmd, src, src_layout, to->buffer, count, copies);
    if (copies != storage) free(copies);
}
