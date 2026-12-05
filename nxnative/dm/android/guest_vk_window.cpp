// The Activity's BLAST layer is detached on Home and Android can still accept
// Vulkan presents to its old window. Render to an Activity-independent queue
// and display its gralloc buffers on a child of the current window. The guest
// keeps its VkSurface, VkSwapchain and image handles across window replacement.
#include <algorithm>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/surface_control.h>
#include <fcntl.h>
#include <media/NdkImageReader.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" void dm_vi_layer_crop(int crop[4]);

struct dm_vk_image_source {
    AImageReader *reader;
    unsigned refs;
    unsigned acquire_failures;
};

namespace {
struct Release;
struct Output {
    ASurfaceControl *layer;
    AHardwareBuffer *detached_buffer;
    unsigned refs;
    Release *displayed;
    int width, height;
    ARect crop;
    ARect viewport;
    int viewport_width, viewport_height;
};

struct Release {
    dm_vk_image_source *source;
    Output *output;
    AImage *image;
    int acquire_fence;
};

pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
ANativeWindow *window;
bool backing_attempted;
dm_vk_image_source *active;
Output *output;

void unref(dm_vk_image_source *source) {
    if (__atomic_sub_fetch(&source->refs, 1, __ATOMIC_ACQ_REL)) return;
    AImageReader_delete(source->reader);
    free(source);
}

void unref(Output *out) {
    if (__atomic_sub_fetch(&out->refs, 1, __ATOMIC_ACQ_REL)) return;
    ASurfaceControl_release(out->layer);
    if (out->detached_buffer) AHardwareBuffer_release(out->detached_buffer);
    free(out);
}

void release_image(void *context, ASurfaceTransactionStats *stats) {
    Release *release = static_cast<Release *>(context);
    ASurfaceControl **layers = nullptr;
    size_t count = 0;
    ASurfaceTransactionStats_getASurfaceControls(stats, &layers, &count);
    int fence = -1;
    for (size_t i = 0; i < count; ++i)
        if (layers[i] == release->output->layer) {
            fence = ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, layers[i]);
            break;
        }
    if (layers) ASurfaceTransactionStats_releaseASurfaceControls(layers);
    // A skipped frame has no scanout release fence. Still wait for its GPU
    // writes before BufferQueue lets the producer reuse its image.
    if (fence < 0) fence = release->acquire_fence;
    else if (release->acquire_fence >= 0) close(release->acquire_fence);
    AImage_deleteAsync(release->image, fence);
    unref(release->source);
    unref(release->output);
    free(release);
}

void retire_previous(ASurfaceTransaction *tx) {
    if (!output->displayed) return;
    ASurfaceTransaction_setOnComplete(tx, output->displayed, release_image);
    output->displayed = nullptr;
}

void detach_output() {
    if (!output) return;
    ASurfaceTransaction *tx = ASurfaceTransaction_create();
    // Replace the previous buffer explicitly so the release callback sees a
    // buffer update even when the parent has already stopped drawing. The
    // placeholder stays hidden in the same transaction which detaches it.
    if (output->displayed && output->detached_buffer)
        ASurfaceTransaction_setBuffer(tx, output->layer, output->detached_buffer, -1);
    retire_previous(tx);
    ASurfaceTransaction_reparent(tx, output->layer, nullptr);
    ASurfaceTransaction_apply(tx);
    ASurfaceTransaction_delete(tx);
    unref(output);
    output = nullptr;
}

void post_window_backing() {
    if (backing_attempted) return;
    backing_attempted = true;
    // A bufferless NativeActivity window can show child layers but has an
    // empty Android touch region. Post a single native-sized backing buffer.
    ANativeWindow_Buffer buffer{};
    int status = ANativeWindow_lock(window, &buffer, nullptr);
    if (!status) {
        const size_t pixels = static_cast<size_t>(buffer.stride) * buffer.height;
        switch (buffer.format) {
        case WINDOW_FORMAT_RGBA_8888:
        case WINDOW_FORMAT_RGBX_8888:
            std::fill_n(static_cast<uint32_t *>(buffer.bits), pixels, UINT32_C(0xff000000));
            break;
        case WINDOW_FORMAT_RGB_565:
            memset(buffer.bits, 0, pixels * sizeof(uint16_t));
            break;
        default:
            __android_log_print(ANDROID_LOG_WARN, "dmhost", "[guest-vk] unexpected Activity buffer format %d", buffer.format);
            break;
        }
        status = ANativeWindow_unlockAndPost(window);
    }
    if (status)
        __android_log_print(ANDROID_LOG_WARN, "dmhost", "[guest-vk] Activity backing buffer failed: %d", status);
    else
        __android_log_print(ANDROID_LOG_INFO, "dmhost", "[guest-vk] Activity backing buffer posted (%dx%d)",
                            buffer.width, buffer.height);
}

bool create_output() {
    if (!window) return false;
    int width = ANativeWindow_getWidth(window), height = ANativeWindow_getHeight(window);
    if (width <= 0 || height <= 0) return false;
    Output *out = static_cast<Output *>(calloc(1, sizeof(*out)));
    if (!out) return false;
    post_window_backing();
    ASurfaceControl *layer = ASurfaceControl_createFromWindow(window, "NX guest Vulkan video");
    if (!layer) { free(out); return false; }
    out->layer = layer;
    out->refs = 1;
    out->width = width;
    out->height = height;
    AHardwareBuffer_Desc spare{};
    spare.width = spare.height = spare.layers = 1;
    spare.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    spare.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    if (AHardwareBuffer_allocate(&spare, &out->detached_buffer)) out->detached_buffer = nullptr;
    output = out;
    __android_log_print(ANDROID_LOG_INFO, "dmhost", "[guest-vk] video layer attached to %p (%dx%d)",
                        static_cast<void *>(window), width, height);
    return true;
}
} // namespace

extern "C" dm_vk_image_source *dm_guest_vk_source_create(int width, int height, ANativeWindow **native) {
    if (width <= 0 || height <= 0) return nullptr;
    dm_vk_image_source *source = static_cast<dm_vk_image_source *>(calloc(1, sizeof(*source)));
    if (!source) return nullptr;
    constexpr uint64_t usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    // Keep room for the current display image and two pending releases.
    if (AImageReader_newWithUsage(width, height, AIMAGE_FORMAT_PRIVATE, usage, 3, &source->reader) != AMEDIA_OK ||
        AImageReader_getWindow(source->reader, native) != AMEDIA_OK) {
        if (source->reader) AImageReader_delete(source->reader);
        free(source);
        return nullptr;
    }
    source->refs = 1;
    return source;
}

extern "C" void dm_guest_vk_source_destroy(dm_vk_image_source *source) {
    pthread_mutex_lock(&lock);
    if (active == source) {
        detach_output();
        active = nullptr;
    }
    pthread_mutex_unlock(&lock);
    unref(source);
}

extern "C" void dm_guest_vk_window_changed(ANativeWindow *next) {
    pthread_mutex_lock(&lock);
    if (window != next) {
        detach_output();
        if (next) ANativeWindow_acquire(next);
        if (window) ANativeWindow_release(window);
        window = next;
        backing_attempted = false;
    }
    if (output && window == next) {
        output->width = ANativeWindow_getWidth(window);
        output->height = ANativeWindow_getHeight(window);
    }
    pthread_mutex_unlock(&lock);
}

extern "C" int dm_guest_vk_picture_rect(float picture[4]) {
    pthread_mutex_lock(&lock);
    bool valid = output && output->viewport_width > 0 && output->viewport_height > 0;
    if (valid) {
        const ARect &rect = output->viewport;
        picture[0] = static_cast<float>(rect.left) / output->viewport_width;
        picture[1] = static_cast<float>(rect.top) / output->viewport_height;
        picture[2] = static_cast<float>(rect.right - rect.left) / output->viewport_width;
        picture[3] = static_cast<float>(rect.bottom - rect.top) / output->viewport_height;
    }
    pthread_mutex_unlock(&lock);
    return valid;
}

extern "C" void dm_guest_vk_source_present(dm_vk_image_source *source, const int presented_crop[4]) {
    pthread_mutex_lock(&lock);
    AImage *image = nullptr;
    int fence = -1;
    media_status_t status = AImageReader_acquireNextImageAsync(source->reader, &image, &fence);
    if (status != AMEDIA_OK) {
        unsigned count = ++source->acquire_failures;
        if (!(count & (count - 1)))
            __android_log_print(ANDROID_LOG_WARN, "dmhost", "[guest-vk] image reader acquire returned %d (%u total)", status, count);
        pthread_mutex_unlock(&lock);
        return;
    }
    if (source != active) { detach_output(); active = source; }
    AHardwareBuffer *buffer = nullptr;
    if (AImage_getHardwareBuffer(image, &buffer) != AMEDIA_OK || (!output && !create_output()) ||
        output->width <= 0 || output->height <= 0) {
        // Without a usable output, return the image with its producer fence.
        AImage_deleteAsync(image, fence);
        pthread_mutex_unlock(&lock);
        return;
    }
    Release *release = static_cast<Release *>(malloc(sizeof(*release)));
    if (!release) {
        AImage_deleteAsync(image, fence);
        pthread_mutex_unlock(&lock);
        return;
    }
    int acquire_fence = fence < 0 ? -1 : fcntl(fence, F_DUPFD_CLOEXEC, 1);
    if (fence >= 0 && acquire_fence < 0) {
        free(release);
        AImage_deleteAsync(image, fence);
        pthread_mutex_unlock(&lock);
        return;
    }
    *release = {source, output, image, acquire_fence};
    __atomic_add_fetch(&source->refs, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&output->refs, 1, __ATOMIC_RELAXED);
    ASurfaceTransaction *tx = ASurfaceTransaction_create();
    retire_previous(tx);
    AHardwareBuffer_Desc desc;
    AHardwareBuffer_describe(buffer, &desc);
    const int width = static_cast<int>(desc.width), height = static_cast<int>(desc.height);
    if (!output->crop.right) {
        ASurfaceTransaction_setZOrder(tx, output->layer, 0);
        ASurfaceTransaction_setVisibility(tx, output->layer, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        ASurfaceTransaction_setBufferTransparency(tx, output->layer, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
    }
    int current_crop[4];
    if (!presented_crop) dm_vi_layer_crop(current_crop);
    const int *crop = presented_crop ? presented_crop : current_crop;
    ARect src = {0, 0, width, height};
    bool vi_crop = crop[2] > 0 && crop[3] > 0 && crop[0] + crop[2] <= width && crop[1] + crop[3] <= height;
    if (vi_crop)
        src = {crop[0], crop[1], crop[0] + crop[2], crop[1] + crop[3]};
    if (memcmp(&src, &output->crop, sizeof src) ||
        output->width != output->viewport_width || output->height != output->viewport_height) {
        ARect dst = {0, 0, output->width, output->height};
        if (vi_crop) {
            int64_t wide = static_cast<int64_t>(output->width) * crop[3];
            int64_t tall = static_cast<int64_t>(output->height) * crop[2];
            if (wide < tall) {
                int fitted = std::max(1, static_cast<int>(wide / crop[2]));
                dst.top = (output->height - fitted) / 2;
                dst.bottom = dst.top + fitted;
            } else {
                int fitted = std::max(1, static_cast<int>(tall / crop[3]));
                dst.left = (output->width - fitted) / 2;
                dst.right = dst.left + fitted;
            }
        }
        ASurfaceTransaction_setGeometry(tx, output->layer, src, dst, 0);
        output->crop = src;
        output->viewport = dst;
        output->viewport_width = output->width;
        output->viewport_height = output->height;
    }
    ASurfaceTransaction_setBuffer(tx, output->layer, buffer, fence);
    ASurfaceTransaction_apply(tx);
    output->displayed = release;
    ASurfaceTransaction_delete(tx);
    pthread_mutex_unlock(&lock);
}
