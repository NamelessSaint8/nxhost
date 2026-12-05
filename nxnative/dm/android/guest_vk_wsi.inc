// The Switch guest may recycle a pair of frame semaphores before Android's
// larger swapchain has finished its waits. Keep the guest's native handles and
// wait for exactly the previous consumer when a semaphore is about to be used
// again. Queue fences cover submit waits, while present fences also cover WSI.
typedef struct guest_wsi_event {
    VkDevice device;
    VkFence fence;
    VkSwapchainKHR swapchain;
    VkSemaphore *semaphores;
    size_t count, capacity;
    unsigned waiters;
    enum { WSI_FREE, WSI_PREPARING, WSI_PENDING } state;
    struct guest_wsi_event *next;
} guest_wsi_event;

typedef struct guest_acquire {
    VkDevice device;
    VkSemaphore semaphore;
    int unconsumed;
    struct guest_acquire *next;
} guest_acquire;

typedef struct guest_queue {
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    struct guest_queue *next;
} guest_queue;

typedef struct guest_wsi_device {
    VkDevice device;
    VkPhysicalDevice physical;
    struct guest_wsi_device *next;
} guest_wsi_device;

typedef struct guest_swapchain_copy guest_swapchain_copy;
enum wsi_image_state {
    WSI_IMAGE_UNTRACKED, WSI_IMAGE_READY, WSI_IMAGE_ACQUIRED, WSI_IMAGE_PRESENTED, WSI_IMAGE_ACQUIRING,
};
typedef struct guest_swapchain {
    VkDevice device;
    VkSwapchainKHR chain;
    dm_vk_image_source *source;
    uint32_t count;
    struct guest_swapchain_image { VkImage image; enum wsi_image_state state; uint32_t native_index; } *images;
    guest_swapchain_copy *copy;
    struct guest_swapchain *next;
} guest_swapchain;

typedef struct guest_surface {
    VkSurfaceKHR handle;
    dm_vk_image_source *source;
    struct guest_surface *next;
} guest_surface;

static pthread_mutex_t wsi_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wsi_enqueued = PTHREAD_COND_INITIALIZER;
static guest_wsi_event *wsi_events;
static guest_acquire *wsi_acquires;
static guest_queue *wsi_queues;
static guest_wsi_device *wsi_devices;
static guest_swapchain *wsi_chains;
static guest_surface *wsi_surfaces;

static int wsi_add_surface(VkSurfaceKHR handle, dm_vk_image_source *source) {
    guest_surface *s = malloc(sizeof(*s));
    if (!s) return 0;
    pthread_mutex_lock(&wsi_mutex);
    *s = (guest_surface){handle, source, wsi_surfaces};
    wsi_surfaces = s;
    pthread_mutex_unlock(&wsi_mutex);
    return 1;
}

static dm_vk_image_source *wsi_remove_surface(VkSurfaceKHR handle) {
    pthread_mutex_lock(&wsi_mutex);
    guest_surface **at = &wsi_surfaces;
    while (*at && (*at)->handle != handle) at = &(*at)->next;
    dm_vk_image_source *source = NULL;
    if (*at) {
        guest_surface *s = *at;
        *at = s->next;
        source = s->source;
        free(s);
    }
    pthread_mutex_unlock(&wsi_mutex);
    return source;
}

static int wsi_trace(void) {
#ifndef DM_RELEASE
    const char *trace = getenv("DM_GUEST_VK_LAYOUT_TRACE");
    return trace && atoi(trace);
#else
    return 0;
#endif
}

static int wsi_succeeded(VkResult result) {
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}

static int wsi_present_enqueued(VkResult result) {
    return wsi_succeeded(result) || result == VK_ERROR_OUT_OF_DATE_KHR ||
           result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT;
}

// All object-list operations take wsi_mutex. The game externally synchronizes
// lifetime of its handles, as required by Vulkan.
static guest_swapchain *wsi_chain(VkDevice device, VkSwapchainKHR chain) {
    for (guest_swapchain *s = wsi_chains; s; s = s->next)
        if (s->device == device && s->chain == chain) return s;
    return NULL;
}

static int guest_wsi_image_state(VkImage image) {
    int state = 0;
    pthread_mutex_lock(&wsi_mutex);
    for (guest_swapchain *s = wsi_chains; s && !state; s = s->next)
        for (uint32_t i = 0; i < s->count; i++)
            if (s->images[i].image == image) { state = s->images[i].state; break; }
    pthread_mutex_unlock(&wsi_mutex);
    return state;
}

static guest_acquire *wsi_acquire(VkDevice device, VkSemaphore semaphore) {
    for (guest_acquire *a = wsi_acquires; a; a = a->next)
        if (a->device == device && a->semaphore == semaphore) return a;
    return NULL;
}

static VkDevice wsi_queue_device(VkQueue queue, uint32_t *family) {
    VkDevice device = VK_NULL_HANDLE;
    pthread_mutex_lock(&wsi_mutex);
    for (guest_queue *q = wsi_queues; q; q = q->next)
        if (q->queue == queue) {
            device = q->device;
            if (family) *family = q->family;
            break;
        }
    pthread_mutex_unlock(&wsi_mutex);
    return device;
}

#include "guest_vk_swapchain_copy.inc"

static VkResult wsi_event_create_locked(VkDevice device, size_t capacity, VkSwapchainKHR swapchain, guest_wsi_event **out) {
    VkResult result = VK_SUCCESS;
    guest_wsi_event *event;
    for (event = wsi_events; event; event = event->next) {
        if (event->device != device || event->waiters || event->state == WSI_PREPARING) continue;
        if (event->state == WSI_PENDING) {
            result = host_vkWaitForFences(device, 1, &event->fence, VK_TRUE, 0);
            if (result == VK_TIMEOUT) { result = VK_SUCCESS; continue; }
            if (result != VK_SUCCESS) break;
        }
        result = host_vkResetFences(device, 1, &event->fence);
        break;
    }
    if (!event && result == VK_SUCCESS) {
        event = calloc(1, sizeof(*event));
        if (!event) result = VK_ERROR_OUT_OF_HOST_MEMORY;
        else {
            const VkFenceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            result = host_vkCreateFence(device, &create, NULL, &event->fence);
            if (result == VK_SUCCESS) {
                event->device = device;
                event->next = wsi_events;
                wsi_events = event;
            } else {
                free(event);
                event = NULL;
            }
        }
    }
    if (result == VK_SUCCESS) {
        event->state = WSI_FREE;
        event->count = 0;
        if (capacity > event->capacity) {
            VkSemaphore *storage = realloc(event->semaphores, capacity * sizeof(*storage));
            if (!storage) result = VK_ERROR_OUT_OF_HOST_MEMORY;
            else {
                event->semaphores = storage;
                event->capacity = capacity;
            }
        }
        if (result == VK_SUCCESS) {
            event->swapchain = swapchain;
            event->state = WSI_PREPARING;
            *out = event;
        }
    }
    return result;
}

static void wsi_event_finish(guest_wsi_event *event, int pending, int consumed) {
    pthread_mutex_lock(&wsi_mutex);
    if (consumed)
        for (size_t i = 0; i < event->count; i++) {
            guest_acquire *a = wsi_acquire(event->device, event->semaphores[i]);
            if (a) a->unconsumed = 0;
        }
    event->state = pending ? WSI_PENDING : WSI_FREE;
    pthread_cond_broadcast(&wsi_enqueued);
    pthread_mutex_unlock(&wsi_mutex);
}

static int wsi_event_matches(const guest_wsi_event *event, VkSemaphore semaphore, VkSwapchainKHR swapchain) {
    if (swapchain) return event->swapchain == swapchain;
    if (!semaphore) return 1;
    for (size_t i = 0; i < event->count; i++)
        if (event->semaphores[i] == semaphore) return 1;
    return 0;
}

static VkResult wsi_wait(VkDevice device, VkSemaphore semaphore, VkSwapchainKHR swapchain, uint64_t timeout) {
    uint64_t start = now_ns();
    pthread_mutex_lock(&wsi_mutex);
    for (;;) {
        guest_wsi_event *event;
        for (event = wsi_events; event; event = event->next)
            if (event->device == device && event->state != WSI_FREE &&
                wsi_event_matches(event, semaphore, swapchain)) break;
        if (!event) break;
        if (event->state == WSI_PREPARING) {
            // A concurrent queue call has reserved this fence but has not
            // published whether it enqueued work. Never wait on it yet.
            if (timeout == UINT64_MAX) pthread_cond_wait(&wsi_enqueued, &wsi_mutex);
            else {
                uint64_t end = timeout > UINT64_MAX - start ? UINT64_MAX : start + timeout;
                struct timespec deadline = {.tv_sec = end / 1000000000, .tv_nsec = end % 1000000000};
                if (!timeout || pthread_cond_timedwait_monotonic_np(&wsi_enqueued, &wsi_mutex, &deadline) == ETIMEDOUT) {
                    pthread_mutex_unlock(&wsi_mutex);
                    return VK_TIMEOUT;
                }
            }
            continue;
        }
        uint64_t elapsed = now_ns() - start;
        uint64_t remaining = timeout == UINT64_MAX ? timeout : timeout > elapsed ? timeout - elapsed : 0;
        event->waiters++;
        pthread_mutex_unlock(&wsi_mutex);
        VkResult result = host_vkWaitForFences(device, 1, &event->fence, VK_TRUE, remaining);
        pthread_mutex_lock(&wsi_mutex);
        event->waiters--;
        if (result == VK_SUCCESS) event->state = WSI_FREE;
        else { pthread_mutex_unlock(&wsi_mutex); return result; }
    }
    pthread_mutex_unlock(&wsi_mutex);
    return VK_SUCCESS;
}

static void bridge_vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue *out) {
    host_vkGetDeviceQueue(device, family, index, out);
    if (!*out) return;
    pthread_mutex_lock(&wsi_mutex);
    guest_queue *q;
    for (q = wsi_queues; q; q = q->next) if (q->queue == *out) break;
    if (!q) {
        q = malloc(sizeof(*q));
        if (!q) die("guest Vulkan: cannot track a device queue");
        *q = (guest_queue){device, *out, family, wsi_queues};
        wsi_queues = q;
    }
    pthread_mutex_unlock(&wsi_mutex);
}

static VkResult bridge_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice physical, VkSurfaceKHR surface,
                                                                VkSurfaceCapabilitiesKHR *caps) {
    VkResult result = host_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, caps);
    if (result == VK_SUCCESS && wsi_trace())
        LOG("[guest-vk] VI caps image count %u..%u extent %ux%u range %ux%u..%ux%u transform %#x current %#x alpha %#x",
            caps->minImageCount, caps->maxImageCount, caps->currentExtent.width, caps->currentExtent.height,
            caps->minImageExtent.width, caps->minImageExtent.height, caps->maxImageExtent.width,
            caps->maxImageExtent.height, caps->supportedTransforms, caps->currentTransform, caps->supportedCompositeAlpha);
    if (result == VK_SUCCESS && wsi_copy_surface(surface) && (caps->supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        if (caps->minImageCount > 2) caps->minImageCount = 2;
        if (caps->supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
            caps->supportedCompositeAlpha |= VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    }
    return result;
}

static VkResult bridge_vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                                           const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    if (allocator) return unsupported_allocator();
    guest_swapchain *chain = calloc(1, sizeof(*chain));
    if (!chain) return VK_ERROR_OUT_OF_HOST_MEMORY;
    chain->device = device;
    pthread_mutex_lock(&wsi_mutex);
    for (guest_surface *s = wsi_surfaces; s; s = s->next)
        if (s->handle == info->surface) { chain->source = s->source; break; }
    pthread_mutex_unlock(&wsi_mutex);
    VkResult result = wsi_copy_enabled() && chain->source ?
        wsi_create_copy_swapchain(chain, info, out) : host_vkCreateSwapchainKHR(device, info, NULL, out);
    if (wsi_trace())
        LOG("[guest-vk] create swapchain: %d (images=%u, format=%d, extent=%ux%u, mode=%d, transform=%#x)",
            result, info->minImageCount, info->imageFormat, info->imageExtent.width, info->imageExtent.height,
            info->presentMode, info->preTransform);
    if (result != VK_SUCCESS) { free(chain); return result; }
    pthread_mutex_lock(&wsi_mutex);
    chain->chain = *out;
    chain->next = wsi_chains;
    wsi_chains = chain;
    pthread_mutex_unlock(&wsi_mutex);
    if (dm_guest_overlay_buffer_extent)
        dm_guest_overlay_buffer_extent(chain->source ? 0 : info->imageExtent.width,
                                       chain->source ? 0 : info->imageExtent.height);
    return result;
}

static VkResult bridge_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR chain,
                                               uint32_t *count, VkImage *images) {
    pthread_mutex_lock(&wsi_mutex);
    guest_swapchain *s = wsi_chain(device, chain);
    if (s && s->copy) {
        uint32_t n = images && *count < s->count ? *count : s->count;
        for (uint32_t i = 0; images && i < n; i++) images[i] = s->images[i].image;
        *count = n;
        VkResult result = n < s->count ? VK_INCOMPLETE : VK_SUCCESS;
        pthread_mutex_unlock(&wsi_mutex);
        return result;
    }
    pthread_mutex_unlock(&wsi_mutex);
    VkResult result = host_vkGetSwapchainImagesKHR(device, chain, count, images);
    if (!images || (result != VK_SUCCESS && result != VK_INCOMPLETE)) return result;
    pthread_mutex_lock(&wsi_mutex);
    s = wsi_chain(device, chain);
    if (s && s->count < *count) {
        struct guest_swapchain_image *entries = realloc(s->images, *count * sizeof(*entries));
        if (!entries) { pthread_mutex_unlock(&wsi_mutex); return VK_ERROR_OUT_OF_HOST_MEMORY; }
        memset(entries + s->count, 0, (*count - s->count) * sizeof(*entries));
        s->images = entries;
        s->count = *count;
    }
    if (s)
        for (uint32_t i = 0; i < *count; i++) {
            s->images[i].image = images[i];
            if (!s->images[i].state) s->images[i].state = WSI_IMAGE_READY;
        }
    pthread_mutex_unlock(&wsi_mutex);
    return result;
}

static VkResult bridge_vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR chain, uint64_t timeout,
                                             VkSemaphore semaphore, VkFence fence, uint32_t *index) {
    uint64_t start = now_ns();
    if (semaphore) {
        VkResult result = wsi_wait(device, semaphore, VK_NULL_HANDLE, timeout);
        if (result != VK_SUCCESS) return result == VK_TIMEOUT && !timeout ? VK_NOT_READY : result;
        pthread_mutex_lock(&wsi_mutex);
        guest_acquire *a = wsi_acquire(device, semaphore);
        if (!a) {
            a = calloc(1, sizeof(*a));
            if (!a) { pthread_mutex_unlock(&wsi_mutex); return VK_ERROR_OUT_OF_HOST_MEMORY; }
            *a = (guest_acquire){device, semaphore, 0, wsi_acquires};
            wsi_acquires = a;
        }
        pthread_mutex_unlock(&wsi_mutex);
        uint64_t elapsed = now_ns() - start;
        if (timeout != UINT64_MAX) timeout = timeout > elapsed ? timeout - elapsed : 0;
    }
    pthread_mutex_lock(&wsi_mutex);
    guest_swapchain *swapchain = wsi_chain(device, chain);
    pthread_mutex_unlock(&wsi_mutex);
    VkResult result = swapchain && swapchain->copy ?
        wsi_acquire_copy(swapchain, timeout, semaphore, fence, index) :
        host_vkAcquireNextImageKHR(device, chain, timeout, semaphore, fence, index);
    if (wsi_succeeded(result)) {
        pthread_mutex_lock(&wsi_mutex);
        guest_swapchain *s = wsi_chain(device, chain);
        if (s && *index < s->count) s->images[*index].state = WSI_IMAGE_ACQUIRED;
        guest_acquire *a = semaphore ? wsi_acquire(device, semaphore) : NULL;
        if (a) a->unconsumed = 1;
        if (wsi_trace()) LOG("[guest-wsi] acquire %p image %u (%p) semaphore %p fence %p",
                             (void *)chain, *index, s && *index < s->count ? (void *)s->images[*index].image : NULL,
                             (void *)semaphore, (void *)fence);
        pthread_mutex_unlock(&wsi_mutex);
    }
    return result;
}

static VkResult wsi_submit(VkQueue queue, uint32_t count, const VkSubmitInfo *submits, VkFence fence) {
    uint32_t family = 0;
    VkDevice device = wsi_queue_device(queue, &family);
    if (!device) return host_vkQueueSubmit(queue, count, submits, fence);
    if (wsi_copy_enabled()) {
        pthread_mutex_lock(&wsi_mutex);
        VkResult result = VK_SUCCESS;
        for (guest_swapchain *s = wsi_chains; s && result == VK_SUCCESS; s = s->next)
            if (s->device == device && s->copy && !s->copy->initialized)
                result = wsi_initialize_copy_images(s, queue, family);
        pthread_mutex_unlock(&wsi_mutex);
        if (result != VK_SUCCESS) return result;
    }
    size_t waits = 0;
    for (uint32_t i = 0; i < count; i++)
        for (uint32_t j = 0; j < submits[i].signalSemaphoreCount; j++) {
            VkResult result = wsi_wait(device, submits[i].pSignalSemaphores[j], VK_NULL_HANDLE, UINT64_MAX);
            if (result != VK_SUCCESS) return result;
        }
    pthread_mutex_lock(&wsi_mutex);
    for (uint32_t i = 0; i < count; i++)
        for (uint32_t j = 0; j < submits[i].waitSemaphoreCount; j++) {
            guest_acquire *a = wsi_acquire(device, submits[i].pWaitSemaphores[j]);
            if (a && a->unconsumed) waits++;
        }
    guest_wsi_event *event = NULL;
    if (waits) {
        VkResult result = wsi_event_create_locked(device, waits, VK_NULL_HANDLE, &event);
        if (result != VK_SUCCESS) { pthread_mutex_unlock(&wsi_mutex); return result; }
        for (uint32_t i = 0; i < count; i++)
            for (uint32_t j = 0; j < submits[i].waitSemaphoreCount; j++) {
                guest_acquire *a = wsi_acquire(device, submits[i].pWaitSemaphores[j]);
                if (a && a->unconsumed)
                    event->semaphores[event->count++] = a->semaphore;
            }
    }
    pthread_mutex_unlock(&wsi_mutex);
    if (wsi_trace())
        for (uint32_t i = 0; i < count; i++) {
            LOG("[guest-wsi] submit queue %p batch %u cmd %u wait %u signal %u fence %p", (void *)queue, i,
                submits[i].commandBufferCount, submits[i].waitSemaphoreCount, submits[i].signalSemaphoreCount, (void *)fence);
            for (uint32_t j = 0; j < submits[i].commandBufferCount; j++)
                LOG("[guest-wsi] submit buffer %p", (void *)submits[i].pCommandBuffers[j]);
            for (uint32_t j = 0; j < submits[i].waitSemaphoreCount; j++)
                LOG("[guest-wsi] submit wait %p stages %#x", (void *)submits[i].pWaitSemaphores[j], submits[i].pWaitDstStageMask[j]);
            for (uint32_t j = 0; j < submits[i].signalSemaphoreCount; j++)
                LOG("[guest-wsi] submit signal %p", (void *)submits[i].pSignalSemaphores[j]);
        }
    VkResult result = host_vkQueueSubmit(queue, count, submits, fence || !event ? fence : event->fence);
    if (!event) return result;
    int enqueued = result == VK_SUCCESS;
    if (enqueued && fence) {
        // The guest owns its fence and can reset it before we see another
        // acquire. A second submission marks completion without replacing it.
        VkResult marker = host_vkQueueSubmit(queue, 0, NULL, event->fence);
        if (marker != VK_SUCCESS) {
            enqueued = 0;
            // The work already went to the queue. Complete it before
            // releasing the semaphore, only on marker allocation failure.
            if (host_vkQueueWaitIdle(queue) != VK_SUCCESS) result = VK_ERROR_DEVICE_LOST;
        }
    }
    wsi_event_finish(event, enqueued, result == VK_SUCCESS);
    return result;
}

static VkResult wsi_present(VkQueue queue, const VkPresentInfoKHR *info) {
    uint32_t family = 0;
    VkDevice device = wsi_queue_device(queue, &family);
    guest_swapchain *staged = NULL;
    if (wsi_copy_enabled()) {
        pthread_mutex_lock(&wsi_mutex);
        for (uint32_t i = 0; i < info->swapchainCount; i++) {
            guest_swapchain *s = wsi_chain(device, info->pSwapchains[i]);
            if (s && s->copy) { staged = s; break; }
        }
        pthread_mutex_unlock(&wsi_mutex);
    }
    if (staged && (info->swapchainCount != 1 || info->pNext || info->pImageIndices[0] >= staged->count ||
                   staged->images[info->pImageIndices[0]].state != WSI_IMAGE_ACQUIRED))
        return VK_ERROR_INITIALIZATION_FAILED;
    uint32_t native_index = 0;
    int crop[4] = {0};
    if (staged) dm_vi_layer_crop(crop);
    int track = staged || (device && info->waitSemaphoreCount && info->swapchainCount);
    int present_fence = track && !staged && guest_wsi_has_present_fences(device);
    const VkPresentInfoKHR *host_info = info;
    VkPresentInfoKHR copy;
    VkSwapchainPresentFenceInfoEXT fence_info;
    guest_wsi_event *primary = NULL;
    if (track) {
        // All wait semaphores are shared by the batch. Khronos guarantees
        // their retirement once any one associated present fence signals.
        pthread_mutex_lock(&wsi_mutex);
        VkResult result = wsi_event_create_locked(device, info->waitSemaphoreCount, info->pSwapchains[0], &primary);
        if (result != VK_SUCCESS) { pthread_mutex_unlock(&wsi_mutex); return result; }
        if (info->waitSemaphoreCount)
            memcpy(primary->semaphores, info->pWaitSemaphores, info->waitSemaphoreCount * sizeof(*primary->semaphores));
        primary->count = info->waitSemaphoreCount;
        pthread_mutex_unlock(&wsi_mutex);
    }
    VkFence one_fence = primary ? primary->fence : VK_NULL_HANDLE;
    VkFence *fences = &one_fence;
    if (present_fence && info->swapchainCount > 1) {
        fences = calloc(info->swapchainCount, sizeof(*fences));
        if (!fences) { wsi_event_finish(primary, 0, 0); return VK_ERROR_OUT_OF_HOST_MEMORY; }
        fences[0] = primary->fence;
    }
    if (present_fence) {
        fence_info = (VkSwapchainPresentFenceInfoEXT){
            .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT, .pNext = info->pNext,
            .swapchainCount = info->swapchainCount, .pFences = fences};
        copy = *info;
        copy.pNext = &fence_info;
        host_info = &copy;
    } else if (primary) {
        // Pre-maintenance WSI has no present-fence API. Consume the game's
        // binary semaphores on the queue and wait for that GPU batch only.
        // The presentation engine doesn't see a semaphore it can retain.
        VkPipelineStageFlags stages_on_stack[8];
        VkPipelineStageFlags *stages = stages_on_stack;
        if (info->waitSemaphoreCount > sizeof(stages_on_stack) / sizeof(*stages_on_stack)) {
            stages = malloc(info->waitSemaphoreCount * sizeof(*stages));
            if (!stages) { wsi_event_finish(primary, 0, 0); return VK_ERROR_OUT_OF_HOST_MEMORY; }
        }
        for (uint32_t i = 0; i < info->waitSemaphoreCount; i++) stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo consume = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = info->waitSemaphoreCount,
            .pWaitSemaphores = info->pWaitSemaphores, .pWaitDstStageMask = stages};
        VkResult result;
        if (staged) {
            uint32_t index = info->pImageIndices[0];
            native_index = staged->images[index].native_index;
            result = wsi_submit_copy(staged, queue, family, index, crop, &consume, one_fence);
        } else result = host_vkQueueSubmit(queue, 1, &consume, one_fence);
        if (stages != stages_on_stack) free(stages);
        if (result != VK_SUCCESS) { wsi_event_finish(primary, 0, 0); return result; }
        result = host_vkWaitForFences(device, 1, &one_fence, VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS) {
            wsi_event_finish(primary, 1, 1);
            return VK_ERROR_DEVICE_LOST;
        }
        copy = *info;
        copy.waitSemaphoreCount = 0;
        copy.pWaitSemaphores = NULL;
        if (staged) copy.pImageIndices = &native_index;
        host_info = &copy;
    }
    VkResult result = host_vkQueuePresentKHR(queue, host_info);
    if (fences != &one_fence) free(fences);
    int enqueued = wsi_present_enqueued(result);
    if (primary && !present_fence &&
        (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)) {
        // OOM means the present never enqueued. Restore the semaphore signal
        // so that retrying sees the same state as before this call.
        const VkSubmitInfo restore = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .signalSemaphoreCount = info->waitSemaphoreCount,
            .pSignalSemaphores = info->pWaitSemaphores};
        if (host_vkResetFences(device, 1, &one_fence) != VK_SUCCESS ||
            host_vkQueueSubmit(queue, 1, &restore, one_fence) != VK_SUCCESS) result = VK_ERROR_DEVICE_LOST;
        else if (host_vkWaitForFences(device, 1, &one_fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
            wsi_event_finish(primary, 1, 1);
            return VK_ERROR_DEVICE_LOST;
        }
    }
    if (primary) wsi_event_finish(primary, present_fence && enqueued, enqueued);
    pthread_mutex_lock(&wsi_mutex);
    for (uint32_t i = 0; i < info->swapchainCount; i++) {
        guest_swapchain *s = wsi_chain(device, info->pSwapchains[i]);
        uint32_t index = info->pImageIndices[i];
        if (enqueued && s && index < s->count) s->images[index].state = WSI_IMAGE_PRESENTED;
        if (wsi_trace()) LOG("[guest-wsi] present queue %p chain %p image %u (%p) wait %u result %d",
                             (void *)queue, (void *)info->pSwapchains[i], index,
                             s && index < s->count ? (void *)s->images[index].image : NULL, info->waitSemaphoreCount, result);
    }
    if (staged && enqueued) pthread_cond_broadcast(&wsi_enqueued);
    if (wsi_trace())
        for (uint32_t i = 0; i < info->waitSemaphoreCount; i++)
            LOG("[guest-wsi] present wait %p", (void *)info->pWaitSemaphores[i]);
    pthread_mutex_unlock(&wsi_mutex);
    if (enqueued && dm_guest_vk_source_present)
        for (uint32_t i = 0; i < info->swapchainCount; i++) {
            pthread_mutex_lock(&wsi_mutex);
            guest_swapchain *s = wsi_chain(device, info->pSwapchains[i]);
            dm_vk_image_source *source = s ? s->source : NULL;
            pthread_mutex_unlock(&wsi_mutex);
            if (source && (info->pResults ? wsi_succeeded(info->pResults[i]) : wsi_succeeded(result)))
                dm_guest_vk_source_present(source, staged ? crop : NULL);
        }
    return result;
}

static int wsi_can_destroy(VkDevice device, VkSemaphore semaphore, VkSwapchainKHR swapchain) {
    VkResult result = wsi_wait(device, semaphore, swapchain, UINT64_MAX);
    if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) return 1;
    LOG("[RED] guest Vulkan: could not complete WSI before destruction (%d)", result);
    return 0;
}

static void bridge_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR chain,
                                         const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    if (!chain) return;
    if (!wsi_can_destroy(device, VK_NULL_HANDLE, chain)) return;
    host_vkDestroySwapchainKHR(device, chain, NULL);
    pthread_mutex_lock(&wsi_mutex);
    guest_swapchain **slot = &wsi_chains;
    while (*slot && ((*slot)->device != device || (*slot)->chain != chain)) slot = &(*slot)->next;
    if (*slot) {
        guest_swapchain *s = *slot;
        *slot = s->next;
        for (uint32_t i = 0; i < s->count; i++) guest_layout_forget_swap_image(s->images[i].image);
        wsi_destroy_copy(s);
        free(s->images);
        free(s);
    }
    pthread_mutex_unlock(&wsi_mutex);
}

static void bridge_vkDestroySemaphore(VkDevice device, VkSemaphore semaphore,
                                       const VkAllocationCallbacks *allocator) {
    if (allocator) unsupported_allocator();
    if (!semaphore) return;
    if (!wsi_can_destroy(device, semaphore, VK_NULL_HANDLE)) return;
    host_vkDestroySemaphore(device, semaphore, NULL);
    pthread_mutex_lock(&wsi_mutex);
    guest_acquire **slot = &wsi_acquires;
    while (*slot && ((*slot)->device != device || (*slot)->semaphore != semaphore)) slot = &(*slot)->next;
    if (*slot) {
        guest_acquire *a = *slot;
        *slot = a->next;
        free(a);
    }
    pthread_mutex_unlock(&wsi_mutex);
}

static int guest_wsi_forget_device(VkDevice device) {
    if (!wsi_can_destroy(device, VK_NULL_HANDLE, VK_NULL_HANDLE)) return 0;
    pthread_mutex_lock(&wsi_mutex);
    guest_wsi_event **event = &wsi_events;
    while (*event) {
        guest_wsi_event *e = *event;
        if (e->device != device) { event = &e->next; continue; }
        *event = e->next;
        host_vkDestroyFence(device, e->fence, NULL);
        free(e->semaphores);
        free(e);
    }
    guest_acquire **acquire = &wsi_acquires;
    while (*acquire) {
        guest_acquire *a = *acquire;
        if (a->device != device) { acquire = &a->next; continue; }
        *acquire = a->next;
        free(a);
    }
    guest_queue **queue = &wsi_queues;
    while (*queue) {
        guest_queue *q = *queue;
        if (q->device != device) { queue = &q->next; continue; }
        *queue = q->next;
        free(q);
    }
    guest_wsi_device **dev = &wsi_devices;
    while (*dev && (*dev)->device != device) dev = &(*dev)->next;
    if (*dev) {
        guest_wsi_device *wsi = *dev;
        *dev = wsi->next;
        free(wsi);
    }
    guest_swapchain **chain = &wsi_chains;
    while (*chain) {
        guest_swapchain *s = *chain;
        if (s->device != device) { chain = &s->next; continue; }
        *chain = s->next;
        for (uint32_t i = 0; i < s->count; i++) guest_layout_forget_swap_image(s->images[i].image);
        if (s->copy) host_vkDestroySwapchainKHR(device, s->chain, NULL);
        wsi_destroy_copy(s);
        free(s->images);
        free(s);
    }
    pthread_mutex_unlock(&wsi_mutex);
    return 1;
}
