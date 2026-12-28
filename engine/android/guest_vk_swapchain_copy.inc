// Games that need an exact image count render to ordinary Vulkan images.
// Each acquire pairs one of those images with a native Android swapchain
// image. Present copies into the paired image and releases the guest slot.
struct guest_swapchain_copy {
    VkExtent2D extent;
    VkImage *native_images;
    VkDeviceMemory *memory;
    VkCommandPool pool;
    VkCommandBuffer command;
    uint32_t family;
    uint32_t next_image;
    int initialized;
};

static pthread_once_t wsi_copy_once = PTHREAD_ONCE_INIT;
static int wsi_copy_requested;

static void wsi_copy_init(void) {
    const char *value = getenv("DM_GUEST_VK_SWAPCHAIN_COPY");
    wsi_copy_requested = value && atoi(value);
}

static int wsi_copy_enabled(void) {
    pthread_once(&wsi_copy_once, wsi_copy_init);
    return wsi_copy_requested;
}

static int wsi_copy_surface(VkSurfaceKHR surface) {
    if (!wsi_copy_enabled()) return 0;
    pthread_mutex_lock(&wsi_mutex);
    guest_surface *s = wsi_surfaces;
    while (s && s->handle != surface) s = s->next;
    int available = s && s->source;
    pthread_mutex_unlock(&wsi_mutex);
    return available;
}

static int wsi_copy_image(VkImage image) {
    if (!wsi_copy_enabled()) return 0;
    int staged = 0;
    pthread_mutex_lock(&wsi_mutex);
    for (guest_swapchain *s = wsi_chains; s && !staged; s = s->next)
        if (s->copy)
            for (uint32_t i = 0; i < s->count; i++)
                if (s->images[i].image == image) { staged = 1; break; }
    pthread_mutex_unlock(&wsi_mutex);
    return staged;
}

static void wsi_destroy_copy(guest_swapchain *s) {
    guest_swapchain_copy *copy = s->copy;
    if (!copy) return;
    if (copy->pool) host_vkDestroyCommandPool(s->device, copy->pool, NULL);
    for (uint32_t i = 0; i < s->count; i++) {
        if (s->images[i].image) host_vkDestroyImage(s->device, s->images[i].image, NULL);
        if (copy->memory[i]) host_vkFreeMemory(s->device, copy->memory[i], NULL);
    }
    free(copy->native_images);
    free(copy->memory);
    free(copy);
}

static VkResult wsi_create_copy_images(guest_swapchain *s, VkPhysicalDevice physical,
                                      const VkSwapchainCreateInfoKHR *info) {
    const VkImageCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = info->imageFormat, .extent = {info->imageExtent.width, info->imageExtent.height, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    VkPhysicalDeviceMemoryProperties properties;
    host_vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    for (uint32_t i = 0; i < s->count; i++) {
        struct guest_swapchain_image *slot = &s->images[i];
        VkResult result = host_vkCreateImage(s->device, &create, NULL, &slot->image);
        if (result != VK_SUCCESS) return result;
        VkMemoryRequirements requirements;
        host_vkGetImageMemoryRequirements(s->device, slot->image, &requirements);
        uint32_t types = requirements.memoryTypeBits;
        for (uint32_t type = 0; type < properties.memoryTypeCount; type++)
            if (!(properties.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                types &= ~(1u << type);
        if (!types) return VK_ERROR_FEATURE_NOT_PRESENT;
        const VkMemoryAllocateInfo allocation = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size,
            .memoryTypeIndex = __builtin_ctz(types),
        };
        result = host_vkAllocateMemory(s->device, &allocation, NULL, &s->copy->memory[i]);
        if (result != VK_SUCCESS) return result;
        result = host_vkBindImageMemory(s->device, slot->image, s->copy->memory[i], 0);
        if (result != VK_SUCCESS) return result;
        slot->state = WSI_IMAGE_READY;
    }
    return VK_SUCCESS;
}

static VkResult wsi_create_copy_swapchain(guest_swapchain *s, const VkSwapchainCreateInfoKHR *info,
                                         VkSwapchainKHR *out) {
    pthread_mutex_lock(&wsi_mutex);
    guest_wsi_device *record = wsi_devices;
    while (record && record->device != s->device) record = record->next;
    VkPhysicalDevice physical = record ? record->physical : VK_NULL_HANDLE;
    pthread_mutex_unlock(&wsi_mutex);
    if (!physical) return VK_ERROR_INITIALIZATION_FAILED;
    VkSurfaceCapabilitiesKHR caps;
    VkResult result = host_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, info->surface, &caps);
    if (result != VK_SUCCESS) return result;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || info->pNext || info->flags ||
        !info->minImageCount || info->imageArrayLayers != 1 || info->imageSharingMode != VK_SHARING_MODE_EXCLUSIVE)
        return VK_ERROR_FEATURE_NOT_PRESENT;

    guest_swapchain_copy *copy = calloc(1, sizeof(*copy));
    if (!copy) return VK_ERROR_OUT_OF_HOST_MEMORY;
    s->copy = copy;
    copy->extent = info->imageExtent;
    copy->memory = calloc(info->minImageCount, sizeof(*copy->memory));
    s->images = calloc(info->minImageCount, sizeof(*s->images));
    result = VK_ERROR_OUT_OF_HOST_MEMORY;
    if (!copy->memory || !s->images) goto fail;
    s->count = info->minImageCount;
    result = wsi_create_copy_images(s, physical, info);
    if (result != VK_SUCCESS) goto fail;

    VkSwapchainCreateInfoKHR native = *info;
    if (native.minImageCount < caps.minImageCount) native.minImageCount = caps.minImageCount;
    native.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (native.compositeAlpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR &&
        !(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) &&
        (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR))
        native.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    result = host_vkCreateSwapchainKHR(s->device, &native, NULL, &chain);
    if (result != VK_SUCCESS) goto fail;
    uint32_t count = 0;
    result = host_vkGetSwapchainImagesKHR(s->device, chain, &count, NULL);
    if (result == VK_SUCCESS) {
        copy->native_images = calloc(count, sizeof(*copy->native_images));
        result = copy->native_images ?
            host_vkGetSwapchainImagesKHR(s->device, chain, &count, copy->native_images) : VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    if (result != VK_SUCCESS) {
        host_vkDestroySwapchainKHR(s->device, chain, NULL);
        goto fail;
    }
    LOG("[guest-vk] swapchain copy: %u guest images, %u Android images, %ux%u",
        s->count, count, copy->extent.width, copy->extent.height);
    *out = chain;
    return VK_SUCCESS;

fail:
    wsi_destroy_copy(s);
    free(s->images);
    return result;
}

static VkResult wsi_acquire_copy(guest_swapchain *s, uint64_t timeout, VkSemaphore semaphore,
                                 VkFence fence, uint32_t *index) {
    uint64_t start = now_ns();
    struct guest_swapchain_image *slot;
    uint32_t guest_index;
    pthread_mutex_lock(&wsi_mutex);
    for (;;) {
        slot = NULL;
        for (uint32_t i = 0; i < s->count; i++) {
            guest_index = (s->copy->next_image + i) % s->count;
            struct guest_swapchain_image *candidate = &s->images[guest_index];
            if (candidate->state == WSI_IMAGE_READY || candidate->state == WSI_IMAGE_PRESENTED) {
                slot = candidate;
                break;
            }
        }
        if (slot) break;
        if (!timeout) { pthread_mutex_unlock(&wsi_mutex); return VK_NOT_READY; }
        if (timeout == UINT64_MAX) pthread_cond_wait(&wsi_enqueued, &wsi_mutex);
        else {
            uint64_t end = timeout > UINT64_MAX - start ? UINT64_MAX : start + timeout;
            struct timespec deadline = {.tv_sec = end / 1000000000, .tv_nsec = end % 1000000000};
            if (pthread_cond_timedwait_monotonic_np(&wsi_enqueued, &wsi_mutex, &deadline) == ETIMEDOUT) {
                pthread_mutex_unlock(&wsi_mutex);
                return VK_TIMEOUT;
            }
        }
    }
    enum wsi_image_state previous = slot->state;
    slot->state = WSI_IMAGE_ACQUIRING;
    s->copy->next_image = (guest_index + 1) % s->count;
    pthread_mutex_unlock(&wsi_mutex);

    uint64_t elapsed = now_ns() - start;
    int finite_wait = timeout && timeout != UINT64_MAX;
    if (timeout != UINT64_MAX) timeout = timeout > elapsed ? timeout - elapsed : 0;
    uint32_t native_index;
    VkResult result = host_vkAcquireNextImageKHR(s->device, s->chain, timeout, semaphore, fence, &native_index);
    if (result == VK_NOT_READY && finite_wait) result = VK_TIMEOUT;
    pthread_mutex_lock(&wsi_mutex);
    if (wsi_succeeded(result)) {
        slot->native_index = native_index;
        *index = guest_index;
    } else {
        slot->state = previous;
        pthread_cond_broadcast(&wsi_enqueued);
    }
    pthread_mutex_unlock(&wsi_mutex);
    return result;
}

static VkResult wsi_begin_copy(guest_swapchain *s, uint32_t family) {
    guest_swapchain_copy *copy = s->copy;
    if (!copy->pool) {
        const VkCommandPoolCreateInfo pool = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        };
        VkResult result = host_vkCreateCommandPool(s->device, &pool, NULL, &copy->pool);
        if (result != VK_SUCCESS) return result;
        const VkCommandBufferAllocateInfo buffers = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = copy->pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
        };
        result = host_vkAllocateCommandBuffers(s->device, &buffers, &copy->command);
        if (result != VK_SUCCESS) {
            host_vkDestroyCommandPool(s->device, copy->pool, NULL);
            copy->pool = VK_NULL_HANDLE;
            return result;
        }
        copy->family = family;
    }
    if (copy->family != family) return VK_ERROR_INITIALIZATION_FAILED;
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    return host_vkBeginCommandBuffer(copy->command, &begin);
}

static VkResult wsi_initialize_copy_images(guest_swapchain *s, VkQueue queue, uint32_t family) {
    // Initialize the render images once before the first guest submission on
    // this queue. Some games use them in a render pass with a defined layout.
    VkFence fence;
    const VkFenceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkResult result = host_vkCreateFence(s->device, &create, NULL, &fence);
    if (result != VK_SUCCESS) return result;
    result = wsi_begin_copy(s, family);
    if (result == VK_SUCCESS) {
        VkCommandBuffer cmd = s->copy->command;
        for (uint32_t i = 0; i < s->count; i++) {
            const VkImageMemoryBarrier barrier = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = s->images[i].image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };
            host_vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                     0, 0, NULL, 0, NULL, 1, &barrier);
        }
        result = host_vkEndCommandBuffer(cmd);
        if (result == VK_SUCCESS) {
            const VkSubmitInfo submit = {
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd,
            };
            result = host_vkQueueSubmit(queue, 1, &submit, fence);
            if (result == VK_SUCCESS) {
                result = host_vkWaitForFences(s->device, 1, &fence, VK_TRUE, UINT64_MAX);
                if (result != VK_SUCCESS) {
                    host_vkQueueWaitIdle(queue);
                    result = VK_ERROR_DEVICE_LOST;
                }
            }
        }
    }
    host_vkDestroyFence(s->device, fence, NULL);
    if (result == VK_SUCCESS) s->copy->initialized = 1;
    return result;
}

static VkResult wsi_submit_copy(guest_swapchain *s, VkQueue queue, uint32_t family, uint32_t index,
                                const int crop[4], VkSubmitInfo *submit, VkFence fence) {
    guest_swapchain_copy *copy = s->copy;
    VkResult result = wsi_begin_copy(s, family);
    if (result != VK_SUCCESS) return result;
    VkCommandBuffer cmd = copy->command;
    const VkImage src = s->images[index].image, dst = copy->native_images[s->images[index].native_index];
    VkImageMemoryBarrier barriers[] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
         .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = src,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = dst,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}},
    };
    host_vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 2, barriers);
    VkImageCopy region = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .extent = {copy->extent.width, copy->extent.height, 1},
    };
    if (crop[2] > 0 && crop[3] > 0 && (uint32_t)(crop[0] + crop[2]) <= copy->extent.width &&
        (uint32_t)(crop[1] + crop[3]) <= copy->extent.height) {
        region.srcOffset = region.dstOffset = (VkOffset3D){crop[0], crop[1], 0};
        region.extent = (VkExtent3D){(uint32_t)crop[2], (uint32_t)crop[3], 1};
    }
    host_vkCmdCopyImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].dstAccessMask = 0;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = 0;
    host_vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, NULL, 0, NULL, 2, barriers);
    result = host_vkEndCommandBuffer(cmd);
    if (result != VK_SUCCESS) return result;
    submit->commandBufferCount = 1;
    submit->pCommandBuffers = &copy->command;
    return host_vkQueueSubmit(queue, 1, submit, fence);
}
