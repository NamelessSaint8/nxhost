// Some Switch games specify PREINITIALIZED even for optimal-tiled images.
// Android cannot accept an initial host-linear layout for these images. Track
// the substituted layout so the first explicit transition matches creation.
// Linear images may contain initialized host data and keep their guest layout.
static int guest_wsi_image_state(VkImage image);

typedef struct guest_initial_image {
    VkDevice device;
    VkImage image;
    struct guest_initial_image *next;
} guest_initial_image;

enum { INITIAL_IMAGE_BUCKETS = 256 };
static guest_initial_image *initial_images[INITIAL_IMAGE_BUCKETS];
static pthread_mutex_t initial_image_lock = PTHREAD_MUTEX_INITIALIZER;

// WSI owns presentable images. Track only the views and framebuffers that
// reference those images. All list mutations are under initial_image_lock.
typedef struct present_view {
    VkDevice device;
    VkImageView view;
    VkImage image;
    struct present_view *next;
} present_view;
typedef struct present_framebuffer {
    VkDevice device;
    VkFramebuffer framebuffer;
    struct present_framebuffer *next;
    uint32_t image_count;
    VkImage images[];
} present_framebuffer;
typedef struct pending_color_transition {
    VkImageMemoryBarrier barrier;
    VkPipelineStageFlags src, dst;
    struct pending_color_transition *next;
} pending_color_transition;
static present_view *present_views;
static present_framebuffer *present_framebuffers;
static pending_color_transition *pending_colors;

static VkResult bridge_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo *info,
                                         const VkAllocationCallbacks *allocator, VkImageView *out) {
    if (allocator) return unsupported_allocator();
    if (!guest_wsi_image_state(info->image)) return host_vkCreateImageView(device, info, NULL, out);
    present_view *entry = malloc(sizeof(*entry));
    if (!entry) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkResult result = host_vkCreateImageView(device, info, NULL, out);
    if (result != VK_SUCCESS) { free(entry); return result; }
    pthread_mutex_lock(&initial_image_lock);
    *entry = (present_view){device, *out, info->image, present_views};
    present_views = entry;
    pthread_mutex_unlock(&initial_image_lock);
    return result;
}

static void bridge_vkDestroyImageView(VkDevice device, VkImageView view, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    pthread_mutex_lock(&initial_image_lock);
    for (present_view **p = &present_views; *p; p = &(*p)->next) {
        present_view *entry = *p;
        if (entry->device == device && entry->view == view) {
            *p = entry->next;
            free(entry);
            break;
        }
    }
    pthread_mutex_unlock(&initial_image_lock);
    host_vkDestroyImageView(device, view, NULL);
}

static VkResult bridge_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *info,
                                           const VkAllocationCallbacks *allocator, VkFramebuffer *out) {
    if (allocator) return unsupported_allocator();
    present_framebuffer *entry = NULL;
    pthread_mutex_lock(&initial_image_lock);
    for (uint32_t i = 0; info->pAttachments && i < info->attachmentCount; i++) {
        present_view *v = present_views;
        while (v && !(v->device == device && v->view == info->pAttachments[i])) v = v->next;
        if (!v) continue;
        if (!entry) {
            entry = calloc(1, sizeof(*entry) + (size_t)info->attachmentCount * sizeof(VkImage));
            if (!entry) { pthread_mutex_unlock(&initial_image_lock); return VK_ERROR_OUT_OF_HOST_MEMORY; }
        }
        entry->images[entry->image_count++] = v->image;
    }
    pthread_mutex_unlock(&initial_image_lock);
    VkResult result = host_vkCreateFramebuffer(device, info, NULL, out);
    if (entry && result == VK_SUCCESS) {
        entry->device = device;
        entry->framebuffer = *out;
        pthread_mutex_lock(&initial_image_lock);
        entry->next = present_framebuffers;
        present_framebuffers = entry;
        pthread_mutex_unlock(&initial_image_lock);
    } else free(entry);
    return result;
}

static void bridge_vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    pthread_mutex_lock(&initial_image_lock);
    for (present_framebuffer **p = &present_framebuffers; *p; p = &(*p)->next) {
        present_framebuffer *entry = *p;
        if (entry->device == device && entry->framebuffer == framebuffer) {
            *p = entry->next;
            free(entry);
            break;
        }
    }
    pthread_mutex_unlock(&initial_image_lock);
    host_vkDestroyFramebuffer(device, framebuffer, NULL);
}

static size_t initial_bucket(VkImage image) {
    uintptr_t key = (uintptr_t)image;
    return (key ^ (key >> 8) ^ (key >> 24)) & (INITIAL_IMAGE_BUCKETS - 1);
}

static VkResult bridge_vkCreateImage(VkDevice device, const VkImageCreateInfo *info,
                                     const VkAllocationCallbacks *allocator, VkImage *out) {
    if (allocator) return unsupported_allocator();
    if (info->tiling != VK_IMAGE_TILING_OPTIMAL || info->initialLayout != VK_IMAGE_LAYOUT_PREINITIALIZED)
        return host_vkCreateImage(device, info, NULL, out);

    guest_initial_image *entry = malloc(sizeof(*entry));
    if (!entry) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkImageCreateInfo translated = *info;
    translated.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = host_vkCreateImage(device, &translated, NULL, out);
    if (result == VK_SUCCESS) {
        size_t bucket = initial_bucket(*out);
        entry->device = device;
        entry->image = *out;
        pthread_mutex_lock(&initial_image_lock);
        entry->next = initial_images[bucket];
        initial_images[bucket] = entry;
        pthread_mutex_unlock(&initial_image_lock);
    } else {
        free(entry);
    }
    return result;
}

static void bridge_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    pthread_mutex_lock(&initial_image_lock);
    guest_initial_image **link = &initial_images[initial_bucket(image)];
    while (*link) {
        guest_initial_image *entry = *link;
        if (entry->image == image && entry->device == device) {
            *link = entry->next;
            free(entry);
            break;
        }
        link = &entry->next;
    }
    pthread_mutex_unlock(&initial_image_lock);
    host_vkDestroyImage(device, image, NULL);
}

static void guest_layout_forget_device(VkDevice device) {
    pthread_mutex_lock(&initial_image_lock);
    for (present_view **p = &present_views; *p; ) {
        present_view *entry = *p;
        if (entry->device == device) { *p = entry->next; free(entry); }
        else p = &entry->next;
    }
    for (present_framebuffer **p = &present_framebuffers; *p; ) {
        present_framebuffer *entry = *p;
        if (entry->device == device) { *p = entry->next; free(entry); }
        else p = &entry->next;
    }
    for (size_t i = 0; i < INITIAL_IMAGE_BUCKETS; i++) {
        guest_initial_image **link = &initial_images[i];
        while (*link) {
            guest_initial_image *entry = *link;
            if (entry->device == device) {
                *link = entry->next;
                free(entry);
            } else {
                link = &entry->next;
            }
        }
    }
    pthread_mutex_unlock(&initial_image_lock);
}

static int guest_image_started_undefined(VkImage image) {
    pthread_mutex_lock(&initial_image_lock);
    guest_initial_image *entry = initial_images[initial_bucket(image)];
    while (entry && entry->image != image) entry = entry->next;
    int found = entry != NULL;
    pthread_mutex_unlock(&initial_image_lock);
    return found;
}

static pthread_once_t layout_trace_once = PTHREAD_ONCE_INIT;
static int layout_trace_enabled;
static void init_layout_trace(void) {
    const char *value = getenv("DM_GUEST_VK_LAYOUT_TRACE");
    layout_trace_enabled = value && atoi(value);
}
static int guest_layout_trace_enabled(void) {
    pthread_once(&layout_trace_once, init_layout_trace);
    return layout_trace_enabled;
}

// KH prepares the entire swapchain once, then prepares the image it has
// just presented while drawing to the newly acquired one. Android WSI owns
// those other images. Move only a full, color-only preparation into the next
// recording that actually needs that image after its acquire.
static int is_color_preparation(const pipeline_barriers *b, const VkImageMemoryBarrier *v) {
    const VkImageSubresourceRange *r = &v->subresourceRange;
    return !v->pNext && !b->flags && v->newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
           ((v->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && b->src == VK_PIPELINE_STAGE_HOST_BIT) ||
            (v->oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && b->src == VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)) &&
           b->dst == VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT && !v->srcAccessMask &&
           v->dstAccessMask == (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) &&
           v->srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED && v->dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED &&
           r->aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && !r->baseMipLevel && r->levelCount == 1 &&
           !r->baseArrayLayer && r->layerCount == 1;
}

static void defer_color(const pipeline_barriers *b, const VkImageMemoryBarrier *barrier) {
    pthread_mutex_lock(&initial_image_lock);
    pending_color_transition *p = pending_colors;
    while (p && p->barrier.image != barrier->image) p = p->next;
    if (!p) {
        p = malloc(sizeof(*p));
        if (!p) die("guest Vulkan: out of memory deferring a swapchain layout transition");
        p->next = pending_colors;
        pending_colors = p;
    }
    p->barrier = *barrier;
    p->src = b->src;
    p->dst = b->dst;
    pthread_mutex_unlock(&initial_image_lock);
}

static pending_color_transition *take_color(VkImage image) {
    pending_color_transition *found = NULL;
    pthread_mutex_lock(&initial_image_lock);
    for (pending_color_transition **p = &pending_colors; *p; p = &(*p)->next) {
        if ((*p)->barrier.image == image) {
            found = *p;
            *p = found->next;
            break;
        }
    }
    pthread_mutex_unlock(&initial_image_lock);
    return found;
}

static void guest_layout_forget_swap_image(VkImage image) {
    free(take_color(image));
}

static void flush_acquired_color(VkCommandBuffer cmd, VkImage image) {
    pending_color_transition *p = take_color(image);
    if (!p) return;
    // The submit waits on the acquisition semaphore at COLOR_ATTACHMENT_OUTPUT.
    // Include that stage in the source scope so the transition follows the wait,
    // including the first use (the original UNDEFINED barrier used only HOST).
    VkPipelineStageFlags src = p->src | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    host_vkCmdPipelineBarrier(cmd, src, p->dst, 0, 0, NULL, 0, NULL, 1, &p->barrier);
    if (guest_layout_trace_enabled())
        LOG("[guest-vk] replay color prepare cmd=%p image=%p old=%u", (void *)cmd, (void *)image, p->barrier.oldLayout);
    free(p);
}

static void bridge_vkCmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo *info, VkSubpassContents contents) {
    pthread_mutex_lock(&initial_image_lock);
    present_framebuffer *f = present_framebuffers;
    while (f && f->framebuffer != info->framebuffer) f = f->next;
    pthread_mutex_unlock(&initial_image_lock);
    // Recording must complete before the application can destroy this
    // framebuffer. Its immutable list stays alive across these WSI lookups.
    for (uint32_t i = 0; f && i < f->image_count; i++)
        if (guest_wsi_image_state(f->images[i]) == 2) flush_acquired_color(cmd, f->images[i]);
    host_vkCmdBeginRenderPass(cmd, info, contents);
}

static __attribute__((used)) void emit_barriers(const pipeline_barriers *b) {
    VkImageMemoryBarrier local[4], *translated = NULL;
    uint32_t kept = 0;
    int trace = guest_layout_trace_enabled();
    for (uint32_t i = 0; i < b->image_count; i++) {
        const VkImageMemoryBarrier *barrier = &b->images[i];
        int preparation = is_color_preparation(b, barrier);
        int from_color = barrier->oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        int state = (trace || preparation || from_color) ? guest_wsi_image_state(barrier->image) : 0;
        if (trace && state) {
            const VkImageSubresourceRange *r = &barrier->subresourceRange;
            LOG("[guest-vk] barrier cmd=%p image=%p state=%d layout=%u->%u stages=%#x->%#x "
                "access=%#x->%#x family=%u->%u aspect=%#x mip=%u+%u layer=%u+%u",
                (void *)b->cmd, (void *)barrier->image, state, barrier->oldLayout, barrier->newLayout,
                b->src, b->dst, barrier->srcAccessMask, barrier->dstAccessMask,
                barrier->srcQueueFamilyIndex, barrier->dstQueueFamilyIndex, r->aspectMask,
                r->baseMipLevel, r->levelCount, r->baseArrayLayer, r->layerCount);
        }
        int defer = preparation && ((state == 1 && barrier->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) ||
                                    (state == 3 && barrier->oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR));
        int undefined = barrier->oldLayout == VK_IMAGE_LAYOUT_PREINITIALIZED && guest_image_started_undefined(barrier->image);
        if ((defer || undefined) && !translated) {
            size_t bytes = (size_t)b->image_count * sizeof(*translated);
            translated = b->image_count <= sizeof(local) / sizeof(*local) ? local : malloc(bytes);
            if (!translated) die("guest Vulkan: out of memory translating image layouts");
            memcpy(translated, b->images, kept * sizeof(*translated));
        }
        if (defer) {
            defer_color(b, barrier);
            continue;
        }
        // A frame may only transition to PRESENT without starting a render
        // pass. In that case the explicit barrier is the first use of COLOR.
        if (state == 2 && from_color) flush_acquired_color(b->cmd, barrier->image);
        if (translated) {
            translated[kept] = *barrier;
            if (undefined) translated[kept].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        kept++;
    }
    // Preserve the guest execution dependency even if every image was deferred.
    host_vkCmdPipelineBarrier(b->cmd, b->src, b->dst, b->flags, b->memory_count, b->memory,
                              b->buffer_count, b->buffers, kept, translated ? translated : b->images);
    if (translated && translated != local) free(translated);
}
