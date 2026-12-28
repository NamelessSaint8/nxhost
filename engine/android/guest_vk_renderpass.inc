// Some guest renderers issue transfers and resets during a render pass.
// Use compatible passes with STORE and resume with LOAD when recording
// those commands outside the pass. Bind state remains set on the command buffer.
typedef struct guest_pass_split {
    VkRenderPass start, resume;
} guest_pass_split;

static pthread_once_t guest_pass_once = PTHREAD_ONCE_INIT;
static int guest_split_enabled;

static void guest_split_configure(void) {
    const char *value = getenv("DM_GUEST_VK_SPLIT_PASSES");
    guest_split_enabled = value && atoi(value);
}

static int guest_split_passes(void) {
    pthread_once(&guest_pass_once, guest_split_configure);
    return guest_split_enabled;
}

static VkResult guest_renderpass_split(VkDevice device, const VkRenderPassCreateInfo *info,
                                      guest_pass_split *variant) {
    if (!guest_split_passes() || info->pNext || info->subpassCount != 1 || info->pSubpasses[0].pResolveAttachments)
        return VK_SUCCESS;
    VkRenderPassCreateInfo translated = *info;
    size_t bytes = (size_t)info->attachmentCount * sizeof(VkAttachmentDescription);
    VkAttachmentDescription *attachments = bytes ? malloc(bytes) : NULL;
    if (bytes && !attachments) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (bytes) memcpy(attachments, info->pAttachments, bytes);
    translated.pAttachments = attachments;
    for (uint32_t i = 0; i < info->attachmentCount; i++) {
        attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkResult result = host_vkCreateRenderPass(device, &translated, NULL, &variant->start);
    if (result == VK_SUCCESS) {
        for (uint32_t i = 0; i < info->attachmentCount; i++) {
            attachments[i].initialLayout = attachments[i].finalLayout;
            attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachments[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        }
        result = host_vkCreateRenderPass(device, &translated, NULL, &variant->resume);
        if (result != VK_SUCCESS) {
            host_vkDestroyRenderPass(device, variant->start, NULL);
            variant->start = VK_NULL_HANDLE;
        }
    }
    free(attachments);
    return result;
}

static void guest_renderpass_forget(VkDevice device, guest_pass_split variant) {
    if (variant.start) host_vkDestroyRenderPass(device, variant.start, NULL);
    if (variant.resume) host_vkDestroyRenderPass(device, variant.resume, NULL);
}

typedef struct guest_active_pass {
    VkDevice device;
    VkCommandBuffer command;
    VkRenderPassBeginInfo resume;
    unsigned queries;
    int suspended;
    struct guest_active_pass *next;
} guest_active_pass;

static pthread_mutex_t guest_pass_lock = PTHREAD_MUTEX_INITIALIZER;
static guest_active_pass *guest_active_passes;
static _Atomic unsigned guest_suspended_passes;

static guest_active_pass *guest_pass_find(VkCommandBuffer command) {
    guest_active_pass *p = guest_active_passes;
    while (p && p->command != command) p = p->next;
    return p;
}

static VkRenderPass guest_pass_record(VkDevice device, VkCommandBuffer cmd, const VkRenderPassBeginInfo *info,
                                     guest_pass_split split) {
    guest_active_pass *entry = malloc(sizeof(*entry));
    if (!entry) die("guest Vulkan: out of memory tracking a render pass");
    VkRenderPassBeginInfo resume = *info;
    resume.renderPass = split.resume;
    resume.clearValueCount = 0;
    resume.pClearValues = NULL;
    pthread_mutex_lock(&guest_pass_lock);
    *entry = (guest_active_pass){.device = device, .command = cmd, .resume = resume, .next = guest_active_passes};
    guest_active_passes = entry;
    pthread_mutex_unlock(&guest_pass_lock);
    return split.start;
}

static void guest_pass_pause(VkCommandBuffer command) {
    if (!guest_split_passes()) return;
    pthread_mutex_lock(&guest_pass_lock);
    guest_active_pass *p = guest_pass_find(command);
    int suspend = p && !p->suspended && !p->queries;
    if (suspend) {
        p->suspended = 1;
        atomic_fetch_add_explicit(&guest_suspended_passes, 1, memory_order_relaxed);
    }
    pthread_mutex_unlock(&guest_pass_lock);
    if (suspend) host_vkCmdEndRenderPass(command);
}

static void guest_pass_resume(VkCommandBuffer command) {
    if (!atomic_load_explicit(&guest_suspended_passes, memory_order_relaxed)) return;
    pthread_mutex_lock(&guest_pass_lock);
    guest_active_pass *p = guest_pass_find(command);
    int resume = p && p->suspended;
    if (resume) {
        p->suspended = 0;
        atomic_fetch_sub_explicit(&guest_suspended_passes, 1, memory_order_relaxed);
    }
    pthread_mutex_unlock(&guest_pass_lock);
    if (resume) host_vkCmdBeginRenderPass(command, &p->resume, VK_SUBPASS_CONTENTS_INLINE);
}

static int guest_pass_end(VkCommandBuffer command) {
    if (!guest_split_passes()) return 0;
    pthread_mutex_lock(&guest_pass_lock);
    guest_active_pass **at = &guest_active_passes;
    while (*at && (*at)->command != command) at = &(*at)->next;
    guest_active_pass *p = *at;
    if (p) *at = p->next;
    pthread_mutex_unlock(&guest_pass_lock);
    int suspended = p && p->suspended;
    if (suspended) atomic_fetch_sub_explicit(&guest_suspended_passes, 1, memory_order_relaxed);
    free(p);
    return suspended;
}

static void guest_pass_forget_device(VkDevice device) {
    if (!guest_split_passes()) return;
    pthread_mutex_lock(&guest_pass_lock);
    for (guest_active_pass **at = &guest_active_passes; *at;) {
        guest_active_pass *p = *at;
        if (p->device == device) {
            *at = p->next;
            if (p->suspended) atomic_fetch_sub_explicit(&guest_suspended_passes, 1, memory_order_relaxed);
            free(p);
        }
        else at = &p->next;
    }
    pthread_mutex_unlock(&guest_pass_lock);
}

static VkResult bridge_vkBeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo *info) {
    VkResult result = host_vkBeginCommandBuffer(cmd, info);
    if (result == VK_SUCCESS) guest_pass_end(cmd);
    return result;
}

static VkResult bridge_vkResetCommandBuffer(VkCommandBuffer cmd, VkCommandBufferResetFlags flags) {
    VkResult result = host_vkResetCommandBuffer(cmd, flags);
    if (result == VK_SUCCESS) guest_pass_end(cmd);
    return result;
}

static void bridge_vkFreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count,
                                       const VkCommandBuffer *commands) {
    if (guest_split_passes())
        for (uint32_t i = 0; i < count; i++) guest_pass_end(commands[i]);
    host_vkFreeCommandBuffers(device, pool, count, commands);
}

static void bridge_vkCmdDraw(VkCommandBuffer cmd, uint32_t vertices, uint32_t instances,
                            uint32_t first, uint32_t first_instance) {
    guest_pass_resume(cmd);
    host_vkCmdDraw(cmd, vertices, instances, first, first_instance);
}

static void bridge_vkCmdDrawIndexed(VkCommandBuffer cmd, uint32_t indices, uint32_t instances, uint32_t first,
                                   int32_t vertex_offset, uint32_t first_instance) {
    guest_pass_resume(cmd);
    host_vkCmdDrawIndexed(cmd, indices, instances, first, vertex_offset, first_instance);
}

static void bridge_vkCmdClearAttachments(VkCommandBuffer cmd, uint32_t count, const VkClearAttachment *attachments,
                                        uint32_t rect_count, const VkClearRect *rects) {
    guest_pass_resume(cmd);
    host_vkCmdClearAttachments(cmd, count, attachments, rect_count, rects);
}

static void bridge_vkCmdBeginQuery(VkCommandBuffer cmd, VkQueryPool pool, uint32_t query, VkQueryControlFlags flags) {
    guest_pass_resume(cmd);
    if (guest_split_passes()) {
        pthread_mutex_lock(&guest_pass_lock);
        guest_active_pass *p = guest_pass_find(cmd);
        if (p) p->queries++;
        pthread_mutex_unlock(&guest_pass_lock);
    }
    host_vkCmdBeginQuery(cmd, pool, query, flags);
}

static void bridge_vkCmdEndQuery(VkCommandBuffer cmd, VkQueryPool pool, uint32_t query) {
    host_vkCmdEndQuery(cmd, pool, query);
    if (guest_split_passes()) {
        pthread_mutex_lock(&guest_pass_lock);
        guest_active_pass *p = guest_pass_find(cmd);
        if (p && p->queries) p->queries--;
        pthread_mutex_unlock(&guest_pass_lock);
    }
}
