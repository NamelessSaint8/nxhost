// Direct Vulkan owns its swapchain. Compose the NativeActivity's controls above its
// window so opening a menu or the keyboard can redraw even when the guest is paused.
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android/surface_control.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

extern "C" {
#include "overlay_layout.h"
int dm_overlay_fps(void);
int dm_overlay_hint(void);
void dm_launch_frame(int now);
int dm_overlay_sprite_layout(int h, float sprites[][3]);
void dm_overlay_draw_atlas(uint8_t *rgba, int w, int h, int strip, const float sprites[][3]);
void dm_overlay_draw_panel(uint8_t *rgba, int w, int h, int menu);
void dm_overlay_draw_fps(uint8_t *rgba, int w, int h, const char *text);
}

namespace {
// The static control artwork and sprites share one immutable buffer. A stick move
// changes just its child layer's destination. The panel changes only with menu state.
enum { BASE, CONTROL, DPAD = CONTROL + OV_N, PANEL = DPAD + 4, MENU_BUTTON, MENU_FLASH, FPS, HINT, LAYERS };
enum { DISC = OV_N, BLACK, SPRITES };
struct Layer {
    ASurfaceControl *control;
    AHardwareBuffer *buffer;
    ARect src, dst;
    float alpha;
    bool shown;
};
struct Scene {
    ASurfaceControl *root;
    AHardwareBuffer *atlas, *panel, *fps, *hint;
    float sprites[SPRITES][3];
    int width, height, aw, ah, panel_state;
    float size;   // the gamepad size the atlas was drawn for
    Layer layers[LAYERS];
};
Scene scene;
pthread_mutex_t window_lock = PTHREAD_MUTEX_INITIALIZER;
ANativeWindow *window;
pthread_once_t start_once = PTHREAD_ONCE_INIT;
int wake_fd = -1;
uint64_t frame_count, fps_count, buffer_extent;
int64_t fps_time;

void release(AHardwareBuffer *&buffer) {
    if (buffer) AHardwareBuffer_release(buffer);
    buffer = nullptr;
}

void discard_scene() {
    if (scene.root) {
        ASurfaceTransaction *t = ASurfaceTransaction_create();
        ASurfaceTransaction_reparent(t, scene.root, nullptr);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
    }
    for (auto &layer : scene.layers) if (layer.control) ASurfaceControl_release(layer.control);
    if (scene.root) ASurfaceControl_release(scene.root);
    release(scene.atlas); release(scene.panel); release(scene.fps); release(scene.hint);
    scene = {};
    fps_time = 0;
}

int64_t monotonic_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

// CPU art uses straight alpha. SurfaceFlinger consumes premultiplied RGBA, and
// the allocator can pad each row. Published buffers are never written again.
AHardwareBuffer *upload(const uint8_t *rgba, int w, int h) {
    AHardwareBuffer_Desc desc{};
    desc.width = w; desc.height = h; desc.layers = 1; desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    AHardwareBuffer *buffer = nullptr;
    if (AHardwareBuffer_allocate(&desc, &buffer)) return nullptr;
    AHardwareBuffer_describe(buffer, &desc);
    void *mapped;
    if (AHardwareBuffer_lock(buffer, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &mapped)) {
        release(buffer); return nullptr;
    }
    for (int y = 0; y < h; ++y) {
        uint8_t *row = (uint8_t *)mapped + 4 * (size_t)y * desc.stride;
        for (int x = 0; x < w; ++x, row += 4, rgba += 4) {
            row[3] = rgba[3];
            for (int k = 0; k < 3; ++k) row[k] = (rgba[k] * rgba[3] + 127) / 255;
        }
    }
    if (AHardwareBuffer_unlock(buffer, nullptr)) release(buffer);  // synchronous CPU write completion
    return buffer;
}

bool prepare(int w, int h) {
    if (scene.root && scene.width == w && scene.height == h && scene.size == dm_overlay_size()) return true;
    discard_scene();
    scene.width = w; scene.height = h; scene.size = dm_overlay_size(); scene.aw = (w + 1) / 2; scene.ah = (h + 1) / 2;
    scene.panel_state = -1;
    int strip = dm_overlay_sprite_layout(scene.ah, scene.sprites);
    int rows = scene.ah + strip;
    uint8_t *rgba = (uint8_t *)calloc((size_t)scene.aw * rows, 4);
    if (!rgba) return false;
    dm_overlay_draw_atlas(rgba, scene.aw, scene.ah, strip, scene.sprites);
    scene.atlas = upload(rgba, scene.aw, rows);
    free(rgba);
    if (!scene.atlas) return false;
    scene.root = ASurfaceControl_createFromWindow(window, "NX touch controls");
    if (!scene.root) return false;
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    ASurfaceTransaction_setZOrder(t, scene.root, 1);
    ASurfaceTransaction_setVisibility(t, scene.root, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    ASurfaceTransaction_apply(t); ASurfaceTransaction_delete(t);
    __android_log_print(ANDROID_LOG_INFO, "dmhost", "[guest-vk] touch overlay %dx%d", w, h);
    return true;
}

struct Draw {
    ASurfaceTransaction *t;
    double parent_scale_x, parent_scale_y;
    bool active[LAYERS];
    bool changed;
};
ARect rect(float l, float t, float r, float b) {
    return {(int)lroundf(l), (int)lroundf(t), (int)lroundf(r), (int)lroundf(b)};
}
// Crop the corresponding texels when a control crosses a window edge. Moving only
// the destination edge would squeeze the artwork back into the visible region.
bool fit_axis(int32_t &src0, int32_t &src1, int32_t &dst0, int32_t &dst1, int limit, double scale) {
    int left = dst0 < 0 ? 0 : dst0;
    int right = dst1 > limit ? limit : dst1;
    if (left >= right || src0 >= src1) return false;
    if (left != dst0 || right != dst1) {
        double texels_per_pixel = (double)(src1 - src0) / (dst1 - dst0);
        int start = src0;
        src0 = start + lround((left - dst0) * texels_per_pixel);
        src1 = start + lround((right - dst0) * texels_per_pixel);
    }
    dst0 = lround(left * scale);
    dst1 = lround(right * scale);
    return src0 < src1 && dst0 < dst1;
}
void quad(Draw &d, int id, AHardwareBuffer *buffer, ARect src, ARect dst, float alpha) {
    if (!buffer || alpha <= 0) return;
    if (!fit_axis(src.left, src.right, dst.left, dst.right, scene.width, d.parent_scale_x) ||
        !fit_axis(src.top, src.bottom, dst.top, dst.bottom, scene.height, d.parent_scale_y)) return;
    Layer &l = scene.layers[id];
    if (!l.control) {
        char name[32]; snprintf(name, sizeof name, "NX control %d", id);
        l.control = ASurfaceControl_create(scene.root, name);
        if (!l.control) return;
        ASurfaceTransaction_setZOrder(d.t, l.control, id + 1);
        ASurfaceTransaction_setBufferTransparency(d.t, l.control, ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
    }
    d.active[id] = true;
    if (l.buffer != buffer) {
        ASurfaceTransaction_setBuffer(d.t, l.control, buffer, -1);
        l.buffer = buffer; d.changed = true;
    }
    if (!l.shown || memcmp(&src, &l.src, sizeof src) || memcmp(&dst, &l.dst, sizeof dst)) {
        ASurfaceTransaction_setGeometry(d.t, l.control, src, dst, 0);
        l.src = src; l.dst = dst; d.changed = true;
    }
    if (!l.shown || l.alpha != alpha) {
        ASurfaceTransaction_setBufferAlpha(d.t, l.control, alpha);
        l.alpha = alpha; d.changed = true;
    }
    if (!l.shown) {
        ASurfaceTransaction_setVisibility(d.t, l.control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        l.shown = true; d.changed = true;
    }
}
void sprite(Draw &d, int id, int sprite_id, float x, float y, float radius, float alpha) {
    const float *s = scene.sprites[sprite_id];
    if (s[2] <= 0) return;
    float p = s[2] + 2, e = radius * p / s[2];
    quad(d, id, scene.atlas, rect(s[0]-p, s[1]-p, s[0]+p, s[1]+p), rect(x-e,y-e,x+e,y+e), alpha);
}
float glow(int64_t press, int64_t now, int &delay) {
    if (!press) return 0;
    float remaining = 1 - (now - press) / (float)OV_FLASH_NS;
    if (remaining <= 0) return .22f;
    delay = 32;
    return .22f + .48f * remaining * remaining;
}

void show_panel(Draw &d, int state) {
    float r[4]; ov_menu_rect(scene.width, scene.height, r);
    int w = (int)ceilf(r[2] / 2), h = (int)ceilf(r[3] / 2);
    if (w < 1 || h < 1) return;
    if (scene.panel_state != state || !scene.panel) {
        uint8_t *rgba = (uint8_t *)calloc((size_t)w * h, 4);
        if (!rgba) return;
        dm_overlay_draw_panel(rgba, w, h, state);
        AHardwareBuffer *next = upload(rgba, w, h);
        free(rgba);
        if (!next) return;
        release(scene.panel); scene.panel = next; scene.panel_state = state;
    }
    const float *black = scene.sprites[BLACK];
    quad(d, BASE, scene.atlas, rect(black[0]-2,black[1]-2,black[0]+2,black[1]+2),
         {0,0,scene.width,scene.height}, .55f);
    quad(d, PANEL, scene.panel, {0,0,w,h}, rect(r[0],r[1],r[0]+r[2],r[1]+r[3]), 1);
}
void show_fps(Draw &d, int64_t now) {
    constexpr int w = 110, h = 22;
    if (!fps_time || now - fps_time >= 500000000) {
        uint64_t n = __atomic_load_n(&frame_count, __ATOMIC_RELAXED);
        char text[32] = "-- FPS";
        if (fps_time) snprintf(text, sizeof text, "%.1f FPS", (n - fps_count) * 1e9 / (now - fps_time));
        uint8_t rgba[w*h*4] = {};
        dm_overlay_draw_fps(rgba, w, h, text);
        AHardwareBuffer *next = upload(rgba, w, h);
        if (next) { release(scene.fps); scene.fps = next; }
        fps_time = now; fps_count = n;
    }
    float scale = scene.height / 720.f, margin = scene.height * .02f;
    quad(d, FPS, scene.fps, {0,0,w,h}, rect(margin,margin,margin+w*scale,margin+h*scale), 1);
}

void show_hint(Draw &d) {   // OV_HINT, centred at the foot of the window
    constexpr int w = 12 * (sizeof OV_HINT - 1) + 8, h = 22;   // dm_overlay_draw_fps: 12 pixels a character, 4 clear on each side
    if (!scene.hint) {
        static uint8_t rgba[w*h*4];
        memset(rgba, 0, sizeof rgba);
        dm_overlay_draw_fps(rgba, w, h, OV_HINT);
        scene.hint = upload(rgba, w, h);
    }
    float scale = fminf(scene.height / 720.f, scene.width * .9f / w), x = (scene.width - w*scale) / 2, y = scene.height * .94f - h*scale;
    quad(d, HINT, scene.hint, {0,0,w,h}, rect(x,y,x+w*scale,y+h*scale), 1);
}

int update() {
    if (!window) return -1;
    int w = ANativeWindow_getWidth(window), h = ANativeWindow_getHeight(window);
    if (w < 2 || h < 2) return -1;
    if (!prepare(w, h)) return 1000;
    Draw d{}; d.t = ASurfaceTransaction_create();
    // Children inherit the game's buffer-to-window transform. Supply each API 29
    // destination rectangle in parent buffer pixels; input still uses window pixels.
    uint64_t extent = __atomic_load_n(&buffer_extent, __ATOMIC_ACQUIRE);
    d.parent_scale_x = extent ? (double)(extent >> 32) / w : 1;
    d.parent_scale_y = extent ? (double)(uint32_t)extent / h : 1;
    int mode = dm_overlay_visible(), menu = dm_menu_state();
    int delay = -1;
    int64_t now = monotonic_ns();
    if (menu >= 0) { dm_launch_frame(1); show_panel(d, menu); }   // the launch picture is above these layers
    else if (mode == 1) quad(d, BASE, scene.atlas, {0,0,scene.aw,scene.ah}, {0,0,w,h}, dm_overlay_alpha());
    for (int i = 0; i < OV_N; ++i) {
        const ov_ctl &c = OV_CTLS[i];
        float x,y; ov_xy(&c,&x,&y); x *= w; y *= h;
        float r = ov_r(&c) * h;
        if (c.kind == OV_MENU && mode) {
            sprite(d, MENU_BUTTON, i, x,y,r,OV_MENU_ALPHA);
            sprite(d, MENU_FLASH, DISC, x,y,r*.93f,glow(dm_overlay_pressed(i,0), now, delay));
        } else if (mode != 1 || menu >= 0) continue;
        else if (c.kind == OV_STICK_L || c.kind == OV_STICK_R) {
            float dx,dy; dm_overlay_knob(c.kind == OV_STICK_R,&dx,&dy);
            sprite(d, CONTROL+i, i, x+dx*r*(1-OV_KNOB),y+dy*r*(1-OV_KNOB),r*OV_KNOB,dm_overlay_alpha());
        } else if (c.kind == OV_BUTTON) {
            bool shoulder = ov_shoulder(&c) != 0;
            sprite(d, CONTROL+i, shoulder ? i : DISC, x,y,r*(shoulder ? OV_SHOULDER_EXT : .93f),
                   glow(dm_overlay_pressed(i,0), now, delay));
        } else if (c.kind == OV_DPAD) {
            for (int k = 0; k < 4; k++) {
                float dx,dy,dr; ov_dpad_dir(k,&dx,&dy,&dr);
                sprite(d, DPAD+k, DISC, x+dx*r,y+dy*r,r*dr*.93f,glow(dm_overlay_pressed(i,OV_DPAD_BITS[k]), now, delay));
            }
        }
    }
    if (dm_overlay_fps() && menu < 0) { show_fps(d, now); if (delay < 0) delay = 500; }
    else fps_time = 0;
    if (dm_overlay_hint() && menu < 0) { show_hint(d); if (delay < 0) delay = 500; }   // looked at again: it goes by itself
    for (int i = 0; i < LAYERS; ++i) {
        Layer &l = scene.layers[i];
        if (!d.active[i] && l.shown) {
            ASurfaceTransaction_setVisibility(d.t, l.control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
            l.shown = false; d.changed = true;
        }
    }
    if (d.changed) ASurfaceTransaction_apply(d.t);
    ASurfaceTransaction_delete(d.t);
    return delay;
}

void *worker(void *) {
    pthread_setname_np(pthread_self(), "touch overlay");
    pollfd fd = {wake_fd, POLLIN, 0};
    for (;;) {
        pthread_mutex_lock(&window_lock);
        int delay = update();
        pthread_mutex_unlock(&window_lock);
        int result;
        do { result = poll(&fd, 1, delay); } while (result < 0 && errno == EINTR);
        if (result < 0) return nullptr;
        if (result) { uint64_t n; (void)read(fd.fd, &n, sizeof n); }
    }
}
void start() {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) return;
    __atomic_store_n(&wake_fd, fd, __ATOMIC_RELEASE);
    pthread_t thread;
    if (!pthread_create(&thread, nullptr, worker, nullptr)) pthread_detach(thread);
    else { __atomic_store_n(&wake_fd, -1, __ATOMIC_RELEASE); close(fd); }
}
} // namespace

extern "C" void dm_guest_overlay_presented() { __atomic_fetch_add(&frame_count, 1, __ATOMIC_RELAXED); }
extern "C" void dm_guest_overlay_request() {
    int fd = __atomic_load_n(&wake_fd, __ATOMIC_ACQUIRE);
    uint64_t one = 1;
    if (fd >= 0) (void)write(fd, &one, sizeof one);
}
extern "C" void dm_guest_overlay_buffer_extent(uint32_t width, uint32_t height) {
    uint64_t extent = width && height ? ((uint64_t)width << 32) | height : 0;
    if (__atomic_exchange_n(&buffer_extent, extent, __ATOMIC_ACQ_REL) != extent)
        dm_guest_overlay_request();
}
extern "C" void dm_guest_overlay_window(ANativeWindow *next) {
    if (next) pthread_once(&start_once, start);
    pthread_mutex_lock(&window_lock);
    if (next != window) {
        discard_scene();
        if (next) ANativeWindow_acquire(next);
        if (window) {
            ANativeWindow_release(window);
            __atomic_store_n(&buffer_extent, (uint64_t)0, __ATOMIC_RELEASE);
        }
        window = next;
    }
    pthread_mutex_unlock(&window_lock);
    dm_guest_overlay_request();
}
