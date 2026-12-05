// Some Switch games specify PREINITIALIZED even for optimal-tiled images.
// Android cannot accept an initial host-linear layout for these images. Track
// the substituted layout so the first explicit transition matches creation.
// Linear images may contain initialized host data and keep their guest layout.
static int guest_wsi_image_state(VkImage image);

typedef struct guest_initial_image {
    VkDevice device;
    VkImage image;
    int substitute_initial, sampled_color;
    struct guest_initial_image *next;
} guest_initial_image;

enum { INITIAL_IMAGE_BUCKETS = 256 };
static guest_initial_image *initial_images[INITIAL_IMAGE_BUCKETS];
static pthread_mutex_t initial_image_lock = PTHREAD_MUTEX_INITIALIZER;

// Track views and framebuffers that reference WSI images or sampled color
// targets that use the compatible render pass. Mutations take initial_image_lock.
typedef struct present_view {
    VkDevice device;
    VkImageView view;
    VkImage image;
    int copy_image;
    struct present_view *next;
} present_view;
typedef struct present_framebuffer {
    VkDevice device;
    VkFramebuffer framebuffer;
    struct present_framebuffer *next;
    int copy_color;
    uint32_t image_count;
    VkImage images[];
} present_framebuffer;
typedef struct pending_color_transition {
    VkImageMemoryBarrier barrier;
    VkPipelineStageFlags src, dst;
    struct pending_color_transition *next;
} pending_color_transition;
typedef struct present_pass {
    VkDevice device;
    VkRenderPass pass, copy;
    guest_pass_split split, split_copy;
    struct present_pass *next;
} present_pass;
static present_view *present_views;
static present_framebuffer *present_framebuffers;
static pending_color_transition *pending_colors;
static present_pass *present_passes;

static int guest_image_sampled_color(VkImage image);

static int guest_resource_trace(void) {
#ifndef DM_RELEASE
    const char *value = getenv("DM_GUEST_VK_RESOURCE_TRACE");
    if (value) return dm_guest_frame() <= strtoull(value, NULL, 10);
#endif
    return 0;
}

static VkResult bridge_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo *info,
                                         const VkAllocationCallbacks *allocator, VkImageView *out) {
    if (allocator) return unsupported_allocator();
    int copy = wsi_copy_image(info->image) || guest_image_sampled_color(info->image);
    if (!copy && !guest_wsi_image_state(info->image)) return host_vkCreateImageView(device, info, NULL, out);
    present_view *entry = malloc(sizeof(*entry));
    if (!entry) return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkResult result = host_vkCreateImageView(device, info, NULL, out);
    if (result != VK_SUCCESS) { free(entry); return result; }
    pthread_mutex_lock(&initial_image_lock);
    *entry = (present_view){device, *out, info->image, copy, present_views};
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
        if (!i) entry->copy_color = v->copy_image;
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
    if (staging_matches(info)) return staging_create(device, info, out);
    int substitute = info->tiling == VK_IMAGE_TILING_OPTIMAL && info->initialLayout == VK_IMAGE_LAYOUT_PREINITIALIZED;
    const VkImageUsageFlags color_read = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    int sampled_color = wsi_copy_enabled() && info->tiling == VK_IMAGE_TILING_OPTIMAL &&
                        (info->usage & color_read) == color_read;
    guest_initial_image *entry = NULL;
    if (substitute || sampled_color) {
        entry = malloc(sizeof(*entry));
        if (!entry) return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    VkImageCreateInfo translated = *info;
    if (substitute) translated.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult result = host_vkCreateImage(device, &translated, NULL, out);
    if (result == VK_SUCCESS && guest_resource_trace())
        LOG("[guest-vk resource] f%llu create image %p %ux%u f=%u tiling=%u usage=%#x flags=%#x levels=%u layers=%u samples=%u",
            (unsigned long long)dm_guest_frame(), (void *)*out, info->extent.width, info->extent.height,
            info->format, info->tiling, info->usage, info->flags, info->mipLevels, info->arrayLayers, info->samples);
    if (result == VK_SUCCESS && entry) {
        size_t bucket = initial_bucket(*out);
        entry->device = device;
        entry->image = *out;
        entry->substitute_initial = substitute;
        entry->sampled_color = sampled_color;
        pthread_mutex_lock(&initial_image_lock);
        entry->next = initial_images[bucket];
        initial_images[bucket] = entry;
        pthread_mutex_unlock(&initial_image_lock);
    } else {
        free(entry);
    }
    return result;
}

static VkResult bridge_vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory,
                                        VkDeviceSize offset) {
    const guest_staging_image *s = staging_find(image);
    VkResult result = s ? host_vkBindBufferMemory(device, s->buffer, memory, offset) :
                         host_vkBindImageMemory(device, image, memory, offset);
    if (guest_resource_trace())
        LOG("[guest-vk resource] f%llu bind image %p memory=%p offset=%llu result=%d",
            (unsigned long long)dm_guest_frame(), (void *)image, (void *)memory, (unsigned long long)offset, result);
    return result;
}

static void bridge_vkGetImageSubresourceLayout(VkDevice device, VkImage image, const VkImageSubresource *sub,
                                               VkSubresourceLayout *layout) {
    const guest_staging_image *s = staging_find(image);
    if (s) *layout = (VkSubresourceLayout){0, s->size, s->row_pitch, s->size, s->size};
    else host_vkGetImageSubresourceLayout(device, image, sub, layout);
    if (guest_resource_trace())
        LOG("[guest-vk resource] f%llu layout image %p mip=%u layer=%u offset=%llu row=%llu size=%llu",
            (unsigned long long)dm_guest_frame(), (void *)image, sub->mipLevel, sub->arrayLayer,
            (unsigned long long)layout->offset, (unsigned long long)layout->rowPitch, (unsigned long long)layout->size);
}

static void bridge_vkCmdCopyImage(VkCommandBuffer cmd, VkImage src, VkImageLayout src_layout, VkImage dst,
                                 VkImageLayout dst_layout, uint32_t count, const VkImageCopy *regions) {
    if (guest_resource_trace() && count)
        LOG("[guest-vk resource] f%llu copy cmd=%p %p(%u) to %p(%u) regions=%u first=%ux%u",
            (unsigned long long)dm_guest_frame(), (void *)cmd, (void *)src, src_layout, (void *)dst,
            dst_layout, count, regions[0].extent.width, regions[0].extent.height);
    guest_pass_pause(cmd);
    const guest_staging_image *from = staging_find(src), *to = staging_find(dst);
    if (from || to) staging_copy_images(cmd, src, src_layout, dst, dst_layout, count, regions, from, to);
    else host_vkCmdCopyImage(cmd, src, src_layout, dst, dst_layout, count, regions);
}

static void bridge_vkCmdResetQueryPool(VkCommandBuffer cmd, VkQueryPool pool, uint32_t first, uint32_t count) {
    if (guest_resource_trace())
        LOG("[guest-vk resource] f%llu reset queries cmd=%p pool=%p %u+%u",
            (unsigned long long)dm_guest_frame(), (void *)cmd, (void *)pool, first, count);
    guest_pass_pause(cmd);
    host_vkCmdResetQueryPool(cmd, pool, first, count);
}

static void bridge_vkCmdEndRenderPass(VkCommandBuffer cmd) {
    if (guest_resource_trace())
        LOG("[guest-vk resource] f%llu end pass cmd=%p", (unsigned long long)dm_guest_frame(), (void *)cmd);
    if (!guest_pass_end(cmd)) host_vkCmdEndRenderPass(cmd);
}

static void bridge_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    if (staging_destroy(image)) return;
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
    for (present_pass **p = &present_passes; *p; ) {
        present_pass *entry = *p;
        if (entry->device == device) {
            *p = entry->next;
            if (entry->copy) host_vkDestroyRenderPass(device, entry->copy, NULL);
            guest_renderpass_forget(device, entry->split);
            guest_renderpass_forget(device, entry->split_copy);
            free(entry);
        } else p = &entry->next;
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
    int found = entry && entry->substitute_initial;
    pthread_mutex_unlock(&initial_image_lock);
    return found;
}

static int guest_image_sampled_color(VkImage image) {
    if (!wsi_copy_enabled()) return 0;
    pthread_mutex_lock(&initial_image_lock);
    guest_initial_image *entry = initial_images[initial_bucket(image)];
    while (entry && entry->image != image) entry = entry->next;
    int found = entry && entry->sampled_color;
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

static VkImageLayout wsi_copy_layout(VkImageLayout layout) {
    if (layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR || layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
        layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) return VK_IMAGE_LAYOUT_GENERAL;
    return layout;
}

static VkResult create_copy_render_pass(VkDevice device, const VkRenderPassCreateInfo *info, present_pass *entry) {
    // A compatible variant keeps the copied color image in GENERAL across
    // passes. Pipelines and framebuffers built for the original can use it.
    if (info->pNext || info->subpassCount != 1 || info->pSubpasses[0].colorAttachmentCount != 1 ||
        info->pSubpasses[0].pColorAttachments[0].attachment != 0 || info->pSubpasses[0].inputAttachmentCount)
        return VK_SUCCESS;
    size_t bytes = (size_t)info->attachmentCount * sizeof(VkAttachmentDescription);
    VkAttachmentDescription *attachments = malloc(bytes);
    if (!attachments) return VK_ERROR_OUT_OF_HOST_MEMORY;
    memcpy(attachments, info->pAttachments, bytes);
    attachments[0].initialLayout = wsi_copy_layout(attachments[0].initialLayout);
    attachments[0].finalLayout = wsi_copy_layout(attachments[0].finalLayout);
    const VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription subpass = info->pSubpasses[0];
    subpass.pColorAttachments = &color;
    VkRenderPassCreateInfo translated = *info;
    translated.pAttachments = attachments;
    translated.pSubpasses = &subpass;
    VkResult result = host_vkCreateRenderPass(device, &translated, NULL, &entry->copy);
    if (result == VK_SUCCESS) result = guest_renderpass_split(device, &translated, &entry->split_copy);
    free(attachments);
    return result;
}

static VkResult bridge_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *info,
                                         const VkAllocationCallbacks *allocator, VkRenderPass *out) {
    if (allocator) return unsupported_allocator();
    VkResult result = host_vkCreateRenderPass(device, info, NULL, out);
    if (result != VK_SUCCESS || (!wsi_copy_enabled() && !guest_split_passes())) return result;
    present_pass *entry = calloc(1, sizeof(*entry));
    if (!entry) { host_vkDestroyRenderPass(device, *out, NULL); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    if (wsi_copy_enabled()) result = create_copy_render_pass(device, info, entry);
    if (result == VK_SUCCESS) result = guest_renderpass_split(device, info, &entry->split);
    if (result != VK_SUCCESS || (!entry->copy && !entry->split.start)) {
        if (entry->copy) host_vkDestroyRenderPass(device, entry->copy, NULL);
        guest_renderpass_forget(device, entry->split);
        guest_renderpass_forget(device, entry->split_copy);
        free(entry);
        if (result != VK_SUCCESS) host_vkDestroyRenderPass(device, *out, NULL);
        return result;
    }
    entry->device = device;
    entry->pass = *out;
    pthread_mutex_lock(&initial_image_lock);
    entry->next = present_passes;
    present_passes = entry;
    pthread_mutex_unlock(&initial_image_lock);
    return VK_SUCCESS;
}

static void bridge_vkDestroyRenderPass(VkDevice device, VkRenderPass pass, const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    pthread_mutex_lock(&initial_image_lock);
    present_pass **at = &present_passes;
    while (*at && ((*at)->device != device || (*at)->pass != pass)) at = &(*at)->next;
    present_pass *entry = *at;
    if (entry) *at = entry->next;
    pthread_mutex_unlock(&initial_image_lock);
    if (entry) {
        if (entry->copy) host_vkDestroyRenderPass(device, entry->copy, NULL);
        guest_renderpass_forget(device, entry->split);
        guest_renderpass_forget(device, entry->split_copy);
        free(entry);
    }
    host_vkDestroyRenderPass(device, pass, NULL);
}

static int has_image_layout(VkDescriptorType type) {
    return type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
           type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE || type == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
}

static void bridge_vkUpdateDescriptorSets(VkDevice device, uint32_t count, const VkWriteDescriptorSet *writes,
                                         uint32_t copy_count, const VkCopyDescriptorSet *copies) {
    size_t descriptors = 0;
    if (wsi_copy_enabled())
        for (uint32_t i = 0; i < count; i++)
            if (has_image_layout(writes[i].descriptorType)) descriptors += writes[i].descriptorCount;
    if (!descriptors) {
        host_vkUpdateDescriptorSets(device, count, writes, copy_count, copies);
        return;
    }
    VkWriteDescriptorSet *translated = malloc((size_t)count * sizeof(*translated));
    VkDescriptorImageInfo *images = malloc(descriptors * sizeof(*images));
    if (!translated || !images) die("guest Vulkan: out of memory translating image descriptors");
    memcpy(translated, writes, (size_t)count * sizeof(*translated));
    VkDescriptorImageInfo *image = images;
    pthread_mutex_lock(&initial_image_lock);
    for (uint32_t i = 0; i < count; i++) {
        if (!has_image_layout(writes[i].descriptorType)) continue;
        translated[i].pImageInfo = image;
        for (uint32_t j = 0; j < writes[i].descriptorCount; j++, image++) {
            *image = writes[i].pImageInfo[j];
            if (image->imageLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                image->imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            for (present_view *v = present_views; v; v = v->next)
                if (v->device == device && v->view == image->imageView && v->copy_image) {
                    image->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                    break;
                }
        }
    }
    pthread_mutex_unlock(&initial_image_lock);
    host_vkUpdateDescriptorSets(device, count, translated, copy_count, copies);
    free(images);
    free(translated);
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
    if (guest_resource_trace())
        LOG("[guest-vk resource] f%llu begin pass cmd=%p pass=%p fb=%p %ux%u",
            (unsigned long long)dm_guest_frame(), (void *)cmd, (void *)info->renderPass, (void *)info->framebuffer,
            info->renderArea.extent.width, info->renderArea.extent.height);
    VkRenderPassBeginInfo translated = *info;
    guest_pass_split split = {0};
    VkDevice device = VK_NULL_HANDLE;
    pthread_mutex_lock(&initial_image_lock);
    present_framebuffer *f = present_framebuffers;
    while (f && f->framebuffer != info->framebuffer) f = f->next;
    for (present_pass *p = present_passes; p; p = p->next) {
        if (p->pass != info->renderPass || (f && p->device != f->device)) continue;
        device = p->device;
        if (f && f->copy_color && p->copy) {
            translated.renderPass = p->copy;
            split = p->split_copy;
        } else split = p->split;
        break;
    }
    pthread_mutex_unlock(&initial_image_lock);
    // Recording must complete before the application can destroy this
    // framebuffer. Its immutable list stays alive across these WSI lookups.
    for (uint32_t i = 0; f && i < f->image_count; i++)
        if (guest_wsi_image_state(f->images[i]) == WSI_IMAGE_ACQUIRED) flush_acquired_color(cmd, f->images[i]);
    if (split.start && !info->pNext && contents == VK_SUBPASS_CONTENTS_INLINE)
        translated.renderPass = guest_pass_record(device, cmd, info, split);
    host_vkCmdBeginRenderPass(cmd, &translated, contents);
}

static VkPipelineStageFlags guest_stages_for_access(VkPipelineStageFlags stages, VkAccessFlags access) {
    if (stages & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT) return stages;
    if ((access & (VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT)) &&
        !(stages & VK_PIPELINE_STAGE_TRANSFER_BIT))
        stages |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    const VkPipelineStageFlags shaders = VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
        VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT | VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT |
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if ((access & (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT)) && !(stages & shaders))
        stages |= VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    return stages;
}

static __attribute__((used)) void emit_barriers(const pipeline_barriers *b) {
    guest_pass_pause(b->cmd);
    VkPipelineStageFlags src = b->src, dst = b->dst;
    VkDependencyFlags flags = b->flags;
    if (staging_buffers_enabled()) flags &= ~VK_DEPENDENCY_DEVICE_GROUP_BIT;
    VkImageMemoryBarrier local[4], *translated = NULL;
    VkBufferMemoryBarrier *staging_barriers = NULL;
    uint32_t buffer_count = b->buffer_count;
    uint32_t kept = 0;
    int trace = guest_layout_trace_enabled();
    for (uint32_t i = 0; i < b->image_count; i++) {
        const VkImageMemoryBarrier *barrier = &b->images[i];
        if (staging_buffers_enabled()) {
            src = guest_stages_for_access(src, barrier->srcAccessMask);
            dst = guest_stages_for_access(dst, barrier->dstAccessMask);
        }
        const guest_staging_image *staging = staging_find(barrier->image);
        if (staging) {
            if (!staging_barriers) {
                staging_barriers = malloc(((size_t)b->buffer_count + b->image_count) * sizeof(*staging_barriers));
                if (!staging_barriers) die("guest Vulkan: out of memory translating staging barriers");
                if (b->buffer_count)
                    memcpy(staging_barriers, b->buffers, b->buffer_count * sizeof(*staging_barriers));
            }
            staging_barriers[buffer_count++] = (VkBufferMemoryBarrier){
                .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                .srcAccessMask = barrier->srcAccessMask, .dstAccessMask = barrier->dstAccessMask,
                .srcQueueFamilyIndex = barrier->srcQueueFamilyIndex, .dstQueueFamilyIndex = barrier->dstQueueFamilyIndex,
                .buffer = staging->buffer, .size = VK_WHOLE_SIZE,
            };
        }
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
        VkImageLayout old_layout = wsi_copy_layout(barrier->oldLayout);
        VkImageLayout new_layout = wsi_copy_layout(barrier->newLayout);
        int remap = old_layout != barrier->oldLayout || new_layout != barrier->newLayout;
        int copy = (remap || preparation) &&
            (wsi_copy_image(barrier->image) || guest_image_sampled_color(barrier->image));
        int defer = !copy && preparation &&
            ((state == WSI_IMAGE_READY && barrier->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED) ||
             (state == WSI_IMAGE_PRESENTED && barrier->oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR));
        int undefined = barrier->oldLayout == VK_IMAGE_LAYOUT_PREINITIALIZED && guest_image_started_undefined(barrier->image);
        if ((staging || defer || undefined || (copy && remap)) && !translated) {
            size_t bytes = (size_t)b->image_count * sizeof(*translated);
            translated = b->image_count <= sizeof(local) / sizeof(*local) ? local : malloc(bytes);
            if (!translated) die("guest Vulkan: out of memory translating image layouts");
            memcpy(translated, b->images, kept * sizeof(*translated));
        }
        if (staging) continue;
        if (defer) {
            defer_color(b, barrier);
            continue;
        }
        // A frame may only transition to PRESENT without starting a render
        // pass. In that case the explicit barrier is the first use of COLOR.
        if (state == WSI_IMAGE_ACQUIRED && from_color) flush_acquired_color(b->cmd, barrier->image);
        if (translated) {
            translated[kept] = *barrier;
            if (undefined) translated[kept].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (copy && remap) {
                translated[kept].oldLayout = old_layout;
                translated[kept].newLayout = new_layout;
            }
        }
        kept++;
    }
    // Preserve the guest execution dependency even if every image was deferred.
    host_vkCmdPipelineBarrier(b->cmd, src, dst, flags, b->memory_count, b->memory,
                              buffer_count, staging_barriers ? staging_barriers : b->buffers,
                              kept, translated ? translated : b->images);
    if (translated && translated != local) free(translated);
    free(staging_barriers);
}
