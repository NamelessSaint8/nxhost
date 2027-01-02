// Android port: the launch picture. Android's own splash screen goes as soon as the app has a window, and a game's first picture can be a minute behind it (shaders,
// a data pack on a card): the screen was black for that time. mkapk.py packs a picture made from the app's icon (assets/launch.bin: the art blurred and dark, and the
// art itself), and two layers above the window show it until the game has presented. They are the compositor's (ASurfaceControl), as in guest_overlay.cpp: the window
// stays free for the swapchain, which cannot be made on a window something else has drawn into. Nothing here is about a game: the picture comes with the APK.
// After SIGN_AFTER_S a light runs to and fro under the art: a first start can take a minute, and a still picture looks the same as a hang.
#include <android/asset_manager.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/surface_control.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define LOG(...) (fputs("[dm] [launch] ", stderr), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))   // log.txt, as dm.h's (which is C only)

namespace {
enum { BACK, ART, SIGN, LAYERS };
enum { SIGN_AFTER_S = 10, SIGN_STEP_US = 50000, SIGN_STEPS = 32 };   // 1.6 s from one side to the other
struct Layer { ASurfaceControl *control; AHardwareBuffer *buffer; };
pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
Layer layers[LAYERS];
ANativeWindow *above;   // the window they are above
int shown;              // the picture is up
int frames;             // the game's presents so far, from the first with something on it (gfx_vk_lit.inc)
// A present is on the screen a few refreshes after the call, so the picture stays for two more. Under direct Vulkan it goes with the first: a layer takes over the
// scale of the game's buffers, which need not have the window's size (guest_overlay.cpp)
#ifdef DM_GUEST_VULKAN
// shortcut: a direct Vulkan game's first present counts, black or not; read its swapchain image back when a game shows a long black start
enum { LAUNCH_FRAMES = 1 };
#else
enum { LAUNCH_FRAMES = 3 };
#endif

AHardwareBuffer *upload(const uint8_t *rgba, uint32_t w, uint32_t h) {   // premultiplied RGBA, as mkapk.py wrote it
    AHardwareBuffer_Desc d{};
    d.width = w; d.height = h; d.layers = 1; d.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    d.usage = AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    AHardwareBuffer *b = nullptr; void *p = nullptr;
    if (AHardwareBuffer_allocate(&d, &b)) return nullptr;
    AHardwareBuffer_describe(b, &d);
    if (AHardwareBuffer_lock(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &p)) { AHardwareBuffer_release(b); return nullptr; }
    for (uint32_t y = 0; y < h; y++) memcpy((uint8_t *)p + 4 * (size_t)y * d.stride, rgba + 4 * (size_t)y * w, 4 * (size_t)w);
    if (AHardwareBuffer_unlock(b, nullptr)) { AHardwareBuffer_release(b); return nullptr; }
    return b;
}
void drop() {   // under mu
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    for (auto &l : layers) if (l.control) ASurfaceTransaction_reparent(t, l.control, nullptr);
    ASurfaceTransaction_apply(t); ASurfaceTransaction_delete(t);
    for (auto &l : layers) {
        if (l.control) ASurfaceControl_release(l.control);
        if (l.buffer) AHardwareBuffer_release(l.buffer);
        l = {};
    }
    above = nullptr; __atomic_store_n(&shown, 0, __ATOMIC_RELEASE);
}
bool load(ANativeWindow *w, AAssetManager *assets) {   // under mu: "NXL1", four 16-bit sizes (the back's, the art's), then the two pictures
    AAsset *a = assets ? AAssetManager_open(assets, "launch.bin", AASSET_MODE_BUFFER) : nullptr;
    if (!a) return false;   // an APK without the picture
    const uint8_t *p = (const uint8_t *)AAsset_getBuffer(a); size_t n = (size_t)AAsset_getLength64(a); uint16_t s[4] = {};
    if (p && n >= 12) memcpy(s, p + 4, sizeof s);
    size_t back = 4 * (size_t)s[0] * s[1], art = 4 * (size_t)s[2] * s[3];
    bool ok = p && n >= 12 && !memcmp(p, "NXL1", 4) && back && art && n == 12 + back + art;
    if (!ok) LOG("[RED] launch.bin is damaged (%zu bytes): no launch picture", n);
    else {
        layers[BACK] = {ASurfaceControl_createFromWindow(w, "NX launch back"), upload(p + 12, s[0], s[1])};
        layers[ART] = {ASurfaceControl_createFromWindow(w, "NX launch art"), upload(p + 12 + back, s[2], s[3])};
        static const uint8_t light[4 * 4] = {200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200, 200};   // 2 x 2, premultiplied
        layers[SIGN] = {ASurfaceControl_createFromWindow(w, "NX launch sign"), upload(light, 2, 2)};
        for (auto &l : layers) ok = ok && l.control && l.buffer;
        if (!ok) LOG("[RED] the system gave no layer for the launch picture");
    }
    AAsset_close(a);
    return ok;
}
void place(ANativeWindow *w) {   // under mu: the back over the whole window (its middle, in the window's shape), the art centred at 42% of the short side
    int W = ANativeWindow_getWidth(w), H = ANativeWindow_getHeight(w);
    if (W <= 0 || H <= 0) return;
    ASurfaceTransaction *t = ASurfaceTransaction_create();
    for (int i = 0; i < SIGN; i++) {
        AHardwareBuffer_Desc d; AHardwareBuffer_describe(layers[i].buffer, &d);
        int bw = (int)d.width, bh = (int)d.height;
        ARect src = {0, 0, bw, bh}, dst = {0, 0, W, H};
        if (i == ART) {
            int side = (W < H ? W : H) * 42 / 100, aw = bw >= bh ? side : side * bw / bh, ah = bh >= bw ? side : side * bh / bw;
            dst.left = (W - aw) / 2; dst.top = (H - ah) / 2; dst.right = dst.left + aw; dst.bottom = dst.top + ah;
        } else if ((int64_t)bw * H > (int64_t)bh * W) {
            int c = (int)((int64_t)bh * W / H); if (c < 1) c = 1;
            src.left = (bw - c) / 2; src.right = src.left + c;
        } else {
            int c = (int)((int64_t)bw * H / W); if (c < 1) c = 1;
            src.top = (bh - c) / 2; src.bottom = src.top + c;
        }
        ASurfaceTransaction_setBuffer(t, layers[i].control, layers[i].buffer, -1);
        ASurfaceTransaction_setBufferTransparency(t, layers[i].control, i == BACK ? ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE : ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
        ASurfaceTransaction_setGeometry(t, layers[i].control, src, dst, 0);
        ASurfaceTransaction_setZOrder(t, layers[i].control, 100 + i);   // above guest_overlay.cpp's controls (1)
        ASurfaceTransaction_setVisibility(t, layers[i].control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    }
    ASurfaceTransaction_apply(t); ASurfaceTransaction_delete(t);
}
void place_sign(ANativeWindow *w, int step) {   // under mu: a bar a sixth of the art's width, in a track as wide as the art and just under it
    int W = ANativeWindow_getWidth(w), H = ANativeWindow_getHeight(w), side = (W < H ? W : H) * 42 / 100, len = side / 6, high = side / 80 + 2;
    if (W <= 0 || H <= 0) return;
    int at = step % (2 * SIGN_STEPS); if (at > SIGN_STEPS) at = 2 * SIGN_STEPS - at;
    ARect src = {0, 0, 2, 2}, dst; dst.left = (W - side) / 2 + (side - len) * at / SIGN_STEPS; dst.top = (H + side) / 2 + side / 10; dst.right = dst.left + len; dst.bottom = dst.top + high;
    ASurfaceTransaction *t = ASurfaceTransaction_create(); ASurfaceControl *c = layers[SIGN].control;
    ASurfaceTransaction_setBuffer(t, c, layers[SIGN].buffer, -1);
    ASurfaceTransaction_setBufferTransparency(t, c, ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
    ASurfaceTransaction_setGeometry(t, c, src, dst, 0);
    ASurfaceTransaction_setZOrder(t, c, 100 + SIGN);
    ASurfaceTransaction_setVisibility(t, c, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    ASurfaceTransaction_apply(t); ASurfaceTransaction_delete(t);
}
void *sign_thread(void *) {
    sleep(SIGN_AFTER_S);
    for (int n = 0; __atomic_load_n(&frames, __ATOMIC_ACQUIRE) < LAUNCH_FRAMES; n++) {
        pthread_mutex_lock(&mu);
        if (above) { place_sign(above, n); if (!n) LOG("no picture after %d s: the sign of work is up", (int)SIGN_AFTER_S); }   // without a window (the app was left) it waits for the next one
        pthread_mutex_unlock(&mu);
        usleep(SIGN_STEP_US);
    }
    return nullptr;
}
} // namespace

// The main thread: a window came, changed its size, or went (w null). The app can be left and entered again while the game still loads
extern "C" void dm_launch_window(ANativeWindow *w, AAssetManager *assets) {
    if (__atomic_load_n(&frames, __ATOMIC_ACQUIRE) >= LAUNCH_FRAMES) return;
    pthread_mutex_lock(&mu);
    if (above && w != above) drop();
    if (w && __atomic_load_n(&frames, __ATOMIC_ACQUIRE) < LAUNCH_FRAMES) {
        if (above) place(w);   // a new size
        else if (load(w, assets)) { above = w; __atomic_store_n(&shown, 1, __ATOMIC_RELEASE); place(w); LOG("the launch picture is up");
            static pthread_t sign; if (!sign && !pthread_create(&sign, nullptr, sign_thread, nullptr)) pthread_detach(sign); }
        else drop();
    }
    pthread_mutex_unlock(&mu);
}
extern "C" int dm_launch_shown() { return __atomic_load_n(&shown, __ATOMIC_ACQUIRE); }
extern "C" void dm_guest_overlay_request() __attribute__((weak));
// A picture of the game's was presented (gfx_vk_present.c, guest_vk.c); now: the menu or the text entry is open, which the picture must not cover
extern "C" void dm_launch_frame(int now) {
    if (__atomic_load_n(&frames, __ATOMIC_RELAXED) >= LAUNCH_FRAMES) return;
    if (now ? __atomic_exchange_n(&frames, LAUNCH_FRAMES, __ATOMIC_ACQ_REL) >= LAUNCH_FRAMES : __atomic_add_fetch(&frames, 1, __ATOMIC_ACQ_REL) != LAUNCH_FRAMES) return;
    pthread_mutex_lock(&mu);
    if (above) { drop(); LOG("the launch picture is gone"); }
    pthread_mutex_unlock(&mu);
    if (dm_guest_overlay_request) dm_guest_overlay_request();   // the hint for a controller waited for this (dm_overlay_hint)
}
