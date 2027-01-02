// Android port, Vulkan backend: presentation (see gfx_vk.h).
// With a window (the app's ANativeWindow, dm_front_window): the game's swap chain texture is scaled into a Vulkan swapchain image (aspect kept, black borders) and
// presented with FIFO (vsync) pacing. Headless (dmhost from adb shell): frames are counted, and DM_VK_SHOT=n1,n2,... writes those presented frames as PPM files to
// DM_VK_SHOT_DIR (default DM_ROOT), which is how a run without a screen is checked.
#include "gfx_vk.h"
#include <android/native_window.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <sys/system_properties.h>
#include "overlay_layout.h"
#include "font5x7.h"
#include "overlay_vert.spv.h"
#include "overlay_frag.spv.h"
#include "present_fsr_frag.spv.h"

__attribute__((weak)) ANativeWindow *dm_front_window(void) { return NULL; }
static uint64_t g_presents;
// Vulkan present IDs include overlay redraws; only the game's tickets have a time for the NVN frame statistics.
enum { PRES_TIMES = 64 };
static struct { uint64_t ticket, ns; } g_pres_t[PRES_TIMES];
static struct { uint32_t id; uint64_t ticket; } g_pres_ids[PRES_TIMES];
static pthread_mutex_t g_pres_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_pres_recorded;   // display times recorded so far (present_time_record): none after 240 presents with display timing on, the hand-over time stands in
static void present_time_begin(uint64_t ticket, uint64_t ns) {   // ns: the time to report now (no display times on this device), or 0 for the display's
    pthread_mutex_lock(&g_pres_mu);
    g_pres_t[ticket % PRES_TIMES] = (typeof(g_pres_t[0])){ticket, ns};
    pthread_mutex_unlock(&g_pres_mu);
}
static void present_time_map(uint32_t id, uint64_t ticket) {   // the present thread, under g_present_mu
    g_pres_ids[id % PRES_TIMES] = (typeof(g_pres_ids[0])){id, ticket};
}
static void present_time_record(uint32_t id, uint64_t ns) {   // the present thread, under g_present_mu
    typeof(g_pres_ids[0]) *m = &g_pres_ids[id % PRES_TIMES];
    if (m->id != id || !m->ticket || !ns) return;
    pthread_mutex_lock(&g_pres_mu);
    typeof(g_pres_t[0]) *p = &g_pres_t[m->ticket % PRES_TIMES];
    if (p->ticket == m->ticket) p->ns = ns;
    pthread_mutex_unlock(&g_pres_mu); g_pres_recorded++;
}
static void present_time_reset(void) {   // the old swapchain's pending results cannot describe the new one
    memset(g_pres_ids, 0, sizeof g_pres_ids);
    pthread_mutex_lock(&g_pres_mu); memset(g_pres_t, 0, sizeof g_pres_t); pthread_mutex_unlock(&g_pres_mu);
}
static double present_time_get(uint64_t ticket) {
    pthread_mutex_lock(&g_pres_mu);
    typeof(g_pres_t[0]) *p = &g_pres_t[ticket % PRES_TIMES];
    double t = ticket && p->ticket == ticket ? p->ns / 1e9 : 0;
    pthread_mutex_unlock(&g_pres_mu);
    return t;
}
static VkSurfaceKHR g_surf; static VkSwapchainKHR g_swap; static VkImage g_simg[8]; static uint32_t g_nsimg; static VkExtent2D g_sext; static VkFormat g_sfmt;
// The swapchain's format follows the window texture's sRGB-ness: a blit from an sRGB image into a UNORM one decodes to linear and stores that unencoded, which darkened the whole
// picture (Donkey Kong Country Returns HD presents RGBA8_SRGB, NVN format 0x38; issue #4). The Switch scans the window texture's bytes out as they are, and an SRGB -> SRGB blit
// decodes and encodes them again. UNORM games keep the UNORM swapchain. The overlay drawn after the blit is encoded too in an sRGB swapchain, so it shows a little lighter there
static VkFormat g_want = VK_FORMAT_R8G8B8A8_UNORM;
static VkSemaphore g_acq[8], g_done_sem[8]; static VkFence g_pfence[8]; static VkCommandPool g_ppool; static VkCommandBuffer g_pcb[8]; static uint32_t g_pi;
static ANativeWindow *g_win;
static VkImageView g_sview[8];
#include "gfx_vk_present_metrics.inc"
// Where the game's picture lies in the window (fractions: x, y, width, height; aspect kept, black borders around it), for the front end's touch points, which hle_touch.c
// takes relative to the picture: normalized by the whole window, a tap in Unpacking's 3040x1904 window (97 px borders) was off by up to 5% of the height
static _Atomic uint32_t g_pic[4] = {0, 0, 1u << 20, 1u << 20};
static void vk_pic_set(float x, float y, float w, float h) { atomic_store(&g_pic[0], (uint32_t)(x * (1 << 20))); atomic_store(&g_pic[1], (uint32_t)(y * (1 << 20))); atomic_store(&g_pic[2], (uint32_t)(w * (1 << 20))); atomic_store(&g_pic[3], (uint32_t)(h * (1 << 20))); }
void dm_picture_rect(float r[4]) { for (int i = 0; i < 4; i++) r[i] = (float)atomic_load(&g_pic[i]) / (1 << 20); }
__attribute__((weak)) int dm_overlay_visible(void) { return 0; }
__attribute__((weak)) float dm_overlay_scale(void) { return 1; }
__attribute__((weak)) void dm_overlay_knob(int stick, float *dx, float *dy) { (void)stick; *dx = *dy = 0; }
__attribute__((weak)) int64_t dm_overlay_pressed(int ctl, uint64_t bit) { (void)ctl; (void)bit; return 0; }
__attribute__((weak)) int dm_menu_state(void) { return -1; }
__attribute__((weak)) int dm_menu_cheat_ask(void) { return -1; }
__attribute__((weak)) float dm_overlay_size(void) { return 1; }
__attribute__((weak)) float dm_overlay_alpha(void) { return 1; }
__attribute__((weak)) int dm_overlay_fps(void) { return 0; }   // front_android.c: the pause menu's Show FPS
__attribute__((weak)) int dm_overlay_hint(void) { return 0; }  // front_android.c: name the menu's keys for the controller just attached
__attribute__((weak)) void dm_launch_frame(int now) { (void)now; }   // launch_screen.cpp: the launch picture goes once the game shows something
__attribute__((weak)) int dm_launch_shown(void) { return 0; }
__attribute__((weak)) void dm_overlay_menu_xy(float *x, float *y) { *x = *y = 0; for (int i = 0; i < OV_N; i++) if (OV_CTLS[i].kind == OV_MENU) { *x = OV_CTLS[i].x; *y = OV_CTLS[i].y; } }
__attribute__((weak)) int dm_text_entry(char *title, int tcap, char *text, int xcap, int *sel, int *shift) { (void)title; (void)tcap; (void)text; (void)xcap; (void)sel; (void)shift; return 0; }
static void pace_reset(void); static void ov_fb_drop(void);
static void swap_destroy(void) {
    pace_reset();
    present_time_reset();
    if (g_swap) { vkDeviceWaitIdle(V.dev); ov_fb_drop(); for (uint32_t i = 0; i < g_nsimg; i++) if (g_sview[i]) { vkDestroyImageView(V.dev, g_sview[i], NULL); g_sview[i] = VK_NULL_HANDLE; }
                  vkDestroySwapchainKHR(V.dev, g_swap, NULL); g_swap = VK_NULL_HANDLE; }
    if (g_surf) { vkDestroySurfaceKHR(V.inst, g_surf, NULL); g_surf = VK_NULL_HANDLE; }
}
static int swap_make(void) {
    if (present_size_poll()) swap_destroy();
    ANativeWindow *w = dm_front_window();
    if (w != g_win) { swap_destroy(); g_win = w; }
    if (!w) return 0;
    if (g_swap) return 1;
    VkAndroidSurfaceCreateInfoKHR si = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, NULL, 0, w};
    if (vkCreateAndroidSurfaceKHR(V.inst, &si, NULL, &g_surf)) return 0;
    VkSurfaceCapabilitiesKHR caps; vkGetPhysicalDeviceSurfaceCapabilitiesKHR(V.pd, g_surf, &caps);
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(V.pd, g_surf, &nf, NULL); VkSurfaceFormatKHR sf[32]; if (nf > 32) nf = 32; vkGetPhysicalDeviceSurfaceFormatsKHR(V.pd, g_surf, &nf, sf);
    g_sfmt = sf[0].format; for (uint32_t i = 0; i < nf; i++) if (sf[i].format == VK_FORMAT_R8G8B8A8_UNORM) g_sfmt = sf[i].format;
    for (uint32_t i = 0; i < nf; i++) if (sf[i].format == g_want) g_sfmt = g_want;   // the window texture's sRGB-ness (g_want), so the blit copies its bytes as they are
    if (g_sfmt != g_want) VKRED_ONCE(95, "the surface offers no format %d for the window texture: its picture is %s", g_want, g_want == VK_FORMAT_R8G8B8A8_SRGB ? "darker" : "lighter");
    // currentExtent is the consumer's preferred window size. getWidth/Height
    // can instead describe buffers from a previously reduced swapchain.
    g_sext = caps.currentExtent;
    if (g_sext.width == UINT32_MAX || g_sext.height == UINT32_MAX)
        g_sext = (VkExtent2D){(uint32_t)ANativeWindow_getWidth(w), (uint32_t)ANativeWindow_getHeight(w)};
    if (!g_sext.width || !g_sext.height) g_sext = caps.currentExtent;
    if (g_present_divisor) { g_sext.width /= g_present_divisor; g_sext.height /= g_present_divisor; }
    else { g_fit_for[0] = g_source_size[2]; g_fit_for[1] = g_source_size[3]; g_sext = present_fit_extent(g_sext, g_fit_for[0], g_fit_for[1]); }
    if (g_sext.width < caps.minImageExtent.width) g_sext.width = caps.minImageExtent.width;
    if (g_sext.height < caps.minImageExtent.height) g_sext.height = caps.minImageExtent.height;
    if (g_sext.width > caps.maxImageExtent.width) g_sext.width = caps.maxImageExtent.width;
    if (g_sext.height > caps.maxImageExtent.height) g_sext.height = caps.maxImageExtent.height;
    uint32_t n = caps.minImageCount < 3 ? 3 : caps.minImageCount; if (caps.maxImageCount && n > caps.maxImageCount) n = caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, NULL, 0, g_surf, n, g_sfmt, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, g_sext, 1,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_PRESENT_MODE_FIFO_KHR, 1, VK_NULL_HANDLE};
    VkResult r = vkCreateSwapchainKHR(V.dev, &ci, NULL, &g_swap);
    if (r) { VKLOG("[RED] swapchain creation failed: %d", r); swap_destroy(); return 0; }
    g_nsimg = 8; vkGetSwapchainImagesKHR(V.dev, g_swap, &g_nsimg, g_simg);
    for (uint32_t i = 0; i < g_nsimg; i++) { VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, g_simg[i], VK_IMAGE_VIEW_TYPE_2D, g_sfmt, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VKCHK(vkCreateImageView(V.dev, &vi, NULL, &g_sview[i])); }
    if (!g_ppool) {
        VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, V.qf}; VKCHK(vkCreateCommandPool(V.dev, &pci, NULL, &g_ppool));
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g_ppool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 8}; VKCHK(vkAllocateCommandBuffers(V.dev, &ai, g_pcb));
        for (int i = 0; i < 8; i++) {
            VkSemaphoreCreateInfo s = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VKCHK(vkCreateSemaphore(V.dev, &s, NULL, &g_acq[i])); VKCHK(vkCreateSemaphore(V.dev, &s, NULL, &g_done_sem[i]));
            VkFenceCreateInfo f = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT}; VKCHK(vkCreateFence(V.dev, &f, NULL, &g_pfence[i]));
        }
    }
    VKLOG("swapchain %ux%u format %d, %u images", g_sext.width, g_sext.height, g_sfmt, g_nsimg);
    present_times_init();
    pace_trace_init();
    return 1;
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to,
        VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
// ---- the on-screen gamepad: rasterized on the CPU once per window size (half resolution), blended over each frame ----
// The texture is the static layer (w x h), a strip of sprites under it (sh rows) and the pause menu's panel under that (pw x ph). The sprites: each stick's
// knob, drawn every frame where the finger holds it; the menu button, drawn on its own at OV_MENU_ALPHA whether the gamepad is shown or not; a white disc, the
// glow over a pressed button; a black block, the dimming behind the menu. sp: each sprite in the strip (centre x, y and radius, texels; r 0 = none). The
// panel is rasterized again whenever the menu's state (dm_menu_state) changes. Under the panel, the frame rate counter's characters (OV_FPS_CHARS, gh rows: one
// cell each), from which the counter is put together on every present, so a changing number needs no upload.
enum { SP_DISC = OV_N, SP_BLACK, SP_N };
#define OV_FPS_CHARS "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ .:-()/+"
static struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkSampler samp; VkDescriptorSetLayout dsl; VkPipelineLayout layout; VkDescriptorPool pool; VkDescriptorSet set;
                VkDescriptorPool pic_pool; VkDescriptorSet pic_set[8];   // the game's picture, drawn through the same pipeline when the window origin is lower left
                VkPipeline pipe; VkPipeline pipe_pic;   // pipe_pic: the same shaders with blending off, for the opaque picture
                VkPipeline pipe_fsr;   // the picture enlarged with FSR (DM_PRESENT_UPSCALE=fsr); none: the blit does it
                VkFormat pfmt; uint32_t w, h, sh, pw, ph, gh, gs, gc, gr; VkBuffer up; VkDeviceMemory upm; uint8_t *px; int uploaded, panel; float size, sp[SP_N][3];
                VkRenderPass rp; VkFramebuffer fb[8]; VkImageView fbview[8]; VkExtent2D fbext[8]; } g_ov;
// Without dynamic rendering (a Vulkan 1.1 / 1.2 device, V.has_dynrender) the overlay draws in a render pass object over the swapchain image: one pass for the swapchain's
// format (load and store, the image already in COLOR_ATTACHMENT_OPTIMAL), and a framebuffer per swapchain image, made again when its view or the extent changes
static VkRenderPass ov_rp(void) {
    static VkFormat fmt; if (g_ov.rp && fmt == g_sfmt) return g_ov.rp;
    if (g_ov.rp) { vkDestroyRenderPass(V.dev, g_ov.rp, NULL); g_ov.rp = VK_NULL_HANDLE; }   // the swapchain's format changed (g_want); swap_destroy dropped its framebuffers
    fmt = g_sfmt;
    VkAttachmentDescription a = {0, g_sfmt, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                 VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference r = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &r, NULL, NULL, 0, NULL};
    VkRenderPassCreateInfo ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &a, 1, &sp, 0, NULL};
    if (vkCreateRenderPass(V.dev, &ci, NULL, &g_ov.rp)) { VKRED_ONCE(93, "overlay render pass failed"); g_ov.rp = VK_NULL_HANDLE; }
    return g_ov.rp;
}
// every overlay framebuffer goes with the views or the pass it was made for: a view handle made again later may have the same value (ov_fb would take it for its own)
static void ov_fb_drop(void) { for (int i = 0; i < 8; i++) { if (g_ov.fb[i]) vkDestroyFramebuffer(V.dev, g_ov.fb[i], NULL); g_ov.fb[i] = VK_NULL_HANDLE; g_ov.fbview[i] = VK_NULL_HANDLE; g_ov.fbext[i] = (VkExtent2D){0, 0}; } }
static VkFramebuffer ov_fb(uint32_t idx) {
    if (idx >= 8 || !ov_rp()) return VK_NULL_HANDLE;
    if (g_ov.fb[idx] && g_ov.fbview[idx] == g_sview[idx] && g_ov.fbext[idx].width == g_sext.width && g_ov.fbext[idx].height == g_sext.height) return g_ov.fb[idx];
    if (g_ov.fb[idx]) vkDestroyFramebuffer(V.dev, g_ov.fb[idx], NULL);   // (swap_destroy drops them all with the views; here only an extent change)
    VkFramebufferCreateInfo ci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, g_ov.rp, 1, &g_sview[idx], g_sext.width, g_sext.height, 1};
    if (vkCreateFramebuffer(V.dev, &ci, NULL, &g_ov.fb[idx])) { VKRED_ONCE(94, "overlay framebuffer failed"); g_ov.fb[idx] = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    g_ov.fbview[idx] = g_sview[idx]; g_ov.fbext[idx] = g_sext;
    return g_ov.fb[idx];
}
static _Atomic uint64_t g_fps_frames;   // the game's frames shown (mtl_present), which the counter counts
static uint32_t ov_layout_sprites(uint32_t h, float sprites[SP_N][3]) {   // places the sprites, returns the strip's height
    float x = 4, top = (float)h, mr = 0, disc = 0;
    for (int i = 0; i < OV_N; i++) if (OV_CTLS[i].kind == OV_BUTTON && ov_r(&OV_CTLS[i]) * h > disc) disc = ov_r(&OV_CTLS[i]) * h;
    for (int i = 0; i < SP_N; i++) {
        const ov_ctl *c = i < OV_N ? &OV_CTLS[i] : NULL;
        float r = !c ? (i == SP_DISC ? disc : 6) : c->kind == OV_STICK_L || c->kind == OV_STICK_R ? ov_r(c) * OV_KNOB * h : c->kind == OV_MENU ? ov_r(c) * h
                : ov_shoulder(c) ? ov_r(c) * OV_SHOULDER_EXT * h : 0;   // a shoulder button's glow is its own shape
        sprites[i][2] = r; if (!r) continue; sprites[i][0] = x + r + 2; x += 2 * r + 8; if (r > mr) mr = r;
    }
    for (int i = 0; i < SP_N; i++) sprites[i][1] = top + mr + 4;
    return (uint32_t)(2 * mr + 8);
}
static void ov_plot(uint8_t *px, uint32_t w, uint32_t h, int x, int y, uint8_t a, uint8_t v) {
    if (x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    uint8_t *p = px + 4 * ((size_t)y * w + (size_t)x); if (p[3] >= a) return;
    p[0] = p[1] = p[2] = v; p[3] = a;
}
static void ov_circle(uint8_t *px, uint32_t w, uint32_t h, float cx, float cy, float r, float ring) {
    for (int y = (int)(cy - r - 2); y <= (int)(cy + r + 2); y++) for (int x = (int)(cx - r - 2); x <= (int)(cx + r + 2); x++) {
        float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
        if (d <= r && d >= r - ring) ov_plot(px, w, h, x, y, 150, 255);   // the ring
        else if (d < r - ring) ov_plot(px, w, h, x, y, 50, 30);           // a dark, see-through inside
    }
}
static void ov_shoulder_ring(uint8_t *px, uint32_t w, uint32_t h, const ov_ctl *c, float cx, float cy, float r, float ring) {   // ov_circle for L, R, ZL, ZR
    float ex = OV_SHOULDER_EXT * r + 2;
    for (int y = (int)(cy - r - 2); y <= (int)(cy + r + 2); y++) for (int x = (int)(cx - ex); x <= (int)(cx + ex); x++) {
        float d = ov_sdf(c, (x - cx) / r, (y - cy) / r) * r;
        if (d <= 0 && d >= -ring) ov_plot(px, w, h, x, y, 150, 255);
        else if (d < -ring) ov_plot(px, w, h, x, y, 50, 30);
    }
}
static void ov_text(uint8_t *px, uint32_t w, uint32_t h, float cx, float cy, const char *s, int scale) {
    int n = (int)strlen(s), x0 = (int)(cx - n * 6 * scale / 2.0f), y0 = (int)(cy - 7 * scale / 2.0f);
    for (int i = 0; i < n; i++) {
        unsigned c = (unsigned char)s[i]; const unsigned char *g = FONT5X7[(c >= 32 && c < 127 ? c : 63) - 32];
        for (int col = 0; col < 5; col++) for (int row = 0; row < 7; row++) if (g[col] >> row & 1)
            for (int dy = 0; dy < scale; dy++) for (int dx = 0; dx < scale; dx++) ov_plot(px, w, h, x0 + i * 6 * scale + col * scale + dx, y0 + row * scale + dy, 220, 255);
    }
}
// colour drawing for the menu button and the panel: straight alpha, "over" blending, shapes antialiased by their distance
typedef struct { uint8_t *px; uint32_t stride, x0, y0, w, h; } ov_canvas;   // a w x h window of rows `stride` texels wide, at (x0, y0)
static void cv_blend(const ov_canvas *cv, int x, int y, const uint8_t c[4], float cov) {
    if (x < 0 || y < 0 || (uint32_t)x >= cv->w || (uint32_t)y >= cv->h || cov <= 0) return;
    uint8_t *p = cv->px + 4 * ((size_t)(cv->y0 + y) * cv->stride + cv->x0 + x);
    float a = c[3] / 255.0f * (cov > 1 ? 1 : cov), da = p[3] / 255.0f, oa = a + da * (1 - a);
    if (oa <= 0) return;
    for (int k = 0; k < 3; k++) p[k] = (uint8_t)((c[k] * a + p[k] * da * (1 - a)) / oa + 0.5f);
    p[3] = (uint8_t)(oa * 255 + 0.5f);
}
static void cv_rrect(const ov_canvas *cv, float x0, float y0, float x1, float y1, float rad, const uint8_t c[4]) {   // a filled rounded rectangle
    float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2 - rad, hy = (y1 - y0) / 2 - rad;
    for (int y = (int)y0 - 1; y <= (int)y1 + 1; y++) for (int x = (int)x0 - 1; x <= (int)x1 + 1; x++) {
        float qx = fabsf(x + 0.5f - cx) - hx, qy = fabsf(y + 0.5f - cy) - hy, ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
        float d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - rad;
        cv_blend(cv, x, y, c, 0.5f - d);
    }
}
static void cv_disc(const ov_canvas *cv, float cx, float cy, float r, const uint8_t c[4]) { cv_rrect(cv, cx - r, cy - r, cx + r, cy + r, r, c); }
static void cv_shoulder(const ov_canvas *cv, const ov_ctl *c, float cx, float cy, float r, float inset, const uint8_t col[4]) {   // a filled shoulder shape, inset texels in
    float ex = OV_SHOULDER_EXT * r + 1;
    for (int y = (int)(cy - r) - 1; y <= (int)(cy + r) + 1; y++) for (int x = (int)(cx - ex); x <= (int)(cx + ex); x++)
        cv_blend(cv, x, y, col, 0.5f - (ov_sdf(c, (x + 0.5f - cx) / r, (y + 0.5f - cy) / r) * r + inset));
}
static void cv_ring(const ov_canvas *cv, float cx, float cy, float r, float t, const uint8_t c[4]) {
    for (int y = (int)(cy - r) - 1; y <= (int)(cy + r) + 1; y++) for (int x = (int)(cx - r) - 1; x <= (int)(cx + r) + 1; x++) {
        float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
        cv_blend(cv, x, y, c, fminf(0.5f - (d - r), 0.5f + (d - (r - t))));
    }
}
static float cv_text_w(const char *s, int scale) { return (float)strlen(s) * 6 * scale - scale; }
static void cv_text(const ov_canvas *cv, float x, float cy, const char *s, int scale, const uint8_t c[4]) {   // x: the left edge
    int x0 = (int)(x + 0.5f), y0 = (int)(cy - 7 * scale / 2.0f + 0.5f);
    for (int i = 0; s[i]; i++) {
        unsigned ch = (unsigned char)s[i]; const unsigned char *g = FONT5X7[(ch >= 32 && ch < 127 ? ch : 63) - 32];
        for (int col = 0; col < 5; col++) for (int row = 0; row < 7; row++) if (g[col] >> row & 1)
            for (int dy = 0; dy < scale; dy++) for (int dx = 0; dx < scale; dx++) cv_blend(cv, x0 + i * 6 * scale + col * scale + dx, y0 + row * scale + dy, c, 1);
    }
}
static const uint8_t C_WHITE[4] = {255, 255, 255, 255}, C_ACCENT[4] = {255, 60, 142, 255};
static void ov_menu_icon(const ov_canvas *cv, float cx, float cy, float r) {   // the menu button: a dark disc with a ring and three bars
    static const uint8_t fill[4] = {20, 20, 26, 170}, ring[4] = {255, 255, 255, 210};
    cv_disc(cv, cx, cy, r, fill); cv_ring(cv, cx, cy, r, fmaxf(2, r * 0.07f), ring);
    float bw = r * 0.50f, bt = fmaxf(2, r * 0.11f), gap = r * 0.30f;
    for (int k = -1; k <= 1; k++) cv_rrect(cv, cx - bw, cy + k * gap - bt / 2, cx + bw, cy + k * gap + bt / 2, bt / 2, C_WHITE);
}
// the text entry (front_android.c front_text_input), in the pause menu's panel: the game's title for it, the field with the text and a caret, the keyboard
// (overlay_layout.h ov_kb_*: the same rectangles the touches are tested against) with the highlighted key, and the controller's keys
static void ov_text_panel(const ov_canvas *cv) {
    char title[128], text[256]; int sel, shift; if (!dm_text_entry(title, sizeof title, text, sizeof text, &sel, &shift)) return;
    float W = (float)cv->w, H = (float)cv->h, p[4] = {0, 0, W, H}, pad = W * 0.03f;
    static const uint8_t bg[4] = {14, 14, 20, 236}, field[4] = {255, 255, 255, 30}, key[4] = {255, 255, 255, 26}, dim[4] = {200, 200, 210, 255};
    cv_rrect(cv, 0, 0, W, H, H * 0.03f, bg);
    int ts = (int)fmaxf(1, roundf(H * 0.045f / 7)), xs = (int)fmaxf(1, roundf(H * 0.06f / 7)), ks = (int)fmaxf(1, roundf(H * 0.05f / 7)), hs = (int)fmaxf(1, roundf(H * 0.036f / 7));
    float room = W - 4 * pad;
    while (title[0] && cv_text_w(title, ts) > room) title[strlen(title) - 1] = 0;   // a long title is cut
    cv_text(cv, (W - cv_text_w(title, ts)) / 2, H * 0.07f, title, ts, C_WHITE);
    cv_rrect(cv, pad, H * 0.14f, W - pad, H * 0.27f, H * 0.02f, field);
    char shown[260]; snprintf(shown, sizeof shown, "%s_", text);   // the caret
    const char *s = shown; while (*s && cv_text_w(s, xs) > room) s++;   // the end of a long text
    cv_text(cv, 2 * pad, H * 0.205f, s, xs, C_WHITE);
    static const char *wide[4] = {"Shift", "Space", "Del", "OK"};
    for (int i = 0; i < OVK_N; i++) {
        float r[4]; ov_kb_key(i, p, r);
        int on = i == sel || (i == OVK_SHIFT && shift);
        cv_rrect(cv, r[0], r[1], r[0] + r[2], r[1] + r[3], r[3] * 0.18f, i == sel ? C_ACCENT : on ? field : key);
        char one[2] = {(char)ov_kb_char(i, shift), 0}; const char *l = i < 40 ? one : wide[i - 40];
        int ls = ks; while (ls > 1 && cv_text_w(l, ls) > r[2] * 0.85f) ls--;   // a wide key's word fits inside it
        cv_text(cv, r[0] + (r[2] - cv_text_w(l, ls)) / 2, r[1] + r[3] / 2, l, ls, i == OVK_OK && i != sel ? C_ACCENT : C_WHITE);
    }
    const char *k = "A key  B delete  Y shift  + OK  - cancel";   // one line, centred, smaller until it fits
    while (hs > 1 && cv_text_w(k, hs) > W - 2 * pad) hs--;
    cv_text(cv, (W - cv_text_w(k, hs)) / 2, H * 0.95f, k, hs, dim);
}
static int ov_segments(ov_canvas *cv, float pad, float rh, float cy, const char *label, int size, const char *const *seg, int n, int cur) {   // a row's choices side by side, the current one filled
    static const uint8_t off[4] = {80, 80, 92, 255}, dim[4] = {200, 200, 210, 255};
    float sh = rh * 0.46f, x1 = (float)cv->w - pad * 1.6f, room = (x1 - pad * 2.6f - cv_text_w(label, size)) / n, wide = 0;
    for (;; size--) {
        wide = 0; for (int k = 0; k < n; k++) wide = fmaxf(wide, cv_text_w(seg[k], size));
        if (size <= 1 || wide + sh <= room) break;
    }
    float sw = wide + sh, x0 = x1 - n * sw;
    cv_rrect(cv, x0, cy - sh / 2, x1, cy + sh / 2, sh / 2, off);
    cv_rrect(cv, x0 + cur * sw, cy - sh / 2, x0 + (cur + 1) * sw, cy + sh / 2, sh / 2, C_ACCENT);
    for (int k = 0; k < n; k++) cv_text(cv, x0 + k * sw + (sw - cv_text_w(seg[k], size)) / 2, cy, seg[k], size, k == cur ? C_WHITE : dim);
    return 1;
}
static void ov_panel(ov_canvas cv, int st) {   // the pause menu, for menu state st (dm_menu_state), into the panel's rows of the upload buffer
    for (uint32_t y = 0; y < cv.h; y++) memset(cv.px + 4 * ((size_t)(cv.y0 + y) * cv.stride + cv.x0), 0, (size_t)cv.w * 4);
    if (st >> 16 & 1) { ov_text_panel(&cv); return; }   // a text entry is open (dm_menu_state)
    float W = (float)cv.w, u = (float)cv.h / ((OVM_N + 1) * OV_MENU_ROW + 2 * OV_MENU_PAD), pad = OV_MENU_PAD * u, rh = OV_MENU_ROW * u;
    static const uint8_t bg[4] = {14, 14, 20, 236}, line[4] = {255, 255, 255, 40}, hi[4] = {255, 255, 255, 34}, dim[4] = {200, 200, 210, 255}, off[4] = {80, 80, 92, 255}, knob_off[4] = {215, 215, 222, 255};
    cv_rrect(&cv, 0, 0, W, (float)cv.h, rh * 0.18f, bg);
    int ts = (int)fmaxf(2, roundf(rh * 0.30f / 7)), is = (int)fmaxf(2, roundf(rh * 0.22f / 7));
    int cheat_menu = st & OV_MENU_CHEATS;
    int page = OV_MENU_CHEAT_PAGE(st), start = page * OVC_PER_PAGE, safe = 0;
    dm_cheat_menu_row cheats[OVC_PER_PAGE];
    int total = cheat_menu ? dm_cheats_menu_view(start, cheats, OVC_PER_PAGE, &safe) : 0;
    char page_title[32];
    const char *title = cheat_menu ? "CHEATS" : "PAUSED";
    if (total > OVC_PER_PAGE) {
        snprintf(page_title, sizeof page_title, "CHEATS %d/%d", page + 1, (total + OVC_PER_PAGE - 1) / OVC_PER_PAGE);
        title = page_title;
    }
    float ty = pad + rh / 2; cv_text(&cv, (W - cv_text_w(title, ts)) / 2, ty, title, ts, C_WHITE);
    cv_rrect(&cv, pad, pad + rh - 1, W - pad, pad + rh, 0.5f, line);
    static const char *labels[OVM_N] = {"Controller overlay", "Overlay size", "Overlay opacity", "Rumble", "Show FPS", "Mode", "Frame rate", "Cheats", "Console", "Resume"};
    int sel = (st >> 4 & 15) - 1;
    for (int i = 0; i < OVM_N; i++) {
        float y0 = pad + (i + 1) * rh, cy = y0 + rh / 2;
        if (i == sel) cv_rrect(&cv, pad * 0.6f, y0 + rh * 0.08f, W - pad * 0.6f, y0 + rh * 0.92f, rh * 0.14f, hi);
        if (cheat_menu) {
            const char *label = NULL;
            if (i == OVC_BACK) label = "Back";
            else if (i == OVC_PREV) label = start > 0 ? "Previous page" : safe ? "Restore saved cheats" : NULL;
            else if (i == OVC_NEXT && start + OVC_PER_PAGE < total) label = "Next page";
            else if (!total && i == 0) label = "No cheats for this build";
            if (label) cv_text(&cv, (W - cv_text_w(label, is)) / 2, cy, label, is, total ? C_ACCENT : dim);
            if (i < OVC_PER_PAGE && start + i < total) {
                dm_cheat_menu_row *row = &cheats[i];
                int ask = row->index == dm_menu_cheat_ask();   // pressed once: say what it does to the save before it does it
                if (ask) snprintf(row->name, sizeof row->name, "This can change your save for good. Press again to go on");
                const char *status = ask ? "Sure?" : row->disabled ? "Unavailable" : row->once ? (row->on ? "Queued" : "Apply") : row->on ? "ON" : "OFF";
                float right = W - pad * 1.6f - cv_text_w(status, is);
                float room = right - pad * 2.6f;
                char *second = NULL;
                if (cv_text_w(row->name, is) > room) {
                    char *split = row->name + strlen(row->name) / 2;
                    while (split > row->name && *split != ' ') split--;
                    if (split > row->name) { *split = 0; second = split + 1; }
                }
                int size = is;
                while (size > 1 && (cv_text_w(row->name, size) > room || (second && cv_text_w(second, size) > room))) size--;
                size_t n = strlen(row->name);
                while (n && cv_text_w(row->name, size) > room) row->name[--n] = 0;
                const uint8_t *ink = row->disabled ? dim : C_WHITE;
                cv_text(&cv, pad * 1.6f, cy - (second ? rh * 0.17f : 0), row->name, size, ink);
                if (second) {
                    n = strlen(second);
                    while (n && cv_text_w(second, size) > room) second[--n] = 0;
                    cv_text(&cv, pad * 1.6f, cy + rh * 0.17f, second, size, ink);
                }
                cv_text(&cv, right, cy, status, is, row->on && !row->disabled ? C_ACCENT : dim);
            }
            continue;
        }
        if (i == OVM_RESUME) { cv_text(&cv, (W - cv_text_w(labels[i], is)) / 2, cy, labels[i], is, C_ACCENT); continue; }
        cv_text(&cv, pad * 1.6f, cy, labels[i], is, i == sel ? C_WHITE : dim);
        if (i == OVM_CONSOLE || i == OVM_CHEATS) {
            const char *word = "Open";
            cv_text(&cv, W - pad * 1.6f - cv_text_w(word, is), cy, word, is, C_ACCENT);
            continue;
        }
        if (i == OVM_RATE && st & OV_MENU_GAME_RATE) {
            const char *word = "Game controlled";
            cv_text(&cv, W - pad * 1.6f - cv_text_w(word, is), cy, word, is, dim);
            continue;
        }
        static const char *const sizes[] = {"Small", "Medium", "Large"}, *const alphas[] = {"40%", "70%", "100%"}, *const modes[] = {"Performance", "Resolution"}, *const rates[] = {"60 fps", "30 fps"};
        int segments = i == OVM_SIZE ? ov_segments(&cv, pad, rh, cy, labels[i], is, sizes, 3, OV_MENU_SIZE(st))
                     : i == OVM_ALPHA ? ov_segments(&cv, pad, rh, cy, labels[i], is, alphas, 3, OV_MENU_OPACITY(st))
                     : i == OVM_MODE ? ov_segments(&cv, pad, rh, cy, labels[i], is, modes, 2, st >> 2 & 1)   // handheld | docked
                     : i == OVM_RATE ? ov_segments(&cv, pad, rh, cy, labels[i], is, rates, 2, !(st >> 8 & 1))   // the NVN host can set its present interval while the game runs
                     : 0;
        if (segments) continue;
        int on = st >> (i == OVM_OVERLAY ? 0 : i == OVM_RUMBLE ? 1 : 3) & 1; float sh = rh * 0.40f, sw = sh * 1.85f, sx1 = W - pad * 1.6f, sx0 = sx1 - sw;   // the switch
        cv_rrect(&cv, sx0, cy - sh / 2, sx1, cy + sh / 2, sh / 2, on ? C_ACCENT : off);
        cv_disc(&cv, on ? sx1 - sh / 2 : sx0 + sh / 2, cy, sh / 2 - fmaxf(2, sh * 0.1f), on ? C_WHITE : knob_off);
        const char *word = on ? "ON" : "OFF"; cv_text(&cv, sx0 - sh * 0.4f - cv_text_w(word, is), cy, word, is, on ? C_WHITE : dim);
    }
}
static void ov_raster(uint8_t *px, uint32_t w, uint32_t h, uint32_t sh, const float sprites[SP_N][3]) {
    memset(px, 0, (size_t)w * (h + sh) * 4);
    float H = (float)h; int ts = h > 600 ? 3 : 2;
    for (int i = 0; i < OV_N; i++) {
        const ov_ctl *c = &OV_CTLS[i]; float cx = c->x * w, cy = c->y * h, r = ov_r(c) * H;
        if (c->kind == OV_MENU) continue;   // a sprite only
        if (c->kind == OV_DPAD) {
            for (int k = 0; k < 4; k++) { float ox, oy, dr; ov_dpad_dir(k, &ox, &oy, &dr); ov_circle(px, w, h, cx + ox * r, cy + oy * r, dr * r, 2.5f); }
            continue;
        }
        if (ov_shoulder(c)) ov_shoulder_ring(px, w, h, c, cx, cy, r, 2.5f);
        else ov_circle(px, w, h, cx, cy, r, c->kind == OV_BUTTON ? 2.5f : 3.0f);
        int ls = ts; while (ls > 1 && 7 * ls > r) ls--;   // smaller on a small button (-, +)
        if (c->label[0]) ov_text(px, w, h, cx, cy, c->label, ls);
    }
    ov_canvas strip = {px, w, 0, 0, w, h + sh};
    for (int i = 0; i < SP_N; i++) {   // the sprites (the knobs are drawn only as sprites, where the finger has them)
        float x = sprites[i][0], y = sprites[i][1], r = sprites[i][2]; if (!r) continue;
        if (i == SP_DISC) cv_disc(&strip, x, y, r, C_WHITE);
        else if (i == SP_BLACK) { static const uint8_t k[4] = {0, 0, 0, 255}; cv_rrect(&strip, x - r, y - r, x + r, y + r, 0, k); }
        else if (OV_CTLS[i].kind == OV_MENU) ov_menu_icon(&strip, x, y, r);
        else if (ov_shoulder(&OV_CTLS[i])) cv_shoulder(&strip, &OV_CTLS[i], x, y, r / OV_SHOULDER_EXT, r / OV_SHOULDER_EXT * 0.07f, C_WHITE);   // inset as the disc's 0.93
        else ov_circle(px, w, h + sh, x, y, r, 2.5f);
    }
}
typedef struct { float pos[4], uv[4], alpha; } ov_quad;
static void ov_draw(VkCommandBuffer cb, const ov_quad *q) { vkCmdPushConstants(cb, g_ov.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof *q, q); vkCmdDraw(cb, 6, 1, 0, 0); }
static void ov_rect(VkCommandBuffer cb, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, float alpha) {   // screen pixels, texels
    float W = (float)g_sext.width, H = (float)g_sext.height, tw = (float)g_ov.w, th = (float)(g_ov.h + g_ov.sh + g_ov.ph + g_ov.gh * g_ov.gr);
    ov_quad q = {{x0 / W * 2 - 1, y0 / H * 2 - 1, x1 / W * 2 - 1, y1 / H * 2 - 1}, {u0 / tw, v0 / th, u1 / tw, v1 / th}, alpha}; ov_draw(cb, &q);
}
static void ov_sprite(VkCommandBuffer cb, int i, float sx, float sy, float r, float alpha) {   // sprite i centred on screen pixel (sx, sy), r screen pixels in radius
    float k = r / g_ov.sp[i][2], hs = g_ov.sp[i][2] + 3;
    ov_rect(cb, sx - hs * k, sy - hs * k, sx + hs * k, sy + hs * k, g_ov.sp[i][0] - hs, g_ov.sp[i][1] - hs, g_ov.sp[i][0] + hs, g_ov.sp[i][1] + hs, alpha);
}
static float ov_glow(int64_t t, int64_t now) {   // a held button's glow: bright at the press, fading to a steady one
    if (!t) return 0;
    float f = (float)(now - t) / OV_FLASH_NS; return f >= 1 ? 0.22f : 0.22f + 0.48f * (1 - f) * (1 - f);
}
#ifdef DM_GUEST_VULKAN
// The Android compositor and NVN presenter use the same CPU artwork and profile geometry.
int dm_overlay_sprite_layout(int h, float sprites[SP_N][3]) { return ov_layout_sprites(h, sprites); }
void dm_overlay_draw_atlas(uint8_t *rgba, int w, int h, int strip, const float sprites[SP_N][3]) {
    ov_raster(rgba, w, h, strip, sprites);
}
void dm_overlay_draw_panel(uint8_t *rgba, int w, int h, int menu) {
    ov_panel((ov_canvas){rgba, w, 0, 0, w, h}, menu);
}
void dm_overlay_draw_fps(uint8_t *rgba, int w, int h, const char *text) {
    ov_canvas cv = {rgba, w, 0, 0, w, h};
    const uint8_t bg[4] = {0, 0, 0, 150};
    cv_rrect(&cv, 0, 0, w, h, 2, bg);
    cv_text(&cv, 4, 0.5f * h, text, 2, C_WHITE);
}
#endif
// The frame rate counter: the game's frames shown per second, measured over half a second, in the window's top left corner on a dark block
static float ov_fps_cell(void) { return 6.0f * g_ov.gs + 2; }   // a character cell's width in texels (a glyph of 5 columns, a gap, a clear texel each side)
static void ov_fps_glyphs(void) {   // the characters into the rows under the panel
    ov_canvas cv = {g_ov.px, g_ov.w, 0, g_ov.h + g_ov.sh + g_ov.ph, g_ov.w, g_ov.gh * g_ov.gr};
    for (int i = 0; OV_FPS_CHARS[i]; i++) { char one[2] = {OV_FPS_CHARS[i], 0}; cv_text(&cv, (i % g_ov.gc) * ov_fps_cell() + 1 + g_ov.gs * 0.5f, (i / g_ov.gc + 0.5f) * g_ov.gh, one, (int)g_ov.gs, C_WHITE); }
}
static void ov_hud_text(VkCommandBuffer cb,const char *s,float x,float y,float cw,float ch) {
    float gy=(float)(g_ov.h+g_ov.sh+g_ov.ph);
    for(unsigned i=0;s[i];i++,x+=cw){int letter=toupper((unsigned char)s[i]);const char *c=strchr(OV_FPS_CHARS,letter);if(!c || letter==' ')continue;
        unsigned index=(unsigned)(c-OV_FPS_CHARS);float u=(index%g_ov.gc)*ov_fps_cell(),v=gy+(index/g_ov.gc)*g_ov.gh;
        ov_rect(cb,x,y,x+cw,y+ch,u,v,u+ov_fps_cell(),v+g_ov.gh,1);
    }
}
static uint64_t ov_proc_kb(const char *path,const char *key) {
    FILE *f=fopen(path,"r");if(!f)return 0;char line[256];unsigned long long kb=0;size_t n=strlen(key);
    while(fgets(line,sizeof line,f))if(!strncmp(line,key,n)){sscanf(line+n,"%llu",&kb);break;}fclose(f);return kb;
}
extern uint32_t g_scene_size[2]; void vk_scene_frame(void);
static void ov_fps(VkCommandBuffer cb, int64_t now) {
    static uint64_t n0;static int64_t t0,mem_time;static double fps=-1;static uint64_t rss,available;
    static int metrics=-1;static char model[PROP_VALUE_MAX],android[PROP_VALUE_MAX];
    if(metrics<0){const char *e=getenv("DM_VK_METRICS");metrics=e && atoi(e);__system_property_get("ro.product.model",model);__system_property_get("ro.build.version.release",android);}
    uint64_t n=atomic_load(&g_fps_frames);
    if(!t0 || (now-t0>2000000000ll && n==n0)){t0=now;n0=n;fps=-1;}
    else if(now-t0>=500000000ll){fps=(double)(n-n0)*1e9/(double)(now-t0);t0=now;n0=n;}
    char lines[10][96];unsigned count=1;
    if(fps<0)snprintf(lines[0],sizeof lines[0],"-- FPS");else snprintf(lines[0],sizeof lines[0],"%.1f FPS",fps);
    if(metrics){
        if(now-mem_time>1000000000ll){rss=ov_proc_kb("/proc/self/status","VmRSS:");available=ov_proc_kb("/proc/meminfo","MemAvailable:");mem_time=now;}
        uint64_t live,peak,allocations;vk_memory_stats(&live,&peak,&allocations);
        snprintf(lines[1],sizeof lines[1],"%s / ANDROID %s",model,android);
        snprintf(lines[2],sizeof lines[2],"%s / VK %u.%u",V.props.deviceName,VK_API_VERSION_MAJOR(V.props.apiVersion),VK_API_VERSION_MINOR(V.props.apiVersion));
        snprintf(lines[3],sizeof lines[3],"PRESENT %ux%u",g_sext.width,g_sext.height);
        snprintf(lines[4],sizeof lines[4],"BUFFER %ux%u CROP %ux%u",g_source_size[0],g_source_size[1],g_source_size[2],g_source_size[3]);
        if(g_scene_size[0])snprintf(lines[5],sizeof lines[5],"SCENE %ux%u",g_scene_size[0],g_scene_size[1]);else snprintf(lines[5],sizeof lines[5],"SCENE --");   // what the 3D picture was drawn at, before the game's own scaling
        if(fps>0)snprintf(lines[6],sizeof lines[6],"FRAME AVG %.2f MS",1000.0/fps);else snprintf(lines[6],sizeof lines[6],"FRAME AVG -- MS");
        snprintf(lines[7],sizeof lines[7],"VK ALLOC %.2f GIB",live/1073741824.0);
        snprintf(lines[8],sizeof lines[8],"CPU RSS %.2f GIB",rss/1048576.0);
        snprintf(lines[9],sizeof lines[9],"SYS AVAIL %.2f GIB",available/1048576.0);count=10;
    }
    float k=(float)g_sext.width/g_ov.w*(metrics?0.48f:1.0f),cw=ov_fps_cell()*k,ch=g_ov.gh*k,m=g_sext.height*0.02f,pad=ch*0.2f;
    size_t longest=0;for(unsigned i=0;i<count;i++)if(strlen(lines[i])>longest)longest=strlen(lines[i]);
    // Long GPU names still fit the window. Memory labels deliberately keep
    // overlapping CPU and Vulkan counters separate; neither is total app RAM.
    float width=longest*cw+2*pad;if(width>g_sext.width-2*m){float scale=(g_sext.width-2*m)/width;cw*=scale;ch*=scale;pad*=scale;width*=scale;}
    float bx=g_ov.sp[SP_BLACK][0],by=g_ov.sp[SP_BLACK][1];
    ov_rect(cb,m,m,m+width,m+count*ch+2*pad,bx-2,by-2,bx+2,by+2,0.6f);
    for(unsigned i=0;i<count;i++)ov_hud_text(cb,lines[i],m+pad,m+pad+i*ch,cw,ch);
}
static void ov_hint(VkCommandBuffer cb) {   // OV_HINT on a dark block, centred at the foot of the window
    size_t n = strlen(OV_HINT); float W = (float)g_sext.width, H = (float)g_sext.height, k = W / g_ov.w * 0.7f;
    if (n * ov_fps_cell() * k > W * 0.9f) k = W * 0.9f / (n * ov_fps_cell());
    float cw = ov_fps_cell() * k, ch = g_ov.gh * k, pad = ch * 0.5f, w = n * cw + 2 * pad, x = (W - w) / 2, y = H * 0.94f - ch - 2 * pad;
    float bx = g_ov.sp[SP_BLACK][0], by = g_ov.sp[SP_BLACK][1];
    ov_rect(cb, x, y, x + w, y + ch + 2 * pad, bx - 2, by - 2, bx + 2, by + 2, 0.6f);
    ov_hud_text(cb, OV_HINT, x + pad, y + pad, cw, ch);
}
static void ov_render(VkCommandBuffer cb, int mode, int menu, int fps, int hint) {
    float W = (float)g_sext.width, H = (float)g_sext.height;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); int64_t now = (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
    if (menu >= 0) {   // paused: the frame dimmed, the panel, and the menu button (which closes it)
        float bx = g_ov.sp[SP_BLACK][0], by = g_ov.sp[SP_BLACK][1];
        ov_rect(cb, 0, 0, W, H, bx - 2, by - 2, bx + 2, by + 2, 0.55f);
        float r[4]; ov_menu_rect(W, H, r);
        ov_rect(cb, r[0], r[1], r[0] + r[2], r[1] + r[3], 0, (float)(g_ov.h + g_ov.sh), (float)g_ov.pw, (float)(g_ov.h + g_ov.sh + g_ov.ph), 1);
    } else if (mode == 1) {
        float seen = dm_overlay_alpha();
        ov_rect(cb, 0, 0, W, H, 0, 0, (float)g_ov.w, (float)g_ov.h, seen);
        for (int i = 0; i < OV_N; i++) { const ov_ctl *c = &OV_CTLS[i]; float cr = ov_r(c) * H;
            if (c->kind == OV_STICK_L || c->kind == OV_STICK_R) {
                float dx, dy; dm_overlay_knob(c->kind == OV_STICK_R, &dx, &dy); float travel = cr * (1 - OV_KNOB);   // the knob's edge reaches the ring
                ov_sprite(cb, i, c->x * W + dx * travel, c->y * H + dy * travel, cr * OV_KNOB, seen);
            } else if (c->kind == OV_BUTTON) { float g = ov_glow(dm_overlay_pressed(i, 0), now); if (g <= 0) continue;
                if (ov_shoulder(c)) ov_sprite(cb, i, c->x * W, c->y * H, cr * OV_SHOULDER_EXT, g); else ov_sprite(cb, SP_DISC, c->x * W, c->y * H, cr * 0.93f, g); }
            else if (c->kind == OV_DPAD) for (int k = 0; k < 4; k++) {
                float g = ov_glow(dm_overlay_pressed(i, OV_DPAD_BITS[k]), now), ox, oy, dr; if (g <= 0) continue;
                ov_dpad_dir(k, &ox, &oy, &dr); ov_sprite(cb, SP_DISC, c->x * W + ox * cr, c->y * H + oy * cr, dr * cr * 0.93f, g);
            }
        }
    }
    for (int i = 0; i < OV_N; i++) if (OV_CTLS[i].kind == OV_MENU && mode) {   // the menu button, on top of everything, where the player dragged it
        const ov_ctl *c = &OV_CTLS[i]; float cr = ov_r(c) * H, g = ov_glow(dm_overlay_pressed(i, 0), now), mx, my; ov_xy(c, &mx, &my);
        ov_sprite(cb, i, mx * W, my * H, cr, OV_MENU_ALPHA);
        if (g > 0) ov_sprite(cb, SP_DISC, mx * W, my * H, cr * 0.93f, g);
    }
    if (fps && menu < 0) ov_fps(cb, now);
    if (hint && menu < 0) ov_hint(cb);
}
static int overlay_ready(VkCommandBuffer cb, uint32_t k, int menu) {   // k: this present's slot (its fence is not signalled yet)
    uint32_t w = g_sext.width / 2, h = g_sext.height / 2;
    if (!g_ov.dsl) {
        VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b}; VKCHK(vkCreateDescriptorSetLayout(V.dev, &li, NULL, &g_ov.dsl));
        VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ov_quad)};
        VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &g_ov.dsl, 1, &pr}; VKCHK(vkCreatePipelineLayout(V.dev, &pl, NULL, &g_ov.layout));
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}; VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps};
        VKCHK(vkCreateDescriptorPool(V.dev, &pi, NULL, &g_ov.pool));
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_ov.pool, 1, &g_ov.dsl}; VKCHK(vkAllocateDescriptorSets(V.dev, &ai, &g_ov.set));
        VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, NULL, 0, VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
        VKCHK(vkCreateSampler(V.dev, &si, NULL, &g_ov.samp));
    }
    if (!g_ov.pic_pool) {   // the game's picture: one descriptor set per present slot, so an update never races a frame still in flight
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8};
        VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 8, 1, &ps};
        VKCHK(vkCreateDescriptorPool(V.dev, &pi, NULL, &g_ov.pic_pool));
    }
    if (!g_ov.pic_set[k]) {
        VkDescriptorSetLayout l = g_ov.dsl;
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g_ov.pic_pool, 1, &l};
        if (vkAllocateDescriptorSets(V.dev, &ai, &g_ov.pic_set[k])) { VKRED_ONCE(95, "picture descriptor set failed"); return 0; }
    }
    if (g_ov.pfmt != g_sfmt) {   // the pipeline renders into the swapchain's format
        VkShaderModule vm, fm;
        VkShaderModuleCreateInfo vc = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof overlay_vert_spv, overlay_vert_spv}; VKCHK(vkCreateShaderModule(V.dev, &vc, NULL, &vm));
        VkShaderModuleCreateInfo fc = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof overlay_frag_spv, overlay_frag_spv}; VKCHK(vkCreateShaderModule(V.dev, &fc, NULL, &fm));
        VkPipelineShaderStageCreateInfo ss[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vm, "main", NULL},
                                                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fm, "main", NULL}};
        VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, 0};
        VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, 0, 0, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0, 0, 0, 0, 1};
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState ba = {1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
        VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, 0, 0, 1, &ba};
        VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}; VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
        VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &g_sfmt};
        if (!V.has_dynrender && g_ov.rp) { ov_fb_drop(); vkDestroyRenderPass(V.dev, g_ov.rp, NULL); g_ov.rp = VK_NULL_HANDLE; }   // the pass follows the swapchain's format, as the pipeline does
        VkRenderPass orp = V.has_dynrender ? VK_NULL_HANDLE : ov_rp();
        if (!V.has_dynrender && !orp) return 0;
        VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, orp ? NULL : &rci, 0, 2, ss, &vi, &ia, NULL, &vs, &rs, &ms, NULL, &cbs, &dy, g_ov.layout, orp};
        VkResult r = vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &ci, NULL, &g_ov.pipe);
        ba.blendEnable = 0;   // the game's picture goes through the same shaders, opaque: exactly the bytes the blit used to copy
        VkResult r2 = vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &ci, NULL, &g_ov.pipe_pic);
        vkDestroyShaderModule(V.dev, fm, NULL); g_ov.pipe_fsr = VK_NULL_HANDLE;
        fc.codeSize = sizeof present_fsr_frag_spv; fc.pCode = present_fsr_frag_spv;
        if (!vkCreateShaderModule(V.dev, &fc, NULL, &ss[1].module)) {
            if (vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &ci, NULL, &g_ov.pipe_fsr)) g_ov.pipe_fsr = VK_NULL_HANDLE;
            vkDestroyShaderModule(V.dev, ss[1].module, NULL);
        }
        vkDestroyShaderModule(V.dev, vm, NULL);
        if (r || r2) { VKRED_ONCE(92, "overlay pipeline failed: %d / %d", r, r2); return 0; }
        g_ov.pfmt = g_sfmt;
    }
    if (g_ov.w != w || g_ov.h != h || g_ov.size != dm_overlay_size()) {   // (re)rasterize for this window size and the player's gamepad size
        vkDeviceWaitIdle(V.dev);
        if (g_ov.view) { vkDestroyImageView(V.dev, g_ov.view, NULL); vkDestroyImage(V.dev, g_ov.img, NULL); vk_memory_free(V.dev, g_ov.mem, NULL); vkDestroyBuffer(V.dev, g_ov.up, NULL); vk_memory_free(V.dev, g_ov.upm, NULL); }
        uint32_t sh = ov_layout_sprites(h, g_ov.sp); float mr[4]; ov_menu_rect((float)g_sext.width, (float)g_sext.height, mr);
        g_ov.pw = (uint32_t)(mr[2] / 2) + 1; g_ov.ph = (uint32_t)(mr[3] / 2) + 1; if (g_ov.pw > w) g_ov.pw = w;
        g_ov.gs = (uint32_t)fmaxf(2, roundf(h * 0.035f / 7)); g_ov.gh = 7 * g_ov.gs + 4;   // the counter's characters: 3.5% of the window's height
        g_ov.gc = (uint32_t)(w / ov_fps_cell()); if (!g_ov.gc) g_ov.gc = 1;
        g_ov.gr = ((uint32_t)strlen(OV_FPS_CHARS) + g_ov.gc - 1) / g_ov.gc;
        uint32_t th = h + sh + g_ov.ph + g_ov.gh * g_ov.gr;
        VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {w, th, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        VKCHK(vkCreateImage(V.dev, &ic, NULL, &g_ov.img)); VkMemoryRequirements rq; vkGetImageMemoryRequirements(V.dev, g_ov.img, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &g_ov.mem)); VKCHK(vkBindImageMemory(V.dev, g_ov.img, g_ov.mem, 0));
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, g_ov.img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VKCHK(vkCreateImageView(V.dev, &vi, NULL, &g_ov.view));
        VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)w * th * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bc, NULL, &g_ov.up)); VkMemoryRequirements bq; vkGetBufferMemoryRequirements(V.dev, g_ov.up, &bq);
        VkMemoryAllocateInfo bi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, bq.size, vk_mem_type(bq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &bi, NULL, &g_ov.upm)); VKCHK(vkBindBufferMemory(V.dev, g_ov.up, g_ov.upm, 0));
        void *px; VKCHK(vkMapMemory(V.dev, g_ov.upm, 0, VK_WHOLE_SIZE, 0, &px)); g_ov.px = px;
        g_ov.w = w; g_ov.h = h; g_ov.size = dm_overlay_size(); g_ov.sh = sh; ov_raster(g_ov.px, w, h, sh, g_ov.sp); memset(g_ov.px + (size_t)w * (h + sh) * 4, 0, (size_t)w * (g_ov.ph + g_ov.gh * g_ov.gr) * 4); ov_fps_glyphs();
        VkDescriptorImageInfo ii = {g_ov.samp, g_ov.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_ov.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii};
        vkUpdateDescriptorSets(V.dev, 1, &wr, 0, NULL);
        g_ov.uploaded = 0; g_ov.panel = -1;
    }
    uint32_t y0 = 0, rows = g_ov.h + g_ov.sh + g_ov.ph + g_ov.gh * g_ov.gr;   // the rows to upload
    if (g_ov.uploaded && menu >= 0 && menu != g_ov.panel) {   // only the panel, after the last copy out of the buffer has run
        VkFence f[8]; uint32_t n = 0; for (uint32_t i = 0; i < 8; i++) if (i != k) f[n++] = g_pfence[i];
        vkWaitForFences(V.dev, n, f, 1, 1000000000ull);
        y0 = g_ov.h + g_ov.sh; rows = g_ov.ph; g_ov.uploaded = 0;
    }
    if (menu >= 0 && menu != g_ov.panel) { ov_panel((ov_canvas){g_ov.px, g_ov.w, 0, g_ov.h + g_ov.sh, g_ov.pw, g_ov.ph}, menu); g_ov.panel = menu; }
    if (!g_ov.uploaded) {
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, y0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_ov.img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        VkBufferImageCopy c = {(VkDeviceSize)y0 * g_ov.w * 4, g_ov.w, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, (int32_t)y0, 0}, {g_ov.w, rows, 1}};
        vkCmdCopyBufferToImage(cb, g_ov.up, g_ov.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        g_ov.uploaded = 1;
    }
    return 1;
}
// ---- frame pacing on the display (VK_GOOGLE_display_timing) ----
// Without a time of its own a frame goes on screen at the first vsync after it is latched. Mario vs. Donkey Kong at 60 fps on the Legion Y700's 120 Hz panel was ready about
// 4.6 ms before that latch (SurfaceFlinger's latency: 12.9 ms from ready to shown, GPU 9.5-10.5 ms a frame), and about one frame in ten missed it by a millisecond or so: shown
// for three vsyncs, the next one for one (11 of 125 frames each way, a visible stutter; Hades II's title, ready far earlier, showed every frame for two). Each frame now gets a
// desired present time: the last one's plus the game's period, on the display's vsync grid (anchored at a past frame's actual present time), half a vsync before that vsync so
// it cannot go out early. A frame that would not be ready in time moves the cadence to the first vsync it can make (a "resync": one longer frame, and from then on a vsync of
// slack). The pause menu's redraws carry no time. DM_VK_PACE=0 (live) presents without times
static uint64_t g_refresh_ns, g_pace_target, g_pace_anchor, g_pace_n, g_pace_resync, g_pace_slip; static uint32_t g_pace_id; static int g_pace_on = 1;
static int g_pace_half_guard, g_pace_short_resync, g_pace_recovery = 1;
static uint64_t g_pace_grace_ns;
static uint64_t mono_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void pace_reset(void) { g_pace_target = g_pace_anchor = g_refresh_ns = 0; }
static uint64_t pace_snap(uint64_t t) {   // the first vsync at or after t on the grid through the anchor
    uint64_t r = g_refresh_ns, a = g_pace_anchor;
    if (t <= a) return a - (a - t) / r * r;
    return a + (t - a + r - 1) / r * r;
}
static uint64_t pace_desired(double period, pace_trace *trace) {   // the frame's desired present time (0 = none)
    if (!V.has_dtiming || !g_swap) return 0;
    if (trace) {
        trace->previous_refresh_ns = g_refresh_ns;
        trace->previous_target_ns = g_pace_target;
        trace->period_ns = period > 0 ? (uint64_t)(period * 1e9) : 0;
    }
    int refresh_changed = 0;
    if (g_pace_n % 30 == 0) {
        const char *e = getenv("DM_VK_PACE"); g_pace_on = !(e && !atoi(e));
        const char *guard = getenv("DM_VK_PACE_HALF_GUARD"); g_pace_half_guard = guard && atoi(guard);
        const char *short_resync = getenv("DM_VK_PACE_SHORT_RESYNC"); g_pace_short_resync = short_resync && atoi(short_resync);
        const char *recovery = getenv("DM_VK_PACE_RECOVERY");
        g_pace_recovery = !recovery || atoi(recovery);
        const char *grace = getenv("DM_VK_PACE_GRACE_MS");
        int grace_ms = grace ? atoi(grace) : 0;
        g_pace_grace_ns = grace_ms > 0 && grace_ms <= 25 ? (uint64_t)grace_ms * 1000000 : 0;
    }
    if (!g_refresh_ns || g_pace_n % 120 == 0) {
        VkRefreshCycleDurationGOOGLE rc;
        if (vkGetRefreshCycleDurationGOOGLE(V.dev, g_swap, &rc) == VK_SUCCESS && rc.refreshDuration > 1000000) {
            if (trace) trace->polled_refresh_ns = rc.refreshDuration;
            uint64_t previous = g_refresh_ns;
            uint64_t delta = rc.refreshDuration > previous ? rc.refreshDuration - previous : previous - rc.refreshDuration;
            // Fixed modes can report slightly different durations on each poll. Keep the current cadence through sub-microsecond jitter.
            refresh_changed = !previous || delta >= 1000;
            if (refresh_changed) g_refresh_ns = rc.refreshDuration;
        }
        if (refresh_changed) { VKLOG("[perf] display timing: refresh %.3f ms", g_refresh_ns / 1e6); g_pace_target = 0; }
    }
    VkPastPresentationTimingGOOGLE pt[16]; uint32_t np = 16;
    if (vkGetPastPresentationTimingGOOGLE(V.dev, g_swap, &np, pt) >= 0)
        for (uint32_t i = 0; i < np; i++) {
            present_time_record(pt[i].presentID, pt[i].actualPresentTime);
            if (trace) {
                const typeof(g_pres_ids[0]) *m = &g_pres_ids[pt[i].presentID % PRES_TIMES];
                trace->feedback[i].timing = pt[i];
                trace->feedback[i].ticket = m->id == pt[i].presentID ? m->ticket : 0;
                trace->feedback_count++;
            }
            if (pt[i].actualPresentTime > g_pace_anchor) g_pace_anchor = pt[i].actualPresentTime;
            if (pt[i].desiredPresentTime && pt[i].actualPresentTime > pt[i].desiredPresentTime + g_refresh_ns) g_pace_slip++;   // went out a vsync or more after its own
        }
    g_pace_n++;
    if (g_pace_n % 600 == 0) DM_REPORT_LOG("[vk] [perf] display timing: %llu frames, %llu resyncs, %llu shown a vsync or more after their time (cumulative)%s",
                                   (unsigned long long)g_pace_n, (unsigned long long)g_pace_resync, (unsigned long long)g_pace_slip, g_pace_on ? "" : "; off (DM_VK_PACE=0)");
    if (trace) { trace->refresh_ns = g_refresh_ns; trace->anchor_ns = g_pace_anchor; }
    if (!g_pace_on || !g_refresh_ns || !g_pace_anchor || period <= 0) {
        if (trace) {
            trace->decision_ns = mono_ns();
            trace->reason = !g_pace_on ? "off" : period <= 0 ? "no_period" : "no_anchor";
        }
        g_pace_target = 0;
        return 0;
    }
    // The earliest vsync this frame can make: its GPU work (submitted just before), the blit, then the latch a vsync before it is shown. When the cadence's next vsync is
    // earlier, the cadence restarts half a vsync further out than that, so the next frames have room for the jitter: restarting at the earliest itself made 31 long frames
    // in 4,200 (5 shown late), and going on until the target was under a vsync away made 54 in 3,600 go out late
    double g = vk_pace_gpu_ms(trace ? &trace->gpu_sample : NULL);
    uint64_t gpu = (uint64_t)((g > 4 ? g : 4) * 1e6) + 3000000;
    uint64_t period_ns = (uint64_t)(period * 1e9);
    uint64_t now = mono_ns(), t = g_pace_target ? pace_snap(g_pace_target + period_ns - g_refresh_ns / 2) : 0;
    if (trace) {
        trace->decision_ns = now;
        trace->candidate_ns = t;
        trace->gpu_budget_ns = gpu;
        trace->reason = "cadence";
    }
    // Use the same GPU estimate and restart target when testing a shorter acceptance guard.
    uint64_t latch_guard = g_pace_half_guard ? g_refresh_ns / 2 : g_refresh_ns;
    if (!t || t + g_pace_grace_ns < now + gpu + latch_guard) {
        if (trace) trace->reason = g_pace_target ? "deadline" : refresh_changed ? "refresh" : "startup";
        if (g_pace_target) g_pace_resync++;
        // In a 36 s Fallout 4 tablet trace, the driver reported an available
        // vsync one refresh earlier on all 22 long gaps. Startup still gets
        // the regular guard while the swapchain establishes its timing.
        uint64_t resync_guard = g_pace_short_resync && g_pace_target ? g_refresh_ns / 2 : g_refresh_ns * 3 / 2;
        t = pace_snap(now + gpu + resync_guard);
    }
    // A timestamp span can contain a stall between GPU submissions. A late frame
    // gave the next present a target hundreds of milliseconds in the future
    // in Skywalker Saga, blocking the present queue again after the GPU recovered.
    // Present as soon as ready when the target is beyond the near-term cadence.
    // Keep the usual FIFO queue lead (up to 89 ms at 60 FPS on the tablet),
    // with a six-frame limit and one refresh for vsync rounding.
    if (g_pace_recovery && t > now + 6 * period_ns + g_refresh_ns) {
        static unsigned reports;
        if (reports < 12) {
            reports++;
            VKLOG("presentation recovery: dropped a %.1f ms lead after a %.1f ms GPU span", (t - now) / 1e6, g);
        }
        g_pace_target = 0;
        if (trace) trace->reason = "recovery";
        return 0;
    }
    g_pace_target = t;
    if (trace) trace->target_ns = t;
    return t - g_refresh_ns / 2;
}
static int present_flip(void) {   // DM_VK_PRESENT_FLIP=0/1 forces the blit or the flipped draw; unset: the window origin decides
    const char *e = getenv("DM_VK_PRESENT_FLIP");
    return e ? atoi(e) != 0 : mtl_origin_lower_left();
}
static int present_fsr(void) {   // DM_PRESENT_UPSCALE=fsr (live): a picture smaller than its rectangle on the screen is enlarged with FSR 1.0 instead of the bilinear blit
    const char *e = getenv("DM_PRESENT_UPSCALE"); static _Atomic int said;
    if (!e || !*e || !strcmp(e, "off")) return 0;
    if (!strcmp(e, "fsr")) return 1;
    if (!atomic_exchange(&said, 1)) VKLOG("[RED] DM_PRESENT_UPSCALE=%s: fsr or off here; keeping off", e);
    return 0;
}
static int pic_view(vkimg_t *im) {   // a view of the whole window image for the flipped draw; kept with the image (img_drop frees it)
    if (im->full) return 1;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, im->img, VK_IMAGE_VIEW_TYPE_2D, im->fmt,
                                {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkResult r = vkCreateImageView(V.dev, &vi, NULL, &im->full);
    if (r) { VKRED_ONCE(96, "window view for the present flip failed: %d", r); im->full = VK_NULL_HANDLE; return 0; }
    return 1;
}
#include "gfx_vk_keep.inc"
#include "gfx_vk_lit.inc"
static void present_window(vkimg_t *im, const int crop[4], double period, uint64_t ticket) {   // period: the game's frame period (s); < 0 for a redraw (ticket 0)
    uint32_t k = g_pi++ % 8;
    vkWaitForFences(V.dev, 1, &g_pfence[k], 1, UINT64_MAX);
    present_times_collect(k);
    VkFormat want = im->fmt == VK_FORMAT_R8G8B8A8_SRGB || im->fmt == VK_FORMAT_B8G8R8A8_SRGB || im->fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32 ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (want != g_want) { g_want = want; swap_destroy(); if (!swap_make()) return; }   // once, at the first present of the other kind
    uint32_t idx; VkResult r = vkAcquireNextImageKHR(V.dev, g_swap, UINT64_MAX, g_acq[k], VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { swap_destroy(); if (!swap_make()) return; r = vkAcquireNextImageKHR(V.dev, g_swap, UINT64_MAX, g_acq[k], VK_NULL_HANDLE, &idx); }
    if (r < 0) { VKRED_ONCE(90, "vkAcquireNextImageKHR: %d", r); return; }
    lit_collect();
    vkResetFences(V.dev, 1, &g_pfence[k]);
    VkCommandBuffer cb = g_pcb[k];
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT}; vkBeginCommandBuffer(cb, &bi);
    if (g_present_queries) vkCmdResetQueryPool(cb, g_present_queries, k * 2, 2);
    vk_img_barrier_all(cb);   // after everything submitted before on this queue
    keep_record(cb, k, im, ticket);
    lit_record(cb, k, im);
    barrier(cb, g_simg[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    // Start after producer dependencies and image acquisition (the submit waits
    // at TRANSFER), so earlier guest rendering is outside the measured interval.
    if (g_present_queries) vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, g_present_queries, k * 2);
    VkClearColorValue black = {{0, 0, 0, 1}}; VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, g_simg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &rg);
    int cx = crop ? crop[0] : 0, cy = crop ? crop[1] : 0, cw = crop && crop[2] ? crop[2] : (int)im->w, ch = crop && crop[3] ? crop[3] : (int)im->h;
    vk_scene_frame();
    g_source_size[0] = im->w; g_source_size[1] = im->h; g_source_size[2] = (uint32_t)cw; g_source_size[3] = (uint32_t)ch;
    double s = fmin((double)g_sext.width / cw, (double)g_sext.height / ch); int dw = (int)(cw * s), dh = (int)(ch * s), dx = ((int)g_sext.width - dw) / 2, dy = ((int)g_sext.height - dh) / 2;
    vk_pic_set((float)dx / g_sext.width, (float)dy / g_sext.height, (float)dw / g_sext.width, (float)dh / g_sext.height);
    int ovm = dm_overlay_visible(), menu = dm_menu_state(), fps = dm_overlay_fps(), hint = dm_overlay_hint();
    // A lower-left origin game (NVN's default, kept by any game that never calls nvnDeviceSetWindowOriginMode) renders GL-style into a top-left Vulkan image,
    // so its window texture is stored bottom-up: Metal and GL flip it at present, and here the picture is drawn through the quad pipeline with V flipped instead
    // of blitted. The overlay still draws on top, upright. DM_VK_PRESENT_FLIP=0/1 forces the blit or the flip (P4G keeps the lower-left origin)
    int pic = im->samples == 1 && (im->aspect & VK_IMAGE_ASPECT_COLOR_BIT) && im->img, flip = present_flip() && pic, fsr = pic && dw > cw && dh > ch && present_fsr();
    int ov_ok = (ovm || menu >= 0 || fps || hint || flip || fsr) && overlay_ready(cb, k, menu) && (V.has_dynrender || ov_fb(idx));   // without dynamic rendering, only with the image's framebuffer
    if ((flip || fsr) && (!ov_ok || (!im->full && !pic_view(im)))) flip = fsr = 0;   // no drawing path or no view to sample: keep the blit rather than show nothing
    if (fsr && !g_ov.pipe_fsr) { VKRED_ONCE(98, "no pipeline for DM_PRESENT_UPSCALE=fsr: the picture is stretched"); fsr = 0; }
    static int shown[5]; int now[5] = {fsr, cw, ch, dw, dh};
    if (memcmp(shown, now, sizeof now)) { memcpy(shown, now, sizeof now); VKLOG("present: %dx%d shown at %dx%d, %s", cw, ch, dw, dh, fsr ? "enlarged with FSR" : flip ? "drawn bilinearly" : "blitted bilinearly"); }
    if (!flip && !fsr) { VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{cx, cy, 0}, {cx + cw, cy + ch, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{dx, dy, 0}, {dx + dw, dy + dh, 1}}};
                 vkCmdBlitImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, g_simg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR); }
    VkImageLayout lay = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if (ov_ok) {
        barrier(cb, g_simg[idx], lay, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL); lay = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkRenderingAttachmentInfo ca = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, g_sview[idx], lay, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, {{0, 0}, g_sext}, 1, 0, 1, &ca, NULL, NULL};
        VkFramebuffer ofb = V.has_dynrender ? VK_NULL_HANDLE : ov_fb(idx);
        if (V.has_dynrender) vkCmdBeginRendering(cb, &ri);
        else { VkRenderPassBeginInfo rbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, g_ov.rp, ofb, {{0, 0}, g_sext}, 0, NULL};
               vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE); }
        VkViewport vp = {0, 0, (float)g_sext.width, (float)g_sext.height, 0, 1}; VkRect2D sc = {{0, 0}, g_sext};
        vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
        if (flip || fsr) {   // the picture: the crop, opaque; sampled bottom-up for a lower-left origin (Metal's uv flip)
            VkDescriptorImageInfo ii = {g_ov.samp, im->full, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g_ov.pic_set[k], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii};
            vkUpdateDescriptorSets(V.dev, 1, &wr, 0, NULL);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fsr ? g_ov.pipe_fsr : g_ov.pipe_pic);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_ov.layout, 0, 1, &g_ov.pic_set[k], 0, NULL);
            float W = (float)g_sext.width, H = (float)g_sext.height;
            ov_quad q = {{(float)dx / W * 2 - 1, (float)dy / H * 2 - 1, (float)(dx + dw) / W * 2 - 1, (float)(dy + dh) / H * 2 - 1},
                         {(float)cx / im->w, (float)(flip ? cy + ch : cy) / im->h, (float)(cx + cw) / im->w, (float)(flip ? cy : cy + ch) / im->h},
                         fsr ? g_want == VK_FORMAT_R8G8B8A8_SRGB : 1.0f};   // the last field: present_fsr.frag's srgb, overlay.frag's opacity
            ov_draw(cb, &q);
        }
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_ov.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g_ov.layout, 0, 1, &g_ov.set, 0, NULL);
        ov_render(cb, ovm, menu, fps, hint);
        if (V.has_dynrender) vkCmdEndRendering(cb); else vkCmdEndRenderPass(cb);
    }
    barrier(cb, g_simg[idx], lay, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    if (g_present_queries) vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_present_queries, k * 2 + 1);
    vkEndCommandBuffer(cb);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &g_acq[k], &ws, 1, &cb, 1, &g_done_sem[k]};
    extern pthread_mutex_t g_vk_queue_mu; extern VkQueue g_vk_present_q; int own = g_vk_present_q != V.q;   // own: only this thread uses the present queue (g_present_mu)
    pthread_mutex_lock(&g_vk_queue_mu);
    if (vkQueueSubmit(V.q, 1, &si, g_pfence[k])) { pthread_mutex_unlock(&g_vk_queue_mu); VKRED_ONCE(91, "present submit failed"); return; }
    if (g_present_queries) {
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        g_present_samples[k] = (present_sample){ticket, ts.tv_sec + ts.tv_nsec / 1e9, {im->w, im->h, (uint32_t)cw, (uint32_t)ch, g_sext.width, g_sext.height}, 1};
    }
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &g_done_sem[k], 1, &g_swap, &idx, NULL};
    pace_trace sample, *trace = g_pace_trace ? &sample : NULL;
    if (trace) {
        int dm_focus_now(void);
        *trace = (pace_trace){.focus = dm_focus_now(), .reason = "redraw"};
    }
    VkPresentTimeGOOGLE ptm = {++g_pace_id, period >= 0 ? pace_desired(period, trace) : 0};
    VkPresentTimesInfoGOOGLE pti = {VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, NULL, 1, &ptm};
    if (V.has_dtiming) pi.pNext = &pti;
    if (own) pthread_mutex_unlock(&g_vk_queue_mu);   // the blit is queued after the frame on V.q; the present waits for it by g_done_sem and may sleep in queueBuffer
    r = vkQueuePresentKHR(g_vk_present_q, &pi);
    if (V.has_dtiming && r >= 0) present_time_map(ptm.presentID, ticket);
    if (!own) pthread_mutex_unlock(&g_vk_queue_mu);
    if (r >= 0 && (menu >= 0 || (ticket && lit_ready()))) dm_launch_frame(menu >= 0);
    if (trace) pace_trace_write(trace, ptm, ticket, r);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) swap_destroy();
}
// headless frame shots
static int shot_wanted(uint64_t n) {
    static uint64_t until; const char *k = getenv("DM_VK_SHOTS");   // a DM_CTL "env DM_VK_SHOTS=N" line: each of the next N presents (a transition caught frame by frame)
    if (k && atoi(k) > 0) { until = n + (uint64_t)atoi(k); setenv("DM_VK_SHOTS", "0", 1); VKLOG("frame shots: presents %llu to %llu", (unsigned long long)n, (unsigned long long)until - 1); }
    if (n < until) return 1;
    static const char *e; static int init; if (!init) { init = 1; e = getenv("DM_VK_SHOT"); }
    if (!e) return 0;
    for (const char *p = e; *p;) { char *end; unsigned long long v = strtoull(p, &end, 10); if (end == p) break; if (v == n) return 1; p = *end == ',' ? end + 1 : end; }
    return 0;
}
static void shot(vkimg_t *im, uint64_t n) {
    void mtl_sub_begin(void); uint64_t mtl_sub_commit(void); int mtl_wait(uint64_t, uint64_t);
    uint32_t w = im->w, h = im->h; VkBuffer sb; VkDeviceSize so;
    mtl_sub_begin();
    uint8_t *p = vk_scratch((VkDeviceSize)w * h * 4, 16, &sb, &so);
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, sb, 1, &c);
    mtl_wait(mtl_sub_commit(), ~0ull);
    const char *dir = getenv("DM_VK_SHOT_DIR"); if (!dir) dir = getenv("DM_ROOT"); if (!dir) dir = ".";
    char path[1024]; snprintf(path, sizeof path, "%s/frame_%06llu.ppm", dir, (unsigned long long)n);
    FILE *f = fopen(path, "wb");
    if (!f) { VKLOG("[RED] cannot write %s", path); return; }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    int bgra = im->fmt == VK_FORMAT_B8G8R8A8_UNORM || im->fmt == VK_FORMAT_B8G8R8A8_SRGB;
    uint8_t *row = malloc((size_t)w * 3);
    for (uint32_t y = 0; y < h; y++) { const uint8_t *s = p + (size_t)(present_flip() ? h - 1 - y : y) * w * 4; for (uint32_t x = 0; x < w; x++) { row[3 * x] = s[4 * x + (bgra ? 2 : 0)]; row[3 * x + 1] = s[4 * x + 1]; row[3 * x + 2] = s[4 * x + (bgra ? 0 : 2)]; } fwrite(row, 1, (size_t)w * 3, f); }
    free(row); fclose(f);
    VKLOG("frame %llu written to %s (%ux%u)", (unsigned long long)n, path, w, h);
}
static pthread_mutex_t g_present_mu = PTHREAD_MUTEX_INITIALIZER;   // the swapchain against the window going away (vk_window_lost, on the main thread)
void vk_window_lost(void) { pthread_mutex_lock(&g_present_mu); swap_destroy(); g_win = NULL; pthread_mutex_unlock(&g_present_mu); }
// The present thread: mtl_present only queues the frame and returns (as on Apple), so the game thread never waits in vkAcquireNextImageKHR or on the
// swapchain's fences (a FIFO swapchain blocks there until a vsync); the window texture is not drawn again before its blit, because NVN's acquire waits for
// its ticket (mtl_present_wait), and the blit's submission comes after the frame's own on the one queue. DM_VK_SYNC_PRESENT=1 presents on the game thread.
#define PQ_N 4
static struct { vkimg_t *im; int crop[4], has_crop; uint64_t n; double period; } g_pq[PQ_N];
static uint64_t g_pq_head, g_pq_tail, g_pq_done;   // queued [tail, head), presents up to ticket g_pq_done are blitted
static pthread_mutex_t g_pq_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_pq_cv = PTHREAD_COND_INITIALIZER;
// While the game is held (the pause menu) no frame comes: dm_overlay_redraw presents the last one again with what the overlay now shows.
static _Atomic int g_redraw;
void dm_overlay_redraw(void) {
#ifdef DM_GUEST_VULKAN
    extern void dm_guest_overlay_request(void);
    dm_guest_overlay_request();
#endif
    atomic_store(&g_redraw, 1); pthread_mutex_lock(&g_pq_mu); pthread_cond_broadcast(&g_pq_cv); pthread_mutex_unlock(&g_pq_mu); }
static void *present_thread(void *arg) {
    (void)arg; pthread_setname_np(pthread_self(), "vk present");
    typeof(g_pq[0]) last = {0};
    for (;;) {
        pthread_mutex_lock(&g_pq_mu);
        while (g_pq_tail == g_pq_head && !atomic_load(&g_redraw)) pthread_cond_wait(&g_pq_cv, &g_pq_mu);
        atomic_store(&g_redraw, 0);
        if (g_pq_tail == g_pq_head) {   // a redraw, no new frame
            pthread_mutex_unlock(&g_pq_mu);
            if (last.im) { pthread_mutex_lock(&g_present_mu); if (swap_make()) present_window(last.im, last.has_crop ? last.crop : NULL, -1, 0); pthread_mutex_unlock(&g_present_mu); }
            continue;
        }
        typeof(g_pq[0]) e = g_pq[g_pq_tail % PQ_N];
        pthread_mutex_unlock(&g_pq_mu);
        if (e.im) { last = e; pthread_mutex_lock(&g_present_mu); if (swap_make()) present_window(e.im, e.has_crop ? e.crop : NULL, e.period, e.n); pthread_mutex_unlock(&g_present_mu); }
        pthread_mutex_lock(&g_pq_mu); g_pq_tail++; g_pq_done = e.n; pthread_cond_broadcast(&g_pq_cv); pthread_mutex_unlock(&g_pq_mu);
    }
    return NULL;
}
static void present_thread_start(void) { pthread_t t; pthread_create(&t, NULL, present_thread, NULL); pthread_detach(t); }
#ifdef DM_AARCH32_BOOT
// The pause menu under a 32-bit game (aarch32_boot.c dm_a32_presented): the guest's one thread stays in here until held() says no, and does the redraws, for which
// this runtime has no present thread. A present without a picture shows no menu either, so it does not hold: the game goes on to its next one
static typeof(g_pq[0]) g_held_pic;   // the last present's; im NULL: it had none
void vk_present_hold(int (*held)(void)) {
    void nvn_replay_drain(void); void dm_gfx_enter(void); void dm_gfx_leave(void);
    nvn_replay_drain();
    while (g_held_pic.im && held()) {
        pthread_mutex_lock(&g_pq_mu);
        while (!atomic_load(&g_redraw)) pthread_cond_wait(&g_pq_cv, &g_pq_mu);   // menu_close asks for one too, after held() turned false
        atomic_store(&g_redraw, 0);
        pthread_mutex_unlock(&g_pq_mu);
        if (!held()) break;
        dm_gfx_enter();   // waits while the app is in the background
        pthread_mutex_lock(&g_present_mu);
        if (swap_make()) present_window(g_held_pic.im, g_held_pic.has_crop ? g_held_pic.crop : NULL, -1, 0);
        pthread_mutex_unlock(&g_present_mu);
        dm_gfx_leave();
    }
}
#endif
static uint64_t present_enqueue(vkimg_t *im, const int crop[4], uint64_t n, double period) {   // im NULL: nothing to show, the ticket still completes in order
    extern _Atomic uint64_t dm_present_ns;   // guest present heartbeat for DM_HITCH_DUMP, as on Apple
    atomic_store(&dm_present_ns, now_ns());
    static pthread_once_t once = PTHREAD_ONCE_INIT;
#ifdef DM_AARCH32_BOOT
    // A32 teardown can release the backing immediately after the native queue
    // finishes. The Android present worker keeps an image for overlay redraws.
    const int sync = 1;
    g_held_pic.im = im; g_held_pic.has_crop = crop != NULL; if (crop) memcpy(g_held_pic.crop, crop, sizeof g_held_pic.crop);
#else
    static int sync = -1;
    if (sync < 0) sync = getenv("DM_VK_SYNC_PRESENT") != NULL;
#endif
    if (sync || !dm_front_window()) {   // headless: nothing to show; or presenting on this thread
        if (sync && im) { pthread_mutex_lock(&g_present_mu); if (swap_make()) present_window(im, crop, period, n); pthread_mutex_unlock(&g_present_mu); }
        pthread_mutex_lock(&g_pq_mu); if (g_pq_tail == g_pq_head) g_pq_done = n; pthread_mutex_unlock(&g_pq_mu);   // done at once (after any queued ones)
        return n;
    }
    pthread_once(&once, present_thread_start);
    pthread_mutex_lock(&g_pq_mu);
    while (g_pq_head - g_pq_tail >= PQ_N) pthread_cond_wait(&g_pq_cv, &g_pq_mu);   // never more than PQ_N frames behind
    typeof(g_pq[0]) *e = &g_pq[g_pq_head % PQ_N]; e->im = im; e->n = n; e->period = period; e->has_crop = crop != NULL; if (crop) memcpy(e->crop, crop, sizeof e->crop);
    g_pq_head++; pthread_cond_broadcast(&g_pq_cv);
    pthread_mutex_unlock(&g_pq_mu);
    return n;
}
void dm_perf_frame(double period); void dm_perf_window(ANativeWindow *w, double fps); void dm_perf_frame_cost(int64_t ns);   // perf_android.c
uint64_t mtl_present(const tex_t *t, double period, const int crop[4]) {
    vk_init();
    { void vk_present_serial_mark(void); vk_present_serial_mark(); }   // DM_VK_X_PRESENT_SERIAL (gfx_vk_core.c)
    { uint64_t vk_replay_ns(void); double vk_gpu_ms_recent(void);   // what else the frame costs: its replay and its GPU time
      static uint64_t last_exec; uint64_t ex = vk_replay_ns(), rp = ex - last_exec; last_exec = ex; double g = vk_gpu_ms_recent(); int64_t gn = g > 0 ? (int64_t)(g * 1e6) : 0;
      dm_perf_frame_cost((int64_t)rp > gn ? (int64_t)rp : gn); }
    dm_perf_frame(period);   // paced to the game's frame period, and its work time reported to ADPF
    static ANativeWindow *rate_win; static double rate_period;
    if (g_win && (g_win != rate_win || period != rate_period)) { rate_win = g_win; rate_period = period; dm_perf_window(g_win, period > 0 ? 1.0 / period : 60); }
    uint64_t n = ++g_presents;
    { uint64_t mtl_last_fence(void); keep_presented(n, mtl_last_fence()); }
    // without display times (no VK_GOOGLE_display_timing, no window, or none came back) the hand-over time stands in, as before: the governor's late check needs readings
    { int disp = V.has_dtiming && dm_front_window() && (n <= 240 || g_pres_recorded); struct timespec ts; if (!disp) clock_gettime(CLOCK_MONOTONIC, &ts);
      present_time_begin(n, disp ? 0 : (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec); }
    vkimg_t *im = vk_tex(t);
    static uint64_t no_img, undrawn, shown;
    if (n % 600 == 0) {
        extern struct { uint64_t draws, skip_prog, skip_rt, skip_pipe, passes, folded, dispatches, pipes_built, rt_kept, ns_exec, ns_desc, ns_pipe, max_pass_draws, skip_cs; } g_vkst; extern uint64_t g_ubd_landed, g_ubd_superseded, g_ubd_shadows, g_ubd_bytes, g_ns_submit, g_gpu_ns, g_pkg_n, g_pkg_bytes, g_pkg_ns, g_set_hits, g_set_new, g_ubd_racy, g_ns_set_build, g_ns_set_hash, g_ns_set_new, g_set_memo, g_set_memo_bad, g_set_memo_atlas;
        static uint64_t psb, psh, psn, pe, pd, pp, ps, pb, pdr, pg, pkn, pkb, pkt, psm, psa;
        DM_REPORT_LOG("[vk] replay up to present %llu: draws %llu, skipped (no program %llu, no target %llu, no pipeline %llu), passes %llu, clears folded %llu, dispatches %llu (skipped %llu), pipelines %llu; presents shown %llu, no image %llu, never drawn %llu; uniform updates landed %llu (superseded %llu, shadows %llu, CPU reads racing a GPU write %llu), same targets kept %llu, most draws in one pass %llu",
              (unsigned long long)n, (unsigned long long)g_vkst.draws, (unsigned long long)g_vkst.skip_prog, (unsigned long long)g_vkst.skip_rt, (unsigned long long)g_vkst.skip_pipe,
              (unsigned long long)g_vkst.passes, (unsigned long long)g_vkst.folded, (unsigned long long)g_vkst.dispatches, (unsigned long long)g_vkst.skip_cs, (unsigned long long)g_vkst.pipes_built,
              (unsigned long long)shown, (unsigned long long)no_img, (unsigned long long)undrawn, (unsigned long long)g_ubd_landed, (unsigned long long)g_ubd_superseded, (unsigned long long)g_ubd_shadows, (unsigned long long)g_ubd_racy, (unsigned long long)g_vkst.rt_kept, (unsigned long long)g_vkst.max_pass_draws);
        double nd = g_vkst.draws > pdr ? (double)(g_vkst.draws - pdr) / 600 : 0;
        DM_REPORT_LOG("[vk] replay per frame (last 600): %.0f draws, replay %.2f ms (descriptor sets %.2f, pipeline keys %.2f), queue submit %.2f ms, uniform shadows %.0f KB; GPU timestamp span %.2f ms (includes submission gaps); texture uploads %.1f (%.2f MB, %.2f ms); descriptor sets reused %llu, new %llu (collecting %.2f ms, hashing %.2f, new ones %.2f), kept per stage %.0f a frame (memo differences %llu, atlas-live hits %llu)",
              nd, (g_vkst.ns_exec - pe) / 6e8, (g_vkst.ns_desc - pd) / 6e8, (g_vkst.ns_pipe - pp) / 6e8, (g_ns_submit - ps) / 6e8, (g_ubd_bytes - pb) / 600.0 / 1024, (g_gpu_ns - pg) / 6e8, (g_pkg_n - pkn) / 600.0, (g_pkg_bytes - pkb) / 600.0 / 1048576, (g_pkg_ns - pkt) / 6e8, (unsigned long long)g_set_hits, (unsigned long long)g_set_new, (g_ns_set_build - psb) / 6e8, (g_ns_set_hash - psh) / 6e8, (g_ns_set_new - psn) / 6e8,
              (g_set_memo - psm) / 600.0, (unsigned long long)g_set_memo_bad, (unsigned long long)(g_set_memo_atlas - psa));
        uint64_t memory_live, memory_peak, memory_count; vk_memory_stats(&memory_live, &memory_peak, &memory_count);
        DM_REPORT_LOG("[vk] Vulkan allocations: live %.2f MiB, peak %.2f MiB, live allocation count %llu (overlap process RAM; exclude driver internals)", memory_live / 1048576.0, memory_peak / 1048576.0, (unsigned long long)memory_count);
        uint64_t cache_hits, cache_unconfirmed; vk_pipeline_cache_feedback_stats(&cache_hits, &cache_unconfirmed);
        DM_REPORT_LOG("[vk] pipeline cache creation feedback: confirmed application hits %llu, unconfirmed %llu (cumulative successful creations)",
              (unsigned long long)cache_hits, (unsigned long long)cache_unconfirmed);
        void vk_pass_report(void); vk_pass_report();
        void vk_desc_perf_report(void); vk_desc_perf_report();
        vk_gmem_report(n);
        void vk_sparse_storage_report(void); vk_sparse_storage_report();
        void vk_mesh_indirect_report(void);vk_mesh_indirect_report();
        void vk_index_batch_report(void); vk_index_batch_report();
        void vk_counter_metrics_report(void);vk_counter_metrics_report();
        vk_occ_report();
        void vk_texture_expr_report(void);vk_texture_expr_report();
        pe = g_vkst.ns_exec; pd = g_vkst.ns_desc; pp = g_vkst.ns_pipe; ps = g_ns_submit; pb = g_ubd_bytes; pdr = g_vkst.draws; pg = g_gpu_ns; pkn = g_pkg_n; pkb = g_pkg_bytes; pkt = g_pkg_ns; psb = g_ns_set_build; psh = g_ns_set_hash; psn = g_ns_set_new; psm = g_set_memo; psa = g_set_memo_atlas;
    }
    if (!im) { no_img++; return present_enqueue(NULL, NULL, n, period); }
    if (im->layout != VK_IMAGE_LAYOUT_GENERAL) { undrawn++; return present_enqueue(NULL, NULL, n, period); }   // never drawn into: nothing to show yet
    shown++; atomic_fetch_add(&g_fps_frames, 1);
    const char *report=getenv("DM_VK_PASS_REPORT");int at=report?atoi(report):0;
    if(at>0 && (at==1 || n>=(uint64_t)at)){void vk_pass_report(void);vk_pass_report();vk_gmem_report(n);setenv("DM_VK_PASS_REPORT","0",1);}
    if (shot_wanted(n)) shot(im, n);
    vk_geometry_census_frame();
    { void vk_pass_dump_poll(uint64_t done); uint64_t vk_fence_done(void); vk_pass_dump_poll(vk_fence_done()); void vk_pass_frame(void); vk_pass_frame(); void vk_tex_sweep(void); vk_tex_sweep(); }
    if (n % 1800 == 0) {   // every ~30 s: the pipeline cache to disk on a thread of its own (an Android app can be killed without any exit path)
        vk_pipeline_cache_schedule();
    }
    return present_enqueue(im, crop, n, period);
}
void mtl_present_wait(uint64_t tk) {   // NVN acquire: the window texture's last present has been blitted (the game may draw into it again)
    if (!tk) return;
    pthread_mutex_lock(&g_pq_mu);
    struct timespec dl; clock_gettime(CLOCK_REALTIME, &dl); dl.tv_sec += 1;
    while (g_pq_done < tk && pthread_cond_timedwait(&g_pq_cv, &g_pq_mu, &dl) == 0) {}
    pthread_mutex_unlock(&g_pq_mu);
}
double mtl_presented_time(uint64_t n) { return present_time_get(n); }
double vk_refresh_ms(void) { return V.has_dtiming && g_pres_recorded && g_refresh_ns ? g_refresh_ns / 1e6 : 0; }   // perf_android.c's late check: the display's refresh, when display times are what it gets
uint32_t mtl_present_qos(void) { return 0; }
int mtl_link_active(void) { return 0; }
int mtl_link_wait_tick(int vsyncs, uint64_t timeout_ns) { (void)vsyncs; (void)timeout_ns; return 0; }
int mtl_has_window(void) { return dm_front_window() != NULL; }
int mtl_display_hz(void) { return 60; }
int mtl_fps_target(void) { return DM_GAME_FPS_TARGET > 0 ? DM_GAME_FPS_TARGET : 60; }
void mtl_xv_window_tex(uint64_t serial) { (void)serial; }
// The window textures get their images when the window is made, in their own format. An image takes the format of the texture that touches its memory first, and Kingdoms of Amalur
// draws into its RGBA8_SRGB window through UNORM textures over the same memory: two of its three images came out SRGB and one UNORM, so two presents in three built a new swapchain
void vk_window_tex(const tex_t *t) { vk_init(); vk_tex(t); }
void mtl_prog_release(prog_t *p) { (void)p; }
