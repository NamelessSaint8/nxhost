// Android port: the host front end (engine/host/front.h), in two forms.
//   dmhost executable (adb shell): headless, the guest runs on the calling thread as on the Mac without DM_WINDOW; no window, no input, no text entry.
//   libdmhost.so in the app (a NativeActivity, no Java): ANativeActivity_onCreate lays out the game's files in the app's external files folder
//   (/sdcard/Android/data/<package>/files: mods/ = the rewritten modules, RomFS/, shaders.dmsv; env.txt = KEY=VALUE switches; log.txt = the log), keeps saves in
//   internal storage, and starts the host on a thread of its own. The window goes to the Vulkan backend's swapchain (dm_front_window); game controllers
//   (KEYCODE_BUTTON_*, sticks, triggers, hat) feed player 1's pad; touches go to the game's touch screen; leaving and coming back pauses as on iOS.
#include "dm.h"
#include "front.h"
#include "dm_input.h"
#include "overlay_layout.h"
#include "pad_menu.h"
#include <math.h>
#include <time.h>
#include <android/configuration.h>
#include <android/input.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/window.h>
#include <android/native_window.h>
#include <android/trace.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <sys/mman.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

// Keep the portable log's writes and FILE lock off threads that produce periodic reports.
// The socket bounds memory use and the writer lives until the game process exits.
enum { REPORT_LOG_LINE = 4096, REPORT_LOG_QUEUE = 64 * 1024 };
static _Atomic int g_report_send = -1;
static _Atomic unsigned g_report_dropped;
static int g_report_recv, g_report_file;

static int report_log_write(const char *line, size_t len) {
    int trace = ATrace_isEnabled();
    if (trace) ATrace_beginSection("Android report log write");
    ssize_t n;
    do n = write(g_report_file, line, len); while (n < 0 && errno == EINTR);
    if (trace) ATrace_endSection();
    return n == (ssize_t)len;
}

static void *report_log_writer(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "dm report log");
    char line[REPORT_LOG_LINE];
    for (;;) {
        ssize_t n = recv(g_report_recv, line, sizeof line, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (!report_log_write(line, (size_t)n)) {
            atomic_fetch_add_explicit(&g_report_dropped, 1, memory_order_relaxed);
            continue;
        }
        unsigned dropped = atomic_exchange_explicit(&g_report_dropped, 0, memory_order_relaxed);
        if (dropped) {
            int len = snprintf(line, sizeof line, "[dm] [android] deferred report log dropped %u messages\n", dropped);
            if (!report_log_write(line, (size_t)len))
                atomic_fetch_add_explicit(&g_report_dropped, dropped, memory_order_relaxed);
        }
    }
    close(g_report_recv);
    close(g_report_file);
    return NULL;
}

static int report_log_start(void) {
    int pair[2], queue_size = REPORT_LOG_QUEUE;
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, pair)) return 0;
    // The duplicate shares stderr's kernel file offset without taking its stdio lock.
    int file = fcntl(fileno(stderr), F_DUPFD_CLOEXEC, 0);
    if (file >= 0 && !setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &queue_size, sizeof queue_size)) {
        g_report_recv = pair[1];
        g_report_file = file;
        pthread_t writer;
        if (!pthread_create(&writer, NULL, report_log_writer, NULL)) {
            pthread_detach(writer);
            atomic_store_explicit(&g_report_send, pair[0], memory_order_release);
            return 1;
        }
    }
    if (file >= 0) close(file);
    close(pair[0]);
    close(pair[1]);
    return 0;
}

void dm_android_report_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int fd = atomic_load_explicit(&g_report_send, memory_order_acquire);
    if (fd < 0) {
        flockfile(stderr);
        fputs("[dm] ", stderr);
        vfprintf(stderr, fmt, args);
        fputc('\n', stderr);
        funlockfile(stderr);
        va_end(args);
        return;
    }
    char line[REPORT_LOG_LINE];
    const size_t prefix = sizeof "[dm] " - 1;
    memcpy(line, "[dm] ", prefix);
    int len = vsnprintf(line + prefix, sizeof line - prefix, fmt, args);
    va_end(args);
    if (len >= 0 && (size_t)len < sizeof line - prefix) {
        size_t n = prefix + (size_t)len;
        line[n++] = '\n';
        if (send(fd, line, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n) return;
    }
    atomic_fetch_add_explicit(&g_report_dropped, 1, memory_order_relaxed);
}

void front_run(void (*guest)(void)) {
    const char *defer = getenv("DM_ANDROID_DEFER_REPORTS");
    if (defer && !strcmp(defer, "1")) {
        if (report_log_start()) LOG("[android] deferred periodic logging enabled");
        else LOG("[RED] [android] cannot start deferred periodic logging");
    }
    guest();
}
void *front_metal_layer(void) { return NULL; }
int front_screen_max_fps(void) { return 0; }
void front_screen_match(int fps) { (void)fps; }
// front_text_input (the game's software keyboard, hle_swkbd.c) is further down, with the text entry

// ---------------- the app ----------------
static ANativeActivity *g_act;
static pthread_mutex_t g_win_mu = PTHREAD_MUTEX_INITIALIZER;
static ANativeWindow *g_win;
static pthread_cond_t g_win_ready = PTHREAD_COND_INITIALIZER;
ANativeWindow *dm_front_window(void) { pthread_mutex_lock(&g_win_mu); ANativeWindow *w = g_win; pthread_mutex_unlock(&g_win_mu); return w; }
#ifdef DM_GUEST_VULKAN
// Surface creation can precede onNativeWindowCreated. The callback owns g_win;
// retain it under the same lock until the Vulkan surface takes its reference.
ANativeWindow *dm_front_acquire_window(void) {
    pthread_mutex_lock(&g_win_mu);
    while (g_act && !g_win) pthread_cond_wait(&g_win_ready, &g_win_mu);
    ANativeWindow *w = g_win;
    if (w) ANativeWindow_acquire(w);
    pthread_mutex_unlock(&g_win_mu);
    return w;
}
#endif
#ifdef DM_GUEST_VULKAN
__attribute__((weak)) void dm_guest_overlay_window(ANativeWindow *window);
__attribute__((weak)) void dm_guest_overlay_request(void);
__attribute__((weak)) void dm_guest_vk_window_changed(ANativeWindow *window);
static void guest_overlay_update(void) { if (dm_guest_overlay_request) dm_guest_overlay_request(); }
static void guest_overlay_window(ANativeWindow *w) { if (dm_guest_overlay_window) dm_guest_overlay_window(w); }
static void guest_vk_window(ANativeWindow *w) { if (dm_guest_vk_window_changed) dm_guest_vk_window_changed(w); }
#else
static inline void guest_overlay_update(void) {}
static inline void guest_overlay_window(ANativeWindow *w) { (void)w; }
static inline void guest_vk_window(ANativeWindow *w) { (void)w; }
#endif
__attribute__((weak)) void vk_window_lost(void) {}   // the backend lets go of the window's swapchain before the window goes
static void redraw_held_window(void);
void dm_launch_window(ANativeWindow *w, AAssetManager *assets); int dm_launch_shown(void);   // launch_screen.cpp: the picture shown until the game's first frames
static void on_window_created(ANativeActivity *a, ANativeWindow *w) {
    guest_vk_window(w);
    pthread_mutex_lock(&g_win_mu);
    g_win = w;
    pthread_cond_broadcast(&g_win_ready);
    pthread_mutex_unlock(&g_win_mu);
    guest_overlay_window(w);
    dm_launch_window(w, a->assetManager);
    redraw_held_window();
}
static void on_window_resized(ANativeActivity *a, ANativeWindow *w) { guest_vk_window(w); guest_overlay_update(); dm_launch_window(w, a->assetManager); }
static void on_window_destroyed(ANativeActivity *a, ANativeWindow *w) {
    (void)a; (void)w;
    pthread_mutex_lock(&g_win_mu);
    g_win = NULL;
    pthread_mutex_unlock(&g_win_mu);
    guest_vk_window(NULL);
    guest_overlay_window(NULL);
    dm_launch_window(NULL, NULL);
    vk_window_lost();
}

void dm_focus_set(int st); void dm_audio_suspend(int on); void guest_clock_freeze_for(int reason, int on); void dm_gfx_suspend(int on);
// ---- settings (the pause menu's), kept in the files folder as KEY=VALUE lines ----
static char g_root[512];
static _Atomic int g_set_overlay = 1, g_set_rumble = 1, g_set_fps;   // the gamepad shown; rumble and tap vibration; the frame rate counter (top left)
static _Atomic int g_set_hint = 1;   // name the controller's menu keys on the screen; 0 once a controller has opened the menu
static _Atomic int g_set_rate60 = -1;   // the pause menu's frame rate: 1 = 60 fps (one frame per display tick), 0 = 30 (the game's own present interval 2). -1 until the profile or settings.txt decides
static int g_game_rate;              // set at startup for builds whose guest controls timing
static _Atomic int g_set_size = 1, g_set_alpha = 2;   // the gamepad's size and opacity: an index into OV_SIZES and OV_ALPHAS (overlay_layout.h)
static _Atomic int g_mpos[2] = {-1, -1};   // where the player dragged the menu button: its centre in 1/10000 of the window's width and height, -1 the table's
int dm_opmode(void); void dm_set_opmode(int m);   // hle_oe.c: 0 handheld, 1 docked; a change reaches the game as the Switch's operation mode notification
static void apply_frame_rate_choice(int rate60) {
    void nvn_present_set_display(int display);
    void dm_fps_lock_set_imported_target(int target);
    void dm_fps_state_choose(int target);   // loader.c: a game with frame step stubs steps by the host's vsyncs, capped at this
    nvn_present_set_display(rate60);
    dm_fps_lock_set_imported_target(rate60 ? 60 : 30);
    dm_fps_state_choose(rate60 ? 60 : 30);
}
static void settings_load(void) {
    char p[600]; snprintf(p, sizeof p, "%s/settings.txt", g_root); FILE *f = fopen(p, "r"); char line[128];
    if (!f) return;
    while (fgets(line, sizeof line, f)) { int v; if (sscanf(line, "overlay=%d", &v) == 1) atomic_store(&g_set_overlay, v != 0); else if (sscanf(line, "rumble=%d", &v) == 1) atomic_store(&g_set_rumble, v != 0);
        else if (sscanf(line, "fps=%d", &v) == 1) atomic_store(&g_set_fps, v != 0);
        else if (sscanf(line, "hint=%d", &v) == 1) atomic_store(&g_set_hint, v != 0);
        else if (sscanf(line, "pad_size=%d", &v) == 1 && v >= 0 && v < 3) atomic_store(&g_set_size, v); else if (sscanf(line, "pad_alpha=%d", &v) == 1 && v >= 0 && v < 3) atomic_store(&g_set_alpha, v);
        else if (sscanf(line, "rate60=%d", &v) == 1) atomic_store(&g_set_rate60, v != 0);
        else if (sscanf(line, "docked=%d", &v) == 1) setenv("DM_OPMODE", v ? "1" : "0", 1);   // over env.txt's: the host reads it once, at its first query
        else if (sscanf(line, "menu_x=%d", &v) == 1 && v >= 0 && v <= 10000) atomic_store(&g_mpos[0], v); else if (sscanf(line, "menu_y=%d", &v) == 1 && v >= 0 && v <= 10000) atomic_store(&g_mpos[1], v); }
    fclose(f);
}
static void settings_save(void) {
    char p[600], tmp[610]; snprintf(p, sizeof p, "%s/settings.txt", g_root); snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *f = fopen(tmp, "w"); if (!f) { LOG("[RED] cannot write %s", tmp); return; }
    fprintf(f, "overlay=%d\nrumble=%d\ndocked=%d\nfps=%d\nhint=%d\npad_size=%d\npad_alpha=%d\n", atomic_load(&g_set_overlay), atomic_load(&g_set_rumble), dm_opmode() != 0, atomic_load(&g_set_fps), atomic_load(&g_set_hint),
        atomic_load(&g_set_size), atomic_load(&g_set_alpha));
    { int r = atomic_load(&g_set_rate60); if (r >= 0) fprintf(f, "rate60=%d\n", r); }   // only once the player (or the profile) has chosen
    if (atomic_load(&g_mpos[0]) >= 0 && atomic_load(&g_mpos[1]) >= 0) fprintf(f, "menu_x=%d\nmenu_y=%d\n", atomic_load(&g_mpos[0]), atomic_load(&g_mpos[1]));
    fclose(f); rename(tmp, p);
}
void dm_haptics_android_start(ANativeActivity *act, int on); void dm_haptics_android_tap(void); void dm_haptics_android_device(int id); void dm_haptics_android_set(int on);
void dm_haptics_suspend(unsigned reason, int suspended);
__attribute__((weak)) void dm_overlay_redraw(void) {}   // the backend presents the last frame again (the pause menu changed while the game is held)

// ---- holding the game: in the background and while the pause menu is open. Its clock reads wait (reason 1) and its audio goes to the silent sink ----
static _Atomic int g_running, g_bg, g_menu;
static pthread_mutex_t g_hold_mu = PTHREAD_MUTEX_INITIALIZER; static int g_held;
static _Atomic int g_tx_on;   // text entry open (front_text_input): the game is held as by the menu
static void pad_reset(void);
int dm_game_held(void) { return atomic_load(&g_menu) || atomic_load(&g_tx_on); }   // by the menu or the text entry (aarch32_boot.c too)
static void redraw_held_window(void) {
    // A paused guest will not submit the first frame to a recreated window.
    if (!atomic_load(&g_bg) && dm_game_held() && dm_front_window()) dm_overlay_redraw();
}
static void hold_sync(void) {
    pthread_mutex_lock(&g_hold_mu);
    int want = atomic_load(&g_bg) || atomic_load(&g_menu) || atomic_load(&g_tx_on);
    if (want != g_held) { g_held = want; if (want) { dm_movie_hold(1); dm_audio_suspend(1); guest_clock_freeze_for(1, 1); } else { guest_clock_freeze_for(1, 0); dm_audio_suspend(0); dm_movie_hold(0); } }
    pthread_mutex_unlock(&g_hold_mu);
}
static void go_background(void) { if (!atomic_load(&g_running) || atomic_exchange(&g_bg, 1)) return; pad_reset(); dm_focus_set(3); hold_sync(); dm_gfx_suspend(1); }
static void go_foreground(void) {
    if (!atomic_load(&g_running) || !atomic_exchange(&g_bg, 0)) return;
    dm_gfx_suspend(0);
    hold_sync();
    dm_focus_set(1);   // The game waits for InFocus before drawing again.
    redraw_held_window();
}
static void on_pause(ANativeActivity *a) { (void)a; go_background(); }
static void on_resume(ANativeActivity *a) { (void)a; go_foreground(); }
static void on_destroy(ANativeActivity *a) { (void)a; dm_cheats_exit(); _exit(0); }   // one game per process

// A microSD card dozes: on the Legion Y700 a 4 KB read after 3 s or more of idle took 0.66-0.82 s (19-60 ms after 2 s or less), and the
// data pack, the mapped shader bundle and an adopted app's private files all live on it. Ocarina of Time stalled 0.8-1 s once or more a
// session on such reads. While the game is in front, read 4 KB of the data pack every 0.5 s with O_DIRECT, which always reaches the card.
// It was a normal read every 1.5 s, and Big Buck Hunter still stopped for 0.4-0.75 s up to three times in a hunt when its main thread read
// 60 KB of an asset bundle: 3 of 8 reads after 1.5 s of idle took 0.67-0.70 s (none of 24 after 1 s or less), and a block trace showed only
// 953 of 1,500 normal reads at the card (1,500 of 1,500 direct ones): the card is mounted over FUSE, and dropping a page there leaves it in
// the cache below. DM_STORAGE_KEEPAWAKE=0 turns it off (read each time, so a ctl.txt env line works live).
static void *storage_keepawake(void *a) {
    int fd = (int)(intptr_t)a; off_t pages = lseek(fd, 0, SEEK_END) / 4096; static char buf[4096] __attribute__((aligned(4096))); uint64_t x = 0x9e3779b97f4a7c15ull;
    for (;;) {
        usleep(500000);
        const char *e = getenv("DM_STORAGE_KEEPAWAKE");
        if (atomic_load(&g_bg) || (e && !atoi(e))) continue;
        x ^= x << 13; x ^= x >> 7; x ^= x << 17; off_t at = (off_t)(x % (uint64_t)pages) * 4096;
        posix_fadvise(fd, at, 4096, POSIX_FADV_DONTNEED);   // for a card that refuses O_DIRECT
        if (pread(fd, buf, sizeof buf, at) < 0) { LOG("[RED] storage keep-awake: read failed (%s), stopped", strerror(errno)); close(fd); return NULL; }
    }
}
static void storage_keepawake_start(void) {
    if (!strncmp(g_root, "/storage/emulated/", 18) || !strncmp(g_root, "/data/", 6)) return;   // internal flash does not doze
    const char *names[] = {"RomFS.img", "shaders.dmsv"}; char p[600]; int fd = -1;
    for (int i = 0; i < 4 && fd < 0; i++) { snprintf(p, sizeof p, "%s/%s", g_root, names[i / 2]); fd = open(p, O_RDONLY | O_CLOEXEC | (i & 1 ? 0 : O_DIRECT)); }
    if (fd < 0 || lseek(fd, 0, SEEK_END) < 4096) { if (fd >= 0) close(fd); LOG("storage keep-awake: no data file to read in %s", g_root); return; }
    pthread_t t; if (pthread_create(&t, NULL, storage_keepawake, (void *)(intptr_t)fd)) { close(fd); return; }
    pthread_detach(t); LOG("storage keep-awake: 4 KB of %s every 0.5 s while in front", p);
}

// ---- input ----
static pthread_mutex_t g_queue_mu = PTHREAD_MUTEX_INITIALIZER;
static AInputQueue *g_queue;
static _Atomic(ALooper *) g_ilooper;
enum { NO_PAD = INT32_MIN };
typedef struct { int32_t id; int native, right_rxry; } android_pad;
static pthread_mutex_t g_pad_mu = PTHREAD_MUTEX_INITIALIZER;
static android_pad g_attached[16];
static int g_attached_count;
static int32_t g_own[DM_PLAYERS] = {[0 ... DM_PLAYERS - 1] = NO_PAD};   // each player's input device (pad_player), NO_PAD while the place is free
static uint32_t g_own_pads;              // bit p: player p + 1's is a controller (not a keyboard or adb's input command)
static uint64_t g_btn[DM_PLAYERS];
static float g_ax[DM_PLAYERS][8];        // lx ly rx ry lt rt hatx haty
static int g_menu_dir[2];    // the direction held in the pause menu (pad_menu_step)
// Android reports the face buttons by the letter printed on them, so the same key code sits at a different place from one pad to another: an
// Xbox-style pad (GameSir, 8BitDo in X-input) prints A at the bottom, a Switch Pro Controller prints A on the right. The Switch UI wants the
// Nintendo positions, so the default swaps (the bottom button becomes B), and a pad whose own layout is already Nintendo must not be swapped:
// Nintendo's vendor id (0x057E: Pro Controller, Joy-Con, the NSO pads) says so per device. DM_PAD_LAYOUT=native|swap forces either way, for a
// pad that reports Nintendo hardware without Nintendo positions (an 8BitDo in Switch mode).
static int pad_layout_env(void) { static _Atomic int v = -1; int x = atomic_load(&v); if (x < 0) { const char *e = getenv("DM_PAD_LAYOUT"); x = e && !strcmp(e, "native") ? 1 : e && !strcmp(e, "swap") ? 0 : -1; atomic_store(&v, x = (x < 0 ? -2 : x)); } return x == -2 ? -1 : x; }
static int pad_native_for_device(int32_t id);
static uint64_t key_bit(int32_t k, int32_t device) {   // Nintendo layout by position: bottom is B, right is A
    switch (k) {
    case AKEYCODE_BUTTON_A: return pad_native_for_device(device) ? DM_BTN_A : DM_BTN_B;
    case AKEYCODE_BUTTON_B: return pad_native_for_device(device) ? DM_BTN_B : DM_BTN_A;
    case AKEYCODE_BUTTON_X: return pad_native_for_device(device) ? DM_BTN_X : DM_BTN_Y;
    case AKEYCODE_BUTTON_Y: return pad_native_for_device(device) ? DM_BTN_Y : DM_BTN_X;
    case AKEYCODE_BUTTON_L1: return DM_BTN_L; case AKEYCODE_BUTTON_R1: return DM_BTN_R; case AKEYCODE_BUTTON_L2: return DM_BTN_ZL; case AKEYCODE_BUTTON_R2: return DM_BTN_ZR;
    case AKEYCODE_BUTTON_THUMBL: return DM_BTN_LS; case AKEYCODE_BUTTON_THUMBR: return DM_BTN_RS; case AKEYCODE_BUTTON_START: return DM_BTN_PLUS; case AKEYCODE_BUTTON_SELECT: return DM_BTN_MINUS;
    case AKEYCODE_DPAD_UP: return DM_BTN_UP; case AKEYCODE_DPAD_DOWN: return DM_BTN_DOWN; case AKEYCODE_DPAD_LEFT: return DM_BTN_LEFT; case AKEYCODE_DPAD_RIGHT: return DM_BTN_RIGHT;
    default: return 0;
    }
}
static int32_t axis(float v) { if (v > -0.12f && v < 0.12f) return 0; return (int32_t)(v * DM_STICK_MAX); }
static void pad_publish(int p) {
    uint64_t b = g_btn[p]; const float *ax = g_ax[p];
    if (ax[4] > 0.5f) b |= DM_BTN_ZL; if (ax[5] > 0.5f) b |= DM_BTN_ZR;
    if (ax[6] < -0.5f) b |= DM_BTN_LEFT; if (ax[6] > 0.5f) b |= DM_BTN_RIGHT; if (ax[7] < -0.5f) b |= DM_BTN_UP; if (ax[7] > 0.5f) b |= DM_BTN_DOWN;
    dm_pad_set_player(p, b, axis(ax[0]), -axis(ax[1]), axis(ax[2]), -axis(ax[3]));   // Android's y grows downward, the Switch's upward
}
static void pad_release_locked(int p) {   // nothing of player p + 1's stays held; the place stays theirs
    g_btn[p] = 0;
    memset(g_ax[p], 0, sizeof g_ax[p]);
    if (p) dm_pad_set_player(p, 0, 0, 0, 0, 0); else dm_pad_clear();
}
static void pad_reset(void) {
    pthread_mutex_lock(&g_pad_mu);
    for (int p = 0; p < DM_PLAYERS; p++) pad_release_locked(p);
    memset(g_menu_dir, 0, sizeof g_menu_dir);
    pthread_mutex_unlock(&g_pad_mu);
}
// Player p + 1 plays with this device from now on (NO_PAD: with none). A game without that player's npad gets the controller as player 1 (hle_hid.c merged_players)
static void pad_own_locked(int p, int32_t device, int is_pad) {
    if (device == g_own[p]) return;
    pad_release_locked(p);
    g_own[p] = device;
    g_own_pads = (g_own_pads & ~(1u << p)) | (uint32_t)(is_pad && device != NO_PAD) << p;
    dm_pad_players(g_own_pads);
    if (!p) dm_haptics_android_device(device == NO_PAD ? -1 : device);
    if (is_pad && device != NO_PAD) LOG("[input] device %d is player %d's controller", device, p + 1);
}
// ---- the on-screen gamepad (overlay_layout.h): a pointer that goes down on a control keeps it until it lifts; every other pointer is the game's touch screen ----
static _Atomic int g_overlay = 1;   // shown until a physical controller is used, again at the next touch (when the player has it on)
static _Atomic int64_t g_hint_t;    // when the hint was first drawn for the controller now attached, 0 = not yet
static _Atomic int g_pads;          // controllers attached (pad_watch): while there is one, nothing of the gamepad is shown, the menu button neither
static _Atomic int g_knob[2][2];    // the sticks' knob offsets, in 1/10000 of the stick radius
static _Atomic int64_t g_press_t[16], g_menu_t;   // when each overlay button (by DM_BTN_* bit) and the menu button went down, 0 = not held
static uint64_t g_touch_btn;        // the overlay buttons held, as of the last touch event
static int64_t mono_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec; }
int dm_overlay_visible(void) { return atomic_load(&g_pads) ? 0 : atomic_load(&g_set_overlay) && atomic_load(&g_overlay) ? 1 : 2; }
void dm_overlay_menu_xy(float *x, float *y) {
    int mx = atomic_load(&g_mpos[0]), my = atomic_load(&g_mpos[1]);
    if (mx >= 0 && my >= 0) { *x = mx / 10000.0f; *y = my / 10000.0f; return; }
    *x = *y = 0; for (int i = 0; i < OV_N; i++) if (OV_CTLS[i].kind == OV_MENU) { *x = OV_CTLS[i].x; *y = OV_CTLS[i].y; }
}
int64_t dm_overlay_pressed(int ctl, uint64_t bit) {
    if (ctl < 0 || ctl >= OV_N) return 0;
    if (OV_CTLS[ctl].kind == OV_MENU) return atomic_load(&g_menu_t);
    if (OV_CTLS[ctl].kind == OV_BUTTON) bit = OV_CTLS[ctl].btn;
    return bit && bit < 1u << 16 ? atomic_load(&g_press_t[__builtin_ctzll(bit)]) : 0;
}
float dm_overlay_size(void) { return OV_SIZES[atomic_load(&g_set_size)]; }
float dm_overlay_alpha(void) { return OV_ALPHAS[atomic_load(&g_set_alpha)]; }
static int g_dpi;   // the display's density (AConfiguration), 0 = unknown
float dm_overlay_scale(void) {
    // The input and overlay threads both query this during rotation.
    pthread_mutex_lock(&g_win_mu);
    int h = g_win ? ANativeWindow_getHeight(g_win) : 0;
    pthread_mutex_unlock(&g_win_mu);
    if (h <= 0 || g_dpi <= 0 || g_dpi >= 0xfffe) return 1;
    float mm = 0.1f * (float)h / (float)g_dpi * 25.4f;
    return fminf(1.45f, fmaxf(1.0f, OV_MIN_MM / mm));
}
void dm_overlay_knob(int stick, float *dx, float *dy) { *dx = atomic_load(&g_knob[stick][0]) / 10000.0f; *dy = atomic_load(&g_knob[stick][1]) / 10000.0f; }
static int g_ptr_ctl[32];   // pointer id → control index + 1 (0 = the touch screen)
static int ctl_at(float x, float y, float W, float H) {   // the control under (x, y) in pixels, -1 if none
    int best = -1, vis = dm_overlay_visible(), shown = vis == 1; float bd = 1e9f;
    if (!vis) return -1;   // a controller is attached: every touch is the game's
    for (int i = 0; i < OV_N; i++) {
        const ov_ctl *c = &OV_CTLS[i]; if (!shown && c->kind != OV_MENU) continue;   // hidden: only the menu button answers
        float cx, cy; ov_xy(c, &cx, &cy);
        float r = ov_r(c), dx = (x - cx * W) / H, dy = (y - cy * H) / H, d = r * (1 + ov_sdf(c, dx / r, dy / r));   // a disc's: the distance from its centre
        float reach = c->kind == OV_BUTTON || c->kind == OV_MENU ? fmaxf(r * 1.25f, OV_REACH_MIN * dm_overlay_scale()) : r * 1.5f;
        if (d < reach && d / reach < bd) { bd = d / reach; best = i; }
    }
    return best;
}
// dragging the menu button: the pointer holding it, whether it has moved past OV_DRAG_SLOP, where it went down and the finger's offset from the button's centre
static struct { int id, moved; float x0, y0, gx, gy; } g_drag = {-1};
static void menu_grab(int id, float x, float y, float W, float H) {
    float mx, my; dm_overlay_menu_xy(&mx, &my);
    g_drag.id = id; g_drag.moved = 0; g_drag.x0 = x; g_drag.y0 = y; g_drag.gx = mx * W - x; g_drag.gy = my * H - y;
}
static void menu_drag(const ov_ctl *m, float x, float y, float W, float H) {   // the button follows the finger once it has moved, kept whole on the screen
    if (!g_drag.moved && hypotf(x - g_drag.x0, y - g_drag.y0) < OV_DRAG_SLOP * H) return;
    g_drag.moved = 1;
    float r = ov_r(m) * H, px = fminf(fmaxf(x + g_drag.gx, r), W - r), py = fminf(fmaxf(y + g_drag.gy, r), H - r);
    atomic_store(&g_mpos[0], (int)(px / W * 10000)); atomic_store(&g_mpos[1], (int)(py / H * 10000));
}

// ---- controllers attached: InputDevice's list, read once a second through JNI (a code-less NativeActivity has no InputManager listener). A device counts
// when it is a gamepad or a joystick and not virtual (the tablet's own keys, touch screen and pen are neither). While one is attached nothing of the gamepad
// is shown and every touch is the game's; its keys open the menu (− and + together, Mode, Menu, Back: handle_event). When the last one goes, the gamepad comes back ----
static int jx(JNIEnv *E) { if (!(*E)->ExceptionCheck(E)) return 0; (*E)->ExceptionClear(E); return 1; }
static int pad_slot(const android_pad *pads, int count, int32_t id) {
    for (int i = 0; i < count; i++) if (pads[i].id == id) return i;
    return -1;
}
static int pad_has_axis(JNIEnv *e, jobject device, jmethodID range, int32_t axis_id) {
    jobject axis_range = (*e)->CallObjectMethod(e, device, range, axis_id);
    int present = !jx(e) && axis_range;
    if (axis_range) (*e)->DeleteLocalRef(e, axis_range);
    return present;
}
static android_pad pad_details(JNIEnv *e, jclass input, jobject device, int32_t id) {
    jmethodID vendor_id = (*e)->GetMethodID(e, input, "getVendorId", "()I");
    int vendor = !jx(e) && vendor_id ? (*e)->CallIntMethod(e, device, vendor_id) : 0;
    if (jx(e)) vendor = 0;
    jmethodID range = (*e)->GetMethodID(e, input, "getMotionRange", "(I)Landroid/view/InputDevice$MotionRange;");
    int right_rxry = !jx(e) && range &&
        !(pad_has_axis(e, device, range, AMOTION_EVENT_AXIS_Z) && pad_has_axis(e, device, range, AMOTION_EVENT_AXIS_RZ)) &&
        pad_has_axis(e, device, range, AMOTION_EVENT_AXIS_RX) && pad_has_axis(e, device, range, AMOTION_EVENT_AXIS_RY);
    return (android_pad){id, vendor == 0x057E, right_rxry};
}
static android_pad pad_info(int32_t id) {
    android_pad info = {.id = id};
    if (id < 0) return info;
    pthread_mutex_lock(&g_pad_mu);
    int slot = pad_slot(g_attached, g_attached_count, id);
    if (slot >= 0) info = g_attached[slot];
    pthread_mutex_unlock(&g_pad_mu);
    if (slot >= 0 || !g_act) return info;

    // Input can arrive before the DeviceIds poll sees a new controller.
    JavaVM *vm = g_act->vm;
    JNIEnv *e;
    jint status = (*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6);
    if (status != JNI_OK && (status != JNI_EDETACHED || (*vm)->AttachCurrentThread(vm, &e, NULL) != JNI_OK)) return info;
    jclass input = (*e)->FindClass(e, "android/view/InputDevice");
    if (!jx(e) && input) {
        jmethodID get = (*e)->GetStaticMethodID(e, input, "getDevice", "(I)Landroid/view/InputDevice;");
        jobject device = !jx(e) && get ? (*e)->CallStaticObjectMethod(e, input, get, id) : NULL;
        if (!jx(e) && device) info = pad_details(e, input, device, id);
        if (device) (*e)->DeleteLocalRef(e, device);
        (*e)->DeleteLocalRef(e, input);
    }
    if (status == JNI_EDETACHED) (*vm)->DetachCurrentThread(vm);
    return info;
}
static int pad_native_for_device(int32_t id) {
    int forced = pad_layout_env();
    return forced >= 0 ? forced : pad_info(id).native;
}
static void *pad_watch(void *a) {
    JavaVM *vm = a; JNIEnv *E; pthread_setname_np(pthread_self(), "padwatch");
    if ((*vm)->AttachCurrentThread(vm, &E, NULL) != JNI_OK) { LOG("[RED] [input] cannot attach to the Java VM: attached controllers are not watched"); return NULL; }
    jclass cID = (*E)->FindClass(E, "android/view/InputDevice");
    jmethodID mIds = cID ? (*E)->GetStaticMethodID(E, cID, "getDeviceIds", "()[I") : NULL, mGet = cID ? (*E)->GetStaticMethodID(E, cID, "getDevice", "(I)Landroid/view/InputDevice;") : NULL;
    jmethodID mSrc = cID ? (*E)->GetMethodID(E, cID, "getSources", "()I") : NULL, mVirt = cID ? (*E)->GetMethodID(E, cID, "isVirtual", "()Z") : NULL;
    jmethodID mName = cID ? (*E)->GetMethodID(E, cID, "getName", "()Ljava/lang/String;") : NULL;
    if (jx(E) || !mIds || !mGet || !mSrc || !mVirt || !mName) { LOG("[RED] [input] InputDevice methods missing: attached controllers are not watched"); return NULL; }
    android_pad prev[16]; int np = 0;
    for (;;) {
        android_pad pads[16]; int n = 0;
        jintArray arr = (*E)->CallStaticObjectMethod(E, cID, mIds);
        int snapshot_ok = !jx(E) && arr;
        if (snapshot_ok) {
            jsize len = (*E)->GetArrayLength(E, arr); jint *v = (*E)->GetIntArrayElements(E, arr, NULL);
            snapshot_ok = !jx(E) && (v || !len);
            for (jsize i = 0; v && i < len && n < 16; i++) {
                jobject d = (*E)->CallStaticObjectMethod(E, cID, mGet, v[i]); if (jx(E) || !d) continue;
                jint src = (*E)->CallIntMethod(E, d, mSrc); jboolean virt = (*E)->CallBooleanMethod(E, d, mVirt);
                if (!jx(E) && !virt && ((src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD || (src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK)) {
                    int slot = pad_slot(prev, np, v[i]);
                    if (slot >= 0) pads[n++] = prev[slot];
                    else {
                        jstring s = (*E)->CallObjectMethod(E, d, mName); const char *nm = !jx(E) && s ? (*E)->GetStringUTFChars(E, s, NULL) : NULL;
                        android_pad info = pad_details(E, cID, d, v[i]);
                        pads[n++] = info;
                        int forced = pad_layout_env(), native = forced >= 0 ? forced : info.native;
                        LOG("[input] controller attached: %s (device %d, %s layout, right stick %s)", nm ? nm : "?", v[i],
                            native ? "Nintendo" : "Xbox-style", info.right_rxry ? "RX/RY" : "Z/RZ");
                        if (nm) (*E)->ReleaseStringUTFChars(E, s, nm);
                        if (s) (*E)->DeleteLocalRef(E, s);
                    }
                }
                (*E)->DeleteLocalRef(E, d);
            }
            if (v) (*E)->ReleaseIntArrayElements(E, arr, v, JNI_ABORT);
            (*E)->DeleteLocalRef(E, arr);
        }
        if (!snapshot_ok) { sleep(1); continue; }
        pthread_mutex_lock(&g_pad_mu);
        uint32_t had = g_own_pads;
        for (int p = 0; p < DM_PLAYERS; p++) if (g_own[p] >= 0 && pad_slot(pads, n, g_own[p]) < 0) {
            // Check the active id directly in case it sent input between the last two polls.
            jobject active = (*E)->CallStaticObjectMethod(E, cID, mGet, g_own[p]);
            if (!jx(E) && !active) pad_own_locked(p, NO_PAD, 0);
            if (active) (*E)->DeleteLocalRef(E, active);
        }
        if (had != g_own_pads && g_own_pads && !(g_own_pads & 1) && !(g_own_pads & (g_own_pads - 1))) {   // one controller is left, and it is not player 1's: whoever holds it plays on
            int p = __builtin_ctz(g_own_pads); int32_t last = g_own[p];
            pad_own_locked(p, NO_PAD, 0); pad_own_locked(0, last, 1);
        }
        memcpy(g_attached, pads, n * sizeof(*pads)); g_attached_count = n;
        pthread_mutex_unlock(&g_pad_mu);
        for (int k = 0; k < np; k++) if (pad_slot(pads, n, prev[k].id) < 0) LOG("[input] controller detached (device %d)", prev[k].id);
        if (!atomic_load(&g_pads)) atomic_store(&g_hint_t, 0);   // before g_pads says there is one
        if (atomic_exchange(&g_pads, n) && !n) {   // the last one went: the gamepad again, and the device's motor for rumble
            atomic_store(&g_overlay, 1);
            LOG("[input] no controller attached: the gamepad is shown");
        }
        if (n != np) { guest_overlay_update(); redraw_held_window(); }   // a held game draws no frame of its own: the menu button comes or goes here
        memcpy(prev, pads, n * sizeof(*pads)); np = n;
        sleep(1);
    }
    return NULL;
}

// ---- the pause menu: the game is held while it is open; touches and a controller's keys go to it ----
static _Atomic int g_menu_hi = -1;   // the highlighted item (a controller's selection, or the row a finger is on), -1 none
static int g_menu_ptr = -1, g_menu_row = -2;   // the pointer pressing in the menu, and the row it went down on (-3 the menu button)
static _Atomic int g_tx_ver;   // the text entry's edit count: the panel is drawn again when it changes
static _Atomic int g_cheat_page = -1, g_cheat_revision;
static _Atomic int g_cheat_ask = -1;   // the cheat that changes the save and was pressed once: the next press on it does it
int dm_menu_cheat_ask(void) { return atomic_load(&g_cheat_ask); }
int dm_menu_state(void) {
    if (atomic_load(&g_tx_on)) return 1 << 16 | (atomic_load(&g_tx_ver) & 0xffff);   // the text entry's panel (gfx_vk_present.c ov_text_panel)
    if (!atomic_load(&g_menu)) return -1;
    int cheat_page = atomic_load(&g_cheat_page);
    if (cheat_page >= 0) return OV_MENU_CHEATS | (cheat_page << 10) | ((atomic_load(&g_cheat_revision) & 0x1fff) << 17) | ((atomic_load(&g_menu_hi) + 1) << 4);
    return atomic_load(&g_set_overlay) | atomic_load(&g_set_rumble) << 1 | (dm_opmode() != 0) << 2 | atomic_load(&g_set_fps) << 3 | (atomic_load(&g_menu_hi) + 1) << 4 | (atomic_load(&g_set_rate60) != 0) << 8 | (g_game_rate ? OV_MENU_GAME_RATE : 0)
        | atomic_load(&g_set_size) << 11 | atomic_load(&g_set_alpha) << 13;
}
int dm_overlay_fps(void) { return atomic_load(&g_set_fps) && !atomic_load(&g_menu); }   // gfx_vk_present.c draws the counter (not while the menu holds the game)
// DM_MENU_CHORD=0 leaves − and + together to the game, for one that uses them (an env row of its profile)
static int menu_chord_on(void) { const char *e = getenv("DM_MENU_CHORD"); return !e || atoi(e); }
// With a controller attached nothing on the screen leads to the menu, so its keys are named there (OV_HINT) for the first OV_HINT_NS of play with it. The
// backends ask on every frame: the time starts at the first one drawn after the launch picture, not while the game loads
int dm_overlay_hint(void) {
    if (!atomic_load(&g_pads) || !atomic_load(&g_set_hint) || !menu_chord_on() || atomic_load(&g_menu) || atomic_load(&g_tx_on) || dm_launch_shown()) return 0;
    int64_t now = mono_ns(), none = 0;
    atomic_compare_exchange_strong(&g_hint_t, &none, now);
    return now - atomic_load(&g_hint_t) < OV_HINT_NS;
}
static void menu_open(int hi) {
    if (!atomic_load(&g_running) || atomic_exchange(&g_menu, 1)) return;
    atomic_store(&g_menu_hi, hi); g_menu_ptr = -1;
    dm_input_set(0, 0, 0, 0, 0); dm_touch_set(NULL, 0); g_touch_btn = 0;   // nothing stays pressed in the game
    for (int i = 0; i < 16; i++) atomic_store(&g_press_t[i], 0);
    for (int s = 0; s < 2; s++) for (int a = 0; a < 2; a++) atomic_store(&g_knob[s][a], 0);
    pthread_mutex_lock(&g_pad_mu);
    float ax[8] = {0};
    for (int p = 0; p < DM_PLAYERS; p++) { for (int i = 0; i < 8; i++) if (fabsf(g_ax[p][i]) > fabsf(ax[i])) ax[i] = g_ax[p][i]; pad_release_locked(p); }
    memset(g_menu_dir, 0, sizeof g_menu_dir);
    pad_menu_step(ax[6], ax[7], ax[0], ax[1], g_menu_dir);   // a stick already pushed when the menu opens moves nothing until it is let go
    pthread_mutex_unlock(&g_pad_mu);
    for (int i = 0; i < 32; i++) g_ptr_ctl[i] = 0;
    dm_haptics_suspend(4, 1);   // (bits 1 and 2 are the iOS front end's reasons)
    hold_sync(); dm_overlay_redraw();
    LOG("[menu] opened: the game is paused");
}
static void menu_open_pad(void) {   // by a controller's own keys: whoever holds it knows the way in, so the hint has done its work (dm_overlay_hint)
    menu_open(0);
    if (atomic_load(&g_menu) && atomic_exchange(&g_set_hint, 0)) settings_save();
}
static void menu_close(void) {
    if (!atomic_exchange(&g_menu, 0)) return;
    atomic_store(&g_cheat_page, -1); atomic_store(&g_cheat_ask, -1);
    g_menu_ptr = -1; atomic_store(&g_menu_t, 0);
    hold_sync(); dm_haptics_suspend(4, 0); dm_overlay_redraw();
    LOG("[menu] closed: the game goes on (gamepad %s, rumble %s, frame rate %s, %s)", atomic_load(&g_set_overlay) ? "on" : "off", atomic_load(&g_set_rumble) ? "on" : "off",
        atomic_load(&g_set_fps) ? "shown" : "hidden", dm_opmode() ? "docked" : "handheld");
}
static void menu_back(void) {
    if (atomic_exchange(&g_cheat_page, -1) < 0) { menu_close(); return; }
    atomic_store(&g_menu_hi, OVM_CHEATS);
    dm_overlay_redraw();
}

static void menu_cheat_do(int item, int page) {
    if (item == OVC_BACK) { menu_back(); return; }
    dm_cheat_menu_row rows[OVC_PER_PAGE];
    int safe, start = page * OVC_PER_PAGE;
    int total = dm_cheats_menu_view(start, rows, OVC_PER_PAGE, &safe), asked = atomic_exchange(&g_cheat_ask, -1);
    if (item == OVC_PREV && page > 0) atomic_store(&g_cheat_page, page - 1);
    else if (item == OVC_PREV && safe) dm_cheats_safe_restore();
    else if (item == OVC_NEXT && start + OVC_PER_PAGE < total) atomic_store(&g_cheat_page, page + 1);
    else if (item >= 0 && item < OVC_PER_PAGE && start + item < total && !rows[item].disabled && !(rows[item].once && rows[item].on)) {
        if (rows[item].saves && !rows[item].on && asked != rows[item].index) atomic_store(&g_cheat_ask, rows[item].index);   // it says so first (gfx_vk_present.c ov_panel)
        else {
            dm_cheat_toggle(rows[item].index);
            LOG("[cheats] %s: %s", rows[item].name, rows[item].once ? "apply queued" : rows[item].on ? "off" : "on");
        }
    }
    atomic_fetch_add(&g_cheat_revision, 1);
    dm_haptics_android_tap();
    dm_overlay_redraw();
}
// ---- the console: DM_CTL's grammar typed on the overlay's keyboard, so a device without adb can still be driven and inspected ----
// It runs on a thread of its own: front_text_input waits for the input thread to finish the entry, so calling it from the input thread would deadlock. The game
// is held only while a line is being typed (as by the menu), so a command that acts on frames - shot, passdump, texdump - has them in the pause between two
// prompts. An empty line, or Back on the keyboard, closes it.
static _Atomic int g_con_on;
static void *console_main(void *a) {
    (void)a; char line[200];
    for (int n = 0; n < 500; n++) {
        memset(line, 0, sizeof line);
        if (front_text_input("Console", "a host command: env, shot, peek, poke, dump, a key name …", "Enter runs it · an empty line closes", "", (int)sizeof line - 1, line, sizeof line) != 1 || !line[0]) break;
        LOG("[console] %s", line);
        if (!dm_ctl_exec(line)) LOG("[RED] [console] unknown command: %s (see hle_hid.c for the list)", line);
        usleep(120000);   // the game presents a few frames before the next prompt, so the commands that need frames work
    }
    LOG("[console] closed");
    atomic_store(&g_con_on, 0);
    return NULL;
}
static void console_open(void) {
    if (atomic_exchange(&g_con_on, 1)) return;
    pthread_t th; if (pthread_create(&th, NULL, console_main, NULL)) { atomic_store(&g_con_on, 0); LOG("[RED] [console] could not start its thread"); return; }
    pthread_detach(th); LOG("[console] open: one command per line, DM_CTL's grammar");
}
#include "fallout_console.inc"

// The Console Scaleform menu and the same parser as its executeCommand callback.
static _Atomic int g_fallout_console_request, g_fallout_console_busy;
enum { FO4_CONSOLE_OPEN = 1, FO4_CONSOLE_COMMAND, FO4_CONSOLE_CLOSE };
static char fallout_command[512];
static int native_text_input(const char *title, const char *hint, const char *initial,
                             int max_chars, char *out, int cap);
static int fallout_console_available(void) {
    return !strcmp(dm_main_build(), "310e4d1bee72165b607bb49b8a43630f");
}
void dm_android_game_console_poll(void) {
    int request = atomic_load(&g_fallout_console_request);
    if (!request || !atomic_compare_exchange_strong(&g_fallout_console_request, &request, 0)) return;
    for (int i = 0; i < g_nmod; i++) {
        module_t *m = &g_mod[i];
        if (strcmp(m->name, "main") || !fallout_console_available() ||
            m->text_end <= FO4_GET_PLAYER || m->size < FO4_CONSOLE_LOG + sizeof(void *)) continue;
        void *queue = *(void **)(m->base + FO4_UI_QUEUE);
        if (!queue) break;
        if (request == FO4_CONSOLE_COMMAND) {
            void (*execute)(const char *) = (void *)(m->base + FO4_CONSOLE_EXECUTE);
            execute(fallout_command);
            fallout_console_add_item(m->base, fallout_command);
        } else {
            const void *(*console_name)(void) = (void *)(m->base + FO4_CONSOLE_NAME);
            void (*send)(void *, const void *, int) = (void *)(m->base + FO4_SEND_UI_MESSAGE);
            send(queue, console_name(), request == FO4_CONSOLE_OPEN ? 1 : 3);
        }
        break;
    }
    if (request != FO4_CONSOLE_OPEN) atomic_store(&g_fallout_console_busy, 0);
}
static void *fallout_console_prompt(void *unused) {
    (void)unused;
    int result = native_text_input("Fallout 4 Console", "Enter or paste a console command", "", 0,
                                   fallout_command, sizeof fallout_command);
    if (result < 0)
        result = front_text_input("Fallout 4 Console", "", "", "", sizeof fallout_command - 1,
                                  fallout_command, sizeof fallout_command);
    atomic_store(&g_fallout_console_request, result == 1 && fallout_command[0] ? FO4_CONSOLE_COMMAND : FO4_CONSOLE_CLOSE);
    return NULL;
}
static void fallout_console_open(void) {
    if (atomic_exchange(&g_fallout_console_busy, 1)) return;
    atomic_store(&g_fallout_console_request, FO4_CONSOLE_OPEN);
    pthread_t thread;
    if (pthread_create(&thread, NULL, fallout_console_prompt, NULL)) {
        atomic_store(&g_fallout_console_request, FO4_CONSOLE_CLOSE);
        return;
    }
    pthread_detach(thread);
}
static void menu_do(int item) {
    int page = atomic_load(&g_cheat_page);
    if (page >= 0) { menu_cheat_do(item, page); return; }
    if (item == OVM_OVERLAY) { atomic_store(&g_set_overlay, !atomic_load(&g_set_overlay)); atomic_store(&g_overlay, 1); settings_save(); }
    else if (item == OVM_SIZE) { atomic_store(&g_set_size, (atomic_load(&g_set_size) + 1) % 3); settings_save(); }
    else if (item == OVM_ALPHA) { atomic_store(&g_set_alpha, (atomic_load(&g_set_alpha) + 1) % 3); settings_save(); }
    else if (item == OVM_RUMBLE) { int on = !atomic_load(&g_set_rumble); atomic_store(&g_set_rumble, on); dm_haptics_android_set(on); settings_save(); }
    else if (item == OVM_FPS) { atomic_store(&g_set_fps, !atomic_load(&g_set_fps)); settings_save(); }
    else if (item == OVM_MODE) { dm_set_opmode(dm_opmode() ? 0 : 1); settings_save(); }   // the game takes it when it goes on
    else if (item == OVM_CHEATS) { atomic_store(&g_cheat_page, 0); atomic_store(&g_menu_hi, -1); }
    else if (item == OVM_CONSOLE) {
        menu_close();
        if (fallout_console_available()) fallout_console_open();
        else console_open();
        return;
    }
    else if (item == OVM_RATE) {   // 60 fps: one frame per display tick, the game's present interval 2 ignored; 30: the game's own interval (hle_nvn.c nvn_present_set_display)
        if (g_game_rate) { dm_overlay_redraw(); return; }
        int on = !(atomic_load(&g_set_rate60) == 1); atomic_store(&g_set_rate60, on);
        apply_frame_rate_choice(on);
        LOG("[menu] selected %d fps", on ? 60 : 30);
        settings_save();
    }
    if (item >= 0 && item < OVM_N) dm_haptics_android_tap();
    if (item == OVM_RESUME) menu_close(); else dm_overlay_redraw();
}
static void menu_touch(AInputEvent *e, float W, float H) {   // a press on a row does it when it lifts there; a tap outside the panel or on the menu button closes
    int act = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK, ai = AMotionEvent_getAction(e) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    int i = act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_UP ? 0 : ai, id = AMotionEvent_getPointerId(e, (size_t)i) & 31;
    float x = AMotionEvent_getX(e, (size_t)i), y = AMotionEvent_getY(e, (size_t)i);
    int c = ctl_at(x, y, W, H), row = c >= 0 && OV_CTLS[c].kind == OV_MENU ? -3 : ov_menu_row_at(x, y, W, H);
    if (act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        if (g_menu_ptr >= 0) return;
        g_menu_ptr = id; g_menu_row = row;
        if (row >= 0) { atomic_store(&g_menu_hi, row); dm_overlay_redraw(); }
    } else if (act == AMOTION_EVENT_ACTION_MOVE && g_menu_ptr >= 0 && g_menu_row >= 0) {   // the highlight follows the finger off its row and back
        for (size_t k = 0; k < AMotionEvent_getPointerCount(e); k++) if ((AMotionEvent_getPointerId(e, k) & 31) == g_menu_ptr) {
            int r = ov_menu_row_at(AMotionEvent_getX(e, k), AMotionEvent_getY(e, k), W, H), hi = r == g_menu_row ? r : -1;
            if (atomic_exchange(&g_menu_hi, hi) != hi) dm_overlay_redraw();
        }
    } else if ((act == AMOTION_EVENT_ACTION_UP || act == AMOTION_EVENT_ACTION_POINTER_UP) && id == g_menu_ptr) {
        int down = g_menu_row; g_menu_ptr = -1; atomic_store(&g_menu_hi, -1);
        if (row == down && row >= 0) menu_do(row);
        else if (row == down && (row == -2 || row == -3)) { dm_haptics_android_tap(); menu_close(); }
        else dm_overlay_redraw();
    } else if (act == AMOTION_EVENT_ACTION_CANCEL) { g_menu_ptr = -1; atomic_store(&g_menu_hi, -1); dm_overlay_redraw(); }
}
static void menu_key(uint64_t bit) {   // a controller key pressed while the menu is open
    int hi = atomic_load(&g_menu_hi);
    int page = atomic_load(&g_cheat_page);
    if (page >= 0 && (bit == DM_BTN_LEFT || bit == DM_BTN_RIGHT || bit == DM_BTN_L || bit == DM_BTN_R)) {
        int next = bit == DM_BTN_RIGHT || bit == DM_BTN_R;
        if (next || page > 0) menu_cheat_do(next ? OVC_NEXT : OVC_PREV, page);
        return;
    }
    if (bit == DM_BTN_UP || bit == DM_BTN_DOWN) {
        int step = bit == DM_BTN_UP ? OVM_N - 1 : 1;
        if (page < 0) hi = hi < 0 ? 0 : (hi + step) % OVM_N;
        else {
            dm_cheat_menu_row rows[OVC_PER_PAGE];
            int safe, start = page * OVC_PER_PAGE;
            int total = dm_cheats_menu_view(start, rows, OVC_PER_PAGE, &safe);
            for (int i = 0; i < OVM_N; i++) {
                hi = hi < 0 ? (bit == DM_BTN_UP ? OVC_BACK : 0) : (hi + step) % OVM_N;
                if (hi == OVC_BACK || (hi == OVC_PREV && (page > 0 || safe)) || (hi == OVC_NEXT && start + OVC_PER_PAGE < total)) break;
                if (hi < OVC_PER_PAGE && start + hi < total && !rows[hi].disabled && !(rows[hi].once && rows[hi].on)) break;
            }
        }
        atomic_store(&g_menu_hi, hi); atomic_store(&g_cheat_ask, -1);
        dm_overlay_redraw();
    }
    else if (bit == DM_BTN_A) {
        menu_do(hi < 0 ? page < 0 ? OVM_RESUME : OVC_BACK : hi);
        if (page < 0 && atomic_load(&g_cheat_page) >= 0) menu_key(DM_BTN_DOWN);   // the Cheats page opens on its first usable row
    }
    else if (bit == DM_BTN_B) menu_back();
    else if (bit == DM_BTN_PLUS) menu_close();
}

// ---- text entry: the game's software keyboard (nn::swkbd, hle_swkbd.c → front_text_input), as an on-screen keyboard of the overlay ----
// The game thread that asks waits here while the player types; the game is held as by the menu and the last frame is shown with the entry's panel and keys
// (overlay_layout.h ov_kb_*, drawn by gfx_vk_present.c ov_text_panel from dm_text_entry). Touch: tap the keys. Controller: the d-pad or left stick moves the highlight,
// A presses it, B erases, + accepts, − cancels. A physical keyboard types (letters, digits, space, punctuation as ASCII, the overlay's font), Del erases,
// Enter accepts. Back cancels and preserves the game's initial text. This fallback works in APKs without the Java dialog.
static pthread_mutex_t g_tx_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_tx_cv = PTHREAD_COND_INITIALIZER;
static struct { char title[128], text[256]; int n, max, done, ok, sel, shift, ptr, dir[2]; } g_tx;
int dm_text_entry(char *title, int tcap, char *text, int xcap, int *sel, int *shift) {   // the panel's content (the present thread); 0 when no entry is open
    if (!atomic_load(&g_tx_on)) return 0;
    pthread_mutex_lock(&g_tx_mu);
    snprintf(title, (size_t)tcap, "%s", g_tx.title); snprintf(text, (size_t)xcap, "%s", g_tx.text); *sel = g_tx.sel; *shift = g_tx.shift;
    pthread_mutex_unlock(&g_tx_mu);
    return 1;
}
static void tx_changed(void) { atomic_fetch_add(&g_tx_ver, 1); dm_overlay_redraw(); }
static void tx_add(int c) {   // the caller holds g_tx_mu; a capital ends the shift, as on a phone
    if (!c || g_tx.n >= g_tx.max) return;
    g_tx.text[g_tx.n++] = (char)c; g_tx.text[g_tx.n] = 0;
    if (c >= 'A' && c <= 'Z') g_tx.shift = 0;
}
static void tx_finish(int ok);
static void tx_press(int i) {   // an on-screen key
    if (i == OVK_OK) { tx_finish(1); return; }
    pthread_mutex_lock(&g_tx_mu);
    if (i == OVK_SHIFT) g_tx.shift = !g_tx.shift;
    else if (i == OVK_SPACE) tx_add(' ');
    else if (i == OVK_DEL) { if (g_tx.n) g_tx.text[--g_tx.n] = 0; }
    else tx_add(ov_kb_char(i, g_tx.shift));
    pthread_mutex_unlock(&g_tx_mu);
    dm_haptics_android_tap(); tx_changed();
}
static int tx_char(int32_t k, int32_t meta) {   // the ASCII character of a key, 0 for none
    int sh = (meta & AMETA_SHIFT_ON) != 0;
    if (k >= AKEYCODE_A && k <= AKEYCODE_Z) return (sh ^ ((meta & AMETA_CAPS_LOCK_ON) != 0) ? 'A' : 'a') + (k - AKEYCODE_A);
    if (k >= AKEYCODE_0 && k <= AKEYCODE_9) return sh ? ")!@#$%^&*("[k - AKEYCODE_0] : '0' + (k - AKEYCODE_0);
    switch (k) {
    case AKEYCODE_SPACE: return ' ';
    case AKEYCODE_COMMA: return sh ? '<' : ','; case AKEYCODE_PERIOD: return sh ? '>' : '.'; case AKEYCODE_MINUS: return sh ? '_' : '-';
    case AKEYCODE_EQUALS: return sh ? '+' : '='; case AKEYCODE_SLASH: return sh ? '?' : '/'; case AKEYCODE_APOSTROPHE: return sh ? '"' : '\'';
    case AKEYCODE_SEMICOLON: return sh ? ':' : ';'; case AKEYCODE_AT: return '@'; case AKEYCODE_PLUS: return '+'; case AKEYCODE_STAR: return '*'; case AKEYCODE_POUND: return '#';
    case AKEYCODE_LEFT_BRACKET: return sh ? '{' : '['; case AKEYCODE_RIGHT_BRACKET: return sh ? '}' : ']';
    default: return 0;
    }
}
static void tx_finish(int ok) {
    pthread_mutex_lock(&g_tx_mu); g_tx.ok = ok; g_tx.done = 1; pthread_cond_broadcast(&g_tx_cv); pthread_mutex_unlock(&g_tx_mu);
}
static int tx_key(AInputEvent *e) {   // every key goes to the entry while it is open
    int32_t k = AKeyEvent_getKeyCode(e);
    if (AKeyEvent_getAction(e) != AKEY_EVENT_ACTION_DOWN) return 1;
    uint64_t bit = key_bit(k, AInputEvent_getDeviceId(e));
    if (k == AKEYCODE_ENTER || k == AKEYCODE_NUMPAD_ENTER || bit == DM_BTN_PLUS) { tx_finish(1); return 1; }
    if (k == AKEYCODE_BACK || k == AKEYCODE_ESCAPE || bit == DM_BTN_MINUS) { tx_finish(0); return 1; }
    if (bit == DM_BTN_A) { int s; pthread_mutex_lock(&g_tx_mu); s = g_tx.sel; pthread_mutex_unlock(&g_tx_mu); tx_press(s); return 1; }
    pthread_mutex_lock(&g_tx_mu);
    int dx = bit == DM_BTN_LEFT ? -1 : bit == DM_BTN_RIGHT ? 1 : 0, dy = bit == DM_BTN_UP ? -1 : bit == DM_BTN_DOWN ? 1 : 0;
    if (dx || dy) g_tx.sel = ov_kb_move(g_tx.sel, dx, dy);
    else if (k == AKEYCODE_DEL || bit == DM_BTN_B) { if (g_tx.n) g_tx.text[--g_tx.n] = 0; }
    else if (bit == DM_BTN_Y) g_tx.shift = !g_tx.shift;
    else tx_add(tx_char(k, AKeyEvent_getMetaState(e)));
    pthread_mutex_unlock(&g_tx_mu);
    tx_changed();
    return 1;
}
static void tx_dir(float hat_x, float hat_y, float stick_x, float stick_y) {   // the d-pad's hat or the left stick
    pthread_mutex_lock(&g_tx_mu);
    uint64_t b = pad_menu_step(hat_x, hat_y, stick_x, stick_y, g_tx.dir);
    int dx = !!(b & DM_BTN_RIGHT) - !!(b & DM_BTN_LEFT), dy = !!(b & DM_BTN_DOWN) - !!(b & DM_BTN_UP);
    if (dx || dy) g_tx.sel = ov_kb_move(g_tx.sel, dx, dy);
    pthread_mutex_unlock(&g_tx_mu);
    if (dx || dy) tx_changed();
}
static void tx_touch(AInputEvent *e, float W, float H) {   // a key is pressed when the finger that went down on it lifts there
    int act = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK, ai = AMotionEvent_getAction(e) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    int i = act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_UP ? 0 : ai;
    float p[4]; ov_menu_rect(W, H, p);
    int key = ov_kb_at(AMotionEvent_getX(e, (size_t)i), AMotionEvent_getY(e, (size_t)i), p);
    if (act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        pthread_mutex_lock(&g_tx_mu); g_tx.ptr = key; if (key >= 0) g_tx.sel = key; pthread_mutex_unlock(&g_tx_mu);
        if (key >= 0) tx_changed();
    } else if (act == AMOTION_EVENT_ACTION_UP || act == AMOTION_EVENT_ACTION_POINTER_UP) {
        int down; pthread_mutex_lock(&g_tx_mu); down = g_tx.ptr; g_tx.ptr = -1; pthread_mutex_unlock(&g_tx_mu);
        if (key >= 0 && key == down) tx_press(key);
    }
}
#include "native_text_input.inc"
int front_text_input(const char *title, const char *sub, const char *guide, const char *initial, int max_chars, char *out, int out_cap) {
    if (!out || out_cap <= 0) return -1;
    if (!g_act || !dm_front_window()) return -1;   // the adb shell executable, or no window yet: nothing is shown
    pthread_mutex_lock(&g_tx_mu);
    const char *t = title && *title ? title : guide && *guide ? guide : sub && *sub ? sub : "Enter text";
    snprintf(g_tx.title, sizeof g_tx.title, "%s", t);
    g_tx.n = 0; g_tx.text[0] = 0;
    for (const char *s = initial ? initial : ""; *s && g_tx.n < (int)sizeof g_tx.text - 1; s++) if ((unsigned char)*s >= 32 && (unsigned char)*s < 127) g_tx.text[g_tx.n++] = *s;   // ASCII of the initial text
    g_tx.text[g_tx.n] = 0;
    g_tx.max = max_chars > 0 && max_chars < (int)sizeof g_tx.text - 1 ? max_chars : (int)sizeof g_tx.text - 1;
    if (g_tx.max > out_cap - 1) g_tx.max = out_cap - 1;
    g_tx.done = g_tx.ok = g_tx.dir[0] = g_tx.dir[1] = 0;
    g_tx.sel = 11; g_tx.shift = g_tx.n == 0; g_tx.ptr = -1;   // a capital first, as on a phone
    pthread_mutex_unlock(&g_tx_mu);
    dm_input_set(0, 0, 0, 0, 0); dm_touch_set(NULL, 0); g_touch_btn = 0;   // nothing stays pressed in the game
    atomic_store(&g_tx_on, 1); pad_reset(); hold_sync(); tx_changed();
    LOG("[text] entry open: \"%s\" (at most %d characters)", g_tx.title, g_tx.max);
    pthread_mutex_lock(&g_tx_mu);
    while (!g_tx.done) pthread_cond_wait(&g_tx_cv, &g_tx_mu);
    int ok = g_tx.ok; if (ok) snprintf(out, (size_t)out_cap, "%s", g_tx.text);
    pthread_mutex_unlock(&g_tx_mu);
    atomic_store(&g_tx_on, 0); hold_sync(); dm_overlay_redraw();
    LOG("[text] entry %s", ok ? "accepted" : "cancelled");
    return ok;
}

__attribute__((weak)) void dm_picture_rect(float r[4]);   // gfx_vk_present.c
__attribute__((weak)) int dm_guest_vk_picture_rect(float r[4]);
static void touch_event(AInputEvent *e) {
    ANativeWindow *w = dm_front_window(); float W = w ? (float)ANativeWindow_getWidth(w) : 1, H = w ? (float)ANativeWindow_getHeight(w) : 1;
    if (atomic_load(&g_tx_on)) { tx_touch(e, W, H); return; }   // the text entry's keys
    if (atomic_load(&g_menu)) { menu_touch(e, W, H); return; }
    int act = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK, ai = AMotionEvent_getAction(e) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
    size_t pc = AMotionEvent_getPointerCount(e);
    if (act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_POINTER_DOWN) {
        int i = act == AMOTION_EVENT_ACTION_DOWN ? 0 : ai, id = AMotionEvent_getPointerId(e, (size_t)i) & 31;
        int c = ctl_at(AMotionEvent_getX(e, (size_t)i), AMotionEvent_getY(e, (size_t)i), W, H);
        g_ptr_ctl[id] = c + 1;
        if (c >= 0 && OV_CTLS[c].kind == OV_MENU) { atomic_store(&g_menu_t, mono_ns()); dm_haptics_android_tap(); menu_grab(id, AMotionEvent_getX(e, (size_t)i), AMotionEvent_getY(e, (size_t)i), W, H); }
        if (!atomic_load(&g_overlay) && !atomic_load(&g_pads)) { atomic_store(&g_overlay, 1); dm_haptics_android_device(-1); }   // a touch brings the gamepad back (not over an attached controller)
    }
    uint64_t btn = 0; int32_t lx = 0, ly = 0, rx = 0, ry = 0; float kn[2][2] = {{0, 0}, {0, 0}}; int open = 0;
    dm_touch t[16]; int n = 0;
    float pic[4] = {0, 0, 1, 1};
    if ((!dm_guest_vk_picture_rect || !dm_guest_vk_picture_rect(pic)) && dm_picture_rect) dm_picture_rect(pic);
    if (pic[2] <= 0 || pic[3] <= 0) pic[2] = pic[3] = 1;
    for (size_t i = 0; i < pc; i++) {
        int id = AMotionEvent_getPointerId(e, i) & 31;
        int lifted = act == AMOTION_EVENT_ACTION_UP || act == AMOTION_EVENT_ACTION_CANCEL || (act == AMOTION_EVENT_ACTION_POINTER_UP && (int)i == ai);
        float x = AMotionEvent_getX(e, i), y = AMotionEvent_getY(e, i);
        int c = g_ptr_ctl[id] - 1;
        if (lifted) {
            if (c >= 0 && OV_CTLS[c].kind == OV_MENU) {   // a tap opens the menu; a drag leaves the button where it is
                atomic_store(&g_menu_t, 0);
                if (id == g_drag.id && g_drag.moved) { settings_save(); LOG("[overlay] menu button moved to %.3f, %.3f", atomic_load(&g_mpos[0]) / 10000.0, atomic_load(&g_mpos[1]) / 10000.0); }
                else open = act != AMOTION_EVENT_ACTION_CANCEL;
                if (id == g_drag.id) g_drag.id = -1;
            }
            g_ptr_ctl[id] = 0; continue;
        }
        if (c < 0) { if (n < 16) { t[n].id = (uint32_t)id & 15; t[n].x = (x / W - pic[0]) / pic[2]; t[n].y = (y / H - pic[1]) / pic[3]; n++; } continue; }   // relative to the game's picture
        const ov_ctl *k = &OV_CTLS[c];
        if (k->kind == OV_MENU) { if (id == g_drag.id) menu_drag(k, x, y, W, H); continue; }
        float dx = (x - k->x * W) / (ov_r(k) * H), dy = (y - k->y * H) / (ov_r(k) * H), m = sqrtf(dx * dx + dy * dy);
        if (k->kind == OV_BUTTON) btn |= k->btn;
        else if (k->kind == OV_DPAD) {
            if (m > 0.25f) { float a = atan2f(dy, dx); int s = (int)lroundf(a / (3.14159265f / 4)) & 7;   // 8 directions, 0 = right, clockwise (y grows downward)
                static const uint64_t dir[8] = {DM_BTN_RIGHT, DM_BTN_RIGHT | DM_BTN_DOWN, DM_BTN_DOWN, DM_BTN_DOWN | DM_BTN_LEFT, DM_BTN_LEFT, DM_BTN_LEFT | DM_BTN_UP, DM_BTN_UP, DM_BTN_UP | DM_BTN_RIGHT};
                btn |= dir[s]; }
        } else {
            if (m > 1) { dx /= m; dy /= m; }
            kn[k->kind == OV_STICK_R][0] = dx; kn[k->kind == OV_STICK_R][1] = dy;   // the knob follows the finger (to the ring)
            int32_t sx = (int32_t)(dx * DM_STICK_MAX), sy = (int32_t)(-dy * DM_STICK_MAX);
            if (k->kind == OV_STICK_L) { lx = sx; ly = sy; } else { rx = sx; ry = sy; }
        }
    }
    uint64_t down = btn & ~g_touch_btn, up = g_touch_btn & ~btn; int64_t now = mono_ns(); g_touch_btn = btn;
    for (int b = 0; b < 16; b++) { if (down >> b & 1) atomic_store(&g_press_t[b], now); else if (up >> b & 1) atomic_store(&g_press_t[b], 0); }
    if (down) dm_haptics_android_tap();   // a tick for each button (or d-pad direction) the finger reaches
    for (int s = 0; s < 2; s++) for (int a = 0; a < 2; a++) atomic_store(&g_knob[s][a], (int)(kn[s][a] * 10000));
    dm_input_set(btn, lx, ly, rx, ry);
    dm_touch_set(t, n);
    if (open) menu_open(-1);
}
static int handle_event(AInputEvent *e) {
    int32_t src = AInputEvent_getSource(e), type = AInputEvent_getType(e), device = AInputEvent_getDeviceId(e);
    int pad_source = (src & AINPUT_SOURCE_JOYSTICK) == AINPUT_SOURCE_JOYSTICK ||
                     (src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD;
    if (type == AINPUT_EVENT_TYPE_KEY) {
        if (atomic_load(&g_tx_on)) return tx_key(e);   // the text entry takes every key while it is open
        int32_t k = AKeyEvent_getKeyCode(e), down = AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_DOWN;
        if (k == AKEYCODE_BACK || k == AKEYCODE_BUTTON_MODE || k == AKEYCODE_MENU) {   // the menu, both ways (Back would otherwise finish the activity, and the game with it)
            if (down && AKeyEvent_getRepeatCount(e) == 0) { if (atomic_load(&g_menu)) menu_back(); else if (k == AKEYCODE_BACK) menu_open(-1); else menu_open_pad(); }
            return 1;
        }
        uint64_t bit = key_bit(k, device);
        if (!bit) {   // the rest: the system's. A controller's key nothing maps is logged once, so a new controller's menu key can be found
            static uint8_t seen[64];
            if ((src & AINPUT_SOURCE_GAMEPAD) == AINPUT_SOURCE_GAMEPAD && down && k >= 0 && k < 512 && !(seen[k >> 3] >> (k & 7) & 1)) {
                seen[k >> 3] |= (uint8_t)(1 << (k & 7)); LOG("[input] controller key %d (device %d): not mapped", k, AInputEvent_getDeviceId(e)); }
            return 0;
        }
        if (atomic_load(&g_menu)) { if (down && AKeyEvent_getRepeatCount(e) == 0) menu_key(bit); return 1; }
        int chord = 0, is_pad = pad_source && device >= 0;
        pthread_mutex_lock(&g_pad_mu);
        int p = pad_player(g_own, g_own_pads, device, is_pad, NO_PAD);
        if (!atomic_load(&g_bg) && !atomic_load(&g_tx_on)) {
            if (down && AKeyEvent_getRepeatCount(e) == 0) {
                atomic_store(&g_overlay, 0);
                pad_own_locked(p, device, is_pad);
                chord = pad_menu_chord(g_btn[p], bit) && menu_chord_on();
                if (!chord) { g_btn[p] |= bit; pad_publish(p); }   // the button that completes − and + never reaches the game
            } else if (g_own[p] == device && AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_UP) {
                g_btn[p] &= ~bit;
                pad_publish(p);
            }
        }
        pthread_mutex_unlock(&g_pad_mu);
        if (chord) menu_open_pad();
        return 1;
    }
    if (pad_source && type == AINPUT_EVENT_TYPE_MOTION) {
        float hat_x = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
        float hat_y = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
        float stick_x = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_X, 0), stick_y = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Y, 0);
        if (atomic_load(&g_tx_on)) { tx_dir(hat_x, hat_y, stick_x, stick_y); return 1; }
        if (atomic_load(&g_menu)) {   // the hat and the left stick move the selection
            pthread_mutex_lock(&g_pad_mu);
            uint64_t b = pad_menu_step(hat_x, hat_y, stick_x, stick_y, g_menu_dir);
            pthread_mutex_unlock(&g_pad_mu);
            if (b) menu_key(b & (DM_BTN_LEFT | DM_BTN_RIGHT) ? b & (DM_BTN_LEFT | DM_BTN_RIGHT) : b);
            return 1;
        }
        int rxry = pad_info(device).right_rxry;
        float axes[] = {
            stick_x, stick_y,
            AMotionEvent_getAxisValue(e, rxry ? AMOTION_EVENT_AXIS_RX : AMOTION_EVENT_AXIS_Z, 0),
            AMotionEvent_getAxisValue(e, rxry ? AMOTION_EVENT_AXIS_RY : AMOTION_EVENT_AXIS_RZ, 0),
            AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0), AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0),
            hat_x, hat_y,
        };
        if (axes[4] == 0) axes[4] = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0);
        if (axes[5] == 0) axes[5] = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0);
        int active = axis(axes[0]) || axis(axes[1]) || axis(axes[2]) || axis(axes[3]) ||
                     axes[4] > 0.5f || axes[5] > 0.5f || fabsf(axes[6]) > 0.5f || fabsf(axes[7]) > 0.5f;
        pthread_mutex_lock(&g_pad_mu);
        int p = pad_player(g_own, g_own_pads, device, device >= 0, NO_PAD);
        if (!atomic_load(&g_bg) && !atomic_load(&g_tx_on) && (active || g_own[p] == device)) {
            if (active) atomic_store(&g_overlay, 0);
            pad_own_locked(p, device, device >= 0);
            memcpy(g_ax[p], axes, sizeof g_ax[p]);
            pad_publish(p);
        }
        pthread_mutex_unlock(&g_pad_mu);
        return 1;
    }
    if ((src & AINPUT_SOURCE_TOUCHSCREEN) == AINPUT_SOURCE_TOUCHSCREEN) { touch_event(e); return 1; }
    return 0;
}
static int on_input(int fd, int events, void *data) {
    (void)fd; (void)events;
    AInputQueue *queue = data;
    pthread_mutex_lock(&g_queue_mu);
    AInputEvent *e;
    while (g_queue == queue && AInputQueue_getEvent(queue, &e) >= 0) {
        // no preDispatch: the app shows no soft keyboard (the text entry draws its own), and the IME's pre-dispatch swallowed a keyboard's letter keys
        int handled = handle_event(e);
        if (handled) guest_overlay_update();
        AInputQueue_finishEvent(queue, e, handled);
    }
    pthread_mutex_unlock(&g_queue_mu);
    return 1;
}
static void *input_thread(void *a) {
    (void)a; atomic_store(&g_ilooper, ALooper_prepare(0));
    for (;;) ALooper_pollOnce(-1, NULL, NULL, NULL);
    return NULL;
}
static void on_queue_created(ANativeActivity *a, AInputQueue *q) {
    (void)a;
    ALooper *looper;
    while (!(looper = atomic_load(&g_ilooper))) usleep(1000);
    pthread_mutex_lock(&g_queue_mu);
    g_queue = q;
    pthread_mutex_unlock(&g_queue_mu);
    AInputQueue_attachLooper(q, looper, 1, on_input, q);
}
static void on_queue_destroyed(ANativeActivity *a, AInputQueue *q) {
    (void)a;
    pthread_mutex_lock(&g_queue_mu);
    if (g_queue == q) { g_queue = NULL; pad_reset(); }
    pthread_mutex_unlock(&g_queue_mu);
    AInputQueue_detachLooper(q);
}

// ---- the host ----
int main(int argc, char **argv);   // engine/host/main.c
static void *host_thread(void *a) {
    (void)a;
    char mods[600]; snprintf(mods, sizeof mods, "%s/mods", g_root);
    char *argv[] = {"dmhost", mods, NULL};
    atomic_store(&g_running, 1);
    int rc = main(2, argv);
    LOG("host returned %d", rc);
    _exit(rc);
}
static void env_file(const char *path) {   // KEY=VALUE per line (# comments): switches without rebuilding, as the iOS app's Documents/env.txt
    FILE *f = fopen(path, "r"); char line[1024];
    if (!f) return;
    const char *files_suffix = strstr(g_root, "/Android/data/");
    size_t suffix_len = files_suffix ? strlen(files_suffix) : 0;
    while (fgets(line, sizeof line, f)) {
        char *e = line + strlen(line); while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        if (!line[0] || line[0] == '#') continue;
        char *eq = strchr(line, '='); if (!eq) continue; *eq = 0;
        const char *value = eq + 1;
        // The pack uses /sdcard for its own paths. Resolve them against the volume that supplied this env.txt.
        if (files_suffix && !strncmp(value, "/sdcard", 7) && !strncmp(value + 7, files_suffix, suffix_len) && value[7 + suffix_len] == '/') {
            char resolved[sizeof g_root + sizeof line];
            snprintf(resolved, sizeof resolved, "%s%s", g_root, value + 7 + suffix_len);
            setenv(line, resolved, 1);
        } else setenv(line, value, 1);
    }
    fclose(f);
}

enum { SAVE_NAME_MAX = 64, SAVE_FILE_MAX = 16 * 1024 * 1024 };

static int save_component(const char *name) {
    const char *alnum = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    if (!name || !*name || !strchr(alnum, *name) || strlen(name) > SAVE_NAME_MAX) return 0;
    for (const char *p = name + 1; *p; p++)
        if (!strchr(alnum, *p) && !strchr("-_.", *p)) return 0;
    return 1;
}

static int save_directory(int parent, const char *name, int create) {
    if (create && mkdirat(parent, name, 0700) && errno != EEXIST) return -1;
    return openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

// Return an errno value. Export uses an exclusive file on the portable volume.
// Import publishes a complete temporary file without replacing a private save.
static int save_copy_file(int source, int dest, const char *name, int importing) {
    int in = openat(source, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (in < 0) return errno;
    struct stat st;
    int error = fstat(in, &st) ? errno : 0;
    if (!error && (!S_ISREG(st.st_mode) || st.st_size <= 0)) error = EINVAL;
    if (!error && st.st_size > SAVE_FILE_MAX) error = EFBIG;

    char temp[64];
    snprintf(temp, sizeof temp, ".save-import-%ld.tmp", (long)getpid());
    const char *output = importing ? temp : name;
    int out = -1;
    if (!error) {
        out = openat(dest, output, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (out < 0) error = errno;
    }
    char buf[16384];
    off_t remaining = error ? 0 : st.st_size;
    while (!error && remaining > 0) {
        size_t chunk = remaining < (off_t)sizeof buf ? (size_t)remaining : sizeof buf;
        ssize_t n = read(in, buf, chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { error = n < 0 ? errno : EIO; break; }
        for (ssize_t written = 0; written < n; ) {
            ssize_t count = write(out, buf + written, (size_t)(n - written));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { error = count < 0 ? errno : EIO; break; }
            written += count;
        }
        remaining -= n;
    }
    close(in);
    if (out >= 0) {
        if (!error && fsync(out)) error = errno;
        if (close(out) && !error) error = errno;
        if (!error && importing && syscall(SYS_renameat2, dest, temp, dest, name, 1u /* RENAME_NOREPLACE */)) error = errno;
        if (error) unlinkat(dest, output, 0);
    }
    return error;
}

static int save_export(int internal, int portable, const char *name) {
    int source = save_directory(internal, "save", 0);
    if (source < 0) return errno;
    int dest = save_directory(portable, "save-export", 1);
    int error = dest < 0 ? errno : save_copy_file(source, dest, name, 0);
    if (dest >= 0) close(dest);
    close(source);
    return error;
}

static int save_slot_import(int portable, int dest, const char *slot, const char *name) {
    int slots = save_directory(portable, "save-slots", 0);
    if (slots < 0) return errno;
    int source = save_directory(slots, slot, 0);
    int error = source < 0 ? errno : save_copy_file(source, dest, name, 1);
    if (source >= 0) close(source);
    close(slots);
    return error;
}

static int save_slot_prepare(int internal, int portable, const char *private_name, const char *slot, const char *name) {
    int dest = save_directory(internal, private_name, 1);
    if (dest < 0) return errno;
    struct stat st;
    int error = 0;
    if (!fstatat(dest, name, &st, AT_SYMLINK_NOFOLLOW)) {
        if (!S_ISREG(st.st_mode) || st.st_size <= 0) error = EINVAL;
        if (!error && st.st_size > SAVE_FILE_MAX) error = EFBIG;
    } else if (errno == ENOENT) {
        error = save_slot_import(portable, dest, slot, name);
        if (!error) LOG("[save] imported %s into Android slot %s", name, slot);
    } else error = errno;
    close(dest);
    return error;
}

static int android_save_transfer(const char *private_dir) {
    const char *export = getenv("DM_ANDROID_SAVE_EXPORT");
    const char *slot = getenv("DM_ANDROID_SAVE_SLOT");
    if (!export && !slot) return 1;
    int internal = open(private_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int internal_error = internal < 0 ? errno : 0;
    int portable = open(g_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int path_error = internal_error ? internal_error : portable < 0 ? errno : 0;
    if (export) {
        int error = !save_component(export) ? EINVAL : path_error ? path_error : save_export(internal, portable, export);
        if (error) LOG("[save] Android export failed (%s)", strerror(error));
        else LOG("[save] exported committed %s to %s/save-export/", export, g_root);
    }
    int error = 0;
    if (slot) {
        const char *name = getenv("DM_ANDROID_SAVE_FILE");
        // A dot could name a different slot's transaction directory, such as save-other.work.
        if (!save_component(slot) || strchr(slot, '.') || !save_component(name)) error = EINVAL;
        else if (path_error) error = path_error;
        else {
            char private_name[SAVE_NAME_MAX + sizeof "save-"];
            snprintf(private_name, sizeof private_name, "save-%s", slot);
            char path[1024];
            int len = snprintf(path, sizeof path, "%s/%s", private_dir, private_name);
            error = len < 0 || (size_t)len >= sizeof path ? ENAMETOOLONG : save_slot_prepare(internal, portable, private_name, slot, name);
            if (!error && setenv("DM_SAVE", path, 1)) error = errno;
            if (!error) LOG("[save] Android slot %s uses %s", slot, path);
        }
        if (error) LOG("[RED] [save] Android slot initialization failed (%s)", strerror(error));
    }
    if (portable >= 0) close(portable);
    if (internal >= 0) close(internal);
    return !error;
}

static void app_files_root(ANativeActivity *act) {
    snprintf(g_root, sizeof g_root, "%s", act->externalDataPath ? act->externalDataPath : act->internalDataPath);
    char marker[600];
    snprintf(marker, sizeof marker, "%s/mods/main.fixups.tsv", g_root);
    if (!access(marker, R_OK)) return;   // keep an existing installation on primary storage

    JNIEnv *e = act->env;
    if ((*e)->PushLocalFrame(e, 8) < 0) { jx(e); return; }
    jclass activity = (*e)->GetObjectClass(e, act->clazz);
    if (jx(e) || !activity) goto done;
    jclass file = (*e)->FindClass(e, "java/io/File");
    if (jx(e) || !file) goto done;
    jmethodID dirs = (*e)->GetMethodID(e, activity, "getExternalFilesDirs", "(Ljava/lang/String;)[Ljava/io/File;");
    if (jx(e) || !dirs) goto done;
    jmethodID path = (*e)->GetMethodID(e, file, "getAbsolutePath", "()Ljava/lang/String;");
    if (jx(e) || !path) goto done;
    jobjectArray roots = (*e)->CallObjectMethod(e, act->clazz, dirs, NULL);
    if (jx(e) || !roots) goto done;
    jsize count = (*e)->GetArrayLength(e, roots);
    for (jsize i = 1; i < count; i++) {   // Android returns the primary directory first
        jobject root = (*e)->GetObjectArrayElement(e, roots, i);
        if (jx(e)) break;
        if (!root) continue;   // the volume may be absent
        jstring name = (*e)->CallObjectMethod(e, root, path);
        (*e)->DeleteLocalRef(e, root);
        if (jx(e) || !name) break;
        const char *dir = (*e)->GetStringUTFChars(e, name, NULL);
        int found = !jx(e) && dir && strlen(dir) < sizeof g_root;
        if (found) {
            snprintf(marker, sizeof marker, "%s/nx2a-data.json", dir);
            found = !access(marker, R_OK);   // the installer writes the manifest after the pack
            if (found) snprintf(g_root, sizeof g_root, "%s", dir);
        }
        if (dir) (*e)->ReleaseStringUTFChars(e, name, dir);
        (*e)->DeleteLocalRef(e, name);
        if (found) break;
    }
done:
    (*e)->PopLocalFrame(e, NULL);
}

// The gesture bar goes too, not only the status bar: while it shows, Android samples the picture behind it every 100 ms (the compositor's RegionSampling
// thread), a graphics job that cuts into the game's each time, and in Stellar Blade on the Adreno 840 the GPU hung on one for 270 ms until the driver
// restarted it. A swipe from the edge brings the bars back for a moment (sticky). The older call serves every Android version from 10 on.
static void hide_system_bars(ANativeActivity *act) {
    JNIEnv *e = act->env; jobject window = NULL, view = NULL; jmethodID m;
    if ((*e)->PushLocalFrame(e, 8) < 0) { jx(e); return; }
    m = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, act->clazz), "getWindow", "()Landroid/view/Window;");
    if (!jx(e)) window = (*e)->CallObjectMethod(e, act->clazz, m);
    if (!jx(e) && window) { m = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, window), "getDecorView", "()Landroid/view/View;"); if (!jx(e)) view = (*e)->CallObjectMethod(e, window, m); }
    if (!jx(e) && view) { m = (*e)->GetMethodID(e, (*e)->GetObjectClass(e, view), "setSystemUiVisibility", "(I)V");
      if (!jx(e)) (*e)->CallVoidMethod(e, view, m, 0x1706); }   // IMMERSIVE_STICKY | LAYOUT_FULLSCREEN | LAYOUT_HIDE_NAVIGATION | LAYOUT_STABLE | FULLSCREEN | HIDE_NAVIGATION
    if (jx(e) || !view) __android_log_print(ANDROID_LOG_ERROR, "dmhost", "[RED] the navigation bar stays on screen");
    (*e)->PopLocalFrame(e, NULL);
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity *act, void *saved, size_t saved_size) {
    (void)saved; (void)saved_size;
    g_act = act;
    char lang[3] = "", country[3] = "";
    { AConfiguration *cfg = AConfiguration_new(); AConfiguration_fromAssetManager(cfg, act->assetManager); g_dpi = AConfiguration_getDensity(cfg);
      AConfiguration_getLanguage(cfg, lang); AConfiguration_getCountry(cfg, country); AConfiguration_delete(cfg); }
    act->callbacks->onNativeWindowCreated = on_window_created; act->callbacks->onNativeWindowDestroyed = on_window_destroyed;
    act->callbacks->onNativeWindowResized = on_window_resized;
    act->callbacks->onInputQueueCreated = on_queue_created; act->callbacks->onInputQueueDestroyed = on_queue_destroyed;
    act->callbacks->onPause = on_pause; act->callbacks->onResume = on_resume; act->callbacks->onDestroy = on_destroy;
    ANativeActivity_setWindowFlags(act, AWINDOW_FLAG_KEEP_SCREEN_ON | AWINDOW_FLAG_FULLSCREEN, 0);
    hide_system_bars(act);
    static int started; if (started++) return;   // a second onCreate (configuration change) keeps the running game
    app_files_root(act);
    char p[700];
    snprintf(p, sizeof p, "%s/log.txt", g_root); char prev[720]; snprintf(prev, sizeof prev, "%s/log.prev.txt", g_root); rename(p, prev);
    if (!freopen(p, "w", stderr)) __android_log_print(ANDROID_LOG_ERROR, "dmhost", "cannot write %s", p);
    setvbuf(stderr, NULL, _IOLBF, 0);
    setenv("DM_ROOT", g_root, 1);
    snprintf(p, sizeof p, "%s/RomFS", g_root); setenv("DM_ROMFS", p, 0);
    snprintf(p, sizeof p, "%s/save", act->internalDataPath); mkdir(p, 0700); setenv("DM_SAVE", p, 0);
    snprintf(p, sizeof p, "%s/temp", act->internalDataPath); mkdir(p, 0700); setenv("DM_TEMP", p, 0);
    snprintf(p, sizeof p, "%s/shaders.dmsv", g_root); setenv("DM_VK_SHADERS", p, 0);
    snprintf(p, sizeof p, "%s/env.txt", g_root); env_file(p);   // DM_TOOL_BOOT (main.c) reads here too: the app and adb-shell boots share it
    { const char *has = getenv("DM_LANGS"); char code[16];   // the game's languages, in the pack when nobody chose one for the port (porter/datapack.py): then the device's, if it is one of them
      if (has && pick_language(has, lang, country, code, sizeof code)) { setenv("DM_LANG", code, 1); LOG("the game starts in the device's language: %s", code); } }
#ifdef DM_GUEST_VULKAN
    g_game_rate = 1;
#else
    const char *rate_menu = getenv("DM_FRAME_RATE_MENU");
    g_game_rate = rate_menu && !strcmp(rate_menu, "game");
#endif
    if (!android_save_transfer(act->internalDataPath)) _exit(EXIT_FAILURE);
#ifdef DM_RELEASE
    unsetenv("DM_CTL");   // a release build takes no remote key presses (the control file is a development tool)
#endif
    settings_load(); dm_haptics_android_start(act, atomic_load(&g_set_rumble));
    if (!g_game_rate) { int r = atomic_load(&g_set_rate60); int nvn_present_get_display(void);
      if (r >= 0) { apply_frame_rate_choice(r); LOG("[menu] the saved frame rate choice applies: %d fps", r ? 60 : 30); }        // settings.txt
      else atomic_store(&g_set_rate60, nvn_present_get_display()); }   // no choice yet: the menu shows what the profile decided (60 for a display-interval port)
    { pthread_t w; if (!pthread_create(&w, NULL, pad_watch, act->vm)) pthread_detach(w); }
    LOG("NX2A host on Android: files %s, saves %s", g_root, act->internalDataPath);
    storage_keepawake_start();
    pthread_t t; pthread_create(&t, NULL, input_thread, NULL); pthread_detach(t);
    // The game's main thread: a 16 MB stack mapped here and handed over whole (pthread_attr_setstack), so the range pthread_getattr_np reports, which
    // svcQueryMemory gives the game as its main thread stack (hle_svc.c), is exactly mapped memory: IL2CPP's garbage collector scans that range from
    // its bottom, and with bionic's own stack the bottom of the reported range was not readable (SIGSEGV at main+0x2a59b4). A guard page sits below it.
    size_t ssz = 16 << 20, guard = 64 << 10;
    uint8_t *stk = mmap(NULL, ssz + guard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    pthread_attr_t at; pthread_attr_init(&at);
    if (stk != MAP_FAILED) { mprotect(stk, guard, PROT_NONE); pthread_attr_setstack(&at, stk + guard, ssz); } else pthread_attr_setstacksize(&at, ssz);
    if (pthread_create(&t, &at, host_thread, NULL)) LOG("[RED] cannot start the host thread"); else pthread_detach(t);
    pthread_attr_destroy(&at);
}
