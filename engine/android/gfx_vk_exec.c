#include "../gfx/tex/nvn_deswizzle.h"
// Android port, Vulkan backend: the command replay (mtl_exec, see gfx_vk.h and nvn_obj.h's record format).
// State records update a shadow of the NVN state; a draw or dispatch turns it into a pipeline (cached by everything that shapes it), descriptor sets (one per
// stage, filled from the shader's reflection: uniform slots, the shader's c1, the driver's c0 / c2 segments, textures and samplers by handle, images, storage
// buffers) and the draw. Render passes open lazily at the first draw or clear after SetRenderTargets and close before anything that is not drawing.
// Version 1 orders everything with whole-pipeline barriers around passes, copies and dispatches.
#include "gfx_vk.h"
#include "nvn_hmap.h"
#include "dmsh_abi.h"
#include <CommonCrypto/CommonDigest.h>
#include <errno.h>
#include <math.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>


void vk_shader_c1(vkshader_t *s, VkBuffer *buf, VkDeviceSize *off, VkDeviceSize *len);
void vk_sub_update(uint64_t dst, const void *data, uint64_t n);
int vk_gpu_pending(uint64_t a, uint64_t n);   // gfx_vk_core.c: a GPU write to that range may not have completed (its result is not in guest memory yet)
int prog_key(const prog_t *p, unsigned st, uint8_t key[8]);
extern uint64_t g_cmd_gen;

// ---------------- NVN state shadow ----------------
static struct {
    const prog_t *prog; vkshader_t *sh[8]; uint64_t declared_sh[8]; int prog_ok; uint32_t prog_mask, failed_sh;   // declared_sh also retains unavailable stages for diagnostics
    p_bind_buf ubo[8][16], ssbo[8][16];
    uint8_t push[DMSH_PUSH_BANKS][2][DMSH_PUSH_SIZE];   // bank, graphics/compute
    uint64_t tex[8][256], samp[8][128], img[8][32];
    blend_st blend[8]; color_st color; chmask_st chmask; ms_st ms; poly_st poly; ds_st ds;
    uint32_t vattr[16]; vs_st vstream[16]; NVNbufferRange vbuf[16];
    float vp[16][4]; float dnear, dfar; p_scissor sc; int sc_set; uint8_t vp_sw[16][4];   // vp_sw: viewport swizzles XOR the identity (p_vp_swizzle)
    const dpool_t *tex_pool,*samp_pool;int tex_base,samp_base;
    int sref[2], smask[2], swmask[2];
    p_poly_offset pofs; float blendc[4], alpha_ref; int depth_clamp, rast_discard, prim_restart, patch_size;
    tex_t rt_col[8], rt_dep; view_t rt_cview[8], rt_dview; uint8_t rt_has_col[8], rt_has_cview[8], rt_has_dep, rt_has_dview; int rt_n; uint32_t rt_bad[8];   // rt_bad: the first word of a colour slot that is not a texture object (traces)
    int rt_set, rt_bad_dep;
    int64_t row_stride, image_stride;
    // the open render pass
    int pass_open; uint32_t pass_w, pass_h; VkFormat cfmt[8], dfmt; VkImageAspectFlags daspect; uint32_t samples; int ncol;
    VkPipeline bound_pipe; int rp_pass;   // rp_pass: the open pass began with vkCmdBeginRenderPass
} S;
static p_tf_bind g_tf[4]; static uint64_t g_tf_off[4]; static int g_tf_on, g_tf_in_pass; static uint32_t g_tf_verts;   // transform feedback: buffers, bytes written into each, capture on, a capture in the open pass (xfb_begin), vertices captured since Begin
static int g_depth_zero = 1, g_lower_left;
void mtl_set_depth_zero(int on) { g_depth_zero = on; }
void mtl_set_origin_lower_left(int on) { g_lower_left = on; }
int mtl_origin_lower_left(void) { return g_lower_left; }
// NVN's upper-left mode has clip space y up (as Metal and D3D): it is drawn with a flipped viewport over the same top-left rectangle, lower-left mode without
// one; the scissor is then never flipped and the winding follows nvn_mtl.m's. Drawn the other way, every blit flipped the picture (NEO docked: upside down)
// and the winding had to be inverted. DM_VK_FLIPY=0 brings the old way back
#include <dlfcn.h>
static int g_flipy;
static void state_reset(void) {
    memset(&S, 0, sizeof S);
    S.patch_size = 3;
    S.dnear = 0; S.dfar = 1;
    S.chmask.mask = 0xffffffffu;
    S.color.logic_op = 3;
    S.poly.front = 1; S.poly.mode = 2;
    S.ds.dw = 1; S.ds.df = 2; S.ds.sf_f = S.ds.sf_b = 8; S.ds.fail_f = S.ds.zfail_f = S.ds.zpass_f = S.ds.fail_b = S.ds.zfail_b = S.ds.zpass_b = 1;
    S.smask[0] = S.smask[1] = S.swmask[0] = S.swmask[1] = 0xff;
    for (int i = 0; i < 8; i++) { S.blend[i].target = i; S.blend[i].src_rgb = S.blend[i].src_a = 2; S.blend[i].dst_rgb = S.blend[i].dst_a = 1; S.blend[i].eq_rgb = S.blend[i].eq_a = 1; }
}
static void prewarm_start(void);
static uint64_t g_set_epoch = 1;   // the submission the descriptor set cache belongs to (stage_set)
static int32_t g_pass_bb[4];   // bounding box of the scissors the open pass's draws used (x0 y0 x1 y1)
// The overlay's SCENE line: the area really drawn by the frame's largest pass with colour and depth. A game that scales its 3D picture (Mario Kart World: a 1440x810
// setting, 932x524 drawn) still hands over a full-size image, so BUFFER / CROP cannot show it.
uint32_t g_scene_size[2]; static uint32_t g_scene_next[2]; static uint64_t g_scene_draws;
void vk_scene_frame(void) {
    static uint32_t frame, said; frame++;   // the changes in the log too, the first 2000 of them
    if (memcmp(g_scene_size, g_scene_next, sizeof g_scene_size) && said < 2000) { said++; VKLOG("scene %ux%u from present %u (%llu draws x pixels)", g_scene_next[0], g_scene_next[1], frame, (unsigned long long)g_scene_draws); }
    memcpy(g_scene_size, g_scene_next, sizeof g_scene_size); memset(g_scene_next, 0, sizeof g_scene_next); g_scene_draws = 0; }
static int g_cb_draws;   // draws in the command buffer being recorded (vk_cmd_split after DM_VK_CB_DRAWS draws, 0 = never)
static int g_psplit, g_psplit_depth, g_psplit_now, g_ord_parts, g_setsplit;   // DM_VK_PASS_SPLIT / _DEPTH (prepare_draw); g_psplit_now: the pass being begun goes on with the one just ended (begin_pass cuts before it);
                                                                    // g_ord_parts: ordinary DM_VK_CB_DRAWS cuts in this submission, kept to the old 15 (MAIN_CBS was 16): the extra parts are for pass splits
static int g_var_now;   // the bisection's change for the draw being recorded (see g_bis_var)
static int g_tracing;   // the draw being recorded is the one the bisection found (its descriptors are logged)
// replay counters, printed by gfx_vk_present.c every 600 presents (draws done and skipped by reason, passes, clears folded into load ops, dispatches)
struct { uint64_t draws, skip_prog, skip_rt, skip_pipe, passes, folded, dispatches, pipes_built, rt_kept, ns_exec, ns_desc, ns_pipe, max_pass_draws, skip_cs; } g_vkst; static uint64_t g_pass_draws;   // ns_*: time in the replay, its descriptor sets, its pipeline keys and lookups
static inline uint64_t tnow(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
// The per-draw timers (about 10 a draw, ~3,000 draws a frame): the arm64 counter register read directly, a few ns against clock_gettime's ~20-40, in ns
static inline uint64_t tick(void) {
#if defined(__aarch64__)
    static uint64_t q; if (!q) { uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); q = (1000000000ull << 32) / f; }
    uint64_t c; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c)); return (uint64_t)(((unsigned __int128)c * q) >> 32);
#else
    return tnow();
#endif
}

// Opt-in elapsed replay diagnostics. Wait time contains real GPU work as well
// as serialization; it must not simply be subtracted from frame time.
typedef struct { uint64_t mesh, pixel, calls, gpu, rejected, zero, groups, land_ns, wait_ns, draw_ns; uint32_t w, h; } mesh_indirect_stat;
static mesh_indirect_stat g_mi_stats[128]; static unsigned g_mi_n;
static pthread_mutex_t g_mi_mu=PTHREAD_MUTEX_INITIALIZER;
static int mesh_indirect_metrics(void) {
    static int on=-1;if(on<0){const char *e=getenv("DM_VK_INDIRECT_METRICS");on=e&&atoi(e);}return on;
}
void vk_mesh_indirect_report(void) {
    if(!mesh_indirect_metrics())return;
    void vk_mesh_batch_report(void);vk_mesh_batch_report();
    mesh_indirect_stat snapshot[128];pthread_mutex_lock(&g_mi_mu);unsigned count=g_mi_n;
    memcpy(snapshot,g_mi_stats,count*sizeof *snapshot);memset(g_mi_stats,0,sizeof g_mi_stats);g_mi_n=0;pthread_mutex_unlock(&g_mi_mu);
    mesh_indirect_stat total={0};for(unsigned i=0;i<count;i++){mesh_indirect_stat *s=&snapshot[i];total.calls+=s->calls;total.gpu+=s->gpu;total.rejected+=s->rejected;total.zero+=s->zero;total.groups+=s->groups;total.land_ns+=s->land_ns;total.wait_ns+=s->wait_ns;total.draw_ns+=s->draw_ns;}
    VKLOG("mesh indirect total: calls=%llu gpu=%llu rejected=%llu readback_zero=%llu readback_groups=%llu land_ms=%.3f wait_ms=%.3f draw_replay_ms=%.3f",
        (unsigned long long)total.calls,(unsigned long long)total.gpu,(unsigned long long)total.rejected,(unsigned long long)total.zero,(unsigned long long)total.groups,total.land_ns/1e6,total.wait_ns/1e6,total.draw_ns/1e6);
    unsigned indices[128];for(unsigned i=0;i<count;i++)indices[i]=i;
    for(unsigned i=0;i<count;i++)for(unsigned j=i+1;j<count;j++)
        if(snapshot[indices[j]].wait_ns>snapshot[indices[i]].wait_ns){unsigned t=indices[i];indices[i]=indices[j];indices[j]=t;}
    for(unsigned i=0;i<count && i<12;i++){
        mesh_indirect_stat *s=&snapshot[indices[i]];
        VKLOG("mesh indirect elapsed: mesh=%016llx pixel=%016llx bound-size=%ux%u calls=%llu gpu=%llu rejected=%llu readback_zero=%llu readback_groups=%llu land_ms=%.3f wait_ms=%.3f draw_replay_ms=%.3f",
            (unsigned long long)s->mesh,(unsigned long long)s->pixel,s->w,s->h,
            (unsigned long long)s->calls,(unsigned long long)s->gpu,(unsigned long long)s->rejected,(unsigned long long)s->zero,(unsigned long long)s->groups,s->land_ns/1e6,s->wait_ns/1e6,s->draw_ns/1e6);
    }
}
static void mesh_indirect_add(const mesh_indirect_stat *s) {
    pthread_mutex_lock(&g_mi_mu);unsigned i;
    for(i=0;i<g_mi_n;i++)if(g_mi_stats[i].mesh==s->mesh && g_mi_stats[i].pixel==s->pixel && g_mi_stats[i].w==s->w && g_mi_stats[i].h==s->h)break;
    if(i==g_mi_n && i<128){g_mi_stats[i]=*s;g_mi_n++;}
    else if(i<128){mesh_indirect_stat *t=&g_mi_stats[i];t->calls+=s->calls;t->gpu+=s->gpu;t->rejected+=s->rejected;t->zero+=s->zero;t->groups+=s->groups;t->land_ns+=s->land_ns;t->wait_ns+=s->wait_ns;t->draw_ns+=s->draw_ns;}
    pthread_mutex_unlock(&g_mi_mu);
}
// Measurement switches, read again at every submission so DM_CTL "env" lines change them while the game runs (never for normal play: they draw wrong):
// DM_VK_X_NOBAR=1 no barrier before a pass, DM_VK_X_DEPTH=1 depth neither loaded nor stored, DM_VK_X_COLOR=1 colour not loaded unless cleared
static int g_x_nobar, g_x_depth, g_x_color, g_x_cbdraws, g_x_tracepass = -1, g_sub_pass;   // DM_VK_TRACE_PASS=n: log every draw of the submission's pass n (once)
static int g_depth_render_area;
static struct { unsigned width, height, divisor; unsigned long long vs, fs; } g_pass_scissor_probe;
static int g_x_listpasses, g_shbar_ends;
static int g_x_keep_dup_col;   // diagnostic A/B: attach identical colour views to each of their slots
uint64_t vk_replay_ns(void) { return g_vkst.ns_exec; }   // the replay time so far (gfx_vk_present.c: a frame's cost for the adaptive rate)
// flicker experiments (DM_CTL env lines, read every submission): DM_VK_X_NOSETC no descriptor set reuse, DM_VK_X_NODRVC no driver segment reuse, DM_VK_X_LANDCUT deferred
// uniform updates land at each cut, DM_VK_X_NOKEEP no pass kept for the same targets, DM_VK_X_NOSHC no shadow reuse
static int g_atest = 1;  // DM_VK_ATEST (live): the alpha test (pipeline key atest)
static int g_fdz = 1;  // DM_VK_FDZ (live): fragment-depth variants for draws on depth written by fragment shaders (pipeline key fdz)
enum { LRZ_LOAD = 1, LRZ_SWITCH = 2, LRZ_CUT = 4, LRZ_CLEAR = 8, LRZ_ALL = 15 };
static int g_x_nosetc, g_x_nodrvc, g_x_landcut, g_x_nokeep, g_x_nobc, g_x_cutany, g_lrz_touch_mask, g_xfb_on = 1, g_x_nogs, g_spv_alt; int g_x_noshc;   // g_xfb_on: DM_VK_XFB=0 captures no transform feedback (A/B)
// DM_VK_X_CSBAR (live, a cost measurement): the full barrier before and after every compute dispatch. 1: the one after names the compute stage as its source, which
// promises the same (the one before has covered everything earlier); 2: none after, may draw wrong; 3: none before either, draws wrong. Measured on the Adreno 840 with
// Stellar Blade, whose first fight has 415 dispatches a scene (18 of the GPU's 34 ms), 300 of them of one work group: such a dispatch takes 23 µs with 0, 1 and 2 and
// 21 with 3 (the still beach, each setting twice in turn, and the fight), and the scene rate stays inside its run-to-run spread. The barriers are 2 µs of a dispatch
// there and the rest is the driver's own: nothing to gain from them
static int g_x_csbar;
static int g_x_zalways;   // DM_VK_X_ZALWAYS=1 (live, draws wrong): depth-tested draws pass the test always; geometry that comes back was submitted and rejected by depth
static int g_x_clamp;     // DM_VK_X_CLAMP=1 (live, A/B): depth clamp on for every draw; geometry that comes back was submitted and clipped at the near or far plane
static int g_x_clearpass = -1;   // DM_VK_X_CLEARPASS=P (live, A/B): the submission's pass P starts with its colour targets cleared to 0, so a pass dump shows only this frame's draws (bisect with DM_VK_X_SKIPVS)
static int g_x_nosetmemo, g_x_setverify;   // DM_VK_X_NOSETMEMO=1 (live, A/B): no per-stage set memo; DM_VK_X_SETVERIFY=1 samples 1/64 hits, =2 checks every hit
static int g_desc_profile, g_setmemo_used_bindings, g_drv_c2_reuse;
static int g_lazy_sparse;
static int g_op_profile;
static uint64_t g_op_time[OP_COUNT_], g_op_peak[OP_COUNT_];
extern uint64_t g_pkg_n, g_pkg_bytes, g_pkg_ns;
static struct {
    uint64_t desc, pipe, pkg_n, pkg_bytes, pkg_ns;
    uint64_t inputs, vertex, index;
} g_replay_sample;
static int g_index_replay;
static int g_index_rebase, g_index_bind_stats;
static uint64_t g_spv_alt_vs[8], g_spv_alt_fs[8], g_spv_alt_cs[8];
static unsigned g_spv_alt_vs_count, g_spv_alt_fs_count, g_spv_alt_fs_variant, g_spv_alt_cs_count;
static unsigned g_spv_alt_cs_reported[8];
static uint64_t g_x_setverify_shader, g_x_setverify_target_checks;   // DM_VK_X_SETVERIFY_SHADER=<hex>: verify every hit for this shader
static int g_rd_touch = 1, g_x_rdkeep, g_x_nskipvs; static uint64_t g_x_skipvs[8];   // DM_VK_RD_TOUCH, DM_VK_X_RDKEEP, DM_VK_X_SKIPVS (see prepare_draw)
static char g_x_tracesize[40], g_x_traceframe[40]; static int g_x_traceframe_on;
// Live, deliberately wrong-picture GPU diagnostic: replace active atlas
// bindings with valid dummy dense descriptors. No sparse-to-dense allocation.
// DM_VK_ATLAS_MUTE=stage:shader-key-hex:binding or all.
static int g_atlas_mute_stage = -1, g_atlas_mute_binding = -1;
static int g_atlas_mute_all;
static uint64_t g_atlas_mute_shader, g_atlas_census_shader;
static uint8_t g_atlas_census_seen[8][64][2];   // DM_VK_ATLAS_CENSUS_SHADER=<shader key, hex>; dense/atlas once per binding
// DM_VK_WATCH=<pool offset, hex>[#n] (live): log the next n (20) uses of images at that offset of their pool (attachment, sampled, copy), with the pass and present
// numbers, to find what fills a texture a pass reads
static long long g_watch_off = -1; static int g_watch_n; extern uint64_t g_tex_frame;
// DM_VK_X_EVERY=N/<key>[,<key>...] (live, up to 8 keys; a picture-quality trade): a render pass whose first draw has one of these vertex or mesh shaders,
// and a dispatch of one of these compute programs, runs in 1 frame of N. In the other frames the pass is left out whole, its folded clear too, so its
// targets keep their last picture (Ocarina of Time's environment cube faces, its atmosphere volumes). The frames that run are a hash of the present
// count, the same for every key, so a chain of dispatches runs together and a game that cycles faces at a fixed rate still gets each one updated.
static int g_x_every, g_x_neveryk, g_every_pass; static uint64_t g_x_everyk[8];
static int every_skip(uint64_t key) {
    for (int i = 0; i < g_x_neveryk; i++) if (key == g_x_everyk[i]) {
        uint64_t h = g_tex_frame * 0x9E3779B97F4A7C15ull; h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull; h ^= h >> 32; return h % (unsigned)g_x_every != 0; }
    return 0;
}
// DM_VK_UBO_LOG=<shader key, hex>[#n] (live): log the next n (40) uniform buffers that shader reads (present, stage, register, address, a hash and the first 16 words)
static uint64_t g_ubolog_key; static int g_ubolog_n;
// DM_VK_TRACE_CS=<key hex>[#n] (live): trace descriptors for the next n
// dispatches of one compute program, including programs missing from the bundle.
// DM_VK_TRACE_CS_INPUTS=1 saves the descriptor registry and up to 4 KiB of
// each bound uniform buffer before the dispatch. This can synchronize the GPU.
static uint64_t g_cstrace_key; static int g_cstrace_n;
// DM_VK_UBO_DUMP with DM_VK_UBO_LOG: what else the logged shader's draws read, as files beside the uniform buffers' (CPU view at replay): each buffer texture, the
// index data and each vertex stream's vertices. With them a draw's vertex positions can be worked out off the device (a cloth-simulated mesh that lands beside its mesh)
static void ubo_dump_bytes(uint64_t key, const char *what, const void *p, uint64_t n) {
    const char *root = getenv("DM_ROOT"); static unsigned sequence; char path[1024]; if (!root || !p || !n || !getenv("DM_VK_UBO_DUMP")) return;
    snprintf(path, sizeof path, "%s/ubo_%016llx_%llu_x%u_%s.bin", root, (unsigned long long)key, (unsigned long long)g_tex_frame, sequence++, what);
    FILE *file = fopen(path, "wb"); if (file) { fwrite(p, 1, (size_t)n, file); fclose(file); VKLOG("ubo bytes: %s", path); }
}
static void ubo_log(const vkshader_t *s, int st, int reg, uint64_t a, uint64_t n) {
    if (!g_ubolog_key || s->key != g_ubolog_key || g_ubolog_n <= 0) return;
    g_ubolog_n--; uint8_t buf[4096]; if (n > sizeof buf) n = sizeof buf; void vk_ubd_read(uint64_t a, uint64_t n, uint8_t *dst); vk_ubd_read(a, n, buf);
    if (getenv("DM_VK_UBO_DUMP")) {
        const char *root = getenv("DM_ROOT"); static unsigned sequence;
        if (root) { char path[1024]; snprintf(path,sizeof path,"%s/ubo_%016llx_%llu_%u_s%d_r%d.bin",root,
            (unsigned long long)s->key,(unsigned long long)g_tex_frame,sequence++,st,reg);
            FILE *file=fopen(path,"wb");if(file){fwrite(buf,1,(size_t)n,file);fclose(file);VKLOG("ubo bytes: %s",path);} }
    }
    uint64_t h = 1469598103934665603ull; for (uint64_t i = 0; i < n; i++) h = (h ^ buf[i]) * 1099511628211ull; float f[16] = {0}; memcpy(f, buf, n < 64 ? n : 64);
    char t[4096]; int k = 0; uint32_t nw = (uint32_t)(n < 512 ? n : 512) / 4; (void)f;   // every word up to 512 bytes, as floats
    for (uint32_t i = 0; i < nw && k < (int)sizeof t - 24; i++) { float v; memcpy(&v, buf + 4 * i, 4); k += snprintf(t + k, sizeof t - k, "%s%g", i ? (i % 4 ? " " : " | ") : "", v); }
    if (st == 0 && reg == 0 && S.vbuf[0].address) {   // the vertex stream 0 the draw reads, hashed the same way (CPU view at replay)
        uint64_t vn = S.vbuf[0].size > sizeof buf ? sizeof buf : S.vbuf[0].size, vh = 1469598103934665603ull; memcpy(buf, (const void *)(uintptr_t)S.vbuf[0].address, vn);
        for (uint64_t i = 0; i < vn; i++) vh = (vh ^ buf[i]) * 1099511628211ull;
        float v[6] = {0}; memcpy(v, buf, vn < 24 ? vn : 24);
        if (S.rt_has_dep) VKLOG("ubo: present %llu pass %d depth target pool %#llx+%#llx serial %llu; depth test %d func %d", (unsigned long long)g_tex_frame, g_sub_pass - 1,
                                (unsigned long long)(uintptr_t)S.rt_dep.pool, (unsigned long long)S.rt_dep.off, (unsigned long long)S.rt_dep.serial, S.ds.dt, S.ds.df);
        VKLOG("ubo: present %llu vertex stream 0 %#llx +%llu hash %016llx: %g %g %g %g %g %g", (unsigned long long)g_tex_frame, (unsigned long long)S.vbuf[0].address, (unsigned long long)S.vbuf[0].size,
              (unsigned long long)vh, v[0], v[1], v[2], v[3], v[4], v[5]);
        void vk_ubd_read(uint64_t a, uint64_t n, uint8_t *dst); vk_ubd_read(a, n, buf); }
    VKLOG("ubo: present %llu pass %d stage %d c%d %#llx +%llu hash %016llx: %s", (unsigned long long)g_tex_frame, g_sub_pass - 1, st, reg, (unsigned long long)a, (unsigned long long)n, (unsigned long long)h, t);
}
// DM_VK_TEXDUMP=<pool hex>+<offset hex> or <width>x<height> (read when a pass dump starts): during the dump, the first matching sampled image is blitted (level 0, up to 6 layers)
// into RGBA16F images and dumped with the passes, so a compressed texture (BC6H cube maps...) can be looked at decoded by the GPU
static long long g_td_off = -1; static unsigned long long g_td_pool; static vkimg_t *g_td_im; static int g_td_done;
static unsigned g_td_width, g_td_height;
// DM_VK_TEXRAW: an image's level 0 exactly as the GPU holds it (compressed blocks and all), so it can be compared with the bytes the game handed the copy.
// The blit path above cannot read a BC image (BLIT_SRC is not offered for them), and this is the only way to tell a wrong upload from a wrong binding
static struct { VkBuffer b; VkDeviceMemory m; void *p; VkDeviceSize n; uint32_t w, h; uint64_t serial, fence; int busy; } g_tr;
void vk_texraw_dump(vkimg_t *im, uint64_t serial) {
    const char *e = getenv("DM_VK_TEXRAW");
    if (!e || g_tr.busy || !im || !(im->aspect & VK_IMAGE_ASPECT_COLOR_BIT) || im->levels < 1 || im->samples > 1) return;
    if (strcasecmp(e, "all") && strtoull(e, NULL, 10) != serial) return;
    const vkfmt_t *f = vk_fmt(im->nvn_format); if (!f || !f->bpb) return;
    unsigned bw = f->bw ? f->bw : 1, bh = f->bh ? f->bh : 1;
    VkDeviceSize n = (VkDeviceSize)f->bpb * ((im->w + bw - 1) / bw) * ((im->h + bh - 1) / bh);
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, n, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &g_tr.b)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, g_tr.b, &rq);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0)};
    VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &g_tr.m)); VKCHK(vkBindBufferMemory(V.dev, g_tr.b, g_tr.m, 0)); VKCHK(vkMapMemory(V.dev, g_tr.m, 0, VK_WHOLE_SIZE, 0, &g_tr.p));
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {im->w, im->h, 1}};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, g_tr.b, 1, &c); vk_img_barrier_all(cb);
    g_tr.n = n; g_tr.w = im->w; g_tr.h = im->h; g_tr.serial = serial; g_tr.fence = mtl_last_fence() + 1; g_tr.busy = 1;
    VKLOG("[vk] texraw: serial %llu %ux%u nvn format %#x level 0, %llu bytes pending", (unsigned long long)serial, im->w, im->h, im->nvn_format, (unsigned long long)n);
}
static void texraw_write(uint64_t done_fence) {   // gfx_vk_present.c's poll, every present
    if (!g_tr.busy || done_fence < g_tr.fence) return;
    g_tr.busy = 0;
    char path[1024]; const char *root = getenv("DM_ROOT");
    snprintf(path, sizeof path, "%s/tex_%llu.raw", root ? root : ".", (unsigned long long)g_tr.serial);
    FILE *f = fopen(path, "wb"); if (f) { fwrite(g_tr.p, 1, g_tr.n, f); fclose(f);
        VKLOG("[vk] texraw: serial %llu %ux%u → %s (%llu bytes as the GPU holds them)", (unsigned long long)g_tr.serial, g_tr.w, g_tr.h, path, (unsigned long long)g_tr.n); }
    vkDestroyBuffer(V.dev, g_tr.b, NULL); vk_memory_free(V.dev, g_tr.m, NULL); g_tr.b = VK_NULL_HANDLE;
}
void vk_texdump_note(vkimg_t *im) {
    if (g_td_off >= 0 && !g_td_done && !g_td_im && im &&
        (g_td_width ? im->w == g_td_width && im->h == g_td_height : im->off == g_td_off && im->pool == g_td_pool)) g_td_im = im;
}
void vk_watch(const vkimg_t *im, const char *what) {
    if (g_watch_off < 0 || !im || im->off != g_watch_off || g_watch_n <= 0) return;
    g_watch_n--; VKLOG("watch: present %llu pass %d (%ux%u): %s %ux%u fmt %d pool %#llx+%#llx (image %p, nvn flags %#x, %d overlapping)", (unsigned long long)g_tex_frame, g_sub_pass - 1, S.pass_w, S.pass_h, what, im->w, im->h, im->fmt,
                       (unsigned long long)im->pool, (unsigned long long)im->off, (const void *)im, im->flags, im->novl);
}
static int g_mesh_trace_writers;
static uint64_t g_mesh_trace_raw_key;
static uint64_t g_mesh_trace_binding_key, g_mesh_trace_binding_start;
enum { MESH_ISOLATE_OFF, MESH_ISOLATE_CAPTURE, MESH_ISOLATE_DRAW, MESH_ISOLATE_DISCARD };
static int g_mesh_isolate;
// Per-draw diagnostics read their switches here, once a submission, not with getenv on every draw: OoT's late walk spent ~3% of its replay in those lookups.
static int g_x_draw_debug, g_x_recipe_keys, g_index_batch_census;
static int g_snap_proven, g_x_racewatch, g_rw_cases;   // DM_VK_X_RACEWATCH (gfx_vk_racewatch.inc)
static void rw_note(int kind, int st, int reg, uint64_t a, uint64_t n);
static void pixel_history_read(void);
static unsigned spv_alt_keys(const char *q, uint64_t keys[8]) {
    unsigned count = 0;
    while (q && *q && count < 8) {
        char *end;
        uint64_t key = strtoull(q, &end, 16);
        if (end == q || (*end && *end != ',')) break;
        if (key) keys[count++] = key;
        q = *end ? end + 1 : end;
    }
    return count;
}
static void spv_alt_cs_read(void) {
    uint64_t keys[8];
    unsigned count = spv_alt_keys(getenv("DM_VK_SPV_ALT_CS"), keys);
    if (count == g_spv_alt_cs_count && !memcmp(g_spv_alt_cs, keys, count * sizeof keys[0])) return;
    memcpy(g_spv_alt_cs, keys, count * sizeof keys[0]);
    g_spv_alt_cs_count = count;
    memset(g_spv_alt_cs_reported, 0, sizeof g_spv_alt_cs_reported);
    VKLOG("scoped compute alternatives: %u selected shader keys", count);
}
static void x_read(void) { const char *c = getenv("DM_VK_CB_DRAWS"); g_x_cbdraws = c ? atoi(c) : 128; g_sub_pass = 0;
    const char *depth_area = getenv("DM_VK_DEPTH_RENDER_AREA");
    g_depth_render_area = depth_area && atoi(depth_area);
    const char *probe = getenv("DM_VK_X_PASS_SCISSOR");
    g_pass_scissor_probe.divisor = 0;
    if (probe) {
        unsigned divisor;
        char trailing;
        if (sscanf(probe, "%ux%u:%llx:%llx:%u%c", &g_pass_scissor_probe.width, &g_pass_scissor_probe.height,
                   &g_pass_scissor_probe.vs, &g_pass_scissor_probe.fs, &divisor, &trailing) == 5 &&
            g_pass_scissor_probe.width && g_pass_scissor_probe.height && g_pass_scissor_probe.vs &&
            g_pass_scissor_probe.fs && divisor >= 2 && divisor <= 8)
            g_pass_scissor_probe.divisor = divisor;
    }
    pixel_history_read();
    g_x_draw_debug = getenv("DM_VK_MISSING_DRAWS") || getenv("DM_VK_CAPTURE_MISSING") || getenv("DM_VK_CAPTURE_DRAW");
    { const char *batch = getenv("DM_VK_INDEX_BATCH_CENSUS"); g_index_batch_census = batch && atoi(batch); }
    { const char *replay = getenv("DM_VK_INDEX_REPLAY"); g_index_replay = replay ? atoi(replay) : 0; }
    { const char *rebase = getenv("DM_VK_INDEX_REBASE"); g_index_rebase = rebase && atoi(rebase); }
    { const char *stats = getenv("DM_VK_INDEX_BIND_STATS"); g_index_bind_stats = stats && atoi(stats); }
    g_spv_alt_vs_count = spv_alt_keys(getenv("DM_VK_SPV_ALT_VS"), g_spv_alt_vs);
    g_spv_alt_fs_count = spv_alt_keys(getenv("DM_VK_SPV_ALT_FS"), g_spv_alt_fs);
    spv_alt_cs_read();
    g_spv_alt_fs_variant = 0;
    const char *fs_variant = getenv("DM_VK_SPV_ALT_FS_VARIANT");
    if (fs_variant && *fs_variant) {
        char *end;
        unsigned long id = strtoul(fs_variant, &end, 10);
        if (!*end && id <= 16) g_spv_alt_fs_variant = (unsigned)id;
    }
    { const char *r = getenv("DM_VK_PIPELINE_RECIPE_KEYS"); g_x_recipe_keys = r && *r; }
    { const char *m = getenv("DM_VK_TRACE_MESH_WRITERS"); g_mesh_trace_writers = m && atoi(m);
      const char *r = getenv("DM_VK_TRACE_MESH_RAW"); g_mesh_trace_raw_key = r ? strtoull(r, NULL, 16) : 0; }
    { const char *b = getenv("DM_VK_TRACE_MESH_BINDINGS"), *start = b ? strchr(b, '#') : NULL;
      g_mesh_trace_binding_key = b ? strtoull(b, NULL, 16) : 0;
      g_mesh_trace_binding_start = start ? strtoull(start + 1, NULL, 10) : 0; }
    { const char *w = getenv("DM_VK_TRACE_CS"); static char last[64];
      if (!w || !*w || !strcmp(w, "0")) g_cstrace_key = 0;
      else if (strcmp(w, last)) { g_cstrace_key = strtoull(w, NULL, 16); const char *h = strchr(w, '#'); g_cstrace_n = h ? atoi(h + 1) : 1; }
      snprintf(last, sizeof last, "%s", w ? w : ""); }
    const char *fy = getenv("DM_VK_FLIPY"); g_flipy = !(fy && !atoi(fy));   // on unless DM_VK_FLIPY=0
    if (g_x_listpasses) { g_x_listpasses = 0; setenv("DM_VK_TRACE_PASS", "-1", 1); }
    const char *tp = getenv("DM_VK_TRACE_PASS"); g_x_tracepass = tp ? atoi(tp) : -1;
    { const char *w = getenv("DM_VK_WATCH"); static char last[40]; if (!w || !*w || !strcmp(w, "0")) g_watch_off = -1;
      else if (strcmp(w, last)) { g_watch_off = strtoll(w, NULL, 16); const char *h = strchr(w, '#'); g_watch_n = h ? atoi(h + 1) : 20; }
      snprintf(last, sizeof last, "%s", w ? w : ""); }
    { const char *w = getenv("DM_VK_UBO_LOG"); static char last[40]; if (!w || !*w || !strcmp(w, "0")) g_ubolog_key = 0;
      else if (strcmp(w, last)) { g_ubolog_key = strtoull(w, NULL, 16); const char *h = strchr(w, '#'); g_ubolog_n = h ? atoi(h + 1) : 40; }
      snprintf(last, sizeof last, "%s", w ? w : ""); }
    if (g_x_traceframe_on) { g_x_traceframe_on = 0; setenv("DM_VK_TRACE_FRAME", "", 1); }   // one submission traced
    { const char *tf = getenv("DM_VK_TRACE_FRAME"); snprintf(g_x_traceframe, sizeof g_x_traceframe, "%s", tf && strcmp(tf, "0") ? tf : ""); }
    { const char *tz = getenv("DM_VK_TRACE_SIZE"); snprintf(g_x_tracesize, sizeof g_x_tracesize, "%s", tz ? tz : ""); } const char *e; g_x_nobar = (e = getenv("DM_VK_X_NOBAR")) && atoi(e); g_x_depth = (e = getenv("DM_VK_X_DEPTH")) && atoi(e); g_x_color = (e = getenv("DM_VK_X_COLOR")) && atoi(e);
    g_x_keep_dup_col = (e = getenv("DM_VK_X_KEEP_DUP_COL")) && atoi(e);
    g_x_nosetc = (e = getenv("DM_VK_X_NOSETC")) && atoi(e); g_x_nodrvc = (e = getenv("DM_VK_X_NODRVC")) && atoi(e); g_x_landcut = (e = getenv("DM_VK_X_LANDCUT")) && atoi(e);
    g_x_nokeep = (e = getenv("DM_VK_X_NOKEEP")) && atoi(e); g_x_nobc = (e = getenv("DM_VK_X_NOBC")) && atoi(e); g_x_noshc = (e = getenv("DM_VK_X_NOSHC")) && atoi(e); g_x_cutany = (e = getenv("DM_VK_X_CUTANY")) && atoi(e); g_x_nogs = (e = getenv("DM_VK_X_NOGS")) && atoi(e); g_spv_alt = (e = getenv("DM_VK_SPV_ALT")) && atoi(e); g_rd_touch = !((e = getenv("DM_VK_RD_TOUCH")) && !atoi(e));
    g_lrz_touch_mask = LRZ_ALL;
    if ((e = getenv("DM_VK_LRZ_TOUCH_MASK"))) {
        char *end;
        long mask = strtol(e, &end, 10);
        if (end != e && !*end && mask >= 0 && mask <= LRZ_ALL) g_lrz_touch_mask = (int)mask;
    }
    if ((e = getenv("DM_VK_LRZ_TOUCH")) && !atoi(e)) g_lrz_touch_mask = 0;
    g_atest = !((e = getenv("DM_VK_ATEST")) && !atoi(e));
    g_fdz = !((e = getenv("DM_VK_FDZ")) && !atoi(e)); g_xfb_on = !((e = getenv("DM_VK_XFB")) && !atoi(e));
    g_psplit = (e = getenv("DM_VK_PASS_SPLIT")) ? atoi(e) : 0; g_setsplit = (e = getenv("DM_VK_SETSPLIT")) && atoi(e); g_psplit_depth = (e = getenv("DM_VK_PASS_SPLIT_DEPTH")) && atoi(e);
    g_x_zalways = (e = getenv("DM_VK_X_ZALWAYS")) && atoi(e); g_x_clamp = (e = getenv("DM_VK_X_CLAMP")) && atoi(e); g_x_clearpass = (e = getenv("DM_VK_X_CLEARPASS")) && *e ? atoi(e) : -1;
    g_x_rdkeep = (e = getenv("DM_VK_X_RDKEEP")) && atoi(e); g_x_nosetmemo = (e = getenv("DM_VK_X_NOSETMEMO")) && atoi(e); g_x_setverify = (e = getenv("DM_VK_X_SETVERIFY")) && atoi(e);
    g_desc_profile = (e = getenv("DM_VK_DESC_PROFILE")) && atoi(e); g_shbar_ends = (e = getenv("DM_VK_SHADER_BARRIER_ENDS_PASS")) && atoi(e);
    g_x_csbar = (e = getenv("DM_VK_X_CSBAR")) ? atoi(e) : 0;
    g_setmemo_used_bindings = (e = getenv("DM_VK_SETMEMO_USED_BINDINGS")) && atoi(e);
    g_drv_c2_reuse = (e = getenv("DM_VK_DRV_C2_REUSE")) && atoi(e);
    g_lazy_sparse = (e = getenv("DM_VK_SPARSE_LAZY_CHECK")) && atoi(e);
    g_op_profile = (e = getenv("DM_VK_OP_PROFILE")) && atoi(e);
    if (g_op_profile) {
        memset(g_op_time, 0, sizeof g_op_time);
        memset(g_op_peak, 0, sizeof g_op_peak);
        g_replay_sample = (typeof(g_replay_sample)){
            .desc = g_vkst.ns_desc, .pipe = g_vkst.ns_pipe,
            .pkg_n = g_pkg_n, .pkg_bytes = g_pkg_bytes, .pkg_ns = g_pkg_ns,
        };
    }
    { extern int g_big_snap; g_big_snap = (e = getenv("DM_VK_BIG_SNAP")) && atoi(e); }
    { extern int g_ubo_snap; int v = (e = getenv("DM_VK_UBO_SNAP")) ? atoi(e) : 0; g_ubo_snap = v; g_snap_proven = v > 1; }   // 2: storage buffers only where the shader set proves they are read-only   // constant buffers as they are at the submit (gfx_vk_core.c vk_ubd_shadow)
    { extern int g_x_present_serial; g_x_present_serial = (e = getenv("DM_VK_X_PRESENT_SERIAL")) ? atoi(e) : 0; }   // bits: which of the presenting thread's waits are on (gfx_vk_core.c)
    { extern int g_x_ring; g_x_ring = (e = getenv("DM_VK_X_RING")) ? atoi(e) : 0; }   // gfx_vk_core.c
    // DM_VK_X_GMEM_NOWAIT=1 (Ocarina of Time's name) or DM_VK_GMEM_WAIT=0 (Stellar Blade's): one switch, gfx_vk_gmem.inc vk_gmem_finish
    { extern int g_x_gmem_nowait, g_x_gmem_pages; g_x_gmem_nowait = (e = getenv("DM_VK_X_GMEM_NOWAIT")) ? atoi(e) : ((e = getenv("DM_VK_GMEM_WAIT")) && !atoi(e)); g_x_gmem_pages = (e = getenv("DM_VK_X_GMEM_PAGES")) ? atoi(e) : 0; }   // gfx_vk_gmem.inc
    { int v = (e = getenv("DM_VK_X_RACEWATCH")) ? atoi(e) : 0; if (v != g_x_racewatch) g_rw_cases = 0; g_x_racewatch = v; }   // 1: watch, 2: and who wrote; the first 24 cases are logged again after a change
    { uint64_t key = (e = getenv("DM_VK_X_SETVERIFY_SHADER")) ? strtoull(e, NULL, 16) : 0;
      if (key != g_x_setverify_shader) { g_x_setverify_target_checks = 0; if (key) VKLOG("set memo targeted verify: shader %016llx", (unsigned long long)key); }
      g_x_setverify_shader = key; }
    { int st = -1; unsigned b = 0; unsigned long long key = 0; const char *m = getenv("DM_VK_ATLAS_MUTE"); int all = m && !strcmp(m, "all");
      if (!all && (!m || sscanf(m, "%d:%llx:%u", &st, &key, &b) != 3 || st < 0 || st >= 8 || b >= 64 || !key)) { st = -1; b = 0; key = 0; }
      int mb = st < 0 ? -1 : (int)b;
      if (all != g_atlas_mute_all || st != g_atlas_mute_stage || mb != g_atlas_mute_binding || (uint64_t)key != g_atlas_mute_shader)
          VKLOG("atlas binding mute: %s stage %d shader %016llx binding %u", all ? "all" : st < 0 ? "off" : "on", st, key, b);
      g_atlas_mute_all = all; g_atlas_mute_stage = st; g_atlas_mute_binding = mb; g_atlas_mute_shader = (uint64_t)key; }
    { const char *q = getenv("DM_VK_ATLAS_CENSUS_SHADER"); uint64_t key = q ? strtoull(q, NULL, 16) : 0;
      if (key != g_atlas_census_shader) { g_atlas_census_shader = key; memset(g_atlas_census_seen, 0, sizeof g_atlas_census_seen);
          if (key) VKLOG("atlas binding census: shader %016llx", (unsigned long long)key); } }
    g_x_nskipvs = 0; for (const char *q = getenv("DM_VK_X_SKIPVS"); q && *q && g_x_nskipvs < 8;) { char *n; uint64_t v = strtoull(q, &n, 16); if (n == q) break; if (v) g_x_skipvs[g_x_nskipvs++] = v; q = *n ? n + 1 : n; }
    g_x_neveryk = 0; g_x_every = (e = getenv("DM_VK_X_EVERY")) ? atoi(e) : 0; e = e ? strchr(e, '/') : NULL;
    if (g_x_every > 1 && e) for (const char *q = e + 1; *q && g_x_neveryk < 8;) { char *n; uint64_t v = strtoull(q, &n, 16); if (n == q) break; if (v) g_x_everyk[g_x_neveryk++] = v; q = *n ? n + 1 : n; } }
// ---------------- conditional rendering (profile render_cond) ----------------
#include "gfx_vk_counter_metrics.inc"
// As nvn_mtl.m (OP_RENDER_COND): SetRenderEnableConditional draws while the 64-bit counters of the reports at addr and addr + 16 are equal / differ, until SetRenderEnable(true).
// Evaluated on the CPU at replay from the records in memory: a report replayed earlier in this submission is not written yet (that happens when the GPU completes), so a timestamp
// one counts with its known counter 0 (vk_sub_complete writes 0 there under the key) and any other one is unknown, which keeps drawing. Inside a block evaluated false, draws and
// clears are dropped. Mario vs. Donkey Kong (gsys, as Tears of the Kingdom and Animal Crossing) clears its HDR scene target under such a condition after lighting it: drawn
// anyway, its levels were black under the HUD
static int g_rc_skip;   // a render-enable block evaluated false is active
#define RC_PEND 256
static struct { uint64_t addr; int kind; } g_rc_pend[RC_PEND]; static int g_rc_npend;   // reports replayed in this submission: kind 1 = timestamp (counter 0), 2 = another counter (unknown)
static uint64_t g_rc_occ[4096];   // addresses ever written by a non-timestamp report (open addressing): conditions on them keep drawing
// DM_VK_REPORT_MAPS=0 (start-up, A/B): the scanned set and the capped pending list as before. By default both are hash maps giving the same
// answers (the set keeps its 4096-address limit). OoT's forest replays thousands of reports a frame: the scans cost replay time and the
// pending list overflowed its 256 (OOT_PENDING_REPORT_MAP / OOT_COUNTER_REPORT_MAP in the private benchmark host)
static int g_rc_maps = -1; static nvn_hmap g_rc_occ_map = {.klen = sizeof(uint64_t)}, g_rc_pend_map = {.klen = sizeof(uint64_t)};
static int rc_maps(void) { if (g_rc_maps < 0) { const char *e = getenv("DM_VK_REPORT_MAPS"); g_rc_maps = !(e && !atoi(e)); } return g_rc_maps; }
static void rc_occ_add(uint64_t a) {
    if (rc_maps()) { if (a && g_rc_occ_map.n < 4096 && !nvn_hm_get(&g_rc_occ_map, &a)) nvn_hm_put(&g_rc_occ_map, &a, &g_rc_occ_map); return; }
    for (uint32_t i = (uint32_t)(a >> 4) & 4095, k = 0; k < 4096; k++, i = (i + 1) & 4095) { if (g_rc_occ[i] == a) return; if (!g_rc_occ[i]) { g_rc_occ[i] = a; return; } } }
static int rc_occ_has(uint64_t a) {
    if (rc_maps()) return a ? nvn_hm_get(&g_rc_occ_map, &a) != NULL : g_rc_occ_map.n < 4096;   // the scanned set's empty slots matched a search for 0
    for (uint32_t i = (uint32_t)(a >> 4) & 4095, k = 0; k < 4096; k++, i = (i + 1) & 4095) { if (g_rc_occ[i] == a) return 1; if (!g_rc_occ[i]) return 0; } return 0; }
static void rc_note(uint64_t a, int kind) {
    if (kind == 2 && !vk_occ_counter_tracked(a)) rc_occ_add(a);
    if (rc_maps()) { nvn_hm_put(&g_rc_pend_map, &a, (void *)(uintptr_t)kind); return; }   // the latest report at the address wins
    for (int i = 0; i < g_rc_npend; i++) if (g_rc_pend[i].addr == a) { g_rc_pend[i].kind = kind; return; }
    if (g_rc_npend < RC_PEND) { g_rc_pend[g_rc_npend].addr = a; g_rc_pend[g_rc_npend++].kind = kind; }
}
static int rc_value(uint64_t a, uint64_t *v) {   // 0 = unknown at replay time
    if (!vk_occ_enabled() && rc_occ_has(a)) return 0;
    if (rc_maps()) { int kind = (int)(uintptr_t)nvn_hm_get(&g_rc_pend_map, &a); if (kind) { if (kind != 1) return 0; *v = 0; return 1; } }
    else for (int i = g_rc_npend - 1; i >= 0; i--) if (g_rc_pend[i].addr == a) { if (g_rc_pend[i].kind != 1) return 0; *v = 0; return 1; }
    int tracked=vk_occ_counter_value(a,v);if(tracked>=0)return tracked;
    if(rc_occ_has(a))return 0;
    *v = *(const volatile uint64_t *)(uintptr_t)a; return 1;
}
static void render_cond(const p_render_cond *rc) {
    if (rc->mode >= 2) { g_rc_skip = rc->mode == 3;
        counter_condition_metric((unsigned)rc->mode,1,g_rc_skip);
        if(g_x_tracepass==-2)VKLOG("--- render enable mode=%d skip=%d",rc->mode,g_rc_skip);
        return; }
    uint64_t x = 0, y = 0; int known = rc_value(rc->addr, &x) & rc_value(rc->addr + 16, &y);
    g_rc_skip = known && (rc->mode ? x == y : x != y);
    counter_condition_metric((unsigned)rc->mode,known,g_rc_skip);
    if(g_x_tracepass==-2)VKLOG("--- render condition mode=%d addr=%#llx known=%d skip=%d values=%#llx/%#llx",
        rc->mode,(unsigned long long)rc->addr,known,g_rc_skip,(unsigned long long)x,(unsigned long long)y);
}

static uint64_t g_fb_epoch; static uint32_t g_fb_wrote, g_fb_read;
void vk_exec_reset(void) {   // a new submission: NVN state does not carry over between command buffers, the replay starts from the defaults
    static int inited; if (!inited) { inited = 1; state_reset(); prewarm_start(); }
    g_rc_npend = 0; g_rc_skip = 0; if (rc_maps()) nvn_hm_clear(&g_rc_pend_map, NULL);
    S.pass_open = 0; S.bound_pipe = VK_NULL_HANDLE; g_cb_draws = 0; g_ord_parts = 0; g_psplit_now = 0; g_set_epoch++; g_fb_epoch++; g_fb_wrote = g_fb_read = 0; x_read();
}

// ---------------- render passes ----------------
// A pass is begun lazily: begin_pass() only sets it up (pass_open 2), and the first command that must run inside it begins it (pass_commit, pass_open 1).
// Until then a clear of a whole attachment becomes that attachment's load op, so a tiler clears in tile memory instead of loading the
// attachment from memory and clearing it with a draw; a pass that is set up and never used is dropped.
static VkRenderingAttachmentInfo P_ca[8], P_da, P_sa; static VkRenderingInfo P_ri; static int P_cleared;
// Render passes. Adreno's driver spent about 40 µs in each vkCmdBeginRendering (a quarter of the replay thread in Xenoblade Chronicles 3's battles, 128 passes a
// frame); a VkRenderPass is made once per set of formats and load operations, and an imageless framebuffer once per set of attachment descriptions, and passes
// then begin with vkCmdBeginRenderPass (the battle's replay went from about 20 to 17.5 ms a frame). Pipelines are made against a compatible render pass (the same
// formats, every load operation LOAD). DM_VK_RP=0 (start-up): dynamic rendering
typedef struct { uint32_t ncol, cfmt[8], cload[8], dfmt, dload, sload, dstore, samples; } rpkey;
typedef struct { VkRenderPass rp; uint32_t w, h, layers, n; struct { uint32_t usage, flags, w, h, layers, fmt, fmt2; } a[9]; } fbkey;   // fmt2: a format-listed image's second format (an imageless framebuffer names the image's whole list)
static nvn_hmap g_rps = {.klen = sizeof(rpkey)}, g_fbs = {.klen = sizeof(fbkey)}; static pthread_mutex_t g_rp_mu = PTHREAD_MUTEX_INITIALIZER;
// Without dynamic rendering (a Vulkan 1.1 / 1.2 device, V.has_dynrender) passes must be render pass objects, whatever DM_VK_RP says (vk_init refuses a device with neither)
static int rp_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("DM_VK_RP"); on = V.has_imageless && (!V.has_dynrender || !(e && !atoi(e))); VKLOG("passes: %s", on ? "render pass objects with imageless framebuffers" : "dynamic rendering"); } return on; }
static int fmt_has_depth(uint32_t f) { return f && f != VK_FORMAT_S8_UINT; }
static int fmt_has_stencil(uint32_t f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_S8_UINT || f == VK_FORMAT_D16_UNORM_S8_UINT; }
static VkRenderPass rp_get(const rpkey *k) {
    pthread_mutex_lock(&g_rp_mu); VkRenderPass rp = nvn_hm_get(&g_rps, k);
    if (!rp) {
        VkAttachmentDescription2 ad[9]; VkAttachmentReference2 cr[8], dr; uint32_t na = 0;
        for (uint32_t i = 0; i < k->ncol; i++) {
            if (!k->cfmt[i]) { cr[i] = (VkAttachmentReference2){VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, NULL, VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT}; continue; }
            ad[na] = (VkAttachmentDescription2){VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, NULL, 0, (VkFormat)k->cfmt[i], (VkSampleCountFlagBits)k->samples, (VkAttachmentLoadOp)k->cload[i], VK_ATTACHMENT_STORE_OP_STORE,
                VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
            cr[i] = (VkAttachmentReference2){VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, NULL, na++, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_ASPECT_COLOR_BIT};
        }
        if (k->dfmt) {
            int hd = fmt_has_depth(k->dfmt), hs = fmt_has_stencil(k->dfmt);
            ad[na] = (VkAttachmentDescription2){VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, NULL, 0, (VkFormat)k->dfmt, (VkSampleCountFlagBits)k->samples,
                hd ? (VkAttachmentLoadOp)k->dload : VK_ATTACHMENT_LOAD_OP_DONT_CARE, hd ? (VkAttachmentStoreOp)k->dstore : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                hs ? (VkAttachmentLoadOp)k->sload : VK_ATTACHMENT_LOAD_OP_DONT_CARE, hs ? (VkAttachmentStoreOp)k->dstore : VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
            dr = (VkAttachmentReference2){VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, NULL, na++, VK_IMAGE_LAYOUT_GENERAL, (hd ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (hs ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)};
        }
        VkSubpassDescription2 sd = {VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, NULL, 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, NULL, k->ncol, cr, NULL, k->dfmt ? &dr : NULL, 0, NULL};
        VkRenderPassCreateInfo2 ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, NULL, 0, na, ad, 1, &sd, 0, NULL, 0, NULL};
        if (vkCreateRenderPass2(V.dev, &ci, NULL, &rp)) { VKRED_ONCE(70, "vkCreateRenderPass2 failed"); rp = VK_NULL_HANDLE; } else nvn_hm_put(&g_rps, k, rp);
    }
    pthread_mutex_unlock(&g_rp_mu); return rp;
}
static VkRenderPass rp_compat(uint32_t ncol, const uint32_t *cfmt, uint32_t dfmt, uint32_t samples) {   // for pipelines: every load operation LOAD
    rpkey k; memset(&k, 0, sizeof k); k.ncol = ncol; for (uint32_t i = 0; i < ncol && i < 8; i++) { k.cfmt[i] = cfmt[i]; k.cload[i] = VK_ATTACHMENT_LOAD_OP_LOAD; }
    k.dfmt = dfmt; k.dload = k.sload = VK_ATTACHMENT_LOAD_OP_LOAD; k.dstore = VK_ATTACHMENT_STORE_OP_STORE; k.samples = samples ? samples : 1; return rp_get(&k);
}
static VkFramebuffer fb_get(const fbkey *k) {
    pthread_mutex_lock(&g_rp_mu); VkFramebuffer fb = nvn_hm_get(&g_fbs, k);
    if (!fb) {
        VkFramebufferAttachmentImageInfo ai[9]; VkFormat vf[9][2];
        for (uint32_t i = 0; i < k->n; i++) { vf[i][0] = (VkFormat)k->a[i].fmt; vf[i][1] = (VkFormat)k->a[i].fmt2;
            ai[i] = (VkFramebufferAttachmentImageInfo){VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, NULL, k->a[i].flags, k->a[i].usage, k->a[i].w, k->a[i].h, k->a[i].layers, k->a[i].fmt2 ? 2u : 1u, vf[i]}; }
        VkFramebufferAttachmentsCreateInfo aci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO, NULL, k->n, ai};
        VkFramebufferCreateInfo ci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, &aci, VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT, k->rp, k->n, NULL, k->w, k->h, k->layers};
        if (vkCreateFramebuffer(V.dev, &ci, NULL, &fb)) { VKRED_ONCE(71, "vkCreateFramebuffer failed"); fb = VK_NULL_HANDLE; } else nvn_hm_put(&g_fbs, k, fb);
    }
    pthread_mutex_unlock(&g_rp_mu); return fb;
}
// the attachments begin_pass found, for the render pass begin: each colour slot's (and the depth's) image, view, view format and layers, size at the view's level
static struct { vkimg_t *im; VkImageView v; uint32_t fmt, layers, w, h; } P_att[9];
static uint8_t P_color_slot[8];   // a repeated attachment clears through the first slot
static unsigned P_linear_colors, P_linear_written;
static vkimg_t *P_color_depth[8];
static int P_depth_area_clipped, P_force_full_depth_area;
static uint64_t g_depth_areas_clipped, g_depth_area_reopens;
static unsigned P_scissor_divisor;
static VkRect2D scissor_rect(void);
void vk_pass_ts(int end, uint32_t w, uint32_t h, uint32_t fmt, uint32_t draws, uint32_t scissor_divisor);

static int rect_contains(VkRect2D outer, VkRect2D inner) {
    if (!inner.extent.width || !inner.extent.height) return 1;
    return inner.offset.x >= outer.offset.x && inner.offset.y >= outer.offset.y &&
        (int64_t)inner.offset.x + inner.extent.width <= (int64_t)outer.offset.x + outer.extent.width &&
        (int64_t)inner.offset.y + inner.extent.height <= (int64_t)outer.offset.y + outer.extent.height;
}

static VkRect2D depth_render_area(VkExtent2D frame, VkRect2D clip, VkExtent2D block) {
    const VkRect2D full = {{0, 0}, frame};
    if (!clip.extent.width || !clip.extent.height || !block.width || !block.height || !rect_contains(full, clip)) return full;
    uint32_t x = (uint32_t)clip.offset.x, y = (uint32_t)clip.offset.y;
    uint32_t left = x / block.width * block.width, top = y / block.height * block.height;
    uint64_t right = ((uint64_t)x + clip.extent.width + block.width - 1) / block.width * block.width;
    uint64_t bottom = ((uint64_t)y + clip.extent.height + block.height - 1) / block.height * block.height;
    if (right > frame.width) right = frame.width;
    if (bottom > frame.height) bottom = frame.height;
    return (VkRect2D){{(int32_t)left, (int32_t)top}, {(uint32_t)(right - left), (uint32_t)(bottom - top)}};
}

// NVN can draw colour through an R16 view of D16 storage. A Vulkan colour
// attachment needs its own R16 image. Transfer the identical 16-bit values
// through a buffer because Vulkan image copies cannot cross these aspects.
static void copy_depth_color(unsigned slot, int to_color) {
    vkimg_t *depth = P_color_depth[slot], *color = P_att[slot].im;
    vkimg_t *src = to_color ? depth : color, *dst = to_color ? color : depth;
    const view_t *view = &S.rt_cview[slot];
    uint32_t level = view->set_levels ? view->base_level : 0;
    uint32_t layer = view->set_layers ? view->min_layer : 0;
    uint32_t w = P_att[slot].w, h = P_att[slot].h, layers = P_att[slot].layers;
    VkBuffer buffer;
    VkDeviceSize offset;
    vk_scratch_gpu((VkDeviceSize)w * h * layers * 2, 4, &buffer, &offset);
    VkBufferImageCopy region = {offset, 0, 0, {src->aspect, level, layer, layers}, {0}, {w, h, 1}};
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    vkCmdCopyImageToBuffer(cb, src->img, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
    vk_img_barrier_all(cb);
    region.imageSubresource.aspectMask = dst->aspect;
    vkCmdCopyBufferToImage(cb, buffer, dst->img, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    vk_img_barrier_all(cb);
    if (!to_color) vk_tex_mark_gpu_write(depth);
}

// Before a pass that goes on with a depth buffer (loads it), one texel of its depth is copied out: a transfer read makes Adreno's driver drop the buffer's
// low-resolution depth (LRZ), which it otherwise kept from earlier passes even within one command buffer. NEO's menu → field wipe drew whole 32x32 squares of
// its old frame brown for two frames (the overlay's tiles rejected); with the read, never. Copying the colour target out instead, or a barrier alone, did not help.
// Depth-only buffers too: 13 Sentinels: Aegis Rim draws its frame (206 sprites, depth test off) and then copies it to the window in one quad, both passes on one
// D32; the quad's second triangle came out as a checkerboard of stale bins in every frame (either diagonal; a command-buffer cut or this read cleared it, the
// depth attachment not loaded did not). write: the texel is also written back (unchanged), a transfer write. DM_VK_LRZ_TOUCH=0 (a DM_CTL "env" line) leaves both touches out
static void lrz_touch(vkimg_t *im, int write) {
    static VkBuffer b; static VkDeviceMemory m;
    if (!im || !(im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || im->samples > 1) return;   // (multisampled images cannot be copied to a buffer)
    if (!b) { VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &b)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, b, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &m)); VKCHK(vkBindBufferMemory(V.dev, b, m, 0)); }
    VkCommandBuffer cb = vk_cmd();
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0, 0, 0}, {1, 1, 1}};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, b, 1, &c); vk_img_barrier_all(cb);   // (begin_pass's barrier already ordered it after the writes)
    if (write) { vkCmdCopyBufferToImage(cb, b, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c); vk_img_barrier_all(cb); }
}
// The depth image of the last pass that had one. When a pass draws with another, that one gets the texel written back: Adreno otherwise applied its LRZ in later
// passes on other depth buffers and rejected whole triangles there. Xenoblade Chronicles 3's cloud layer (one 720-index dome drawn into a 200x112 target, its D32
// depth downsampled from the scene's 776x440 D24S8 by a shader writing gl_FragDepth) lost whole triangles while the camera turned and kept losing them with the
// camera still at some angles: a primitive-ID dump showed whole triangles missing, triangles reaching past the screen edge kept, the same with the dome's depth
// forced to a constant; the dome drawn with gl_FragDepth written (no LRZ for it) lost none in 47 frames. Reading the dome's depth buffer before its pass (the
// read above), or writing it back, did not help; writing back every depth buffer before every pass that loads one did (0 broken frames of 53 against 17 of 46,
// GPU +1 ms), as did writing back only the one a pass switches away from (0 genuine drops in about 140 frames, GPU +0.6-0.8 ms of 13-18)
static vkimg_t *g_lrz_prev;
// The depth image whose last pass only cleared it (vk_end_pass). The pass that goes on with it gets the texel written back, not only read: Valkyria Chronicles
// clears its scene's 1600x1600 D24S8 in a pass of its own and then draws its HUD on it. In 35-43 of 230 recorded frames whole 32x32 squares of the HUD were
// rejected, as if the scene's depth were still there (none with the depth test off); with the write, 0 of 692. The read alone did not help.
static vkimg_t *g_lrz_cleared;
static FILE *g_geometry_census;
static void geometry_census_pass(vkimg_t *depth);
static void geometry_census_clear(VkImageAspectFlags aspect, unsigned slot, VkRect2D rect);
static void geometry_census_sample(vkimg_t *image, VkImageView view, int stage, unsigned binding);
void vk_lrz_forget(vkimg_t *im) { if (g_lrz_prev == im) g_lrz_prev = NULL; if (g_lrz_cleared == im) g_lrz_cleared = NULL; }   // an image dropped (gfx_vk_tex.c img_drop)
// 0: no pass could be begun (no render pass or framebuffer, and no dynamic rendering to fall back on): the caller records nothing that needs one
static int pass_commit(void) {
    if (S.pass_open != 2) return S.pass_open == 1;
    P_scissor_divisor = 0;
    for (unsigned i = 0; i < P_ri.colorAttachmentCount; i++)
        if (P_color_depth[i]) copy_depth_color(i, 1);
    vkimg_t *dim = S.daspect ? P_att[8].im : NULL;
    if ((g_lrz_touch_mask & LRZ_SWITCH) && dim && g_lrz_prev && g_lrz_prev != dim) lrz_touch(g_lrz_prev, 1);
    if (dim) g_lrz_prev = dim;
    int cleared = (g_lrz_touch_mask & LRZ_CLEAR) && dim && dim == g_lrz_cleared;
    if (dim == g_lrz_cleared) g_lrz_cleared = NULL;
    if (((g_lrz_touch_mask & LRZ_LOAD) || cleared) && dim && P_da.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) lrz_touch(dim, cleared);
    S.rp_pass = 0;
    if (rp_on()) {
        rpkey k; memset(&k, 0, sizeof k); k.ncol = P_ri.colorAttachmentCount; k.samples = S.samples ? S.samples : 1;
        fbkey fk; memset(&fk, 0, sizeof fk); VkImageView views[9]; VkClearValue cv[9]; uint32_t na = 0;
        for (uint32_t i = 0; i < k.ncol; i++) if (P_ca[i].imageView) {
            k.cfmt[i] = P_att[i].fmt; k.cload[i] = P_ca[i].loadOp; cv[na] = P_ca[i].clearValue; views[na] = P_ca[i].imageView;
            // Attachment views narrow inherited usage in vk_tex_view. An
            // imageless framebuffer must name that usage, not the image's
            // broader sampled/storage/transfer capabilities (VUID 04627).
            fk.a[na].usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; fk.a[na].flags = P_att[i].im->cflags; fk.a[na].w = P_att[i].w; fk.a[na].h = P_att[i].h; fk.a[na].layers = P_att[i].layers;
            fk.a[na].fmt = P_att[i].im->fmt2 ? (uint32_t)P_att[i].im->fmt : P_att[i].fmt; fk.a[na].fmt2 = (uint32_t)P_att[i].im->fmt2; na++; }   // (a format-listed image (DM_VK_UBWC): its whole list, as imageless framebuffers require)
        if (P_ri.pDepthAttachment || P_ri.pStencilAttachment) {
            k.dfmt = P_att[8].fmt; k.dload = P_da.loadOp; k.sload = P_sa.imageView ? P_sa.loadOp : VK_ATTACHMENT_LOAD_OP_DONT_CARE; k.dstore = P_da.storeOp;
            cv[na] = P_da.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ? P_da.clearValue : P_sa.clearValue; if (P_sa.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) cv[na].depthStencil.stencil = P_sa.clearValue.depthStencil.stencil;
            views[na] = P_da.imageView;
            fk.a[na].usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT; fk.a[na].flags = P_att[8].im->cflags; fk.a[na].w = P_att[8].w; fk.a[na].h = P_att[8].h; fk.a[na].layers = P_att[8].layers; fk.a[na].fmt = P_att[8].fmt; na++; }
        VkRenderPass rp = rp_get(&k);
        fk.rp = rp_compat(k.ncol, k.cfmt, k.dfmt, k.samples); fk.w = S.pass_w; fk.h = S.pass_h; fk.layers = P_ri.layerCount; fk.n = na;
        VkFramebuffer fb = rp && fk.rp ? fb_get(&fk) : VK_NULL_HANDLE;
        if (fb) { VkRenderPassAttachmentBeginInfo abi = {VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, NULL, na, views};
            // Preserve the framebuffer and clip coordinates. Limit attachment loads and
            // stores for single-layer depth passes whose scissor covers less of the image.
            if (g_depth_render_area && !P_force_full_depth_area && !k.ncol && k.dfmt == VK_FORMAT_D16_UNORM &&
                k.samples == 1 && fk.layers == 1 && S.sc_set && k.dload == VK_ATTACHMENT_LOAD_OP_LOAD &&
                k.dstore == VK_ATTACHMENT_STORE_OP_STORE) {
                VkExtent2D granularity;
                vkGetRenderAreaGranularity(V.dev, rp, &granularity);
                VkRect2D area = depth_render_area((VkExtent2D){fk.w, fk.h}, scissor_rect(), granularity);
                P_depth_area_clipped = area.extent.width < fk.w || area.extent.height < fk.h;
                if (P_depth_area_clipped) {
                    P_ri.renderArea = area;
                    g_depth_areas_clipped++;
                }
            }
            VkRenderPassBeginInfo rbi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, &abi, rp, fb, P_ri.renderArea, na, cv};
            vk_pass_ts(0, 0, 0, 0, 0, 0); vkCmdBeginRenderPass(vk_cmd(), &rbi, VK_SUBPASS_CONTENTS_INLINE); S.rp_pass = 1; }
        else if (!V.has_dynrender) { VKRED_ONCE(76, "render pass or framebuffer failed without dynamic rendering: pass skipped"); return 0; }   // (still pass_open 2: vk_end_pass drops it)
    }
    if (!S.rp_pass) { vk_pass_ts(0, 0, 0, 0, 0, 0); vkCmdBeginRendering(vk_cmd(), &P_ri); }
    S.pass_open = 1; g_vkst.passes++; g_sub_pass++;
    if (g_geometry_census) geometry_census_pass(dim);
    { extern uint64_t g_cmd_gen; g_cmd_gen++; }   // the bind cache starts empty in each pass: Adreno does not keep the state a pass's draws set for the next pass (XC3 drew its lighting black)
    if (g_x_tracepass == -2) { g_x_listpasses = 1; VKLOG("--- pass %d: %ux%u, colour formats %d %d, depth format %d", g_sub_pass - 1, S.pass_w, S.pass_h, S.cfmt[0], S.cfmt[1], S.dfmt); }
    if (g_x_traceframe[0]) {   // DM_VK_TRACE_FRAME=WxH[:fmt[:fmt]] (live): trace every pass of the next submission whose targets match (a whole effect chain in one log)
        char b[48]; snprintf(b, sizeof b, "%ux%u:%d:%d", S.pass_w, S.pass_h, S.cfmt[0], S.cfmt[1]);
        g_x_tracepass = !strncmp(b, g_x_traceframe, strlen(g_x_traceframe)) ? g_sub_pass - 1 : -1; g_x_traceframe_on = 1; }
    if (g_x_tracesize[0] && g_x_tracepass < 0) {   // DM_VK_TRACE_SIZE=WxH[:format[:format]] (live): trace the next pass whose first colour target is that (passes are numbered anew each frame)
        char b[48]; snprintf(b, sizeof b, "%ux%u:%d:%d", S.pass_w, S.pass_h, S.cfmt[0], S.cfmt[1]);
        const char *h = strchr(g_x_tracesize, '#'); size_t l = h ? (size_t)(h - g_x_tracesize) : strlen(g_x_tracesize);   // #n: the (n+1)th such pass
        if (!strncmp(b, g_x_tracesize, l)) { if (h && atoi(h + 1) > 0) { snprintf(g_x_tracesize + l, sizeof g_x_tracesize - l, "#%d", atoi(h + 1) - 1); setenv("DM_VK_TRACE_SIZE", g_x_tracesize, 1); }
            else { g_x_tracepass = g_sub_pass - 1; g_x_tracesize[0] = 0; setenv("DM_VK_TRACE_SIZE", "", 1); } } }
    if (g_x_tracepass >= 0 && g_sub_pass - 1 == g_x_tracepass) VKLOG("=== traced pass %d: %ux%u, colour formats %d %d, depth format %d", g_x_tracepass, S.pass_w, S.pass_h, S.cfmt[0], S.cfmt[1], S.dfmt); g_pass_draws = 0; g_pass_bb[0] = g_pass_bb[1] = INT32_MAX; g_pass_bb[2] = g_pass_bb[3] = INT32_MIN;
    return 1;
}
void vk_ubd_land(VkCommandBuffer cb); int vk_ubd_shadow(uint64_t a, uint64_t n, VkBuffer *buf, VkDeviceSize *off, int unaligned); void vk_ubd_read(uint64_t a, uint64_t n, uint8_t *dst);
// DM_VK_PASSDUMP=1 (a DM_CTL "env" line; =N waits N - 1 presents first): the next submissions' passes each leave their first colour target in a buffer (up to 48 passes), written as
// DM_ROOT/pass_NN.ppm when the GPU is done (RGBA8 as is, RGBA16F clamped to 0..1, with its NaN / infinite pixel count logged)
// DM_VK_PASSDUMP_SKIP=n (read when a dump starts): leave out each submission's first n passes, to reach a frame's later passes (Xenoblade Chronicles 3's title frame has about 200);
// =WxH: start at the first pass of that size (pass numbers move by tens from frame to frame)
// DM_VK_PASSDUMP_SIZE=WxH[,WxH...] (read when a dump starts): only passes whose first colour target has one of these sizes, over every submission of the frame (no depth),
// to follow one effect's targets when the pass numbers move from frame to frame (Xenoblade Chronicles 3's 384x216 clouds)
// DM_VK_PASSDUMP_FRAMES=N (read when a dump starts): keep dumping for N presents (up to 96 dumps in all), to catch an effect that is wrong in single frames
// DM_VK_PASSDUMP_RAW=1 (read when a dump starts): also retain exact packed B10G11R11_UFLOAT pixels and metadata for the captured color targets.
// DM_VK_PASSDUMP_TRACE_SHADER=key (read when a dump starts): log descriptors for up to eight draws with the given shader key in the capture.
// DM_VK_PASSDUMP_SAMPLE_RAW=1 (read when a dump starts): retain selected traced shader's read-only 32-bit float inputs after a single-draw pass.
// No pass cuts. Require the original sampled image, one 2D subresource, no feedback or attachment alias, and cap total readback storage.
typedef struct {
    VkBuffer b; VkDeviceMemory m; void *p; uint32_t w, h; VkFormat f; uint64_t fence; int pass; uint64_t present;
    int raw, noncoherent; uint32_t level, layer, samples, nvn_format;
    uint64_t submission, serial, pool; int64_t offset;
    uint64_t draw_setups, first_keys[3], last_keys[3];
} pdump_t;
enum { PD_MAX = 96 };
static pdump_t g_pd[PD_MAX]; static int g_npd, g_pd_state, g_pd_skip, g_pd_frames, g_pd_raw; static char g_pd_size[128], g_pd_from[32];   // state 0 off, 1 dumping this submission's passes, 2 waiting to write
static uint64_t g_pd_draw_setups, g_pd_first_keys[3], g_pd_last_keys[3];
static uint64_t g_pd_trace_shader;
static int g_pd_trace_remaining, g_pd_trace_active, g_pd_trace_previous;
enum { PD_SAMPLE_MAX = 8, PD_SAMPLE_BYTES = 16 * 1024 * 1024 };
typedef struct {
    VkImage image; VkFormat format; VkImageAspectFlags aspect; VkComponentMapping swizzle;
    uint32_t width, height, level, layer, nvn_format, stage, binding, channels;
    uint64_t present, submission, command, fence, shader, serial, pool; int64_t offset, size;
    int pass, descriptor_pass;
    uintptr_t owner_key; VkImageView view; VkDescriptorSet descriptor_set; uint32_t set_index; int bound;
} pdump_sample_source;
typedef struct {
    pdump_sample_source source; VkBuffer buffer; VkDeviceMemory memory; void *mapped;
    int noncoherent;
} pdump_sample;
static pdump_sample_source g_pd_sample_collect[PD_SAMPLE_MAX], g_pd_sample_pending[PD_SAMPLE_MAX];
static pdump_sample g_pd_samples[PD_SAMPLE_MAX];
static unsigned g_pd_sample_collect_n, g_pd_sample_pending_n, g_pd_sample_n;
static uint64_t g_pd_sample_bytes, g_pd_sample_fence;
static int g_pd_sample_raw, g_pd_sample_collecting;
static int pass_dump_sample_aliases(VkImage image, uint64_t pool, int64_t offset, int64_t size, const vkimg_t *other) {
    if (!other) return 0;
    if (image == other->img) return 1;
    if (!pool || pool != other->pool) return 0;
    // Fail closed for ranges we cannot prove disjoint, including signed or overflowing offsets.
    if (offset < 0 || other->off < 0 || size <= 0 || other->size <= 0) return 1;
    uint64_t a = (uint64_t)offset, b = (uint64_t)other->off;
    return (a <= b ? b - a < (uint64_t)size : a - b < (uint64_t)other->size);
}
static int pass_dump_sample_attachment(VkImage image, uint64_t pool, int64_t offset, int64_t size) {
    for (unsigned i = 0; i < 9; i++) {
        if (pass_dump_sample_aliases(image, pool, offset, size, P_att[i].im) ||
            (i < 8 && pass_dump_sample_aliases(image, pool, offset, size, P_color_depth[i]))) return 1;
    }
    return 0;
}
static unsigned pass_dump_sample_channels(VkFormat format) {
    if (format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_R32_SFLOAT) return 1;
    if (format == VK_FORMAT_R32G32B32A32_SFLOAT) return 4;
    return 0;
}
static void pass_dump_sample_note(int st, const dmsv_bind *b, vkimg_t *image,
                                  uint64_t serial, VkImageView original, VkImageView sampled) {
    if (!g_pd_sample_collecting || !image || !S.sh[st] || S.sh[st]->key != g_pd_trace_shader ||
        g_pd_sample_collect_n >= PD_SAMPLE_MAX) return;
    unsigned channels = pass_dump_sample_channels(image->fmt);
    if (!channels) return;
    if (!original || original != sampled || b->count != 1) {
        VKLOG("pass dump sample raw: binding %u skipped (feedback replacement or descriptor array)", b->binding);
        return;
    }
    VkImageAspectFlags aspect = image->fmt == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageViewCreateInfo view;
    if (!image->img || image->samples != 1 || image->d != 1 || image->sparse_snapshot || image->sparse_run_count ||
        image->layout != VK_IMAGE_LAYOUT_GENERAL || image->aspect != aspect || !(image->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !vk_tex_view_description(image, original, &view) || view.image != image->img || view.format != image->fmt ||
        view.viewType != VK_IMAGE_VIEW_TYPE_2D || view.subresourceRange.aspectMask != aspect ||
        view.subresourceRange.levelCount != 1 || view.subresourceRange.layerCount != 1 ||
        view.subresourceRange.baseMipLevel >= image->levels || view.subresourceRange.baseArrayLayer >= image->layers) {
        VKLOG("pass dump sample raw: binding %u skipped (unsupported image or view)", b->binding);
        return;
    }
    if (pass_dump_sample_attachment(image->img, image->pool, image->off, image->size)) {
        VKLOG("pass dump sample raw: binding %u skipped (attachment or overlapping guest storage)", b->binding);
        return;
    }
    for (unsigned i = 0; i < g_pd_sample_collect_n; i++)
        if (g_pd_sample_collect[i].stage == (uint32_t)st && g_pd_sample_collect[i].binding == b->binding) return;
    uint32_t level = view.subresourceRange.baseMipLevel;
    uint32_t w = image->w >> level ? image->w >> level : 1, h = image->h >> level ? image->h >> level : 1;
    if ((uint64_t)w * h * channels * 4 > PD_SAMPLE_BYTES / 2) {
        VKLOG("pass dump sample raw: binding %u skipped (readback exceeds per-image limit)", b->binding);
        return;
    }
    // Note-use protects the image from file-cache retirement in this present and deferred GPU destruction
    // retains its handle through this submission. The owner address is only an opaque key for the locked
    // cached-view lookup; it is not dereferenced outside that lookup after this call.
    g_pd_sample_collect[g_pd_sample_collect_n++] = (pdump_sample_source){
        .image = image->img, .format = image->fmt, .aspect = aspect, .swizzle = view.components,
        .width = w, .height = h, .level = level, .layer = view.subresourceRange.baseArrayLayer,
        .nvn_format = image->nvn_format, .stage = (uint32_t)st, .binding = b->binding, .channels = channels,
        .present = g_tex_frame, .submission = g_set_epoch, .command = g_cmd_gen, .fence = mtl_last_fence() + 1,
        .shader = g_pd_trace_shader, .serial = serial, .pool = image->pool, .offset = image->off, .size = image->size,
        .pass = g_sub_pass - 1, .descriptor_pass = g_sub_pass - 1, .owner_key = (uintptr_t)image, .view = sampled,
    };
}
static void pass_dump_sample_confirm_set(int st, uint32_t set_index, VkDescriptorSet set,
                                         const VkWriteDescriptorSet *writes, unsigned count) {
    for (unsigned i = 0; i < g_pd_sample_collect_n; i++) {
        pdump_sample_source *source = &g_pd_sample_collect[i];
        if (source->stage != (uint32_t)st) continue;
        for (unsigned j = 0; j < count; j++) {
            const VkWriteDescriptorSet *w = &writes[j];
            if (w->dstBinding != source->binding) continue;
            if (w->descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && w->dstArrayElement == 0 &&
                w->descriptorCount == 1 && w->pImageInfo && w->pImageInfo->imageView == source->view &&
                w->pImageInfo->imageLayout == VK_IMAGE_LAYOUT_GENERAL) {
                source->descriptor_set = set;
                source->set_index = set_index;
            }
            break;
        }
    }
}
static int pass_dump_sample_same_submission(const pdump_sample_source *source) {
    return source->present == g_tex_frame && source->submission == g_set_epoch && source->fence == mtl_last_fence() + 1;
}
static int pass_dump_sample_same_pass(const pdump_sample_source *source) {
    return pass_dump_sample_same_submission(source) && source->command == g_cmd_gen && source->pass == g_sub_pass - 1;
}
static int pass_dump_sample_revalidate(const pdump_sample_source *source) {
    if (!pass_dump_sample_same_submission(source) || !source->bound || !source->descriptor_set ||
        !S.sh[source->stage] || S.sh[source->stage]->key != source->shader) {
        VKLOG("pass dump sample raw: binding %u skipped (submission or final descriptor changed)", source->binding);
        return 0;
    }
    // Feedback setup can close/reopen the target pass between this input's lookup and the actual draw.
    // The final bound descriptor above confirms the same GENERAL view. Revalidate its cached image and
    // subresource without re-resolving a texture or touching an invalidated host image pointer. The view
    // table is locked by vk_tex_view_description, and drops all entries before destroying an image.
    VkImageViewCreateInfo view;
    if (!vk_tex_view_description((vkimg_t *)source->owner_key, source->view, &view) ||
        view.image != source->image || view.format != source->format || view.viewType != VK_IMAGE_VIEW_TYPE_2D ||
        view.subresourceRange.aspectMask != source->aspect || view.subresourceRange.baseMipLevel != source->level ||
        view.subresourceRange.baseArrayLayer != source->layer || view.subresourceRange.levelCount != 1 ||
        view.subresourceRange.layerCount != 1 || memcmp(&view.components, &source->swizzle, sizeof source->swizzle)) {
        VKLOG("pass dump sample raw: binding %u skipped (sample view no longer describes the same image)", source->binding);
        return 0;
    }
    if (pass_dump_sample_attachment(source->image, source->pool, source->offset, source->size)) {
        VKLOG("pass dump sample raw: binding %u skipped (overlaps the final draw's attachments)", source->binding);
        return 0;
    }
    return 1;
}
static void pass_dump_sample_issued(void) {
    if (!g_pd_sample_collect_n) return;
    if (S.pass_open == 1 && g_pass_draws == 1 && !g_pd_sample_pending_n) {
        for (unsigned i = 0; i < g_pd_sample_collect_n; i++) {
            const pdump_sample_source *source = &g_pd_sample_collect[i];
            if (!pass_dump_sample_revalidate(source)) continue;
            pdump_sample_source *pending = &g_pd_sample_pending[g_pd_sample_pending_n++];
            *pending = *source;
            pending->command = g_cmd_gen;
            pending->pass = g_sub_pass - 1;
            VKLOG("pass dump sample raw: binding %u accepted for draw pass %d (descriptor pass %d, command %llu → %llu)",
                source->binding, pending->pass, source->descriptor_pass, (unsigned long long)source->command, (unsigned long long)pending->command);
        }
    } else VKLOG("pass dump sample raw: skipped %u inputs (draw is not the sole draw in its pass)", g_pd_sample_collect_n);
    g_pd_sample_collect_n = 0;
}
static void pass_dump_samples(void) {
    unsigned pending = g_pd_sample_pending_n;
    g_pd_sample_pending_n = 0;
    if (!pending) return;
    if (g_pd_state != 1 || g_pass_draws != 1) {
        VKLOG("pass dump sample raw: skipped %u inputs (pass is no longer a single draw)", pending);
        return;
    }
    for (unsigned i = 0; i < pending && g_pd_sample_n < PD_SAMPLE_MAX; i++) {
        const pdump_sample_source *source = &g_pd_sample_pending[i];
        if (!pass_dump_sample_same_pass(source)) continue;
        VkDeviceSize bytes = (VkDeviceSize)source->width * source->height * source->channels * 4;
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VkBuffer buffer;
        if (vkCreateBuffer(V.dev, &bi, NULL, &buffer) != VK_SUCCESS) continue;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(V.dev, buffer, &req);
        if (req.size > PD_SAMPLE_BYTES - g_pd_sample_bytes) { vkDestroyBuffer(V.dev, buffer, NULL); break; }
        uint32_t type = vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0);
        if (type == UINT32_MAX) type = vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, 0);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, type};
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = NULL;
        if (type == UINT32_MAX || vk_memory_allocate(V.dev, &ai, NULL, &memory) != VK_SUCCESS ||
            vkBindBufferMemory(V.dev, buffer, memory, 0) != VK_SUCCESS ||
            vkMapMemory(V.dev, memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vkDestroyBuffer(V.dev, buffer, NULL);
            if (memory) vk_memory_free(V.dev, memory, NULL);
            VKLOG("pass dump sample raw: binding %u skipped (readback buffer unavailable)", source->binding);
            continue;
        }
        VkCommandBuffer cb = vk_cmd();
        VkBufferImageCopy copy = {0, 0, 0, {source->aspect, source->level, source->layer, 1}, {0, 0, 0}, {source->width, source->height, 1}};
        vk_img_barrier_all(cb);
        vkCmdCopyImageToBuffer(cb, source->image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &copy);
        VkBufferMemoryBarrier host = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, buffer, 0, bytes};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &host, 0, NULL);
        vk_img_barrier_all(cb);
        g_pd_samples[g_pd_sample_n++] = (pdump_sample){.source = *source, .buffer = buffer, .memory = memory, .mapped = mapped,
            .noncoherent = !(V.mem.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        g_pd_sample_bytes += req.size;
    }
}
static inline void pass_dump_note_draw(uint64_t a, uint64_t b, uint64_t c) {
    if (!g_pd_raw || g_pd_state != 1) return;
    uint64_t keys[3] = {a, b, c};
    if (!g_pd_draw_setups++) memcpy(g_pd_first_keys, keys, sizeof keys);
    memcpy(g_pd_last_keys, keys, sizeof keys);
}
static void pass_dump_depth(void);
static void texdump_flush(void);
static VkImage pass_dump_resolve(VkCommandBuffer cb, const vkimg_t *image,
                                 VkImageSubresourceLayers *layers, VkExtent3D extent) {
    VkImageCreateInfo info = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, image->fmt,
        extent, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkImage resolved;
    VKCHK(vkCreateImage(V.dev, &info, NULL, &resolved));
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(V.dev, resolved, &requirements);
    VkMemoryAllocateInfo allocation = {
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, requirements.size,
        vk_mem_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0),
    };
    VkDeviceMemory memory;
    VKCHK(vk_memory_allocate(V.dev, &allocation, NULL, &memory));
    VKCHK(vkBindImageMemory(V.dev, resolved, memory, 0));
    VkImageMemoryBarrier transition = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED,
        VK_QUEUE_FAMILY_IGNORED, resolved, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &transition);
    VkImageSubresourceLayers resolved_layers = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    VkImageResolve region = {*layers, {0, 0, 0}, resolved_layers, {0, 0, 0}, extent};
    vkCmdResolveImage(cb, image->img, VK_IMAGE_LAYOUT_GENERAL, resolved, VK_IMAGE_LAYOUT_GENERAL,
                      1, &region);
    vk_img_barrier_all(cb);
    vk_defer_free_image(resolved, memory);
    *layers = resolved_layers;
    return resolved;
}
static void pass_dump(void) {
    texdump_flush();
    if (g_pd_state == 1 && g_sub_pass - 1 < g_pd_skip) return;   // (a submission with fewer passes dumps nothing, and the next one is tried)
    if (g_pd_state == 1 && g_pd_from[0]) { char wh[32]; snprintf(wh, sizeof wh, "%ux%u", S.pass_w, S.pass_h); if (strcmp(wh, g_pd_from)) return; g_pd_from[0] = 0; }
    if (!g_pd_size[0]) pass_dump_depth();
    if (g_pd_state != 1 || g_npd >= PD_MAX || !S.ncol || !S.rt_has_col[0]) return;
    vkimg_t *im = vk_tex(&S.rt_col[0]);
    if (im && g_pd_size[0]) { char wh[32]; snprintf(wh, sizeof wh, "%ux%u", im->w, im->h); const char *f = strstr(g_pd_size, wh); size_t l = strlen(wh);
        if (!f || (f != g_pd_size && f[-1] != ',') || (f[l] && f[l] != ',')) return;
        const char *dd = getenv("DM_VK_PASSDUMP_DEPTH"); if (dd && atoi(dd)) pass_dump_depth(); }   // DM_VK_PASSDUMP_DEPTH=1: the size-filtered passes' depth too
    if (!im || (im->fmt != VK_FORMAT_R8G8B8A8_UNORM && im->fmt != VK_FORMAT_R8G8B8A8_SRGB && im->fmt != VK_FORMAT_R16G16B16A16_SFLOAT && im->fmt != VK_FORMAT_B8G8R8A8_UNORM &&
                                                    im->fmt != VK_FORMAT_B10G11R11_UFLOAT_PACK32 && im->fmt != VK_FORMAT_R16_SFLOAT && im->fmt != VK_FORMAT_R8_UNORM && im->fmt != VK_FORMAT_A2B10G10R10_UNORM_PACK32)) return;
    const view_t *cv = S.rt_has_cview[0] ? &S.rt_cview[0] : NULL;   // the view's level and layer (a cube face of an array, a mip)
    uint32_t lv = cv && cv->set_levels ? cv->base_level : 0, ly = cv && cv->set_layers ? cv->min_layer : 0, w = im->w >> lv ? im->w >> lv : 1, h = im->h >> lv ? im->h >> lv : 1;
    if (lv >= im->levels || ly >= im->layers) lv = ly = 0, w = im->w, h = im->h;
    uint32_t bpp = im->fmt == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : im->fmt == VK_FORMAT_R16_SFLOAT ? 2 : im->fmt == VK_FORMAT_R8_UNORM ? 1 : 4; VkDeviceSize n = (VkDeviceSize)w * h * bpp;
    pdump_t *d = &g_pd[g_npd++];
    *d = (pdump_t){.w = w, .h = h, .f = im->fmt, .pass = g_sub_pass - 1, .present = g_tex_frame,
        .raw = g_pd_raw && im->fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32, .level = lv, .layer = ly,
        .samples = im->samples, .nvn_format = im->nvn_format, .submission = g_set_epoch,
        .serial = S.rt_col[0].serial, .pool = im->pool, .offset = im->off, .draw_setups = g_pd_draw_setups};
    if (d->raw && d->draw_setups) {
        memcpy(d->first_keys, g_pd_first_keys, sizeof d->first_keys);
        memcpy(d->last_keys, g_pd_last_keys, sizeof d->last_keys);
    }
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, n, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &d->b)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, d->b, &rq);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0)};
    VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &d->m)); VKCHK(vkBindBufferMemory(V.dev, d->b, d->m, 0)); VKCHK(vkMapMemory(V.dev, d->m, 0, VK_WHOLE_SIZE, 0, &d->p));
    d->noncoherent = !(V.mem.memoryTypes[ai.memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, lv, ly, 1}, {0, 0, 0}, {w, h, 1}};
    // Image-to-buffer copies require a single-sample source.
    VkImage source = im->img;
    if (im->samples > 1) {
        VKLOG("pass dump %02d: resolving %u samples before readback", g_npd - 1, im->samples);
        source = pass_dump_resolve(cb, im, &c.imageSubresource, c.imageExtent);
    }
    vkCmdCopyImageToBuffer(cb, source, VK_IMAGE_LAYOUT_GENERAL, d->b, 1, &c); vk_img_barrier_all(cb);
}
static void texdump_flush(void) {   // DM_VK_TEXDUMP: outside a render pass (pass_dump runs after its end)
    vkimg_t *im = g_td_im; if (!im || g_pd_state != 1) return; g_td_im = NULL; g_td_done = 1;
    if (im->samples > 1) { VKLOG("texdump: skipping multisampled texture (%u samples)", im->samples); return; }
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(V.pd, im->fmt, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) { VKLOG("texdump: format %d cannot be blitted", im->fmt); return; }
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    for (uint32_t ly = 0; ly < im->layers && ly < 6 && g_npd < PD_MAX; ly++) {
        VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, {im->w, im->h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        VkImage ti; VKCHK(vkCreateImage(V.dev, &ic, NULL, &ti)); VkMemoryRequirements rq; vkGetImageMemoryRequirements(V.dev, ti, &rq);
        VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
        VkDeviceMemory tm; VKCHK(vk_memory_allocate(V.dev, &ma, NULL, &tm)); VKCHK(vkBindImageMemory(V.dev, ti, tm, 0));
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, ti, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
        VkImageBlit r = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, ly, 1}, {{0, 0, 0}, {(int32_t)im->w, (int32_t)im->h, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)im->w, (int32_t)im->h, 1}}};
        vkCmdBlitImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, ti, VK_IMAGE_LAYOUT_GENERAL, 1, &r, VK_FILTER_NEAREST); vk_img_barrier_all(cb);
        pdump_t *d = &g_pd[g_npd++]; *d = (pdump_t){.w = im->w, .h = im->h, .f = VK_FORMAT_R16G16B16A16_SFLOAT, .pass = -100 - (int)ly, .present = g_tex_frame};
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)im->w * im->h * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &d->b)); vkGetBufferMemoryRequirements(V.dev, d->b, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &d->m)); VKCHK(vkBindBufferMemory(V.dev, d->b, d->m, 0)); VKCHK(vkMapMemory(V.dev, d->m, 0, VK_WHOLE_SIZE, 0, &d->p));
        VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {im->w, im->h, 1}};
        vkCmdCopyImageToBuffer(cb, ti, VK_IMAGE_LAYOUT_GENERAL, d->b, 1, &c); vk_img_barrier_all(cb);
        vk_defer_free_image(ti, tm);
    }
    VKLOG("texdump: %ux%u fmt %d layers %u levels %u at pool %#llx+%#llx: dumps with pass -100 - layer", im->w, im->h, im->fmt, im->layers, im->levels, (unsigned long long)im->pool, (unsigned long long)im->off);
}
static void pass_dump_depth(void) {   // the pass's depth (D24S8 / D32 / D16) as a pdump_t with f = the depth format; written as a grayscale stretched between its min and max
    if (g_pd_state != 1 || g_npd >= PD_MAX || !S.rt_has_dep) return;
    vkimg_t *im = vk_tex(&S.rt_dep); if (!im || !(im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT)) return;
    if (im->samples > 1) { VKLOG("pass dump: skipping multisampled depth (%u samples)", im->samples); return; }
    uint32_t bpp = im->fmt == VK_FORMAT_D16_UNORM ? 2 : 4; VkDeviceSize n = (VkDeviceSize)im->w * im->h * bpp;
    pdump_t *d = &g_pd[g_npd++]; *d = (pdump_t){.w = im->w, .h = im->h, .f = im->fmt, .pass = g_sub_pass - 1, .present = g_tex_frame};
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, n, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
    VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &d->b)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, d->b, &rq);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0)};
    VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &d->m)); VKCHK(vkBindBufferMemory(V.dev, d->b, d->m, 0)); VKCHK(vkMapMemory(V.dev, d->m, 0, VK_WHOLE_SIZE, 0, &d->p));
    VkCommandBuffer cb = vk_cmd(); vk_img_barrier_all(cb);
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0, 0, 0}, {im->w, im->h, 1}};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, d->b, 1, &c); vk_img_barrier_all(cb);
}
static inline float half2f(uint16_t h) { uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023, f;
    if (!e) { if (!m) f = s; else { e = 1; while (!(m & 1024)) { m <<= 1; e--; } m &= 1023; f = s | ((e + 112) << 23) | (m << 13); } } else if (e == 31) f = s | 0x7f800000 | (m << 13); else f = s | ((e + 112) << 23) | (m << 13);
    float r; memcpy(&r, &f, 4); return r; }
static void pass_dump_raw(const pdump_t *d, const char *path, int index) {
    const size_t bytes = (size_t)d->w * d->h * 4;  // bufferRowLength=0, one packed 32-bit word per pixel
    char raw_path[1100], meta_path[1120];
    snprintf(raw_path, sizeof raw_path, "%s.raw", path);
    snprintf(meta_path, sizeof meta_path, "%s.json", raw_path);
    FILE *raw = fopen(raw_path, "wb");
    if (!raw) { VKLOG("pass dump %02d: cannot open raw sidecar %s", index, raw_path); return; }
    size_t written = fwrite(d->p, 1, bytes, raw);
    int closed = fclose(raw);
    if (written != bytes || closed) {
        unlink(raw_path);
        VKLOG("pass dump %02d: incomplete raw sidecar %s", index, raw_path);
        return;
    }
    FILE *meta = fopen(meta_path, "wb");
    if (!meta) { unlink(raw_path); VKLOG("pass dump %02d: cannot open raw metadata %s", index, meta_path); return; }
    int result = fprintf(meta,
        "{\"dump_index\":%d,\"present\":%llu,\"submission\":%llu,\"pass\":%d,\"attachment\":0,"
        "\"serial\":%llu,\"pool\":\"0x%llx\",\"offset\":%lld,\"width\":%u,\"height\":%u,"
        "\"format\":%u,\"format_name\":\"VK_FORMAT_B10G11R11_UFLOAT_PACK32\",\"nvn_format\":%u,"
        "\"level\":%u,\"layer\":%u,\"samples\":%u,\"resolved\":%s,\"row_bytes\":%zu,\"bytes\":%zu,"
        "\"draw_setups\":%llu,\"first_shader_keys\":[\"%016llx\",\"%016llx\",\"%016llx\"],"
        "\"last_shader_keys\":[\"%016llx\",\"%016llx\",\"%016llx\"]}\n",
        index, (unsigned long long)d->present, (unsigned long long)d->submission, d->pass,
        (unsigned long long)d->serial, (unsigned long long)d->pool, (long long)d->offset,
        d->w, d->h, (unsigned)d->f, d->nvn_format, d->level, d->layer, d->samples,
        d->samples > 1 ? "true" : "false", (size_t)d->w * 4, bytes, (unsigned long long)d->draw_setups,
        (unsigned long long)d->first_keys[0], (unsigned long long)d->first_keys[1], (unsigned long long)d->first_keys[2],
        (unsigned long long)d->last_keys[0], (unsigned long long)d->last_keys[1], (unsigned long long)d->last_keys[2]);
    closed = fclose(meta);
    if (result < 0 || closed) {
        unlink(raw_path); unlink(meta_path);
        VKLOG("pass dump %02d: incomplete raw metadata %s", index, meta_path);
        return;
    }
    VKLOG("pass dump %02d: raw packed color %zu bytes, serial %llu → %s", index, bytes,
        (unsigned long long)d->serial, raw_path);
}
static int pass_dump_readback_valid(VkDeviceMemory memory, int noncoherent) {
    if (!noncoherent) return 1;
    VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, NULL, memory, 0, VK_WHOLE_SIZE};
    PFN_vkInvalidateMappedMemoryRanges invalidate = (PFN_vkInvalidateMappedMemoryRanges)vkGetDeviceProcAddr(V.dev, "vkInvalidateMappedMemoryRanges");
    return invalidate && invalidate(V.dev, 1, &range) == VK_SUCCESS;
}
static void pass_dump_sample_write(const pdump_sample *sample, const char *root, unsigned index) {
    const pdump_sample_source *s = &sample->source;
    const size_t stride = (size_t)s->width * s->channels * 4, bytes = stride * s->height;
    const char *format = s->format == VK_FORMAT_D32_SFLOAT ? "VK_FORMAT_D32_SFLOAT" :
        s->format == VK_FORMAT_R32_SFLOAT ? "VK_FORMAT_R32_SFLOAT" : "VK_FORMAT_R32G32B32A32_SFLOAT";
    char raw_path[1100], meta_path[1120];
    snprintf(raw_path, sizeof raw_path, "%s/sample_%02u.f32", root ? root : ".", index);
    snprintf(meta_path, sizeof meta_path, "%s.json", raw_path);
    FILE *raw = fopen(raw_path, "wb");
    if (!raw) { VKLOG("pass dump sample raw: cannot open %s", raw_path); return; }
    size_t written = fwrite(sample->mapped, 1, bytes, raw);
    int closed = fclose(raw);
    if (written != bytes || closed) {
        unlink(raw_path); VKLOG("pass dump sample raw: incomplete file %s", raw_path); return;
    }
    FILE *meta = fopen(meta_path, "wb");
    if (!meta) { unlink(raw_path); VKLOG("pass dump sample raw: cannot open %s", meta_path); return; }
    int result = fprintf(meta,
        "{\"present\":%llu,\"submission\":%llu,\"pass\":%d,\"descriptor_pass\":%d,\"shader\":\"%016llx\",\"stage\":%u,\"binding\":%u,"
        "\"serial\":%llu,\"pool\":\"0x%llx\",\"offset\":%lld,\"width\":%u,\"height\":%u,"
        "\"format\":%u,\"format_name\":\"%s\",\"nvn_format\":%u,\"aspect\":%u,\"level\":%u,\"layer\":%u,"
        "\"channel_count\":%u,\"row_bytes\":%zu,\"bytes\":%zu,\"swizzle\":[%u,%u,%u,%u]}\n",
        (unsigned long long)s->present, (unsigned long long)s->submission, s->pass, s->descriptor_pass, (unsigned long long)s->shader, s->stage, s->binding,
        (unsigned long long)s->serial, (unsigned long long)s->pool, (long long)s->offset, s->width, s->height,
        (unsigned)s->format, format, s->nvn_format, s->aspect, s->level, s->layer, s->channels, stride, bytes,
        (unsigned)s->swizzle.r, (unsigned)s->swizzle.g, (unsigned)s->swizzle.b, (unsigned)s->swizzle.a);
    closed = fclose(meta);
    if (result < 0 || closed) {
        unlink(raw_path); unlink(meta_path); VKLOG("pass dump sample raw: incomplete metadata %s", meta_path); return;
    }
    VKLOG("pass dump sample raw: binding %u serial %llu %zu bytes → %s", s->binding, (unsigned long long)s->serial, bytes, raw_path);
}
void vk_pass_dump_poll(uint64_t done_fence) {   // gfx_vk_present.c, every present: start on the switch, write once the GPU finished
    texraw_write(done_fence);
    const char *e = getenv("DM_VK_PASSDUMP");
    if (g_pd_state == 0 && e && atoi(e) > 1) { char n[16]; snprintf(n, sizeof n, "%d", atoi(e) - 1); setenv("DM_VK_PASSDUMP", n, 1); return; }   // =N: the frame after N - 1 more presents
    if (g_pd_state == 0 && e && atoi(e)) { const char *sk = getenv("DM_VK_PASSDUMP_SKIP"); g_pd_skip = sk && !strchr(sk, 'x') ? atoi(sk) : 0;
        snprintf(g_pd_from, sizeof g_pd_from, "%s", sk && strchr(sk, 'x') ? sk : "");
        const char *sz = getenv("DM_VK_PASSDUMP_SIZE"); snprintf(g_pd_size, sizeof g_pd_size, "%s", sz && strcmp(sz, "0") ? sz : "");
        const char *raw = getenv("DM_VK_PASSDUMP_RAW"); g_pd_raw = raw && !strcmp(raw, "1");
        const char *trace = getenv("DM_VK_PASSDUMP_TRACE_SHADER"); char *trace_end = NULL;
        g_pd_trace_shader = trace ? strtoull(trace, &trace_end, 16) : 0;
        if (trace && (trace_end == trace || *trace_end)) g_pd_trace_shader = 0;
        g_pd_trace_remaining = g_pd_trace_shader ? 8 : 0;
        const char *sample = getenv("DM_VK_PASSDUMP_SAMPLE_RAW"); g_pd_sample_raw = g_pd_trace_shader && sample && !strcmp(sample, "1");
        g_pd_sample_collect_n = g_pd_sample_pending_n = g_pd_sample_n = 0; g_pd_sample_bytes = 0;
        { const char *td = getenv("DM_VK_TEXDUMP"); const char *pl = td ? strchr(td, '+') : NULL;
          g_td_width = g_td_height = 0;
          unsigned w, h; char trailing;
          if (td && !pl && sscanf(td, "%ux%u%c", &w, &h, &trailing) == 2 && w && h) { g_td_width = w; g_td_height = h; }
          g_td_pool = pl ? strtoull(td, NULL, 16) : 0; g_td_off = pl ? strtoll(pl + 1, NULL, 16) : g_td_width ? 0 : -1;
          g_td_im = NULL; g_td_done = 0; }
        const char *fr = getenv("DM_VK_PASSDUMP_FRAMES"); g_pd_frames = fr && atoi(fr) > 1 ? atoi(fr) : 1;
        g_pd_state = 1; g_npd = 0; g_pd_draw_setups = 0; setenv("DM_VK_PASSDUMP", "0", 1); VKLOG("pass dump: the next submission's passes from pass %d", g_pd_skip); return; }
    if (g_pd_state == 1 && (g_npd || g_pd_sample_n) && --g_pd_frames > 0 && g_npd < PD_MAX - 8) return;   // DM_VK_PASSDUMP_FRAMES=N: N presents in a row (with DM_VK_PASSDUMP_SIZE)
    if (g_pd_state == 1 && (g_npd || g_pd_sample_n)) { g_pd_state = 2; g_pd_sample_fence = mtl_last_fence() + 1; for (int i = 0; i < g_npd; i++) g_pd[i].fence = g_pd_sample_fence; return; }
    if (g_pd_state != 2 || done_fence < g_pd_sample_fence) return;
    const char *root = getenv("DM_ROOT");
    for (int i = 0; i < g_npd; i++) {
        pdump_t *d = &g_pd[i]; char path[1024]; snprintf(path, sizeof path, "%s/pass_%02d.ppm", root ? root : ".", i);
        VKLOG("pass dump %02d is the submission's pass %d (present %llu)", i, d->pass, (unsigned long long)d->present);
        if (d->raw) {
            if (pass_dump_readback_valid(d->m, d->noncoherent)) pass_dump_raw(d, path, i);
            else VKLOG("pass dump %02d: raw readback cache invalidation failed, sidecar skipped", i);
        }
        FILE *f = fopen(path, "wb"); if (!f) { vkDestroyBuffer(V.dev, d->b, NULL); vk_memory_free(V.dev, d->m, NULL); continue; } fprintf(f, "P6\n%u %u\n255\n", d->w, d->h);
        uint8_t *row = malloc((size_t)d->w * 3); uint64_t bad = 0; float mx = 0, mn = 0;
        if (d->f == VK_FORMAT_D24_UNORM_S8_UINT || d->f == VK_FORMAT_D32_SFLOAT || d->f == VK_FORMAT_D32_SFLOAT_S8_UINT || d->f == VK_FORMAT_D16_UNORM || d->f == VK_FORMAT_X8_D24_UNORM_PACK32) {
            size_t np = (size_t)d->w * d->h; float lo = 1e30f, hi = -1e30f; float *v = malloc(np * sizeof *v);
            for (size_t k = 0; k < np; k++) { float x;
                if (d->f == VK_FORMAT_D16_UNORM) x = ((const uint16_t *)d->p)[k] / 65535.f;
                else if (d->f == VK_FORMAT_D32_SFLOAT || d->f == VK_FORMAT_D32_SFLOAT_S8_UINT) memcpy(&x, (const uint8_t *)d->p + 4 * k, 4);
                else x = (((const uint32_t *)d->p)[k] & 0xffffff) / 16777215.f;
                v[k] = x; if (x < lo) lo = x; if (x > hi) hi = x; }
            for (uint32_t y = 0; y < d->h; y++) { for (uint32_t x = 0; x < d->w; x++) { float t = hi > lo ? (v[(size_t)y * d->w + x] - lo) / (hi - lo) : 0; row[3 * x] = row[3 * x + 1] = row[3 * x + 2] = (uint8_t)(t * 255); } fwrite(row, 1, (size_t)d->w * 3, f); }
            { char rp[1100]; snprintf(rp, sizeof rp, "%s.f32", path); FILE *rf = fopen(rp, "wb"); if (rf) { fwrite(v, sizeof *v, np, rf); fclose(rf); } }   // the values themselves
            free(v); free(row); fclose(f); VKLOG("pass dump %02d: depth %ux%u format %d, values %.6f .. %.9g → %s", i, d->w, d->h, d->f, lo, hi, path);
            vkDestroyBuffer(V.dev, d->b, NULL); vk_memory_free(V.dev, d->m, NULL); continue;
        }
        for (uint32_t y = 0; y < d->h; y++) { for (uint32_t x = 0; x < d->w; x++) {
            if (d->f == VK_FORMAT_R16G16B16A16_SFLOAT || d->f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || d->f == VK_FORMAT_R16_SFLOAT) { float v3[3];
                if (d->f == VK_FORMAT_R16G16B16A16_SFLOAT) { const uint16_t *p = (const uint16_t *)d->p + ((size_t)y * d->w + x) * 4; for (int c = 0; c < 3; c++) v3[c] = half2f(p[c]); }
                else if (d->f == VK_FORMAT_R16_SFLOAT) v3[0] = v3[1] = v3[2] = half2f(((const uint16_t *)d->p)[(size_t)y * d->w + x]);
                else { uint32_t w = ((const uint32_t *)d->p)[(size_t)y * d->w + x];   // 11-bit and 10-bit floats: a half's exponent and top mantissa bits
                    v3[0] = half2f((uint16_t)((w & 0x7ff) << 4)); v3[1] = half2f((uint16_t)((w >> 11 & 0x7ff) << 4)); v3[2] = half2f((uint16_t)((w >> 22 & 0x3ff) << 5)); }
                for (int c = 0; c < 3; c++) { float v = v3[c]; if (v != v || v > 65000.f || v < -65000.f) { bad++; v = 1; } if (v > mx) mx = v; if (v < mn) mn = v; row[3 * x + c] = (uint8_t)(v <= 0 ? 0 : v >= 1 ? 255 : v * 255 + .5f); } }
            else if (d->f == VK_FORMAT_R8_UNORM) row[3 * x] = row[3 * x + 1] = row[3 * x + 2] = ((const uint8_t *)d->p)[(size_t)y * d->w + x];
            else if (d->f == VK_FORMAT_A2B10G10R10_UNORM_PACK32) { uint32_t w = ((const uint32_t *)d->p)[(size_t)y * d->w + x]; for (int c = 0; c < 3; c++) row[3 * x + c] = (uint8_t)((w >> (10 * c) & 0x3ff) >> 2); }
            else { const uint8_t *p = (const uint8_t *)d->p + ((size_t)y * d->w + x) * 4; int bgr = d->f == VK_FORMAT_B8G8R8A8_UNORM; row[3 * x] = p[bgr ? 2 : 0]; row[3 * x + 1] = p[1]; row[3 * x + 2] = p[bgr ? 0 : 2]; } }
            fwrite(row, 1, (size_t)d->w * 3, f); }
        free(row); fclose(f);
        VKLOG("pass dump %02d: %ux%u format %d → %s%s", i, d->w, d->h, d->f, path, d->f == VK_FORMAT_R16G16B16A16_SFLOAT ? "" : "");
        if (d->f == VK_FORMAT_R16G16B16A16_SFLOAT || d->f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || d->f == VK_FORMAT_R16_SFLOAT) VKLOG("   NaN/inf channels %llu, finite values %.3f .. %.3f", (unsigned long long)bad, mn, mx);
        vkDestroyBuffer(V.dev, d->b, NULL); vk_memory_free(V.dev, d->m, NULL);
    }
    for (unsigned i = 0; i < g_pd_sample_n; i++) {
        const pdump_sample *sample = &g_pd_samples[i];
        if (pass_dump_readback_valid(sample->memory, sample->noncoherent)) pass_dump_sample_write(sample, root, i);
        else VKLOG("pass dump sample raw: binding %u readback cache invalidation failed", sample->source.binding);
        vkUnmapMemory(V.dev, sample->memory); vkDestroyBuffer(V.dev, sample->buffer, NULL); vk_memory_free(V.dev, sample->memory, NULL);
    }
    g_npd = 0; g_pd_state = 0; g_pd_raw = 0; g_pd_trace_remaining = 0;
    g_pd_sample_raw = 0; g_pd_sample_n = 0; g_pd_sample_bytes = 0; g_pd_sample_collect_n = g_pd_sample_pending_n = 0;
}
// DM_VK_CRUMBS=1 records each completed pass or dispatch. Consecutive
// dispatches can share a pass number, so each GPU marker has its own sequence.
static int g_crumbs = -1; static VkBuffer g_crumb_buf; static volatile uint32_t *g_crumb;
typedef struct {
    uint64_t sub, present, compute;
    uint32_t groups[3];
    int pass, draw_keys, indirect;
    uint64_t k[8][3];
} crumb_t;
#define CRUMB_COUNT 4096
static crumb_t g_cring[CRUMB_COUNT], g_crumb_pass;
static uint64_t g_cn;
static int crumbs_on(void) {
    if (g_crumbs < 0) { const char *e = getenv("DM_VK_CRUMBS"); g_crumbs = e && atoi(e);
        if (g_crumbs) { VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, 256, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
            VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &g_crumb_buf)); VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, g_crumb_buf, &rq);
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
            VkDeviceMemory m; VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &m)); VKCHK(vkBindBufferMemory(V.dev, g_crumb_buf, m, 0)); void *p; VKCHK(vkMapMemory(V.dev, m, 0, VK_WHOLE_SIZE, 0, &p)); g_crumb = p; g_crumb[0] = 0; } }
    return g_crumbs;
}
static void crumb_draw(uint64_t a, uint64_t b, uint64_t c3) {
    if (!crumbs_on()) return;
    crumb_t *c = &g_crumb_pass;
    for (int i = 0; i < c->draw_keys; i++)
        if (c->k[i][0] == a && c->k[i][1] == b && c->k[i][2] == c3) return;
    if (c->draw_keys < 8) {
        uint64_t *key = c->k[c->draw_keys++];
        key[0] = a; key[1] = b; key[2] = c3;
    }
}
static void crumb_mark(uint64_t compute, const uint32_t *groups, int indirect) {
    if (!crumbs_on()) return;
    crumb_t *c = &g_cring[g_cn++ % CRUMB_COUNT];
    if (compute) {
        *c = (crumb_t){.compute = compute, .indirect = indirect};
        memcpy(c->groups, groups, sizeof c->groups);
    } else {
        *c = g_crumb_pass;
        g_crumb_pass.draw_keys = 0;
    }
    c->sub = mtl_last_fence() + 1;
    c->present = g_tex_frame;
    c->pass = g_sub_pass - 1;
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    vkCmdFillBuffer(cb, g_crumb_buf, 0, 4, (uint32_t)g_cn);
}
void vk_crumbs_report(void) {
    if (g_crumbs <= 0 || !g_crumb || !g_cn) return;
    uint64_t pending = (uint32_t)g_cn - g_crumb[0];
    if (pending > g_cn || pending >= CRUMB_COUNT) {
        VKLOG("[crumbs] GPU completion marker fell outside the retained history");
        return;
    }
    uint64_t done = g_cn - pending;
    for (uint64_t seq = done ? done : 1; seq <= g_cn && seq <= done + 12; seq++) {
        const crumb_t *c = &g_cring[(seq - 1) % CRUMB_COUNT];
        const char *status = seq == done ? "completed" : "queued";
        if (c->compute) {
            VKLOG("[crumbs] %s present %llu submission %llu dispatch %016llx %ux%ux%u%s after pass %d",
                  status, (unsigned long long)c->present, (unsigned long long)c->sub, (unsigned long long)c->compute,
                  c->groups[0], c->groups[1], c->groups[2], c->indirect ? " indirect" : "", c->pass);
        } else {
            VKLOG("[crumbs] %s present %llu submission %llu pass %d",
                  status, (unsigned long long)c->present, (unsigned long long)c->sub, c->pass);
            for (int k = 0; k < c->draw_keys; k++)
                VKLOG("[crumbs]   shaders %016llx %016llx %016llx", (unsigned long long)c->k[k][0],
                      (unsigned long long)c->k[k][1], (unsigned long long)c->k[k][2]);
        }
    }
}
void vk_end_pass(void) {
    if (g_x_listpasses && S.pass_open == 1) { Dl_info di; void *ra = __builtin_return_address(0); uintptr_t base = dladdr((void *)vk_end_pass, &di) ? (uintptr_t)di.dli_fbase : 0; VKLOG("    ended from %#llx (%llu draws)", (unsigned long long)((uintptr_t)ra - base), (unsigned long long)g_pass_draws); }   // (DM_VK_TRACE_PASS=-2: who ends each pass)
    if (S.pass_open == 2 && P_cleared && pass_commit() && S.daspect && P_da.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) g_lrz_cleared = P_att[8].im;   // only clears: the pass still runs, for its load ops
    if (S.pass_open == 1 && S.ncol && S.daspect && (uint64_t)g_pass_draws * S.pass_w * S.pass_h > g_scene_draws) {   // draws times area: a small picture with many draws is not the scene (a split scene pass has few)
        g_scene_draws = (uint64_t)g_pass_draws * S.pass_w * S.pass_h; for (int i = 0; i < 2; i++) { int32_t e = g_pass_bb[2 + i] - (g_pass_bb[i] > 0 ? g_pass_bb[i] : 0), m = (int32_t)(i ? S.pass_h : S.pass_w); g_scene_next[i] = (uint32_t)(e < 0 ? 0 : e < m ? e : m); } }
    if (S.pass_open == 1) { if (S.rp_pass) vkCmdEndRenderPass(vk_cmd()); else vkCmdEndRendering(vk_cmd()); vk_pass_ts(1, S.pass_w, S.pass_h, (uint32_t)S.cfmt[0], (uint32_t)g_pass_draws | (g_pass_draws ? (uint32_t)((g_pass_bb[2] - g_pass_bb[0]) & 0xffff) << 16 : 0), P_scissor_divisor);  pass_dump_samples(); pass_dump(); g_pd_draw_setups = 0; if (g_x_tracepass >= 0 && g_sub_pass - 1 == g_x_tracepass) { setenv("DM_VK_TRACE_PASS", "-1", 1); g_x_tracepass = -1; } }
    if (S.pass_open == 1 && P_linear_written) {
        for (int i = 0; i < S.ncol; i++)
            if (P_linear_written & (1u << i)) vk_tex_writeback_linear(P_att[i].im, &S.rt_col[i], 0);
    }
    if (S.pass_open == 1) for (int i = 0; i < S.ncol; i++)
        if (P_color_depth[i]) copy_depth_color((unsigned)i, 0);
    if (S.pass_open == 1) crumb_mark(0, NULL, 0);
    S.pass_open = 0; S.bound_pipe = VK_NULL_HANDLE; g_tf_in_pass = 0; g_every_pass = 0; g_fb_wrote = g_fb_read = 0;
}
// a pass end before something that reads or writes pool memory other than through a uniform binding (copies, fills, dispatches, buffer ↔ texture
// copies, the submission's end): the deferred uniform updates land first (draws read them through their shadows, so ordinary pass ends keep them)
void vk_end_pass_land(void) { vk_end_pass(); if (vk_sub_open()) vk_ubd_land(vk_cmd()); }
static int pass_whole(VkRect2D r) { return !r.offset.x && !r.offset.y && r.extent.width >= S.pass_w && r.extent.height >= S.pass_h; }
static VkExtent2D attachmentless_extent(void) {
    const float *vp = S.vp[0];
    int viewport_set = vp[2] != 0 || vp[3] != 0;
    double right = viewport_set ? fmax(vp[0], (double)vp[0] + vp[2]) : S.sc_set ? (double)S.sc.x + S.sc.w : 1;
    double bottom = viewport_set ? fmax(vp[1], (double)vp[1] + vp[3]) : S.sc_set ? (double)S.sc.y + S.sc.h : 1;
    return (VkExtent2D){(uint32_t)fmin(fmax(ceil(right), 1), V.props.limits.maxFramebufferWidth),
                        (uint32_t)fmin(fmax(ceil(bottom), 1), V.props.limits.maxFramebufferHeight)};
}
static int begin_pass_for_clear(int overwrite, int draw) {
    int reopen_full_area = 0;
    if (S.pass_open) {
        if (S.pass_open == 1 && P_depth_area_clipped && !rect_contains(P_ri.renderArea, scissor_rect())) {
            reopen_full_area = 1;
            g_depth_area_reopens++;
        } else {
            if (!draw || S.ncol || S.daspect) return 1;
            VkExtent2D extent = attachmentless_extent();
            if (extent.width == S.pass_w && extent.height == S.pass_h) return 1;
        }
        vk_end_pass();
    }
    P_depth_area_clipped = 0;
    P_force_full_depth_area = reopen_full_area;
    int psplit = g_psplit_now; g_psplit_now = 0;   // a pass split (prepare_draw): taken before any early return, so the flag never forces a later pass's cut
    VkCommandBuffer cb = vk_cmd();
    VkRenderingAttachmentInfo *ca = P_ca; memset(ca, 0, sizeof P_ca);
    P_linear_colors = P_linear_written = 0;
    memset(P_color_depth, 0, sizeof P_color_depth);
    for (int i = 0; i < 9; i++) P_att[i].im = NULL;
    VkRenderingAttachmentInfo da = {0}, sa = {0};
    uint32_t w = UINT32_MAX, h = UINT32_MAX, samples = 1; int ncol = 0, have = 0;
    int requested = S.rt_has_dep || S.rt_bad_dep;
    memset(S.cfmt, 0, sizeof S.cfmt);
    for (int i = 0; i < S.rt_n; i++) {
        P_color_slot[i] = (uint8_t)i;
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; ca[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL; ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        requested |= S.rt_has_col[i] || S.rt_bad[i];
        if (!S.rt_has_col[i]) continue;
        const tex_t *texture = &S.rt_col[i];
        const view_t *view = S.rt_has_cview[i] ? &S.rt_cview[i] : NULL;
        tex_t shadow;
        vkimg_t *depth = NULL;
        if (texture->pool && texture->d.format == NVN_FORMAT_DEPTH16 && view && view->set_format && view->format == NVN_FORMAT_R16 &&
            texture->d.samples <= 1 && (texture->d.target == NVN_TEXTURE_TARGET_2D || texture->d.target == NVN_TEXTURE_TARGET_2D_ARRAY)) {
            depth = vk_tex(texture);
            if (!depth || (view->set_levels && view->base_level >= depth->levels) ||
                (view->set_layers && view->min_layer >= depth->layers)) continue;
            vk_tex_prepare(cb, depth);
            shadow = *texture;
            shadow.d.format = NVN_FORMAT_R16;
            texture = &shadow;
        }
        vkimg_t *im; VkImageView v = vk_tex_view(texture, view, 0xff, 0, i == overwrite ? 3 : 1, &im);
        if (!v) continue;
        // Identical attachment views share storage. A masked duplicate can
        // still store its loaded tile over the earlier slot's colour writes.
        if (!g_x_keep_dup_col) for (int j = 0; j < i; j++) {
            if (ca[j].imageView == v) { P_color_slot[i] = (uint8_t)j; break; }
        }
        if (P_color_slot[i] != i) continue;
        P_color_depth[i] = depth;
        if (S.rt_col[i].d.flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET) P_linear_colors |= 1u << i;
        vk_tex_wrote(im, &S.rt_col[i], 1, NULL);
        vk_tex_prepare(cb, im);
        uint32_t lv = S.rt_has_cview[i] && S.rt_cview[i].set_levels ? S.rt_cview[i].base_level : 0;
        uint32_t iw = im->w >> lv ? im->w >> lv : 1, ih = im->h >> lv ? im->h >> lv : 1;
        // Imageless attachment declarations name the selected image mip's
        // dimensions; the render area uses the block view's texel dimensions.
        uint32_t image_w = iw, image_h = ih;
        const vkfmt_t *base_format = vk_fmt(im->nvn_format);
        if (base_format->compressed && vk_view_fmt != im->fmt) {
            const view_t *view = S.rt_has_cview[i] ? &S.rt_cview[i] : NULL;
            const vkfmt_t *view_format = view && view->set_format ? vk_fmt(view->format) : base_format;
            if (view_format && !view_format->compressed) { iw = (iw + base_format->bw - 1) / base_format->bw; ih = (ih + base_format->bh - 1) / base_format->bh; }
        }
        if (iw < w) w = iw; if (ih < h) h = ih; samples = im->samples; have = 1;
        ca[i].imageView = v; S.cfmt[i] = vk_view_fmt; ncol = i + 1; P_att[i].im = im;   // (the view's format: a render pass's attachment and its pipelines take it)
        P_att[i].fmt = vk_view_fmt; P_att[i].layers = vk_view_layers ? vk_view_layers : 1; P_att[i].w = image_w; P_att[i].h = image_h;
    }
    S.dfmt = VK_FORMAT_UNDEFINED; S.daspect = 0;
    if (S.rt_has_dep) {
        vkimg_t *im; VkImageView v = vk_tex_view(&S.rt_dep, S.rt_has_dview ? &S.rt_dview : NULL, 0xff, 0, 1, &im);
        if (v) {
            vk_tex_prepare(cb, im);
            uint32_t lv = S.rt_has_dview && S.rt_dview.set_levels ? S.rt_dview.base_level : 0;
            uint32_t iw = im->w >> lv ? im->w >> lv : 1, ih = im->h >> lv ? im->h >> lv : 1;
            if (iw < w) w = iw; if (ih < h) h = ih; samples = im->samples; have = 1;
            da = (VkRenderingAttachmentInfo){VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, v, VK_IMAGE_LAYOUT_GENERAL, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE};
            S.dfmt = im->fmt; S.daspect = im->aspect; P_att[8].im = im; P_att[8].fmt = vk_view_fmt; P_att[8].layers = vk_view_layers ? vk_view_layers : 1; P_att[8].w = iw; P_att[8].h = ih;
            if (im->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) sa = da;
        }
    }
    if (!have) {
        if (!draw || !S.rt_set || requested) { VKRED_ONCE(30, "draw with no usable render target: skipped"); return 0; }
        // NVN allows an empty attachment set when a draw writes to shader storage or transform feedback.
        VkExtent2D extent = attachmentless_extent(); w = extent.width; h = extent.height;
        static int once; if (!once++) VKLOG("attachmentless pass: draws with no targets at %ux%u", w, h);
    }
    // The cut (DM_VK_CB_DRAWS): only before a pass whose depth attachment no earlier pass of this submission drew with. Adreno keeps a low-resolution copy of a depth
    // attachment (LRZ) that it trusts within a command buffer; a pass that goes on with a depth buffer begun in an earlier command buffer had whole 8x8 blocks of its
    // nearest objects rejected in some frames (NEO: bushes, trees and the phone booth near the camera flickered light blue). DM_VK_X_CUTANY=1 cuts before any pass.
    // The rule looks only at the pass at the cut: a later pass may still go on with a depth buffer drawn before it. Hades II cuts before its depth-less passes and then
    // goes on with the 1280x720 D24S8 of the passes before the cut: its lights went out for single frames while Melinoe walked near them (one-frame dark spikes in
    // 6-23 of 600 recorded frames; 0 with DM_VK_CB_DRAWS=0, also 2-15 with the parts submitted together, 135 without the LRZ touches). Such a pass first gets a texel of its
    // depth written back (lrz_touch), the transfer write that made Adreno drop a stale LRZ for Xenoblade Chronicles 3 (DM_VK_LRZ_TOUCH=0 leaves it out)
    static uint64_t g_cuts; int cut_touch = 0;
    vkimg_t *dim = NULL; if (da.imageView) vk_tex_view(&S.rt_dep, S.rt_has_dview ? &S.rt_dview : NULL, 0xff, 0, 1, &dim);
    if (psplit || (g_x_cbdraws > 0 && g_cb_draws >= g_x_cbdraws && (!dim || dim->depth_sub != g_set_epoch || g_x_cutany))) {   // (a pass split: prepare_draw checked the depth rule and the part budget)
        void vk_cmd_split(void); if (g_x_landcut) vk_ubd_land(vk_cmd());
        if (psplit) vk_cmd_split(); else if (g_ord_parts < 15) { vk_cmd_split(); g_ord_parts++; }   // ordinary cuts as before MAIN_CBS 32 (refused past 15; g_cuts still counts, as it did)
        g_cb_draws = 0; cb = vk_cmd(); g_cuts++;   // no pass is open here; deferred uniform updates stay deferred (draws read their shadows)
    }
    if (dim) { cut_touch = (g_lrz_touch_mask & LRZ_CUT) && dim->depth_sub == g_set_epoch && dim->depth_cut != g_cuts; dim->depth_sub = g_set_epoch; dim->depth_cut = g_cuts; }
    { static int n; uint32_t cs[9] = {0}; int any = 0, mis = 0; uint32_t s0 = 0;   // multisampled passes: every attachment's sample count (they must agree)
      for (int i = 0; i < ncol; i++) if (ca[i].imageView) { vkimg_t *im2; vk_tex_view(&S.rt_col[i], S.rt_has_cview[i] ? &S.rt_cview[i] : NULL, 0xff, 0, 1, &im2); cs[i] = im2 ? im2->samples : 0; if (cs[i] > 1) any = 1; if (!s0) s0 = cs[i]; else if (cs[i] != s0) mis = 1; }
      if (da.imageView) { vkimg_t *im2; vk_tex_view(&S.rt_dep, S.rt_has_dview ? &S.rt_dview : NULL, 0xff, 0, 1, &im2); cs[8] = im2 ? im2->samples : 0; if (cs[8] > 1) any = 1; if (s0 && cs[8] != s0) mis = 1; }
      if ((any || mis) && n < 10) { n++; VKLOG("pass %ux%u samples: colour %u %u %u %u, depth %u%s", w, h, cs[0], cs[1], cs[2], cs[3], cs[8], mis ? " MISMATCH" : ""); } }
    if (!g_x_nobar) vk_img_barrier_all(cb);
    if (cut_touch) lrz_touch(dim, 1);   // (after the barrier: the earlier command buffer's depth writes come first)
    if (g_x_depth) { da.loadOp = sa.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; da.storeOp = sa.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE; }
    if (g_x_color) for (int i = 0; i < ncol; i++) ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    if (g_x_clearpass == g_sub_pass) for (int i = 0; i < ncol; i++) { ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; memset(&ca[i].clearValue, 0, sizeof ca[i].clearValue); }   // (g_sub_pass: the pass about to begin)
    // Layer indices are relative to the attachment views, including 2D-array views of a 3D image.
    // The pass must expose every layer shared by the bound views so a shader can select it.
    uint32_t layers = have ? V.props.limits.maxFramebufferLayers : 1;
    for (int i = 0; i < 9; i++) {
        if (P_att[i].im && P_att[i].layers < layers) layers = P_att[i].layers;
    }
    P_da = da; P_sa = sa; P_cleared = 0;
    P_ri = (VkRenderingInfo){VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, {{0, 0}, {w, h}}, layers, 0, (uint32_t)ncol, P_ca,
                             (S.daspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? &P_da : NULL, (S.daspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? &P_sa : NULL};
    S.pass_open = 2; S.pass_w = w; S.pass_h = h; S.samples = samples; S.ncol = ncol; S.bound_pipe = VK_NULL_HANDLE;
    return 1;
}
static int begin_pass(void) { return begin_pass_for_clear(-1, 1); }
static VkRect2D scissor_rect(void) {
    int32_t x = 0, y = 0; int64_t x1 = S.pass_w, y1 = S.pass_h;
    if (S.sc_set) {
        int64_t sx = S.sc.x, sy = S.sc.y, sx1 = (int64_t)S.sc.x + S.sc.w, sy1 = (int64_t)S.sc.y + S.sc.h;
        if (g_lower_left && !g_flipy) { int64_t t = (int64_t)S.pass_h - sy1; sy1 = (int64_t)S.pass_h - sy; sy = t; }
        if (sx > x) x = (int32_t)sx; if (sy > y) y = (int32_t)sy; if (sx1 < x1) x1 = sx1; if (sy1 < y1) y1 = sy1;
    }
    if (x1 < x) x1 = x; if (y1 < y) y1 = y;
    return (VkRect2D){{x, y}, {(uint32_t)(x1 - x), (uint32_t)(y1 - y)}};
}
static int full_color_clear(const p_clear_color *c) {
    if (S.pass_open || c->index < 0 || c->index >= S.rt_n || !S.rt_has_col[c->index] || (c->mask & 0xf) != 0xf) return 0;
    const tex_t *t = &S.rt_col[c->index];
    int nvn_sparse_pool(const void *);
    if (!vk_atlas_enabled() || !t->pool || !nvn_sparse_pool(t->pool) ||
        t->d.target != NVN_TEXTURE_TARGET_2D || t->d.levels != 1 || t->d.samples > 1) return 0;
    if (S.sc_set && (S.sc.x > 0 || S.sc.y > 0 ||
        (int64_t)S.sc.x + S.sc.w < t->d.width || (int64_t)S.sc.y + S.sc.h < t->d.height)) return 0;
    for (int i = 0; i <= S.rt_n; i++) {
        int depth = i == S.rt_n;
        if (!(depth ? S.rt_has_dep : S.rt_has_col[i])) continue;
        const tex_t *other = depth ? &S.rt_dep : &S.rt_col[i];
        const view_t *view = depth ? (S.rt_has_dview ? &S.rt_dview : NULL) : (S.rt_has_cview[i] ? &S.rt_cview[i] : NULL);
        const vkfmt_t *f = vk_fmt(other->d.format);
        unsigned lv = view && view->set_levels ? view->base_level : 0;
        if (!f || f->compressed || lv >= 32 || other->d.width >> lv < t->d.width ||
            other->d.height >> lv < t->d.height) return 0;
    }
    return 1;
}
static void clear_color(const p_clear_color *c) {
    // an earlier draw of the pass read this attachment directly (feedback_view): it must not see the clear in another tile
    if (S.pass_open && c->index >= 0 && c->index < S.rt_n && P_color_slot[c->index] < S.ncol && (g_fb_read >> P_color_slot[c->index] & 1)) vk_end_pass();
    if (!begin_pass_for_clear(full_color_clear(c) ? c->index : -1, 0)) return;
    if (c->index < 0 || c->index >= S.rt_n) return;
    uint32_t slot = P_color_slot[c->index];
    if (slot >= S.ncol || S.cfmt[slot] == VK_FORMAT_UNDEFINED) return;
    if ((c->mask & 0xf) != 0xf && c->mask) VKRED_ONCE(31, "partial channel clear mask %#x cleared in full", c->mask);
    if (!c->mask) return;
    VkClearAttachment a = {VK_IMAGE_ASPECT_COLOR_BIT, slot, {{{c->rgba[0], c->rgba[1], c->rgba[2], c->rgba[3]}}}};
    const vkfmt_t *f = vk_fmt(S.rt_col[slot].d.format);
    if (f && f->is_int) for (int i = 0; i < 4; i++) { if (f->is_sint) a.clearValue.color.int32[i] = (int32_t)c->rgba[i]; else a.clearValue.color.uint32[i] = c->rgba[i] > 0 ? (uint32_t)c->rgba[i] : 0; }
    VkClearRect r = {scissor_rect(), 0, P_ri.layerCount};
    if (S.pass_open == 2 && (c->mask & 0xf) == 0xf && pass_whole(r.rect)) {   // the whole attachment before any draw: its load op
        P_linear_written |= P_linear_colors & (1u << slot);
        P_ca[slot].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; P_ca[slot].clearValue.color = a.clearValue.color; P_cleared = 1; g_vkst.folded++; return;
    }
    if (!pass_commit()) return;
    if (r.rect.extent.width && r.rect.extent.height) {
        vkCmdClearAttachments(vk_cmd(), 1, &a, 1, &r); g_fb_wrote |= 1u << slot;
        if (g_geometry_census) geometry_census_clear(a.aspectMask, slot, r.rect);
        P_linear_written |= P_linear_colors & (1u << slot);
    }
}
static void clear_ds(const p_clear_ds *c) {
    // With no competing attachment, a full-scissor D32 clear covers the
    // entire sole view. Check before begin_pass_for_clear can page it in.
    // The texture helper verifies the exact storage and precreates the view;
    // keep the original folded clear for rendering and LRZ behavior.
    if (!S.pass_open && S.rt_set && S.rt_has_dep && !S.rt_bad_dep && c->depth_mask &&
        c->depth >= 0.0f && c->depth <= 1.0f) {
        int depth_only = 1;
        for (int i = 0; i < S.rt_n; i++) if (S.rt_has_col[i] || S.rt_bad[i]) depth_only = 0;
        const tex_t *t = &S.rt_dep;
        if (depth_only && (!S.sc_set || (S.sc.x <= 0 && S.sc.y <= 0 &&
            (int64_t)S.sc.x + S.sc.w >= t->d.width && (int64_t)S.sc.y + S.sc.h >= t->d.height)))
            vk_tex_clear_paged_depth(t, S.rt_has_dview ? &S.rt_dview : NULL, c->depth);
    }
    if (!begin_pass_for_clear(-1, 0) || !S.daspect) return;
    VkImageAspectFlags as = (c->depth_mask ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (c->stencil_mask && (S.daspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    as &= S.daspect; if (!as) return;
    VkClearAttachment a = {as, 0, {.depthStencil = {c->depth, (uint32_t)c->stencil}}};
    VkClearRect r = {scissor_rect(), 0, P_ri.layerCount};
    if (S.pass_open == 2 && pass_whole(r.rect) && (!(as & VK_IMAGE_ASPECT_STENCIL_BIT) || (c->stencil_mask & 0xff) == 0xff)) {   // into the load ops
        if (as & VK_IMAGE_ASPECT_DEPTH_BIT) { P_da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; P_da.clearValue.depthStencil = a.clearValue.depthStencil; }
        if (as & VK_IMAGE_ASPECT_STENCIL_BIT) { P_sa.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; P_sa.clearValue.depthStencil = a.clearValue.depthStencil; }
        P_cleared = 1; g_vkst.folded++; return;
    }
    if (!pass_commit()) return;
    if (r.rect.extent.width && r.rect.extent.height) {
        vkCmdClearAttachments(vk_cmd(), 1, &a, 1, &r);
        if (g_geometry_census) geometry_census_clear(as, 0, r.rect);
    }
}

// ---------------- formats and enums ----------------
static VkFormat vertex_format(int f, int want_int, int want_sint) {
    static const uint16_t rgb[] = {VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16_UNORM,
        VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT};
    static const uint16_t rgb_scaled[] = {VK_FORMAT_R8G8B8_USCALED, VK_FORMAT_R8G8B8_SSCALED, VK_FORMAT_R16G16B16_USCALED, VK_FORMAT_R16G16B16_SSCALED, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT};
    VkFormat v;
    if (f >= 0x19 && f <= 0x24) v = (VkFormat)rgb[f - 0x19];
    else if (f >= 0x5D && f <= 0x62) v = (VkFormat)rgb_scaled[f - 0x5D];
    else { const vkfmt_t *e = vk_fmt(f); v = e ? e->vk : VK_FORMAT_UNDEFINED; }
    if (want_int) {   // the shader declared an integer input: the attribute must be an integer format of the same layout
        switch (v) {
        case VK_FORMAT_R32_SFLOAT: return want_sint ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT;
        case VK_FORMAT_R32G32_SFLOAT: return want_sint ? VK_FORMAT_R32G32_SINT : VK_FORMAT_R32G32_UINT;
        case VK_FORMAT_R32G32B32_SFLOAT: return want_sint ? VK_FORMAT_R32G32B32_SINT : VK_FORMAT_R32G32B32_UINT;
        case VK_FORMAT_R32G32B32A32_SFLOAT: return want_sint ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT;
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_USCALED: return want_sint ? VK_FORMAT_R8G8B8A8_SINT : VK_FORMAT_R8G8B8A8_UINT;
        case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R16G16_USCALED: return want_sint ? VK_FORMAT_R16G16_SINT : VK_FORMAT_R16G16_UINT;
        case VK_FORMAT_R16G16B16A16_UNORM: case VK_FORMAT_R16G16B16A16_USCALED: return want_sint ? VK_FORMAT_R16G16B16A16_SINT : VK_FORMAT_R16G16B16A16_UINT;
        default: return v;
        }
    }
    return v;
}
static unsigned vertex_numeric(VkFormat f) {
    switch(f){
#define VERT_NUM(T,N) case VK_FORMAT_R8_##T: case VK_FORMAT_R8G8_##T: case VK_FORMAT_R8G8B8_##T: case VK_FORMAT_R8G8B8A8_##T: case VK_FORMAT_R16_##T: case VK_FORMAT_R16G16_##T: case VK_FORMAT_R16G16B16_##T: case VK_FORMAT_R16G16B16A16_##T: case VK_FORMAT_R32_##T: case VK_FORMAT_R32G32_##T: case VK_FORMAT_R32G32B32_##T: case VK_FORMAT_R32G32B32A32_##T: return N;
        VERT_NUM(UINT,1) VERT_NUM(SINT,2)
#undef VERT_NUM
        case VK_FORMAT_A2B10G10R10_UINT_PACK32:case VK_FORMAT_A2R10G10B10_UINT_PACK32:return 1;
        default:return 0;
    }
}
static const VkBlendFactor BF[0x65] = {
    [1] = VK_BLEND_FACTOR_ZERO, [2] = VK_BLEND_FACTOR_ONE, [3] = VK_BLEND_FACTOR_SRC_COLOR, [4] = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, [5] = VK_BLEND_FACTOR_SRC_ALPHA,
    [6] = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, [7] = VK_BLEND_FACTOR_DST_ALPHA, [8] = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA, [9] = VK_BLEND_FACTOR_DST_COLOR,
    [10] = VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, [11] = VK_BLEND_FACTOR_SRC_ALPHA_SATURATE, [0x10] = VK_BLEND_FACTOR_SRC1_COLOR, [0x11] = VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR,
    [0x12] = VK_BLEND_FACTOR_SRC1_ALPHA, [0x13] = VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA, [0x61] = VK_BLEND_FACTOR_CONSTANT_COLOR, [0x62] = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR,
    [0x63] = VK_BLEND_FACTOR_CONSTANT_ALPHA, [0x64] = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA};
static VkBlendFactor bfac(unsigned f) { return f < 0x65 && (f == 1 || BF[f]) ? BF[f] : VK_BLEND_FACTOR_ONE; }
static VkBlendOp bop(unsigned e) { return e >= 1 && e <= 5 ? (VkBlendOp)(e - 1) : VK_BLEND_OP_ADD; }
static VkCompareOp cmpop(unsigned f) { return f >= 1 && f <= 8 ? (VkCompareOp)(f - 1) : VK_COMPARE_OP_ALWAYS; }
static VkStencilOp sop(unsigned o) { return o >= 1 && o <= 8 ? (VkStencilOp)(o - 1) : VK_STENCIL_OP_KEEP; }
static VkPrimitiveTopology topo(int p) {
    switch (p) { case 0: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST; case 1: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST; case 2: case 3: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
                 case 5: case 8: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; case 6: case 9: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
                 case 0xA: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY; case 0xB: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
                 case 0xC: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY; case 0xD: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY; case 0xE: return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
                 default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; }
}

// ---------------- programs and pipelines ----------------
static uint64_t key64(const uint8_t k[8]) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | k[i]; return v; }
// DM_NVN_SHDUMP (debugging; hle_nvn.c then keeps each program's control sections): a shader missing from the bundle is written to <files>/shader_<key>.bin as its 0x880-byte
// control section followed by its code area (control +0x704 bytes), so it can be looked for in the game files (Xenoblade Chronicles 3's title had one such program)
static void shader_dump(const prog_t *p, unsigned i, uint64_t kk) {
    static int on = -1; if (on < 0) on = getenv("DM_NVN_SHDUMP") != NULL;
    if (!on || i >= p->nstage || !p->sd[i].control || !p->sd[i].data) return;
    uint32_t head[2]; memcpy(head, p->sd[i].control, 8); int nvn2 = head[0] == 0x98761234 && head[1] == 0xc9;
    uint32_t ncode; memcpy(&ncode, (const uint8_t *)p->sd[i].control + (nvn2 ? 0x44 : 0x704), 4);
    const char *dir = getenv("DM_ROOT"); char path[1024]; snprintf(path, sizeof path, "%s/shader_%016llx.bin", dir ? dir : ".", (unsigned long long)kk);
    FILE *f = fopen(path, "wb"); if (!f) return;
    fwrite(p->sd[i].control, 1, nvn2 ? 0xd8 : 0x880, f); if (ncode < (1u << 24)) fwrite((const void *)(uintptr_t)p->sd[i].data, 1, ncode, f); fclose(f);
    VKLOG("shader %016llx written to %s", (unsigned long long)kk, path);
}
static void bind_program(const p_bind_program *bp) {
    // NVN binds by stage mask (vertex 1, fragment 2, geometry 4, tessellation 8 / 0x10, compute 0x20): only the masked stages change, so a game that keeps
    // its vertex and fragment shaders in programs of their own (NEO, AI: THE SOMNIUM FILES) binds them one after the other and draws with both.
    // prog_key's index is the position in the program's shader array (as the game passed them to SetShaders), not the stage: the stage is the bundle's.
    int vk_shader_stage(uint64_t key);
    // A stage mask of 0 replaces no stage: the bits say which stages take this program's shaders, and an empty mask leaves every bound shader alone. Reading
    // it as "all stages" (the old default) cleared them instead, and one BindProgram(program, 0) then made every later draw skip (Skyrim draws nothing after
    // it; the log's "draw skipped ... the program holds <vertex> 0 0 ... stage mask 0x1" is that one early bind still poisoning the pixel stage)
    uint32_t mask = (uint32_t)bp->stages & 0xff;
    for (int st = 0; st < 8; st++) if (mask >> st & 1) { S.sh[st] = NULL; S.declared_sh[st] = 0; }
    S.failed_sh &= ~mask;
    if (mask) S.prog = bp->prog;
    S.prog_mask = mask;
    if (S.prog) for (unsigned i = 0; i < 6; i++) {
        uint8_t k[8]; if (!prog_key(S.prog, i, k)) break;
        uint64_t kk = key64(k); int st = kk ? vk_shader_stage(kk) : -1;
        if (kk && st < 0) {   // the draw or dispatch is skipped. Logged and captured once per shader (the first 16 binds were 4 shaders of Xenoblade Chronicles 3 over and over,
            // which hid others), with no cap: a 256-key cap was full by minute 2 in Ocarina of Time's village, so no later area's shaders were logged or captured
            static nvn_hmap seen = {.klen = sizeof(uint64_t)}; static pthread_mutex_t seen_mu = PTHREAD_MUTEX_INITIALIZER;
            pthread_mutex_lock(&seen_mu); int known = nvn_hm_get(&seen, &kk) != NULL; if (!known) nvn_hm_put(&seen, &kk, &seen); pthread_mutex_unlock(&seen_mu);
            if (!known) { void vk_shader_missing(uint64_t key); vk_shader_missing(kk); shader_dump(S.prog, i, kk); } }
        if (st < 0) st = prog_stage(S.prog, i);
        if (st < 0 || st > 7 || !(mask >> st & 1)) continue;
        S.declared_sh[st] = kk;
        S.sh[st] = vk_shader(kk, st);
        if (!S.sh[st]) S.failed_sh |= 1u << st;
    }
    // DM_VK_PROGBIND=1 (live, a DM_CTL env line, read on each bind): every distinct (program, mask) with the stage the bundle gives each of its keys and
    // what the shadow holds afterwards -- the inventory a draw that loses a stage is traced through. Capped at 200 (a boot binds thousands)
    { static int on = -1; if (on < 0) { const char *e = getenv("DM_VK_PROGBIND"); on = e && atoi(e) != 0; } if (on) {
        static struct { const void *p; uint32_t m; } seen[200]; static int n; int known = 0;
        for (int i = 0; i < n; i++) if (seen[i].p == (const void *)S.prog && seen[i].m == mask) known = 1;
        if (!known && n < 200) {
            seen[n].p = (const void *)S.prog; seen[n].m = mask; n++;
            uint64_t keys[3] = {0}; int stages[3] = {-1,-1,-1};
            if (S.prog) for (unsigned i = 0; i < 3; i++) { uint8_t b[8]; if (prog_key(S.prog, i, b)) { keys[i] = key64(b); stages[i] = keys[i] ? vk_shader_stage(keys[i]) : -1; } }
            VKLOG("progbind %p mask %#x: %016llx stage %d, %016llx stage %d, %016llx stage %d -> vertex %s pixel %s%s", (const void *)S.prog, mask,
                  (unsigned long long)keys[0], stages[0], (unsigned long long)keys[1], stages[1], (unsigned long long)keys[2], stages[2], S.sh[0] ? "bound" : "empty", S.sh[1] ? "bound" : "empty",
                  (!S.sh[0] || !S.sh[1]) ? "   (a stage is empty)" : "");
        } } }
    S.prog_ok = S.sh[7] || (S.sh[0] && (S.sh[1] || S.rast_discard)) || S.sh[5];
}
typedef struct {
    uint64_t key[3]; uint32_t mesh, topo, restart, raster_discard, cull, front, mode, depth_clamp, bias_en;
    uint32_t dt, dw, df, st, sf[2], sfail[2], szfail[2], szpass[2];
    uint32_t nattr; struct { uint32_t loc, binding, fmt, off; } attr[16];
    uint32_t nbind; struct { uint32_t binding, stride, rate, divisor; } bind[17];
    uint32_t ncol, cfmt[8], dfmt, samples, a2c, blend_en, atest, logic_op, wmask[8];   // atest: the alpha test function, 0 without a test (the word was logic_en, always 0, so the PPE3 files keep their meaning)
    struct { uint32_t src, dst, srca, dsta, eq, eqa; } bl[8];
    uint32_t clip_neg1, alt, fdz, depth_only;   // fdz: the fragment shader's variant that writes gl_FragDepth = gl_FragCoord.z; depth_only: no pixel shader, depth written from the vertex stage (a depth prepass)
    uint64_t um[3], im[3], atlas[3];   // integer views and mapped/native atlas modes per stage
    struct {
        uint64_t key[2], um[2], im[2], atlas[2];
        uint32_t points;
    } tess;
} pkey;
enum { PIPE_ALT_ALL = 1, PIPE_ALT_VERTEX = 2, PIPE_ALT_FRAGMENT = 4, PIPE_ALT_FS_VARIANT_SHIFT = 8 };
enum { DRAW_STAGES = 5 };
// Preserve the PPE3 file format and its shipped seeds. Tessellation pipelines use
// the in-memory key and Vulkan driver's own cache until the recipe format is extended.
#define PIPE_RECORD_SIZE offsetof(pkey, tess)
_Static_assert(PIPE_RECORD_SIZE == 1016, "PPE3 record layout changed");
#include "gfx_vk_gpl.inc"
static nvn_hmap g_pipes = {.klen = sizeof(pkey)}; static pthread_mutex_t g_pipe_mu = PTHREAD_MUTEX_INITIALIZER;   // the replay thread and the prewarm threads
static VkPipeline build_pipeline(const pkey *k, VkPipelineLayout layout, vkshader_t *const stg[DRAW_STAGES]);
static void pipe_record(const pkey *k);
static pthread_cond_t g_pipe_ready=PTHREAD_COND_INITIALIZER;
// Value2 reserves one key while its compiler runs outside the global mutex.
// The replay waits for that exact key; prewarm can move on to unrelated keys.
static VkPipeline pipeline_claim(const pkey *k,int wait,int replay) {
    pthread_mutex_lock(&g_pipe_mu);
    VkPipeline p=nvn_hm_get(&g_pipes,k);
    if(p==(VkPipeline)2 && wait){
        uint64_t wait_begin = replay && g_op_profile ? tnow() : 0;
        uint64_t started=replay ? vk_pace_compile_start() : 0;
        do {pthread_cond_wait(&g_pipe_ready,&g_pipe_mu);p=nvn_hm_get(&g_pipes,k);} while(p==(VkPipeline)2);
        if(started)vk_pace_compile_end(started);
        if (wait_begin) {
            uint64_t end = tnow();
            if (end - wait_begin >= 4000000)
                DM_REPORT_LOG("[pipeline wait] shaders=%016llx/%016llx/%016llx tid=%d begin_ns=%llu end_ns=%llu ms=%.3f",
                    (unsigned long long)k->key[0], (unsigned long long)k->key[1], (unsigned long long)k->key[2],
                    (int)gettid(), (unsigned long long)wait_begin, (unsigned long long)end, (end - wait_begin) / 1e6);
        }
    }
    if(!p)nvn_hm_put(&g_pipes,k,(VkPipeline)2);
    pthread_mutex_unlock(&g_pipe_mu);return p;
}
static VkPipeline pipeline_publish(const pkey *k,VkPipeline p,int record) {
    if(!p)p=(VkPipeline)1;
    pthread_mutex_lock(&g_pipe_mu);nvn_hm_put(&g_pipes,k,p);if(record && p!=(VkPipeline)1)pipe_record(k);
    pthread_cond_broadcast(&g_pipe_ready);pthread_mutex_unlock(&g_pipe_mu);return p;
}
// The last key and its pipeline (the replay thread's only; pipelines are never dropped): runs of draws with one pipeline skip the 992-byte hash and the lock
static pkey g_last_k; static VkPipeline g_last_p;
static VkPipeline graphics_pipeline(const pkey *k, VkPipelineLayout layout, vkshader_t *const stg[DRAW_STAGES]) {
    if (g_last_p && !memcmp(k, &g_last_k, sizeof *k)) return g_last_p == (void *)1 ? VK_NULL_HANDLE : g_last_p;
    VkPipeline p=pipeline_claim(k,1,1);
    if (p) { g_last_k = *k; g_last_p = p; return p == (void *)1 ? VK_NULL_HANDLE : p; }
    vk_shader_lead_trace("demand_begin", k->key[0], k->key[1], k->key[2]);
    uint64_t started=vk_pace_compile_start();
    p=build_pipeline(k,layout,stg);
    if(started)vk_pace_compile_end(started);
    vk_shader_lead_trace("demand_end", k->key[0], k->key[1], k->key[2]);
    p=pipeline_publish(k,p,1);
    g_last_k=*k;g_last_p=p;
    return p == (void *)1 ? VK_NULL_HANDLE : p;
}
// ---- pipeline prewarm: exact pipeline states are recorded in DM_ROOT/vk_pipelines.bin.
// Later boots can prepare them on background threads, or before replay with
// DM_VK_PREWARM_SYNC=1. This moves known first-use compilation out of gameplay;
// unseen states still compile when used. DM_VK_NOPREWARM disables both modes.
#define PIPE_MAGIC 0x33455050u   // "PPE3": atlas specialization modes are part of the pipeline key
#include "gfx_vk_recipes.inc"
static FILE *g_prec;
static int g_mesh_recipe_only;
static void pipeline_recipe_record(const pkey *key,int graphics) {
    static FILE *file[2];static int opened[2];static nvn_hmap seen[2]={{.klen=sizeof(pkey)},{.klen=sizeof(pkey)}};
    if (key->tess.points) return;
    if(nvn_hm_get(&seen[graphics],key))return;
    if(!opened[graphics]){opened[graphics]=1;const char *root=getenv("DM_ROOT");if(!root)return;
        char path[1024];snprintf(path,sizeof path,"%s/%s",root,graphics?"prospective-pipelines.ppe":"indirect-pipelines.ppe");file[graphics]=fopen(path,"wb");
        uint32_t header[2]={PIPE_MAGIC,PIPE_RECORD_SIZE};if(file[graphics])fwrite(header,sizeof header,1,file[graphics]);
    }
    if(file[graphics]){fwrite(key,PIPE_RECORD_SIZE,1,file[graphics]);fflush(file[graphics]);nvn_hm_put(&seen[graphics],key,(void*)1);}
}
static int shader_recipe_only(const pkey *key) {
    if(!g_x_recipe_keys)return 0;
    const char *filter=getenv("DM_VK_PIPELINE_RECIPE_KEYS");if(!filter || !*filter)return 0;
    int match=!strcmp(filter,"all");
    for(unsigned i=0;i<3 && !match;i++)if(key->key[i]){char text[17];snprintf(text,sizeof text,"%016llx",(unsigned long long)key->key[i]);
        for(const char *p=filter;*p;){const char *end=strchr(p,',');size_t n=end?(size_t)(end-p):strlen(p);if(n==16 && !memcmp(p,text,16)){match=1;break;}if(!end)break;p=end+1;}}
    if(match)pipeline_recipe_record(key,1);return match;
}
static void pipe_record(const pkey *k) {   // under g_pipe_mu
    if (!g_prec || k->alt || k->tess.points) return;   // DM_VK_SPV_ALT's pipelines are a debugging run's own
    fwrite(k, PIPE_RECORD_SIZE, 1, g_prec); fflush(g_prec);
}
static pkey *g_pw; static size_t g_pw_n; static volatile size_t g_pw_next, g_pw_done;
static size_t g_seed_n, g_seed_done, g_seed_ready;
static uint64_t g_seed_start;
void vk_prewarm_stats(uint64_t *processed,uint64_t *total){*processed=__atomic_load_n(&g_pw_done,__ATOMIC_ACQUIRE);*total=g_pw_n;}
// A shipped recipe can have been captured on a GPU with a different choice
// of vertex or attachment formats. The draw will request its own exact key.
static int seed_formats_supported(const pkey *k) {
    const VkPhysicalDeviceLimits *limits = &V.props.limits;
    if (k->ncol > limits->maxColorAttachments || k->nbind > limits->maxVertexInputBindings ||
        k->nattr > limits->maxVertexInputAttributes) return 0;
    VkFormatProperties props;
    for (size_t i = 0; i < k->nattr; i++) {
        vkGetPhysicalDeviceFormatProperties(V.pd, (VkFormat)k->attr[i].fmt, &props);
        if (!(props.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) return 0;
    }
    for (size_t i = 0; i < k->ncol; i++) {
        if (!k->cfmt[i]) continue;
        vkGetPhysicalDeviceFormatProperties(V.pd, (VkFormat)k->cfmt[i], &props);
        if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) ||
            !(limits->framebufferColorSampleCounts & k->samples)) return 0;
    }
    if (k->dfmt) {
        vkGetPhysicalDeviceFormatProperties(V.pd, (VkFormat)k->dfmt, &props);
        if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) ||
            (fmt_has_depth(k->dfmt) && !(limits->framebufferDepthSampleCounts & k->samples)) ||
            (fmt_has_stencil(k->dfmt) && !(limits->framebufferStencilSampleCounts & k->samples))) return 0;
    }
    return 1;
}
static int prewarm_pipeline(const pkey *k, int seed) {
    if (!k->key[0] || k->nattr > 16 || k->nbind > 17 || k->ncol > 8 || k->alt || k->topo == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST ||
        (k->mesh && (!V.has_mesh || (k->key[2] && !V.has_task))) ||
        (!k->mesh && k->key[2] && !V.has_gs)) return 0;
    for (size_t i = 0; i < k->nattr; i++)
        if (k->attr[i].loc >= 16 || k->attr[i].binding > 16) return 0;
    for (size_t i = 0; i < k->nbind; i++) if (k->bind[i].binding > 16) return 0;
    if (seed && !seed_formats_supported(k)) return 0;
    vkshader_t *stg[DRAW_STAGES] = {0};
    VkDescriptorSetLayout dsl[5] = {0};
    pkey normalized = *k;
    int nsets = 0;
    for (int i = 0; i < 3; i++) {
        if (!k->key[i] || (i == 1 && k->raster_discard)) continue;
        int stage = k->mesh ? (i == 0 ? 7 : i == 2 ? 6 : 1) : i;
        stg[i] = vk_shader(k->key[i], stage);
        if (!stg[i]) return 0;
        normalized.um[i] &= ~stg[i]->compare_arrays;
        normalized.im[i] &= ~stg[i]->compare_arrays;
        int set = stg[i]->set;
        dsl[set] = stg[i]->dsl;
        if (set + 1 > nsets) nsets = set + 1;
    }
    // Existing recipes may have counted an unrelated integer texture in a
    // comparison array. Prewarm the key the corrected draws will request.
    k = &normalized;
    VkPipeline p = pipeline_claim(k, seed, 0);
    if (p) return p != (VkPipeline)1 && p != (VkPipeline)2;
    vk_shader_lead_trace("prewarm_begin", k->key[0], k->key[1], k->key[2]);
    p = build_pipeline(k, vk_pipeline_layout(dsl, nsets, k->mesh, k->atest != 0), stg);
    if (p && p != (VkPipeline)1) {
        vk_shader_lead_trace("prewarm_ready", k->key[0], k->key[1], k->key[2]);
        pipeline_publish(k, p, 0);
        return 1;
    }
    // Speculative creation can fail on a different GPU. Let a waiting draw
    // retry in its own context rather than keeping a failed prewarm entry.
    pthread_mutex_lock(&g_pipe_mu);
    nvn_hm_del(&g_pipes, k);
    pthread_cond_broadcast(&g_pipe_ready);
    pthread_mutex_unlock(&g_pipe_mu);
    return 0;
}
static void *prewarm_thread(void *arg) {
    if(!arg){pthread_setname_np(pthread_self(), "vk prewarm");setpriority(PRIO_PROCESS, 0, 10);}   // async workers use idle cores; synchronous startup retains replay policy
    for (;;) {
        size_t i = __atomic_fetch_add(&g_pw_next, 1, __ATOMIC_RELAXED); if (i >= g_pw_n) break;
        int seed = i < g_seed_n;
        int ready = prewarm_pipeline(g_pw + i, seed);
        if (seed) {
            if (ready) __atomic_add_fetch(&g_seed_ready, 1, __ATOMIC_RELAXED);
            if (__atomic_add_fetch(&g_seed_done, 1, __ATOMIC_ACQ_REL) == g_seed_n)
                VKLOG("prewarm: %zu of %zu profile pipelines ready in %.2f ms",
                      __atomic_load_n(&g_seed_ready, __ATOMIC_RELAXED), g_seed_n, (tick() - g_seed_start) / 1e6);
        }
        size_t d = __atomic_add_fetch(&g_pw_done, 1, __ATOMIC_RELAXED);
        if (d == g_pw_n || d % 500 == 0) VKLOG("prewarm: %zu of %zu pipelines", d, g_pw_n);
    }
    return NULL;
}
static void prewarm_start(void) {
    const char *root = getenv("DM_ROOT"); if (!root) return;
    char path[1024]; snprintf(path, sizeof path, "%s/vk_pipelines.bin", root);
    g_prec = open_learned_recipes(path, &g_pw, &g_pw_n);
    if (getenv("DM_VK_NOPREWARM")) { VKLOG("prewarm: off (DM_VK_NOPREWARM), %zu pipelines recorded", g_pw_n); return; }
    size_t learned = g_pw_n;
    g_seed_n = prepend_profile_recipes(&g_pw, &g_pw_n);
    if (g_seed_n) {
        VKLOG("prewarm: queued %zu profile pipelines first, %zu unique total with %zu learned", g_seed_n, g_pw_n, learned);
        g_seed_start = tick();
    }
    if (!g_pw_n) { VKLOG("prewarm: 0 pipelines recorded"); return; }
    if(getenv("DM_VK_PREWARM_SYNC") && atoi(getenv("DM_VK_PREWARM_SYNC"))){VKLOG("prewarm: preparing %zu recorded pipelines before replay on one thread",g_pw_n);prewarm_thread((void*)1);vk_pipeline_cache_save();return;}
    long nc = sysconf(_SC_NPROCESSORS_ONLN); int nt = nc >= 8 ? 3 : nc >= 4 ? 2 : 1;
    VKLOG("prewarm: %zu recorded pipelines on %d threads", g_pw_n, nt);
    for (int i = 0; i < nt; i++) { pthread_t t; pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED); pthread_create(&t, &a, prewarm_thread, NULL); pthread_attr_destroy(&a); }
}
static VkPipeline build_pipeline(const pkey *k, VkPipelineLayout layout, vkshader_t *const stg[DRAW_STAGES]) {
    const char *capture = getenv("DM_VK_PIPE_CAPTURE"), *root = getenv("DM_ROOT");
    if (!k->tess.points && root && capture && (!strcmp(capture, "all") || strtoull(capture, NULL, 16) == k->key[0])) {
        // Unlike successful-pipeline recording, retain the exact state before
        // entering the native compiler so an abort can be reproduced alone.
        char path[1024]; snprintf(path, sizeof path, "%s/pipeline_%016llx.ppe", root, (unsigned long long)k->key[0]);
        uint32_t header[2] = {PIPE_MAGIC, PIPE_RECORD_SIZE};
        pthread_mutex_lock(&g_pipe_mu);
        FILE *file = fopen(path, "wb");
        if (file) { fwrite(header, sizeof header, 1, file); fwrite(k, PIPE_RECORD_SIZE, 1, file); fclose(file); }
        pthread_mutex_unlock(&g_pipe_mu);
    }
    VkPipeline p;
    VkPipelineShaderStageCreateInfo ss[DRAW_STAGES]; uint32_t ns = 0;
    VkSpecializationInfo atlas_info[DRAW_STAGES]; VkSpecializationMapEntry atlas_entries[DRAW_STAGES][64]; uint32_t atlas_values[DRAW_STAGES][64];
    VkShaderStageFlagBits fl[DRAW_STAGES] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
                                           VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT};
    if (k->mesh) { fl[0] = VK_SHADER_STAGE_MESH_BIT_EXT; fl[2] = VK_SHADER_STAGE_TASK_BIT_EXT; }
    // Match scalar shader interfaces across the active stages. Control to evaluation links use per-patch and per-vertex arrays.
    const vkshader_t *fs = stg[1] && !k->raster_discard ? stg[1] : NULL; uint32_t xo[DRAW_STAGES] = {0};
    const vkshader_t *after_vertex = stg[3] ? stg[3] : stg[2] ? stg[2] : fs;
    if (!k->mesh && stg[0] && after_vertex) xo[0] = after_vertex->in_locs & ~stg[0]->out_locs;
    if (stg[4]) xo[4] = (stg[2] ? stg[2]->in_locs : fs ? fs->in_locs : 0) & ~stg[4]->out_locs;
    if (!k->mesh && stg[2]) xo[2] = (fs ? fs->in_locs : 0) & ~stg[2]->out_locs;
    uint32_t ou = 0, oi = 0, vu=0, v_int=0;
    if(!k->mesh && stg[0])for(uint32_t a=0;a<k->nattr;a++){
        unsigned loc=k->attr[a].loc,num=vertex_numeric((VkFormat)k->attr[a].fmt);
        unsigned declared=stg[0]->local[1]>>loc&1?2:stg[0]->local[2]>>loc&1?1:0;
        if(num && num!=declared){if(num==1)vu|=1u<<loc;else v_int|=1u<<loc;}
    }
    // cfmt is already in the pipeline key; use the actual attachment view type.
    for (uint32_t i = 0; i < k->ncol; i++) {
        int num = vk_color_num((VkFormat)k->cfmt[i]);
        if (num == 1) ou |= 1u << i; else if (num == 2) oi |= 1u << i;
    }
    for (int i = 0; i < DRAW_STAGES; i++) {
        if (!stg[i] || (i == 1 && k->raster_discard)) continue;
        uint64_t um = i < 3 ? k->um[i] : k->tess.um[i - 3];
        uint64_t im = i < 3 ? k->im[i] : k->tess.im[i - 3];
        uint64_t atlas = i < 3 ? k->atlas[i] : k->tess.atlas[i - 3];
        uint32_t stage_xo = xo[i];
        uint32_t pm = k->mesh && i == 1 ? stg[0]->mesh.primitive_mask : 0;
        int alternate = k->alt == PIPE_ALT_ALL || ((k->alt & PIPE_ALT_VERTEX) && i == 0);
        // DM_VK_SPV_ALT: the shader's file whatever variant was asked for (a skinned mesh's integer vertex inputs are the file's to declare);
        // a pixel shader's extra outputs stay off the marker, where they would read as a numbered probe
        if (alternate && !k->mesh && (i != 1 || !xo[i])) stage_xo = xo[i] | 1u << 31;
        if (i == 1 && (k->alt & PIPE_ALT_FRAGMENT)) {
            unsigned variant = k->alt >> PIPE_ALT_FS_VARIANT_SHIFT;
            // This diagnostic module retains the bundle's bindings and interface.
            // A mesh with per-primitive outputs needs input qualifiers rewritten too.
            // When the original fragment needs a runtime transform, keep that transform.
            if (!k->tess.points && (k->mesh || !k->key[2]) && !pm && !um && !im && !xo[i] && !k->fdz && !k->atest && !(ou | oi))
                stage_xo = (1u << 31) | variant;
            else VKLOG("shader %016llx: scoped fragment alternative %u skipped (bindings %#llx/%#llx, outputs %#x, fragment depth %u, integer outputs %#x/%#x, mesh primitive mask %#x)",
                       (unsigned long long)stg[i]->key, variant, (unsigned long long)um, (unsigned long long)im, xo[i], k->fdz, ou, oi, pm);
        }
        VkShaderModule mod = vk_shader_module(stg[i], um, im, stage_xo, i == 1 && k->fdz, pm, i == 1 ? ou : i==0?vu:0, i == 1 ? oi : i==0?v_int:0, (k->mesh&2)!=0 && i!=1, i == 1 ? k->atest : 0);
        if (!mod) return VK_NULL_HANDLE;
        vk_shader_atlas_info(stg[i],atlas,&atlas_info[i],atlas_entries[i],atlas_values[i]);
        ss[ns++] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, fl[i], mod, "main", stg[i]->atlas_specs?&atlas_info[i]:NULL};
    }
    VkShaderModule nomod = VK_NULL_HANDLE;
    if (k->depth_only && !k->raster_discard && !stg[1]) {
        // An empty fragment shader, so the pipeline is valid and no colour is written: the draw writes depth only, as a program without a pixel shader
        // does on the hardware. 45 words of SPIR-V 1.0, from glslangValidator on "#version 450\nvoid main() {}", checked with spirv-val
        static const uint32_t noop[] = {
            0x07230203u, 0x00010000u, 0x0008000bu, 0x00000006u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0006000bu,
            0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
            0x0005000fu, 0x00000004u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x00030010u, 0x00000004u, 0x00000007u,
            0x00030003u, 0x00000002u, 0x000001c2u, 0x00040005u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x00020013u,
            0x00000002u, 0x00030021u, 0x00000003u, 0x00000002u, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u,
            0x00000003u, 0x000200f8u, 0x00000005u, 0x000100fdu, 0x00010038u,
        };
        VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof noop, noop};
        VkResult sr = vkCreateShaderModule(V.dev, &smi, NULL, &nomod);
        if (sr == VK_SUCCESS) ss[ns++] = (VkPipelineShaderStageCreateInfo){VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, nomod, "main", NULL};
        else VKRED_ONCE(90, "the empty fragment shader for a depth-only draw was refused by the driver (%d)", sr);
    }
    VkVertexInputAttributeDescription ad[16]; VkVertexInputBindingDescription bd[17]; VkVertexInputBindingDivisorDescriptionEXT dd[17]; uint32_t ndd = 0;
    for (uint32_t i = 0; i < k->nattr; i++) ad[i] = (VkVertexInputAttributeDescription){k->attr[i].loc, k->attr[i].binding, (VkFormat)k->attr[i].fmt, k->attr[i].off};
    for (uint32_t i = 0; i < k->nbind; i++) { bd[i] = (VkVertexInputBindingDescription){k->bind[i].binding, k->bind[i].stride, (VkVertexInputRate)k->bind[i].rate};
        if (k->bind[i].rate && k->bind[i].divisor > 1) dd[ndd++] = (VkVertexInputBindingDivisorDescriptionEXT){k->bind[i].binding, k->bind[i].divisor}; }
    VkPipelineVertexInputDivisorStateCreateInfoEXT dvs = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT, NULL, ndd, dd};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, ndd ? &dvs : NULL, 0, k->nbind, bd, k->nattr, ad};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, (VkPrimitiveTopology)k->topo, k->restart};
    VkPipelineTessellationStateCreateInfo tess = {VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, NULL, 0, k->tess.points};
    VkPipelineViewportDepthClipControlCreateInfoEXT dcc = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT, NULL, k->clip_neg1};
    VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, k->clip_neg1 && V.has_depth_clip_ctl ? &dcc : NULL, 0, 1, NULL, 1, NULL};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, NULL, 0, k->depth_clamp, k->raster_discard,
        k->mode == 0 ? VK_POLYGON_MODE_POINT : k->mode == 1 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL, k->cull, k->front ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE,
        k->bias_en, 0, 0, 0, 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, (VkSampleCountFlagBits)k->samples, 0, 0, NULL, k->a2c, 0};
    VkStencilOpState sf = {sop(k->sfail[0]), sop(k->szpass[0]), sop(k->szfail[0]), cmpop(k->sf[0]), 0xff, 0xff, 0}, sb = {sop(k->sfail[1]), sop(k->szpass[1]), sop(k->szfail[1]), cmpop(k->sf[1]), 0xff, 0xff, 0};
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, NULL, 0, k->dt, k->dt && k->dw, cmpop(k->df), 0, k->st, sf, sb, 0, 1};
    VkPipelineColorBlendAttachmentState cba[8];
    // Two live A/B switches for a material that draws but never reaches the target (Skyrim's actor skin: armour, hair and eyes draw, the skin does not):
    // DM_VK_NOBLEND=1 turns blending off for every attachment, DM_VK_NOWMASK=1 forces the colour write mask to all four bits. Each read at use, so a DM_CTL
    // env line flips it in a running game and the player can say whether the missing material appears
    const char *nb = getenv("DM_VK_NOBLEND"), *nw = getenv("DM_VK_NOWMASK");   // read per pipeline build (pipelines are keyed and reused, so this is rare)
    int noblend = nb && atoi(nb) != 0, nowmask = nw && atoi(nw) != 0;
    // A draw with no pixel shader is a depth-only draw: on the GPU the vertex stage runs and the rasterizer writes depth, which is how Skyrim's depth prepass
    // works (and its shading pass then tests depth EQUAL against what this wrote). Vulkan wants a fragment stage, so an empty one is used and no colour is
    // written: the depth comes from the vertex stage's position, as on the hardware
    for (uint32_t i = 0; i < k->ncol; i++) cba[i] = (VkPipelineColorBlendAttachmentState){k->depth_only ? 0 : (noblend ? 0 : ((k->blend_en >> i) & 1)), bfac(k->bl[i].src), bfac(k->bl[i].dst), bop(k->bl[i].eq),
        bfac(k->bl[i].srca), bfac(k->bl[i].dsta), bop(k->bl[i].eqa), k->depth_only ? 0 : (nowmask ? 0xf : k->wmask[i])};
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, (VkLogicOp)k->logic_op, k->ncol, cba, {0, 0, 0, 0}};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
                            VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_LINE_WIDTH};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, sizeof dyn / sizeof *dyn, dyn};
    VkFormat cf[8]; for (uint32_t i = 0; i < k->ncol; i++) cf[i] = (VkFormat)k->cfmt[i];
    VkFormat df = (VkFormat)k->dfmt;
    int has_stencil = df == VK_FORMAT_D24_UNORM_S8_UINT || df == VK_FORMAT_D32_SFLOAT_S8_UINT || df == VK_FORMAT_S8_UINT;
    VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, k->ncol, cf, df == VK_FORMAT_S8_UINT ? VK_FORMAT_UNDEFINED : df, has_stencil ? df : VK_FORMAT_UNDEFINED};
    VkRenderPass prp = rp_on() ? rp_compat(k->ncol, k->cfmt, k->dfmt, k->samples) : VK_NULL_HANDLE;   // with render passes, pipelines are made against a compatible one
    if (!prp && !V.has_dynrender) return (VkPipeline)1;   // no compatible render pass and no dynamic rendering: no valid pipeline (pass_commit skips such passes)
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, prp ? NULL : &rci, 0, ns, ss, k->mesh ? NULL : &vi, k->mesh ? NULL : &ia, k->tess.points ? &tess : NULL, &vs, &rs, &ms, &ds, &cb, &dy, layout, prp, 0, VK_NULL_HANDLE, -1};
    // The geometry bridge shares its key with the fragment module. Apply
    // coarser shading only to those color materials, leaving depth, UI and
    // unrelated postprocessing at their normal fragment rate.
    int coarse = V.has_coarse_fragment && k->samples == 1 && k->ncol && !k->raster_discard &&
                 k->key[1] && k->key[1] == k->key[2] && !k->fdz;
    VkPipelineFragmentShadingRateStateCreateInfoKHR shading = {
        VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR, ci.pNext, {2, 2},
        {VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR}};
    if (coarse) ci.pNext = &shading;
    // Isolate a driver compiler stall while keeping the fragment active.
    const char *noopt = getenv("DM_VK_PIPE_NOOPT");
    if (noopt && k->key[1] && strtoull(noopt, NULL, 16) == k->key[1])
        ci.flags |= VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;
    VkPipeline library=VK_NULL_HANDLE;VkPipelineLibraryCreateInfoKHR linking={.sType=VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR,.libraryCount=1,.pLibraries=&library};
    VkGraphicsPipelineLibraryCreateInfoEXT subsets={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT,.pNext=&linking,.flags=VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT|VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT|VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT};
    if(V.has_gpl && prp && !k->mesh && !k->raster_discard && !coarse){
        for(uint32_t i=0;i<ns;i++)if(ss[i].stage==VK_SHADER_STAGE_FRAGMENT_BIT){library=fragment_library(k,layout,prp,&ss[i],&ms,&ds);
            if(library){memmove(ss+i,ss+i+1,(ns-i-1)*sizeof *ss);ns--;ci.stageCount=ns;ci.pDepthStencilState=NULL;ci.pNext=&subsets;}break;}
    }
    int trace_compile=getenv("DM_VK_PIPE_TIMING") && atoi(getenv("DM_VK_PIPE_TIMING"));uint64_t compile_start=tick();
    if(trace_compile)VKLOG("pipeline begin shaders=%016llx/%016llx/%016llx atlas=%016llx flags=%#x",(unsigned long long)k->key[0],(unsigned long long)k->key[1],(unsigned long long)k->key[2],(unsigned long long)k->atlas[1],ci.flags);
    VkPipelineCreationFeedback feedback={0};
    VkPipelineCreationFeedbackCreateInfo feedback_ci={.sType=VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,.pNext=ci.pNext,.pPipelineCreationFeedback=&feedback};
    if(V.has_cache_feedback)ci.pNext=&feedback_ci;
    uint64_t driver_start = trace_compile ? tnow() : 0;
    VkResult r = vkCreateGraphicsPipelines(V.dev, V.pcache, 1, &ci, NULL, &p);
    if (driver_start) {
        uint64_t end = tnow();
        if (end - driver_start >= 4000000)
            DM_REPORT_LOG("[pipeline compile] kind=graphics shaders=%016llx/%016llx/%016llx tid=%d begin_ns=%llu end_ns=%llu ms=%.3f",
                (unsigned long long)k->key[0], (unsigned long long)k->key[1], (unsigned long long)k->key[2],
                (int)gettid(), (unsigned long long)driver_start, (unsigned long long)end, (end - driver_start) / 1e6);
    }
    if(r==VK_SUCCESS)crash_watch_work_completed();
    if(!r)vk_pipeline_cache_compiled(V.has_cache_feedback?&feedback:NULL);
    uint64_t compile_ns=tick()-compile_start;
    if (r == VK_SUCCESS && compile_ns >= 2000000000ull) vk_pipeline_cache_schedule();
    if(trace_compile || compile_ns>50000000ull)VKLOG("pipeline end result=%d ms=%.2f shaders=%016llx/%016llx/%016llx",r,compile_ns/1e6,(unsigned long long)k->key[0],(unsigned long long)k->key[1],(unsigned long long)k->key[2]);
    if (nomod != VK_NULL_HANDLE) vkDestroyShaderModule(V.dev, nomod, NULL);   // the empty fragment stage is per pipeline; the pipeline keeps what it needs
    static uint64_t n; uint64_t c = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if (r) { LOG("[RED] [vk] graphics pipeline failed (%d): shaders %016llx %016llx %016llx", r, (unsigned long long)k->key[0], (unsigned long long)k->key[1], (unsigned long long)k->key[2]); p = (VkPipeline)1; }
    else if (c % 200 == 0) VKLOG("%llu graphics pipelines", (unsigned long long)c);
    __atomic_add_fetch(&g_vkst.pipes_built, 1, __ATOMIC_RELAXED);
    return p;   // (VkPipeline)1 = failed
}

// ---------------- descriptors ----------------
static uint64_t c2_handle(int st, int off) {   // the driver's handle table c2, as dmsh_build.py lays it out
    if (off >= 0x20 && off < 0x120) return S.tex[st][(off - 0x20) / 8];
    if (off >= 0x120 && off < 0x160) return S.img[st][(off - 0x120) / 8];
    if (off >= 0x168 && off < 0x568) return S.tex[st][128 + (off - 0x168) / 8];
    if (off >= 0x568 && off < 0x968) return S.samp[st][(off - 0x568) / 8];
    return 0;
}
static uint32_t ubo_word(int st, int reg, int off) {
    const p_bind_buf *u = reg >= 0 && reg < 16 ? &S.ubo[st][reg] : NULL; uint32_t v = 0;
    if (u && u->addr && off >= 0 && (uint64_t)off + 4 <= (u->size ? u->size : 4) &&
        vk_pool_of(u->addr, (uint64_t)off + 4)) vk_ubd_read(u->addr + off, 4, (uint8_t *)&v);   // with the deferred updates
    return v;
}
// The texture handle of a binding whose handle is in a uniform buffer, with its separate sampler's field. A shader ORs the two words together in either order, so the
// word the translator names first can be the sampler's: 237,960 of Stellar Blade's 732,750 pairs. Read as a texture it is ID 0, and the fog draw multiplied the whole
// scene by the placeholder's 0. The word with a texture ID is the texture's (offsets do not tell: FFX keeps the sampler first, Stellar Blade the texture).
// shortcut: a null texture masked out of a combined handle takes the sampler word's texture, mark masked pairs in the bundle if a game has one
static uint32_t ubo_tex_handle(int st, const dmsv_bind *b, int k) {
    uint32_t t = ubo_word(st, b->reg, b->off + 8 * k);
    if (b->samp != RS_UBO) return t;
    uint32_t s = ubo_word(st, b->samp_arg & 0xff, b->samp_arg >> 8);
    if (!(t & 0xfffff)) { uint32_t w = t | (s & 0xfff00000); t = s; s = w; }
    return (t & 0xfffff) | (s & 0xfff00000);
}
// Unlike command-buffer binds, handles read from game memory still index the
// descriptor pools bound at this draw. Resolve the fields separately: host
// registry indices can exceed the width of the guest texture or sampler field.
static int ubo_pool_id(uint32_t id, const dpool_t *pool, int base) {
    if (!id || (pool && id >= (uint32_t)pool->n)) return 0;
    return base + (int)id;
}
static int texture_id(const dmsv_bind *b, uint64_t handle) {
    uint32_t id = handle & 0xfffff;
    if (b->kind == RK_TEX_UBO || b->kind == RK_IMG_UBO || b->kind == RK_TBUF_UBO)
        return ubo_pool_id(id, S.tex_pool, S.tex_base);
    return (int)id;
}
static uint32_t g_dispatch[3], g_draw_binst;static uint64_t g_dispatch_ind;
#define SB_ALIGN 256   // storage buffers are bound from this boundary below their address (porttools/android/shader_vk.py SB_ALIGN, which the shaders were translated for)
static void drv_segment(int st, int bank, uint8_t *d) {
    memset(d, 0, 0x1000);
    if(((unsigned)bank - DMSH_PUSH_BANK < DMSH_PUSH_BANKS)){memcpy(d,S.push[bank-DMSH_PUSH_BANK][st==5],DMSH_PUSH_SIZE);return;}
    if (bank == 0) {
        int base = st == 0 ? 0x110 : st == 5 ? 0x310 : st == 1 ? 0x510 : st == 6 ? 0x670 : st == 7 ? 0x770 : -1;
        if (base >= 0) for (int r = 0; r < 16; r++) { uint64_t a = S.ssbo[st][r].addr; uint32_t n = (uint32_t)S.ssbo[st][r].size; memcpy(d + base + 16 * r, &a, 8); memcpy(d + base + 16 * r + 8, &n, 4); }
        if (st != 5) { const float mp = 2047.0f; memcpy(d + 0x610, &mp, 4); memcpy(d + 0x644, &g_draw_binst, 4); }
        else { memcpy(d + DMSH_C0_DISPATCH, g_dispatch, 12);if(S.sh[5] && S.sh[5]->nvn2)memcpy(d+DMSH_C0_DISPATCH_NVN2,g_dispatch,12);for (int r = 0; r < 16; r++) { uint64_t a = S.ubo[5][r].addr; uint32_t n = (uint32_t)S.ubo[5][r].size; memcpy(d + 0x210 + 16 * r, &a, 8); memcpy(d + 0x210 + 16 * r + 8, &n, 4); } }
    } else if(bank==2)for (int off = 0x20; off < 0x968; off += 8) { uint64_t h = c2_handle(st, off); memcpy(d + off, &h, 8); }
    else die("[RED] [vk] unsupported driver constant bank %d",bank);
}
static p_bind_buf pushed_storage(int st, const dmsv_bind *b) {
    p_bind_buf range = {0};
    if ((unsigned)b->reg - DMSH_PUSH_BANK >= DMSH_PUSH_BANKS || b->off < 0 || b->off > DMSH_PUSH_SIZE - 8) return range;
    const uint8_t *words = S.push[b->reg - DMSH_PUSH_BANK][st == 5] + b->off;
    memcpy(&range.addr, words, sizeof range.addr);
    if (b->samp_arg > 0 && b->off <= DMSH_PUSH_SIZE - 12) {
        uint32_t size;
        memcpy(&size, words + 8, sizeof size);
        range.size = ((uint64_t)size + 3) & ~3ull;
        if (range.size < (uint32_t)b->samp_arg) range.size = (uint32_t)b->samp_arg;
    } else if (!(b->off & 15) && b->off <= DMSH_PUSH_SIZE - 16) {
        uint32_t size, reserved;
        memcpy(&size, words + 8, sizeof size);
        memcpy(&reserved, words + 12, sizeof reserved);
        if (!reserved) range.size = size;
    }
    return range;
}
#include "gfx_vk_texture_expr.inc"
// vk_samp_by_id without the registry lock while no sampler ID was registered with other parameters (g_samp_gen): a 32-slot texture array took the lock
// per slot, a lock the game thread takes for every texture it registers (DM_NVN_ASYNC). VkSamplers are never destroyed, so a kept handle stays valid
extern uint64_t g_samp_gen;
static VkSampler samp_cached(int sid) {
    enum { SC = 1024 }; static struct { uint64_t gen; int sid; VkSampler s; } c[SC]; unsigned k = (unsigned)sid % SC;
    uint64_t g = __atomic_load_n(&g_samp_gen, __ATOMIC_ACQUIRE);   // read before the lookup: a registration racing it leaves the entry outdated, never wrong and current
    if (c[k].gen == g && c[k].sid == sid) return c[k].s;
    VkSampler s = vk_samp_by_id(sid); c[k].gen = g; c[k].sid = sid; c[k].s = s; return s;
}
static VkSampler samp_for(int st, const dmsv_bind *b, uint64_t texh, int compare) {
    int sid = 0;
    switch (b->samp) {
    case RS_NONE:
        // Combined UBO handles and c2 array elements include their sampler
        // ID even when the bundle omits a separate sampler source.
        if (b->kind != RK_TEX_UBO && b->kind != RK_TEX_C2A) break;
        /* fall through */
    case RS_TEX: case RS_UBO:
        sid = b->kind == RK_TEX_UBO ? ubo_pool_id((uint32_t)texh >> 20, S.samp_pool, S.samp_base) : (int)(texh >> 20);
        break;
    case RS_SLOT: sid = b->samp_arg >= 0 && b->samp_arg < 128 ? (int)(S.samp[st][b->samp_arg] >> 20) : 0; break;
    case RS_ID: sid = b->samp_arg; break;
    default: break;
    }
    VkSampler s = sid ? samp_cached(sid) : VK_NULL_HANDLE;
    if (g_tracing) { char d[256]; void vk_samp_describe(int sid, char *out, size_t n); vk_samp_describe(sid, d, sizeof d); VKLOG("  binding %d: %s", b->binding, d); }
    return s ? s : compare ? vk_dummy_compare_sampler() : vk_dummy_sampler();
}
// texture views by ID within a submission: a draw's texture arrays (32 slots) looked every slot up again, each through the registry's and the view table's
// locks (NEO: about 2 ms a frame). An entry holds while no texture ID is registered again and no view is dropped (g_tex_gen)
enum { TVC = 4096 };
static struct { uint64_t epoch, gen, sparse_epoch; int tid, dim, arr, storage, num, nearest; VkImageView v; vkimg_t *im; } g_tvc[TVC];
static uint64_t g_desc_sparse_epoch;
static int g_desc_sparse_snapshot;
// what a view's texels are, as gfx_vk_shader.c's integer-texel variants need it: 0 float, 1 uint (unsigned integer formats, a stencil), 2 int
static int view_num(const tex_t *t, const view_t *v) {
    const vkfmt_t *f = vk_fmt(v && v->set_format ? v->format : t->d.format); if (!f) return 0;
    if (f->depth || f->stencil) return f->stencil && (!f->depth || t->stencil || (v && v->set_dsmode && v->dsmode == 1));   // vk_tex_view's aspect
    return f->is_int ? (f->is_sint ? 2 : 1) : 0;
}
static uint64_t g_num_um, g_num_im, g_num_atlas;   // integer view ordinals and active atlas binding numbers
static struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view, source_view;
    vkimg_t *source;
    VkFormat format;
    VkComponentMapping components;
    uint32_t width, height;
    uint64_t last_use, epoch;
    VkImage source_image;
} g_feedback[8];
enum { FEEDBACK_NONE, FEEDBACK_RASTER, FEEDBACK_COMPUTE };
static int g_feedback_mode;
static uint64_t g_feedback_use;
static unsigned g_feedback_used;
static vkimg_t *g_feedback_storage[96];
static unsigned g_feedback_storage_count;
// NVN shows rendering to texture reads only from the game's next barrier on, so a draw may read a snapshot taken since the last one
// (the Metal backend's rule, fb_prepare in nvn_mtl.m). A snapshot for every such draw cost Breath of the Wild's first scene 39 ms of GPU instead of 12.
static uint64_t g_fb_epoch = 1;   // barriers, copies, dispatches and submissions so far: what can change what a read may see
static uint32_t g_fb_wrote, g_fb_read, g_fb_draw_writes, g_fb_draw_read;   // colour attachments: written / read directly by earlier draws of the open pass; the same for this draw

// A draw or dispatch can sample the previous contents of a colour image it
// also writes. Copy outside rendering and bind the snapshot as the sampled view.
static VkImageView feedback_view(vkimg_t *image, VkImageView original) {
    if (!g_feedback_mode || !image || !original || image->aspect != VK_IMAGE_ASPECT_COLOR_BIT ||
        image->samples != 1 || image->levels != 1 || image->layers != 1 || image->d != 1 ||
        !(image->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return original;
    int overlap = 0;
    if (g_feedback_mode == FEEDBACK_RASTER) {
        uint32_t written = g_fb_wrote | g_fb_draw_writes, direct = 0;
        for (int i = 0; i < S.ncol; i++) if (P_att[i].im == image) { overlap = 1; if (!(written >> i & 1) && P_ca[i].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD) direct |= 1u << i; else { direct = 0; break; } }
        if (direct) { g_fb_draw_read |= direct; return original; }   // nothing in this pass changes it: its memory holds what the draw may read
    } else {
        for (unsigned i = 0; i < g_feedback_storage_count; i++) overlap |= g_feedback_storage[i] == image;
    }
    if (!overlap) return original;

    VkImageViewCreateInfo view;
    if (!vk_tex_view_description(image, original, &view) || view.viewType != VK_IMAGE_VIEW_TYPE_2D ||
        view.format != image->fmt) return original;
    int match = -1, empty = -1, oldest = -1;
    for (unsigned i = 0; i < sizeof g_feedback / sizeof g_feedback[0]; i++) {
        const typeof(g_feedback[0]) *entry = &g_feedback[i];
        if (g_feedback_used & (1u << i)) {
            if (entry->source == image && entry->source_view == original) return entry->view;
            continue;
        }
        if (g_feedback_mode == FEEDBACK_RASTER && entry->image && entry->epoch == g_fb_epoch && entry->source == image &&
            entry->source_image == image->img && entry->source_view == original) { g_feedback_used |= 1u << i; g_feedback[i].last_use = ++g_feedback_use; return entry->view; }
        if (!entry->image) { if (empty < 0) empty = i; continue; }
        if (oldest < 0 || entry->last_use < g_feedback[oldest].last_use) oldest = i;
        if (entry->width == image->w && entry->height == image->h && entry->format == view.format &&
            !memcmp(&entry->components, &view.components, sizeof view.components)) match = i;
    }
    int slot = match >= 0 ? match : empty >= 0 ? empty : oldest;
    if (slot < 0) return original;
    g_feedback_used |= 1u << slot;
    typeof(g_feedback[0]) *snapshot = &g_feedback[slot];
    snapshot->last_use = ++g_feedback_use;
    snapshot->epoch = g_feedback_mode == FEEDBACK_RASTER ? g_fb_epoch : 0;
    snapshot->source_image = image->img;
    vk_end_pass();
    VkCommandBuffer cb = vk_cmd();
    if (match < 0) {
        if (snapshot->view) vk_defer_free_view(snapshot->view);
        if (snapshot->image) vk_defer_free_image(snapshot->image, snapshot->memory);
        VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, view.format,
            {image->w, image->h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        VKCHK(vkCreateImage(V.dev, &info, NULL, &snapshot->image));
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(V.dev, snapshot->image, &requirements);
        VkMemoryAllocateInfo memory = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, requirements.size,
            vk_mem_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &memory, NULL, &snapshot->memory));
        VKCHK(vkBindImageMemory(V.dev, snapshot->image, snapshot->memory, 0));
        view.image = snapshot->image;
        VKCHK(vkCreateImageView(V.dev, &view, NULL, &snapshot->view));
        VkImageMemoryBarrier transition = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
            snapshot->image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, NULL, 0, NULL, 1, &transition);
        snapshot->width = image->w;
        snapshot->height = image->h;
        snapshot->format = view.format;
        snapshot->components = view.components;
        VKLOG("colour feedback snapshot: %ux%u format %d", image->w, image->h, view.format);
    }
    VkImageCopy region = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
                          {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {image->w, image->h, 1}};
    vk_img_barrier_all(cb);
    vkCmdCopyImage(cb, image->img, VK_IMAGE_LAYOUT_GENERAL, snapshot->image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    vk_img_barrier_all(cb);
    snapshot->source = image;
    snapshot->source_view = original;
    return snapshot->view;
}

static uint64_t image_handle(int st, const dmsv_bind *b) {
    if (b->kind == RK_IMG_UBO) return ubo_word(st, b->reg, b->off);
    return b->reg >= 0 && b->reg < 32 ? S.img[st][b->reg] : 0;
}

static void compute_feedback_prepare(const vkshader_t *shader) {
    g_feedback_storage_count = 0;
    for (int i = 0; i < shader->nbind && g_feedback_storage_count < sizeof g_feedback_storage / sizeof g_feedback_storage[0]; i++) {
        const dmsv_bind *b = &shader->b[i];
        if (b->desc != RD_STORAGE || (b->kind != RK_IMG && b->kind != RK_IMG_UBO)) continue;
        int tid = texture_id(b, image_handle(5, b));
        const tex_t *texture;
        if (!tid || !vk_tex_by_id(tid, NULL, &texture)) continue;
        vkimg_t *image = vk_tex(texture);
        if (image) g_feedback_storage[g_feedback_storage_count++] = image;
    }
    g_feedback_used = 0;
    g_feedback_mode = g_feedback_storage_count ? FEEDBACK_COMPUTE : FEEDBACK_NONE;
}

#include "gfx_vk_capture.inc"
#include "gfx_vk_mesh_capture.inc"
extern uint64_t g_tex_gen;
static int sampled_format_needs_nearest(VkFormat format) {
    // The selected physical device and its format features are fixed.
    enum { FORMATS = 32 };
    static _Thread_local struct { VkFormat format; int valid, nearest; } cache[FORMATS];
    unsigned key = (unsigned)format % FORMATS;
    if (!cache[key].valid || cache[key].format != format) {
        VkFormatProperties features;
        vkGetPhysicalDeviceFormatProperties(V.pd, format, &features);
        int nearest = !(features.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        cache[key] = (typeof(cache[0])){format, 1, nearest};
    }
    return cache[key].nearest;
}
static int tex_desc_for(int st, const dmsv_bind *b, uint64_t h, VkDescriptorImageInfo *ii, int storage, int compare, VkDescriptorBufferInfo *atlas_meta, vkimg_t **image_out) {   // the view's view_num
    int tid = texture_id(b, h); const view_t *v = NULL; const tex_t *t = NULL;
    if (image_out) *image_out = NULL;
    ii->imageLayout = VK_IMAGE_LAYOUT_GENERAL; ii->sampler = storage ? VK_NULL_HANDLE : samp_for(st, b, h, compare); ii->imageView = VK_NULL_HANDLE;
    if (atlas_meta) *atlas_meta=(VkDescriptorBufferInfo){vk_zero_buffer(),0,65536};
    if (!storage && (b->flags & 16) && tid && vk_tex_by_id(tid,&v,&t) && t) {
        int directional=!S.sh[st] || b->binding>=64 || ((S.sh[st]->atlas_directional>>b->binding)&1);
        static int trace_anisotropy=-1;if(trace_anisotropy<0)trace_anisotropy=getenv("DM_VK_ATLAS_TRACE") && atoi(getenv("DM_VK_ATLAS_TRACE"));
        samp_par parameters;if(trace_anisotropy && directional && t->pool && t->pool->vp && vk_samp_parameters(ii->sampler,&parameters) && parameters.aniso>1)
            VKLOG("sparse directional anisotropy binding: stage=%d shader=%016llx binding=%u format=%#x target=%u size=%ux%ux%u levels=%u aniso=%g",st,(unsigned long long)(S.sh[st]?S.sh[st]->key:0),b->binding,t->d.format,t->d.target,t->d.width,t->d.height,t->d.depth,t->d.levels,parameters.aniso);
        VkDescriptorBufferInfo meta; int atlas=vk_atlas_descriptor(t,v,ii->sampler,ii,&meta,directional);
        if(g_atlas_census_shader && S.sh[st] && S.sh[st]->key==g_atlas_census_shader && b->binding<64 && !g_atlas_census_seen[st][b->binding][!!atlas]){
            g_atlas_census_seen[st][b->binding][!!atlas]=1;
            VKLOG("atlas binding census: stage %d shader %016llx binding %u atlas %d serial %llu format %#x %ux%ux%u levels %u flags %#x",
                st,(unsigned long long)S.sh[st]->key,b->binding,!!atlas,(unsigned long long)t->serial,t->d.format,t->d.width,t->d.height,t->d.depth,t->d.levels,t->d.flags);}
        if(atlas){
            if(g_atlas_mute_all || (st==g_atlas_mute_stage && S.sh[st] && S.sh[st]->key==g_atlas_mute_shader && (int)b->binding==g_atlas_mute_binding)){
                ii->imageView=vk_dummy_view(b->dim==0xff?1:b->dim,b->flags&1,(b->flags&2)!=0,0,0);ii->sampler=vk_dummy_sampler();return 0;}
            if(atlas_meta)*atlas_meta=meta;if(b->binding<64)g_num_atlas|=1ull<<b->binding;return 0;}
    }
    unsigned view_flags = b->flags & (1 | 8);   // arrayed and wrapped 1D fetch
    unsigned ck = ((unsigned)tid * 2654435761u ^ (unsigned)b->dim * 97u ^ view_flags ^ (unsigned)storage*7919u) % TVC;
    if (tid && g_var_now != 3 && !g_tracing && g_tvc[ck].epoch == g_set_epoch && g_tvc[ck].gen == g_tex_gen && g_tvc[ck].tid == tid && g_tvc[ck].dim == b->dim && g_tvc[ck].arr == view_flags && g_tvc[ck].storage == storage &&
        (!g_lazy_sparse || !g_tvc[ck].im || !g_tvc[ck].im->sparse_snapshot || g_tvc[ck].sparse_epoch == g_desc_sparse_epoch) &&
        (!compare || (g_tvc[ck].im && (g_tvc[ck].im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && !g_tvc[ck].num))) {
        if (g_tvc[ck].im && g_tvc[ck].im->sparse_snapshot) g_desc_sparse_snapshot = 1;
        if (g_tvc[ck].nearest) ii->sampler = vk_samp_nearest(ii->sampler);
        ii->imageView = storage ? g_tvc[ck].v : feedback_view(g_tvc[ck].im, g_tvc[ck].v);
        if (g_geometry_census) geometry_census_sample(g_tvc[ck].im, ii->imageView, st, b->binding);
        if (image_out) *image_out = g_tvc[ck].im;
        vk_tex_note_use(g_tvc[ck].im); vk_texdump_note(g_tvc[ck].im); return g_tvc[ck].num;
    }
    int num = 0;
    if (tid && g_var_now != 3 && (t || (vk_tex_by_id(tid, &v, &t) && t))) {
        if (compare) {
            const vkfmt_t *f = vk_fmt(v && v->set_format ? v->format : t->d.format);
            if (!f || !f->depth || view_num(t, v)) return 0;
        }
        if(vk_atlas_candidate(t))VKLOG("compressed sparse binding missing atlas: stage=%d binding=%d flags=%#x dim=%d storage=%d handle=%#llx format=%#x target=%u %ux%ux%u levels=%u",st,b->binding,b->flags,b->dim,storage,(unsigned long long)h,t->d.format,t->d.target,t->d.width,t->d.height,t->d.depth,t->d.levels);
        vkimg_t *im = NULL;
        if (!storage && view_flags == 8 && b->dim == 1 && t->d.target == NVN_TEXTURE_TARGET_BUFFER)
            ii->imageView = vk_tbuf_rows_view(t, v, &im);
        else ii->imageView = vk_tex_view(t, v, b->dim, b->flags & 1, storage ? 2 : 0, &im);
        if (g_geometry_census && ii->imageView) geometry_census_sample(im, ii->imageView, st, b->binding);
        if (storage && im) { vk_tex_mark_gpu_write(im); vk_tex_wrote(im, t, 2, NULL); }
        if (g_tracing) VKLOG("  texture handle %#llx id %d: %ux%u nvn format %#x target %d serial %llu pool %p+%#llx size %#llx → image %p (%ux%u fmt %d layers %u levels %u) view %p", (unsigned long long)h, tid, t->d.width, t->d.height, t->d.format, t->d.target,
                             (unsigned long long)t->serial, (const void *)t->pool, (unsigned long long)t->off, (unsigned long long)t->L.size, (void *)im, im ? im->w : 0, im ? im->h : 0, im ? im->fmt : 0, im ? im->layers : 0, im ? im->levels : 0, (void *)ii->imageView);
        if (g_tracing) VKLOG("  image descriptor: stage %d binding %u %s view format %d nvn flags %#x image usage %#x", st, b->binding,
                             storage ? "storage" : "sampled", vk_view_fmt, t->d.flags, im ? im->usage : 0);
        if(g_tracing && im) { VkImageViewCreateInfo description;
            if(vk_tex_view_description(im,ii->imageView,&description)) {
                VKLOG("  sampled mapping RGBA %u %u %u %u; texture mapping set %u bits %#x; view mapping set %u",
                    description.components.r,description.components.g,description.components.b,description.components.a,t->set_swz,t->swz,v?v->set_swizzle:0);
                if (g_pd_trace_active && !storage) VKLOG("pass dump sample: present %llu submission %llu pass %d stage %d binding %u serial %llu pool %#llx offset %lld format %u level %u layer %u",
                    (unsigned long long)g_tex_frame, (unsigned long long)g_set_epoch, g_sub_pass - 1, st, b->binding, (unsigned long long)t->serial,
                    (unsigned long long)im->pool, (long long)im->off, description.format, description.subresourceRange.baseMipLevel, description.subresourceRange.baseArrayLayer);
            } }
        if(st==5)cscap_image(b,im,ii->imageView,ii->sampler,storage);
        if (g_mesh_isolate == MESH_ISOLATE_CAPTURE)
            mesh_capture_image(st, b, im, ii, storage);
        vk_tex_note_use(im);
        if (ii->imageView) {
            if (im && im->sparse_snapshot) g_desc_sparse_snapshot = 1;
            int nearest = 0;
            num = view_num(t, v);
            if (!storage) {
                nearest = sampled_format_needs_nearest(vk_view_fmt);
                if (nearest) ii->sampler = vk_samp_nearest(ii->sampler);
            }
            g_tvc[ck] = (typeof(g_tvc[0])){g_set_epoch, g_tex_gen, g_desc_sparse_epoch, tid, b->dim, view_flags, storage, num, nearest, ii->imageView, im};
            if (image_out) *image_out = im;
            if (!storage) {
                VkImageView original = ii->imageView;
                ii->imageView = feedback_view(im, original);
                if (g_pd_sample_collecting) pass_dump_sample_note(st, b, im, t->serial, original, ii->imageView);
            }
        }
    }
    if (!ii->imageView) {
        if (compare) return 0;   // the caller fills unused comparison-array elements with depth views
        const vkfmt_t *f = t ? vk_fmt(t->d.format) : NULL;
        ii->imageView = vk_dummy_view(b->dim == 0xff ? 1 : b->dim, b->flags & 1, (b->flags & 2) != 0, storage, f && f->is_int); num = f && f->is_int ? (f->is_sint ? 2 : 1) : 0;
        if (!storage && num) ii->sampler = vk_samp_nearest(ii->sampler);
    }
    return num;
}
#include "gfx_vk_shadow_pool.inc"
// Reuse within a submission (the cache is emptied when it begins, vk_exec_reset): descriptor sets by their whole content (layout, and every buffer range,
// view, sampler and texel buffer view written), and driver segments by their bytes. Unity draws many times with the same bindings, and every new set
// is an allocation and a vkUpdateDescriptorSets; the driver segment's copy is shared so that a set using it can match.
enum { SETC = 8192, DRVC = 1024 };
static struct { uint64_t h, epoch; VkDescriptorSetLayout l; VkDescriptorSet set; } g_setc[SETC];
static struct { uint64_t h, epoch; VkBuffer b; VkDeviceSize o; } g_drvc[DRVC];
typedef struct { uint64_t epoch; VkBuffer buffer; VkDeviceSize offset; } drv_c2_memo_t;
static drv_c2_memo_t g_drv_c2[8];
static uint64_t g_drv_c2_hits, g_drv_c2_builds, g_drv_c2_checks;
uint64_t g_set_hits, g_set_new, g_ns_set_build, g_ns_set_hash, g_ns_set_new;   // descriptor sets: reused, new; time collecting their descriptors, hashing them, allocating and writing new ones
// content hash of descriptor sets and driver segments: 8 bytes a step (a set with 32-slot texture arrays is several KB, which byte-wise FNV took milliseconds a frame over)
static inline uint64_t fnv(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p; size_t i = 0;
    for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, b + i, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}
static void drv_shared_content(int st, int bank, VkBuffer *buf, VkDeviceSize *off) {   // one copy per distinct content in the submission
    uint8_t d[0x1000]; drv_segment(st, bank, d);
    // only the bytes drv_segment can write are hashed (bank 0 ends at 0x648, or 0x870 for task/mesh storage tables; c2 ends at 0x968; the rest is always zero): 4 KB was 512 hash steps a segment
    uint64_t h = fnv(0xcbf29ce484222325ull, d, ((unsigned)bank - DMSH_PUSH_BANK < DMSH_PUSH_BANKS)?DMSH_PUSH_SIZE:bank ? 0x968 : st >= 6 ? 0x870 : 0x648); unsigned k = (unsigned)(h % DRVC);
    int indirect=st==5 && bank==0 && g_dispatch_ind;
    if (!indirect && g_drvc[k].epoch == g_set_epoch && g_drvc[k].h == h && !g_x_nodrvc) { *buf = g_drvc[k].b; *off = g_drvc[k].o; return; }
    uint8_t *p = vk_scratch(0x1000, V.props.limits.minUniformBufferOffsetAlignment, buf, off); memcpy(p, d, sizeof d);
    if(indirect){
        VkBuffer source;VkDeviceSize offset;if(!vk_buf_at(g_dispatch_ind,12,&source,&offset) || offset%4)die("[RED] [vk] indirect dispatch arguments outside a valid aligned buffer");
        // Arguments may be written by earlier GPU commands. Each dispatch gets
        // fresh driver storage so later copies cannot alter earlier dispatches.
        VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);VkBufferCopy copy[2]={{offset,*off+DMSH_C0_DISPATCH,12},{offset,*off+DMSH_C0_DISPATCH_NVN2,12}};
        vkCmdCopyBuffer(cb,source,*buf,S.sh[5]->nvn2?2:1,copy);vk_img_barrier_all(cb);return;
    }
    g_drvc[k].h = h; g_drvc[k].epoch = g_set_epoch; g_drvc[k].b = *buf; g_drvc[k].o = *off;
}
static int drv_c2_memo_verify(int st, const drv_c2_memo_t *keep) {
    uint8_t expected[0x1000];
    drv_segment(st, 2, expected);
    const void *saved = vk_scratch_read(keep->buffer, keep->offset, sizeof expected);
    if (saved && memcmp(saved, expected, sizeof expected) == 0) return 1;
    VKRED_ONCE(95, "driver c2 memo mismatch on stage %d", st);
    return 0;
}
static void drv_shared(int st, int bank, VkBuffer *buf, VkDeviceSize *off) {
    if (bank != 2 || !g_drv_c2_reuse || g_x_nodrvc) {
        drv_shared_content(st, bank, buf, off);
        return;
    }
    // Bank 2 contains only the bound handles. Its scratch range survives until
    // this submission completes, even if a later draw changes those handles.
    drv_c2_memo_t *keep = &g_drv_c2[st];
    if (keep->epoch == g_set_epoch) {
        int valid = 1;
        if (g_x_setverify && (g_x_setverify >= 2 || !(g_drv_c2_hits % 64))) {
            g_drv_c2_checks++;
            valid = drv_c2_memo_verify(st, keep);
        }
        if (valid) {
            g_drv_c2_hits++;
            *buf = keep->buffer;
            *off = keep->offset;
            return;
        }
    }
    drv_shared_content(st, bank, buf, off);
    *keep = (drv_c2_memo_t){g_set_epoch, *buf, *off};
    g_drv_c2_builds++;
}
#include "gfx_vk_racewatch.inc"
// a constant buffer binding's descriptor (stage_set, set_memo_get): its pool's buffer from the alignment boundary below it, or the shadow of the deferred updates over it
static void cbuf_desc(int st, const vkshader_t *s, const dmsv_bind *b, VkDescriptorBufferInfo *bi) {
    const p_bind_buf *u = b->reg >= 0 && b->reg < 16 ? &S.ubo[st][b->reg] : NULL;
    uint64_t n = u && u->size ? (u->size > 65536 ? 65536 : u->size) : 65536; VkBuffer buf; VkDeviceSize off;
    vkpool_t *p = g_var_now != 9 && u && u->addr ? vk_pool_of(u->addr, 1) : NULL;
    if (!p) { *bi = (VkDescriptorBufferInfo){vk_zero_buffer(), 0, 65536}; return; }
    buf = vk_pool_buffer(p); off = u->addr - p->lo; if (off + n > p->hi - p->lo) n = p->hi - p->lo - off;
    VkDeviceSize al = V.props.limits.minUniformBufferOffsetAlignment;
    ubo_log(s, st, b->reg, u->addr, n);
    if (vk_ubd_shadow(u->addr, n, &buf, &off, off % al != 0)) { *bi = (VkDescriptorBufferInfo){buf, off, n}; return; }
    rw_note(0, st, b->reg, u->addr, n);
    if (n > V.props.limits.maxUniformBufferRange) n = V.props.limits.maxUniformBufferRange;
    if (off % al) {
        // The shader indexes from the guest binding's first byte. Align the
        // copy, since aligning the descriptor down changes every shader read.
        VkBuffer aligned;
        VkDeviceSize aligned_offset;
        vk_scratch(n, al, &aligned, &aligned_offset);
        vk_end_pass_land();
        VkCommandBuffer cb = vk_cmd();
        VkBufferCopy copy = {off, aligned_offset, n};
        vk_img_barrier_all(cb);
        vkCmdCopyBuffer(cb, buf, aligned, 1, &copy);
        vk_img_barrier_all(cb);
        static unsigned reports;
        if (reports++ < 8) VKLOG("staged GPU-backed uniform at %#llx +%llu (shader %016llx, stage %d slot %d)",
            (unsigned long long)u->addr, (unsigned long long)n, (unsigned long long)s->key, st, b->reg);
        buf = aligned;
        off = aligned_offset;
    }
    *bi = (VkDescriptorBufferInfo){buf, off, n};
}
// The set a stage's last draw got, and what it was built from. Between two draws most stages change no texture, sampler, image or storage buffer, only
// the offsets of their constant buffers, which go to the bind (dynamic uniform buffers). Then nothing is collected or hashed: the constant buffers alone are
// looked at again, and their buffer and range must be the same (the offset too for one that is not dynamic). It holds within one submission (the sets and
// the driver segments' copies are its own) while the stage's shader and bindings (g_bind_gen, g_ubo_gen; only real changes count), the texture IDs (g_tex_gen),
// sampler IDs (g_samp_gen), memory pools (vk_pool_gen) and the base instance (the driver segment's c0 + 0x644) are unchanged. Images keep the last_use the
// first build gave them: the fence it names is the same for the whole submission. Not for compute (its driver segment holds the dispatch size and its storage
// buffers are marked written), nor for a shader that reads handles or addresses from uniform buffer memory (that memory changes under the same bindings).
// DM_VK_X_NOSETMEMO=1 (live): always collected. DM_VK_X_SETVERIFY=1 samples 1/64 memo hits, =2 collects every hit; [RED] on a difference
// Atlas shaders (setmemo 3; Mario Kart World Toad's Factory: 886 of 975 main-pass draws, about 12.7 ms a frame collecting) are also keyed on vk_atlas_version.
// The memo epoch is the atlas epoch (vk_exec_reset is the only g_set_epoch++, the commit the only ++g_fence), so a submission's first draw collects and marks the
// cells' fences, used_fence and used_frame; mute/census are re-read there too. A verify hash difference alone can be atlas metadata copied again (as good).
enum { MEMO_CB = 16, MEMO_WRITES = 96, MEMO_IMAGES = 96 * 4 };
typedef struct { uint32_t binding, type, count; uint16_t image; uint8_t form; VkDescriptorBufferInfo buffer; VkBufferView view; } memo_write_t;
typedef struct { vkshader_t *s; uint64_t snap, epoch, pass, bind, ubo, ubd, tex, samp, h, um, im, atlas, av, sparse_epoch; uint32_t pool, binst, dofs[96]; int ncb, sparse_snapshot; uint8_t ci[MEMO_CB], cpos[MEMO_CB]; VkDescriptorBufferInfo cd[MEMO_CB]; VkDescriptorSet set;
    // Only filled in verify mode. Preserve the previous set's actual writes so a hash mismatch identifies the binding, not just the shader.
    uint16_t nw, ni; memo_write_t dw[MEMO_WRITES]; VkDescriptorImageInfo di[MEMO_IMAGES];
} set_memo_t;
static set_memo_t g_smemo[8]; static uint64_t g_bind_gen[8], g_ubo_gen[8];   // a stage's handles or storage buffers changed (bind_handles_rec, OP_BIND_SSBO), its uniform buffers (OP_BIND_UBO)
static uint64_t g_setmemo_unused_changes;
uint64_t g_set_memo, g_set_memo_bad, g_set_memo_atlas;   // memo hits, differences the verify mode found, and hits that had an atlas binding live
static struct {
    uint64_t samples, poll_ns, memo_ns, texture_ns, uniform_ns;
    uint64_t ineligible, shader, epoch, bindings, tex, sampler, pool, instance, atlas, uniform, hits;
} g_desc_perf;
void vk_desc_perf_report(void) {
    if (g_depth_areas_clipped || g_depth_area_reopens) {
        DM_REPORT_LOG("[depth render area] cropped %llu passes, reopened %llu for larger scissors",
            (unsigned long long)g_depth_areas_clipped, (unsigned long long)g_depth_area_reopens);
        g_depth_areas_clipped = g_depth_area_reopens = 0;
    }
    if (g_setmemo_unused_changes) {
        DM_REPORT_LOG("[descriptor memo] unused texture or sampler slot changes ignored %llu",
            (unsigned long long)g_setmemo_unused_changes);
        g_setmemo_unused_changes = 0;
    }
    if (g_drv_c2_hits || g_drv_c2_builds) {
        DM_REPORT_LOG("[driver c2 memo] reused %llu, rebuilt %llu, byte checks %llu",
            (unsigned long long)g_drv_c2_hits, (unsigned long long)g_drv_c2_builds, (unsigned long long)g_drv_c2_checks);
        g_drv_c2_hits = g_drv_c2_builds = g_drv_c2_checks = 0;
    }
    if (!g_desc_perf.samples) return;
    DM_REPORT_LOG("[descriptor profile] samples %llu, poll %.3f ms, memo %.3f ms, textures %.3f ms, uniform %.3f ms; misses ineligible %llu shader %llu epoch %llu bindings %llu tex %llu sampler %llu pool %llu instance %llu atlas %llu uniform %llu; hits %llu",
        (unsigned long long)g_desc_perf.samples, g_desc_perf.poll_ns / 1e6, g_desc_perf.memo_ns / 1e6,
        g_desc_perf.texture_ns / 1e6, g_desc_perf.uniform_ns / 1e6, (unsigned long long)g_desc_perf.ineligible,
        (unsigned long long)g_desc_perf.shader, (unsigned long long)g_desc_perf.epoch, (unsigned long long)g_desc_perf.bindings,
        (unsigned long long)g_desc_perf.tex, (unsigned long long)g_desc_perf.sampler, (unsigned long long)g_desc_perf.pool,
        (unsigned long long)g_desc_perf.instance, (unsigned long long)g_desc_perf.atlas, (unsigned long long)g_desc_perf.uniform,
        (unsigned long long)g_desc_perf.hits);
    memset(&g_desc_perf, 0, sizeof g_desc_perf);
}
extern uint64_t g_ubd_gen; uint32_t vk_pool_gen(void);
static void set_memo_note_slot_reads(vkshader_t *s, const dmsv_bind *b) {
    switch (b->kind) {
    case RK_SUPPORT: case RK_CBUF: case RK_C1: case RK_SBUF:
        return;
    case RK_DRV:
        // Bank zero encodes storage buffers and draw state. Keep broad
        // invalidation for driver banks that can read the handle table.
        if (!b->reg) return;
        break;
    case RK_TEX: case RK_TBUF:
        if (b->flags & 16) break;
        if ((unsigned)b->reg < 256)
            s->setmemo_tex_slots[(unsigned)b->reg / 64] |= 1ull << ((unsigned)b->reg % 64);
        if (b->kind == RK_TEX && b->samp == RS_SLOT && (unsigned)b->samp_arg < 128)
            s->setmemo_samp_slots[(unsigned)b->samp_arg / 64] |= 1ull << ((unsigned)b->samp_arg % 64);
        return;
    default:
        break;
    }
    s->setmemo_tracks_slots = 0;
}
static int set_memo_ok(vkshader_t *s) {
    if (!s->setmemo) { int ok = 1, ncb = 0, atlas = 0;
        s->setmemo_tracks_slots = 1;
        for (int i = 0; i < s->nbind; i++) { const dmsv_bind *b = &s->b[i]; ncb += b->kind == RK_CBUF; atlas |= b->kind == RK_ATLAS || (b->flags & 16);
            set_memo_note_slot_reads(s, b);
            ok &= b->kind != RK_TEX_EXPR && b->kind != RK_GMEM_MAP && b->kind != RK_GMEM_LOG && b->kind != RK_SBUF_UBO && b->kind != RK_SBUF_PUSH && b->kind != RK_UBO_PTR && b->kind != RK_TEX_UBO && b->kind != RK_IMG_UBO && b->kind != RK_TBUF_UBO && b->samp != RS_UBO && i < 256; }
        s->setmemo = ok && ncb <= MEMO_CB ? (atlas ? 3 : 1) : 2; }
    return s->setmemo != 2;
}
extern int g_ubo_snap; extern uint64_t g_snap_gen;
static int set_memo_matches(int st, const vkshader_t *s) {
    const set_memo_t *m = &g_smemo[st];
    return m->s == s && m->snap == (g_ubo_snap ? g_snap_gen : 0) && m->epoch == g_set_epoch && m->pass == g_cmd_gen && m->bind == g_bind_gen[st] && m->tex == g_tex_gen &&
           m->samp == __atomic_load_n(&g_samp_gen, __ATOMIC_ACQUIRE) && m->pool == vk_pool_gen() &&
           m->binst == g_draw_binst && (s->setmemo != 3 || m->av == vk_atlas_version()) &&
           (!g_lazy_sparse || !m->sparse_snapshot || m->sparse_epoch == vk_sparse_cpu_epoch());
}
static int set_memo_get(int st, vkshader_t *s, uint32_t *dofs) {
    set_memo_t *m = &g_smemo[st];
    if (!set_memo_matches(st, s)) return 0;
    if (m->ubo != g_ubo_gen[st] || m->ubd != g_ubd_gen) {   // the constant buffers again: most draws move only their offsets
        for (int c = 0; c < m->ncb; c++) { VkDescriptorBufferInfo d; cbuf_desc(st, s, &s->b[m->ci[c]], &d);
            if (d.buffer != m->cd[c].buffer || d.range != m->cd[c].range || (m->cpos[c] == 0xff && d.offset != m->cd[c].offset)) return 0;
            if (m->cpos[c] != 0xff) m->dofs[m->cpos[c]] = (uint32_t)d.offset; }
        m->ubo = g_ubo_gen[st]; m->ubd = g_ubd_gen; }
    memcpy(dofs, m->dofs, sizeof *dofs * (size_t)s->ndyn); g_num_um = m->um; g_num_im = m->im;g_num_atlas=m->atlas;
    return 1;
}
static void set_memo_snapshot(set_memo_t *m, const VkWriteDescriptorSet *w, uint32_t nw) {
    m->nw = m->ni = 0;
    if (nw > MEMO_WRITES) return;
    for (uint32_t i = 0; i < nw; i++) {
        memo_write_t *d = &m->dw[i]; memset(d, 0, sizeof *d);
        d->binding = w[i].dstBinding; d->type = w[i].descriptorType; d->count = w[i].descriptorCount;
        if (w[i].pBufferInfo) { d->form = 1; d->buffer = *w[i].pBufferInfo; }
        else if (w[i].pImageInfo) {
            if (w[i].descriptorCount > MEMO_IMAGES - m->ni) { m->nw = m->ni = 0; return; }
            d->form = 2; d->image = m->ni;
            memcpy(&m->di[m->ni], w[i].pImageInfo, sizeof *m->di * w[i].descriptorCount);
            m->ni += (uint16_t)w[i].descriptorCount;
        } else if (w[i].pTexelBufferView) { d->form = 3; d->view = *w[i].pTexelBufferView; }
        m->nw++;
    }
}
typedef struct { uint32_t b, o; int i; } memo_dyn_t;
static int set_memo_buffer_equal(const VkDescriptorBufferInfo *a, uint32_t ao, const VkDescriptorBufferInfo *b, uint32_t bo) {
    if (a->range != b->range || a->offset > UINT64_MAX - ao || b->offset > UINT64_MAX - bo) return 0;
    const void *ap = vk_scratch_read(a->buffer, a->offset + ao, a->range);
    const void *bp = vk_scratch_read(b->buffer, b->offset + bo, b->range);
    return ap && bp && !memcmp(ap, bp, a->range);
}
static int set_memo_describe(int st, const vkshader_t *s, const set_memo_t *m, const VkWriteDescriptorSet *w, uint32_t nw,
                             const memo_dyn_t *dp, int nd, const uint32_t *old, const uint32_t *fresh, int emit) {
    if (m->nw != nw) { if (emit) VKLOG("[RED] set memo writes: stage %d shader %016llx count %u / %u", st, (unsigned long long)s->key, nw, m->nw); return 1; }
    int changed = 0;
    for (uint32_t i = 0; i < nw; i++) {
        const memo_write_t *d = &m->dw[i]; const VkWriteDescriptorSet *x = &w[i];
        if (d->binding != x->dstBinding || d->type != x->descriptorType || d->count != x->descriptorCount) {
            if (emit) VKLOG("[RED] set memo binding: stage %d shader %016llx index %u binding %u/%u type %u/%u count %u/%u", st, (unsigned long long)s->key, i, x->dstBinding, d->binding, x->descriptorType, d->type, x->descriptorCount, d->count); changed++; continue;
        }
        if (d->form == 1 && x->pBufferInfo) {
            const VkDescriptorBufferInfo *a = x->pBufferInfo, *b = &d->buffer;
            if (a->buffer != b->buffer || a->offset != b->offset || a->range != b->range) {
                uint32_t ao = 0, bo = 0;
                if (x->descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) for (int j = 0; j < nd; j++) if (dp[j].b == d->binding) { ao = fresh[j]; bo = old[j]; break; }
                if (set_memo_buffer_equal(a, ao, b, bo)) continue;
                if (emit) VKLOG("[RED] set memo binding: stage %d shader %016llx binding %u buffer %p/%p offset %llu/%llu range %llu/%llu", st, (unsigned long long)s->key, d->binding, (void *)a->buffer, (void *)b->buffer, (unsigned long long)a->offset, (unsigned long long)b->offset, (unsigned long long)a->range, (unsigned long long)b->range); changed++; }
        } else if (d->form == 2 && x->pImageInfo && d->image + d->count <= m->ni) {
            for (uint32_t k = 0; k < d->count; k++) {
                const VkDescriptorImageInfo *a = &x->pImageInfo[k], *b = &m->di[d->image + k];
                if (a->sampler != b->sampler || a->imageView != b->imageView || a->imageLayout != b->imageLayout) {
                    if (emit) VKLOG("[RED] set memo binding: stage %d shader %016llx binding %u[%u] image %p/%p sampler %p/%p layout %u/%u", st, (unsigned long long)s->key, d->binding, k, (void *)a->imageView, (void *)b->imageView, (void *)a->sampler, (void *)b->sampler, a->imageLayout, b->imageLayout); changed++; }
            }
        } else if (d->form == 3 && x->pTexelBufferView) {
            if (d->view != *x->pTexelBufferView) {
                if (emit) VKLOG("[RED] set memo binding: stage %d shader %016llx binding %u texel view %p/%p", st, (unsigned long long)s->key, d->binding, (void *)*x->pTexelBufferView, (void *)d->view); changed++; }
        } else {
            if (emit) VKLOG("[RED] set memo binding: stage %d shader %016llx binding %u descriptor form changed", st, (unsigned long long)s->key, d->binding); changed++;
        }
    }
    return changed != 0;
}
static int set_memo_offsets(int st, const vkshader_t *s, const set_memo_t *m, const VkWriteDescriptorSet *w, uint32_t nw, const memo_dyn_t *dp, int nd, const uint32_t *old, const uint32_t *fresh, int emit) {
    int changed = 0;
    for (int j = 0; j < nd; j++) {
        if (old[j] == fresh[j]) continue;
        const VkDescriptorBufferInfo *a = NULL, *b = NULL;
        for (uint32_t i = 0; i < nw; i++) if (w[i].dstBinding == dp[j].b) { a = w[i].pBufferInfo; break; }
        for (uint32_t i = 0; i < m->nw; i++) if (m->dw[i].binding == dp[j].b && m->dw[i].form == 1) { b = &m->dw[i].buffer; break; }
        const char *result = "unavailable"; VkDeviceSize first = 0;
        if (a && b && a->range == b->range && a->offset <= UINT64_MAX - fresh[j] && b->offset <= UINT64_MAX - old[j]) {
            const uint8_t *ap = vk_scratch_read(a->buffer, a->offset + fresh[j], a->range);
            const uint8_t *bp = vk_scratch_read(b->buffer, b->offset + old[j], b->range);
            if (ap && bp) { result = "equal"; for (first = 0; first < a->range; first++) if (ap[first] != bp[first]) { result = "different"; break; } }
        }
        if (strcmp(result, "equal")) changed++;
        if (emit) VKLOG("[RED] set memo offset: stage %d shader %016llx binding %u kind %u old %u fresh %u bytes %s first_diff %llu range %llu", st, (unsigned long long)s->key, dp[j].b, s->b[dp[j].i].kind, old[j], fresh[j], result, (unsigned long long)first, (unsigned long long)(a ? a->range : 0));
    }
    return changed != 0;
}
// dofs (at least s->ndyn entries): the dynamic offsets of the set's dynamic uniform buffers, in binding order as vkCmdBindDescriptorSets takes them
#include "gfx_vk_mesh_trace.inc"
typedef struct {
    VkBuffer scratch, backing;
    VkBufferCopy copy;
    uint64_t physical;
} sparse_writeback;
static sparse_writeback g_sparse_writebacks[512];
static unsigned g_n_sparse_writebacks;
static struct {
    uint64_t address, size;
    size_t bias;
    VkDescriptorBufferInfo binding;
} g_sparse_outputs[96];
static unsigned g_n_sparse_outputs;
static int g_sparse_scratch_in_use;
static int g_sparse_direct_graphics_write;
static uint64_t g_sparse_gathered, g_sparse_scattered, g_sparse_filled, g_sparse_snapshots, g_sparse_direct_stores;
static uint64_t g_sparse_direct_loads, g_sparse_direct_load_hits, g_sparse_vertex_trimmed;
static uint64_t g_sparse_reused, g_sparse_reused_bytes;
enum { SPARSE_STORAGE, SPARSE_VERTEX, SPARSE_INDEX, SPARSE_KEY_STATS = 128 };
static struct { uint64_t key, count, bytes, cleared; unsigned use; } g_sparse_keys[SPARSE_KEY_STATS];
static unsigned g_n_sparse_keys;

void vk_sparse_storage_report(void) {
    if (!g_sparse_snapshots && !g_sparse_direct_stores && !g_sparse_direct_loads && !g_sparse_reused && !g_sparse_vertex_trimmed) return;
    const double report_mib = 600.0 * 1048576.0;
    VKLOG("sparse buffer staging (last 600 frames): %.2f snapshots/frame, %.2f MiB gathered, %.2f MiB written back, %.2f MiB cleared, %.2f direct stores per frame",
          g_sparse_snapshots / 600.0, g_sparse_gathered / report_mib,
          g_sparse_scattered / report_mib, g_sparse_filled / report_mib, g_sparse_direct_stores / 600.0);
    g_sparse_gathered = g_sparse_scattered = g_sparse_filled = g_sparse_snapshots = g_sparse_direct_stores = 0;
    if (g_sparse_direct_loads) VKLOG("sparse direct storage: %.2f read bindings and %.2f reused segment tables per frame",
        g_sparse_direct_loads / 600.0, g_sparse_direct_load_hits / 600.0);
    g_sparse_direct_loads = g_sparse_direct_load_hits = 0;
    if (g_sparse_vertex_trimmed) VKLOG("sparse vertex bounds: %.2f MiB outside the draw omitted per frame", g_sparse_vertex_trimmed / report_mib);
    g_sparse_vertex_trimmed = 0;
    if (g_sparse_reused) VKLOG("sparse snapshot cache: %.2f hits and %.2f MiB reused per frame",
        g_sparse_reused / 600.0, g_sparse_reused_bytes / report_mib);
    g_sparse_reused = g_sparse_reused_bytes = 0;
    const char *names[] = {"storage", "vertex", "index"};
    for (unsigned i = 0; i < 8 && i < g_n_sparse_keys; i++) {
        unsigned best = i;
        for (unsigned j = i + 1; j < g_n_sparse_keys; j++)
            if (g_sparse_keys[j].bytes > g_sparse_keys[best].bytes) best = j;
        typeof(g_sparse_keys[0]) sample = g_sparse_keys[best];
        g_sparse_keys[best] = g_sparse_keys[i];
        g_sparse_keys[i] = sample;
        VKLOG("sparse snapshot %s shader %016llx: %.2f copies and %.2f MiB per frame (%.2f MiB cleared)",
              names[sample.use], (unsigned long long)sample.key, sample.count / 600.0,
              sample.bytes / report_mib, sample.cleared / report_mib);
    }
    g_n_sparse_keys = 0;
}

static void finish_sparse_storage(void) {
    if (!g_n_sparse_writebacks && !g_sparse_direct_graphics_write) return;
    void vk_gpu_wrote(uint64_t, uint64_t);
    vk_end_pass_land();
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    for (unsigned i = 0; i < g_n_sparse_writebacks; i++) {
        const sparse_writeback *w = &g_sparse_writebacks[i];
        vkCmdCopyBuffer(cb, w->scratch, w->backing, 1, &w->copy);
        g_sparse_scattered += w->copy.size;
        vk_gpu_wrote(w->physical, w->copy.size);
    }
    vk_img_barrier_all(cb);
    g_n_sparse_writebacks = g_n_sparse_outputs = 0;
    g_sparse_direct_graphics_write = 0;
}
static VkDescriptorBufferInfo snapshot_sparse_range(uint64_t addr, uint64_t size, size_t bias, uint64_t shader, int writable, unsigned use) {
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    uint64_t nvn_sparse_gen(void), nvn_dirty_now(void);
    extern uint64_t g_vk_sparse_write_epoch;
    enum { SNAPSHOTS = 64 };
    static struct {
        uint64_t address, size, bias, epoch, mapping, dirty, writes, uniforms;
        VkDescriptorBufferInfo binding;
    } cache[SNAPSHOTS];
    uint64_t bytes = size + bias;
    if (bytes < size || addr > UINT64_MAX - size || bytes > V.props.limits.maxStorageBufferRange || (addr | size | bias) & 3)
        die("[RED] [vk] cannot stage sparse range %#llx +%llu for shader %016llx",
            (unsigned long long)addr, (unsigned long long)size, (unsigned long long)shader);
    for (unsigned i = 0; i < g_n_sparse_outputs; i++) {
        if (g_sparse_outputs[i].address == addr && g_sparse_outputs[i].size == size && g_sparse_outputs[i].bias == bias)
            return g_sparse_outputs[i].binding;
        if (addr < g_sparse_outputs[i].address + g_sparse_outputs[i].size && g_sparse_outputs[i].address < addr + size)
            die("[RED] [vk] incompatible overlapping sparse storage bindings for shader %016llx", (unsigned long long)shader);
    }
    uint64_t hash = ((addr >> 2) ^ (size << 27) ^ bias) * 0x9e3779b97f4a7c15ull;
    unsigned k = (unsigned)(hash >> 58) % SNAPSHOTS;
    uint64_t mapping = nvn_sparse_gen(), dirty = nvn_dirty_now();
    int reuse = !writable && cache[k].epoch == g_set_epoch && cache[k].address == addr && cache[k].size == size &&
        cache[k].bias == bias && cache[k].mapping == mapping && cache[k].dirty == dirty &&
        cache[k].writes == g_vk_sparse_write_epoch && cache[k].uniforms == g_ubd_gen;
    if (reuse) {
        g_sparse_reused++;
        g_sparse_reused_bytes += size;
        return cache[k].binding;
    }
    static uint64_t budget, retained, retained_epoch;
    if (!retained_epoch) {
        const char *option = getenv("DM_VK_SPARSE_KEEP_MIB");
        unsigned mib = option ? (unsigned)strtoul(option, NULL, 10) : 0;
        if (mib <= 256) budget = (uint64_t)mib << 20;
    }
    if (retained_epoch != g_set_epoch) {
        retained_epoch = g_set_epoch;
        retained = 0;
    }
    int transient = writable || (bytes >= (2u << 20) && (bytes > budget - retained || use == SPARSE_STORAGE));
    if (!transient && bytes >= (2u << 20)) retained += bytes;

    VkDescriptorBufferInfo binding = {.range = bytes};
    g_sparse_snapshots++;
    vk_end_pass_land();
    VkCommandBuffer cb = vk_cmd();
    if (transient) {
        vk_scratch_gpu(bytes, SB_ALIGN, &binding.buffer, &binding.offset);
        g_sparse_scratch_in_use = 1;
    } else {
        vk_scratch(bytes, SB_ALIGN, &binding.buffer, &binding.offset);
    }
    // Previous draws or dispatches may have used the same GPU-only range.
    vk_img_barrier_all(cb);
    uint64_t unmapped = 0, cleared = 0;
    for (uint64_t copied = 0; copied < size;) {
        uint64_t part = size - copied, physical;
        int mapped = nvn_sparse_address_prefix(addr + copied, &part, &physical);
        VkDeviceSize dst = binding.offset + bias + copied;
        if (mapped == 2) {
            if (writable && copied && copied + part == size && V.robust_storage_bounds) {
                // A resident prefix can span multiple pools. After gathering
                // it, leave the unmapped tail outside the shader's descriptor.
                binding.range = bias + copied;
                unmapped += part;
                break;
            }
            if (writable)
                die("[RED] [vk] writable sparse range %#llx +%#llx has a hole at +%#llx for %#llx bytes (shader %016llx)",
                    (unsigned long long)addr, (unsigned long long)size, (unsigned long long)copied,
                    (unsigned long long)part, (unsigned long long)shader);
            vkCmdFillBuffer(cb, binding.buffer, dst, part, 0);
            g_sparse_filled += part;
            cleared += part;
            unmapped += part;
        } else {
            vkpool_t *pool = mapped == 1 ? vk_pool_of(physical, part) : NULL;
            if (!pool || (part | (physical - pool->lo)) & 3)
                die("[RED] [vk] invalid sparse snapshot source at %#llx (shader %016llx)",
                    (unsigned long long)(addr + copied), (unsigned long long)shader);
            VkBuffer backing = vk_pool_sparse_buffer(pool);
            VkBufferCopy copy = {physical - pool->lo, dst, part};
            vkCmdCopyBuffer(cb, backing, binding.buffer, 1, &copy);
            g_sparse_gathered += part;
            if (writable) {
                if (g_n_sparse_writebacks == sizeof g_sparse_writebacks / sizeof g_sparse_writebacks[0])
                    die("[RED] [vk] too many sparse copies for one draw or dispatch");
                for (unsigned i = 0; i < g_n_sparse_writebacks; i++) {
                    const sparse_writeback *other = &g_sparse_writebacks[i];
                    if (physical < other->physical + other->copy.size && other->physical < physical + part)
                        die("[RED] [vk] writable sparse ranges alias physical storage (shader %016llx)", (unsigned long long)shader);
                }
                g_sparse_writebacks[g_n_sparse_writebacks++] = (sparse_writeback){
                    binding.buffer, backing, {dst, physical - pool->lo, part}, physical};
            }
        }
        copied += part;
    }
    vk_img_barrier_all(cb);
    if (!transient) {
        cache[k] = (typeof(cache[0])){addr, size, bias, g_set_epoch, mapping, dirty, g_vk_sparse_write_epoch, g_ubd_gen, binding};
    }
    if (writable) {
        if (g_n_sparse_outputs == sizeof g_sparse_outputs / sizeof g_sparse_outputs[0])
            die("[RED] [vk] too many sparse output bindings for one draw or dispatch");
        g_sparse_outputs[g_n_sparse_outputs++] = (typeof(g_sparse_outputs[0])){addr, size, bias, binding};
    }
    unsigned stat = 0;
    for (; stat < g_n_sparse_keys; stat++)
        if (g_sparse_keys[stat].key == shader && g_sparse_keys[stat].use == use) break;
    if (stat < SPARSE_KEY_STATS) {
        if (stat == g_n_sparse_keys) {
            g_sparse_keys[stat] = (typeof(g_sparse_keys[0])){.key = shader, .use = use};
            g_n_sparse_keys++;
        }
        g_sparse_keys[stat].count++;
        g_sparse_keys[stat].bytes += binding.range - bias;
        g_sparse_keys[stat].cleared += cleared;
    }
    static unsigned logged;
    if (logged++ < 12) VKLOG("gathered %#llx +%#llx across sparse backing for shader %016llx (%s, %.2f MiB unmapped)",
        (unsigned long long)addr, (unsigned long long)size, (unsigned long long)shader, writable ? "writeback" : "read", unmapped/1048576.0);
    return binding;
}
static VkDescriptorBufferInfo g_push_snapshots[8][96];
typedef struct {
    VkDeviceAddress address;
    uint32_t lo, hi;
} sparse_store_segment;
_Static_assert(sizeof(sparse_store_segment) == 16, "sparse store segment");

static VkDescriptorBufferInfo prepare_sparse_access(p_bind_buf range, uint64_t key, int atlas, int writable) {
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    uint64_t nvn_sparse_gen(void);
    void vk_gpu_wrote(uint64_t address, uint64_t bytes);
    enum { TABLES = 256 };
    static struct {
        uint64_t epoch, mapping, address, size;
        uint32_t pools;
        int atlas;
        VkDescriptorBufferInfo binding;
    } tables[TABLES];
    uint64_t mapping = 0, input_size = range.size;
    uint32_t pools = 0;
    unsigned index = 0;
    if (writable) {
        g_sparse_direct_stores++;
    } else {
        g_sparse_direct_loads++;
        mapping = nvn_sparse_gen();
        pools = vk_pool_gen();
        uint64_t hash = ((range.addr >> 3) ^ (input_size << 19)) * 0x9e3779b97f4a7c15ull;
        index = (unsigned)(hash >> 56);
        const typeof(tables[0]) *entry = &tables[index];
        if (entry->epoch == g_set_epoch && entry->mapping == mapping && entry->pools == pools &&
            entry->address == range.addr && entry->size == input_size && entry->atlas == atlas) {
            g_sparse_direct_load_hits++;
            return entry->binding;
        }
    }
    sparse_store_segment segments[512];
    unsigned count = 0;
    uint64_t bias = range.addr % SB_ALIGN;
    if (range.addr && !range.size) {
        uint64_t physical;
        int mapped = atlas ? nvn_sparse_address_prefix(range.addr, &range.size, &physical) : 0;
        if (!mapped) {
            vkpool_t *pool = vk_pool_of(range.addr, 1);
            if (pool) range.size = pool->hi - range.addr;
        }
    }
    if (range.addr && (range.size > UINT32_MAX - bias ||
                       range.addr > UINT64_MAX - range.size || (range.addr | range.size) & 3))
        die("[RED] invalid direct sparse storage range for shader %016llx", (unsigned long long)key);
    for (uint64_t done = 0; range.addr && done < range.size;) {
        uint64_t part = range.size - done, physical = range.addr + done;
        int mapped = atlas ? nvn_sparse_address_prefix(physical, &part, &physical) : 0;
        if (mapped < 0 || !part)
            die("[RED] invalid direct sparse storage page at %#llx", (unsigned long long)(range.addr + done));
        if (mapped != 2) {
            vkpool_t *pool = vk_pool_of(physical, mapped ? part : 1);
            if (!pool) {
                if (mapped) die("[RED] direct sparse storage page has no physical pool");
                break;
            }
            if (!mapped && part > pool->hi - physical) part = pool->hi - physical;
            VkBuffer buffer = mapped ? vk_pool_sparse_buffer(pool) : vk_pool_buffer(pool);
            VkBufferDeviceAddressInfo info = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, buffer};
            VkDeviceAddress address = vkGetBufferDeviceAddress(V.dev, &info);
            if (!address || count == sizeof segments / sizeof segments[0])
                die("[RED] direct sparse storage segment table cannot represent shader %016llx", (unsigned long long)key);
            uint32_t lo = (uint32_t)(done + bias), hi = (uint32_t)(lo + part);
            segments[count++] = (sparse_store_segment){address + physical - pool->lo, lo, hi};
            if (writable) vk_gpu_wrote(physical, part);
        }
        done += part;
        // A dense descriptor extends to the end of its original backing.
        if (!mapped) break;
    }
    VkDescriptorBufferInfo binding = {.range = 16 + count * sizeof segments[0]};
    uint32_t *table = vk_scratch(binding.range, V.props.limits.minStorageBufferOffsetAlignment, &binding.buffer, &binding.offset);
    const uint32_t header[4] = {count, 0, 0, 0};
    memcpy(table, header, sizeof header);
    memcpy(table + 4, segments, count * sizeof segments[0]);
    if (!writable) tables[index] = (typeof(tables[0])){g_set_epoch, mapping, range.addr, input_size, pools, atlas, binding};
    return binding;
}

static void prepare_pushed_storage(int st, const vkshader_t *s) {
    if (!s) return;
    int atlas = vk_atlas_enabled();
    if (!atlas && !s->direct_sparse_store) return;
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    for (int i = 0; i < s->nbind && i < 96; i++) {
        const dmsv_bind *b = &s->b[i];
        if (b->kind != RK_SBUF_PUSH) continue;
        VkDescriptorBufferInfo *binding = &g_push_snapshots[st][i];
        *binding = (VkDescriptorBufferInfo){0};
        p_bind_buf range = pushed_storage(st, b);
        if (b->flags & DMSV_BIND_DIRECT_SPARSE_STORE) {
            int writable = !!(b->flags & 4);
            if (writable && st != 5 && !g_sparse_direct_graphics_write) {
                vk_end_pass_land();
                vk_img_barrier_all(vk_cmd());
                g_sparse_direct_graphics_write = 1;
            }
            *binding = prepare_sparse_access(range, s->key, atlas, writable);
            continue;
        }
        if (!atlas) continue;
        if (!range.addr || !range.size) continue;
        uint64_t length = range.size, physical;
        int first = nvn_sparse_address_prefix(range.addr, &length, &physical);
        if (first <= 0 || (first == 1 && length == range.size)) continue;
        if (V.robust_storage_bounds) {
            if (first == 2 && length == range.size) {
                *binding = (VkDescriptorBufferInfo){VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
                static unsigned logged_null;
                if (b->samp_arg > 0 && logged_null++ < 8) VKLOG("verified sparse storage range uses null backing: shader %016llx bank %d offset %d length %llu",
                    (unsigned long long)s->key, b->reg, b->off, (unsigned long long)range.size);
                continue;
            }
            uint64_t tail = range.size - length, covered = tail, ignored;
            if (first == 1 && nvn_sparse_address_prefix(range.addr + length, &covered, &ignored) == 2 && covered == tail) {
                vkpool_t *pool = vk_pool_of(physical, length);
                if (!pool) die("[RED] [vk] sparse storage binding has no physical buffer");
                VkDeviceSize offset = physical - pool->lo, bias = offset % SB_ALIGN;
                if (length + bias > V.props.limits.maxStorageBufferRange)
                    die("[RED] [vk] sparse storage binding exceeds the device range");
                *binding = (VkDescriptorBufferInfo){vk_pool_sparse_buffer(pool), offset - bias, length + bias};
                if (b->flags & 4) { void vk_gpu_wrote(uint64_t, uint64_t); vk_gpu_wrote(physical, length); }
                static unsigned logged;
                if (logged++ < 10) VKLOG("bound sparse storage for %016llx: %#llx resident bytes, %#llx unmapped tail",
                    (unsigned long long)s->key, (unsigned long long)length, (unsigned long long)tail);
                continue;
            }
        }
        *binding = snapshot_sparse_range(range.addr, range.size, range.addr % SB_ALIGN, s->key, b->flags & 4, SPARSE_STORAGE);
    }
}
static int vertex_attributes_fit_sparse_boundary(const vkshader_t *vertex, unsigned stream, uint64_t boundary) {
    uint32_t stride = S.vstream[stream].stride;
    for (int loc = 0; loc < 16; loc++) {
        if (!(vertex->local[0] >> loc & 1)) continue;
        va_st attr;
        memcpy(&attr, &S.vattr[loc], sizeof attr);
        if (!attr.fmt || attr.stream != stream || attr.offset >= boundary) continue;
        const vkfmt_t *format = vk_fmt(attr.fmt);
        if (!format || format->bw != 1 || format->bh != 1) return 0;
        uint64_t behind_boundary = boundary - attr.offset;
        if (stride) {
            if (format->bpb > stride) return 0;
            behind_boundary %= stride;
            if (!behind_boundary) continue;
        }
        if (behind_boundary < format->bpb) return 0;
    }
    return 1;
}

static int64_t sparse_vertex_last(const p_draw *draw, const p_draw_idx *indexed) {
    if (draw) {
        if (draw->ind || draw->mdi_cnt || draw->first < 0 || draw->count <= 0) return -1;
        return (int64_t)draw->first + draw->count - 1;
    }
    if (!indexed || indexed->ind || indexed->mdi_cnt || indexed->prim == NVN_DRAW_PRIMITIVE_QUADS ||
        indexed->count <= 0 || indexed->count > 65536) return -1;
    unsigned width = indexed->itype == 0 ? 1 : indexed->itype == 1 ? 2 : 4;
    uint64_t bytes = (uint64_t)indexed->count * width;
    uint64_t address = indexed->ibuf;
    if (!address || address % width || address > UINT64_MAX - bytes) return -1;
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    uint64_t mapped_bytes = bytes, physical;
    int sparse = nvn_sparse_address_prefix(address, &mapped_bytes, &physical);
    if (sparse && (sparse != 1 || mapped_bytes != bytes)) return -1;
    if (sparse) address = physical;
    const vkpool_t *pool = vk_pool_of(address, bytes);
    if (!pool || !vk_ubd_plain(address, bytes) ||
        !(sparse ? vk_pool_sparse_cpu_exact(pool, address, bytes) : vk_pool_cpu_exact(pool, address, bytes))) return -1;
    const uint8_t *indices = (const uint8_t *)(uintptr_t)address;
    uint32_t max_index = 0;
    for (int i = 0; i < indexed->count; i++) {
        uint32_t index = 0;
        memcpy(&index, indices + i * width, width);
        if (index > max_index) max_index = index;
    }
    return (int64_t)max_index + indexed->base_vertex;
}

static uint64_t sparse_vertex_bytes(const vkshader_t *vertex, unsigned stream, uint64_t last) {
    uint64_t max_end = 0;
    for (int loc = 0; loc < 16; loc++) {
        if (!(vertex->local[0] >> loc & 1)) continue;
        va_st attr;
        memcpy(&attr, &S.vattr[loc], sizeof attr);
        if (!attr.fmt || attr.stream != stream) continue;
        const vkfmt_t *format = vk_fmt(attr.fmt);
        if (!format || format->bw != 1 || format->bh != 1) return 0;
        uint64_t end = (uint64_t)attr.offset + format->bpb;
        if (end > max_end) max_end = end;
    }
    uint64_t stride = S.vstream[stream].stride;
    if (!max_end || (stride && last > (UINT64_MAX - max_end - 3) / stride)) return 0;
    return (max_end + last * stride + 3) & ~3ull;
}

static void prepare_sparse_vertices(vkshader_t *vertex, VkDescriptorBufferInfo bindings[16],
                                    const p_draw *draw, const p_draw_idx *indexed) {
    if (!vertex || !vk_atlas_enabled()) return;
    static int fast = -1, trim;
    if (fast < 0) {
        const char *option = getenv("DM_VK_SPARSE_VERTEX_DIRECT");
        fast = option && atoi(option) && V.robust_storage_bounds && vkCmdBindVertexBuffers2;
        option = getenv("DM_VK_SPARSE_VERTEX_TRIM");
        trim = fast && option && atoi(option);
    }
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    uint32_t used = 0;
    int64_t last_vertex = INT64_MIN;
    for (int loc = 0; loc < 16; loc++) {
        if (!(vertex->local[0] >> loc & 1)) continue;
        va_st attr;
        memcpy(&attr, &S.vattr[loc], sizeof attr);
        if (!attr.fmt || attr.stream >= 16 || used >> attr.stream & 1) continue;
        used |= 1u << attr.stream;
        const NVNbufferRange *range = &S.vbuf[attr.stream];
        if (!range->address || !range->size) continue;
        uint64_t size = range->size, part = size, physical;
        int mapped = nvn_sparse_address_prefix(range->address, &part, &physical);
        if (!mapped) continue;
        if (trim && vertex->nvn2 && part < size &&
            ((draw && !draw->ind && !draw->mdi_cnt) || (indexed && !indexed->ind && !indexed->mdi_cnt))) {
            unsigned divisor = S.vstream[attr.stream].divisor;
            int64_t last = 0;
            if (S.vstream[attr.stream].stride && divisor) {
                int base = draw ? draw->base_instance : indexed->base_instance;
                int count = draw ? draw->instances : indexed->instances;
                last = base < 0 || count < 0 ? -1 : (int64_t)base + (count ? (count - 1) / divisor : 0);
            } else if (S.vstream[attr.stream].stride) {
                if (last_vertex == INT64_MIN) last_vertex = sparse_vertex_last(draw, indexed);
                last = last_vertex;
            }
            uint64_t bound = last < 0 ? 0 : sparse_vertex_bytes(vertex, attr.stream, (uint64_t)last);
            if (bound && bound < size) {
                g_sparse_vertex_trimmed += size - bound;
                size = bound;
                if (part > size) part = size;
            }
        }
        if (fast && mapped == 2 && part == size) {
            bindings[attr.stream].range = VK_WHOLE_SIZE;  // null vertex binding supplies the hole's zeros
            continue;
        }
        uint64_t tail = size - part, ignored, gap = tail;
        if (mapped == 1 && (part == size ||
            (fast && nvn_sparse_address_prefix(range->address + part, &gap, &ignored) == 2 && gap == tail &&
             vertex_attributes_fit_sparse_boundary(vertex, attr.stream, part)))) {
            vkpool_t *pool = vk_pool_of(physical, part);
            if (!pool) die("[RED] [vk] sparse vertex buffer's physical pool is missing");
            bindings[attr.stream] = (VkDescriptorBufferInfo){vk_pool_sparse_buffer(pool), physical - pool->lo, part};
        } else {
            bindings[attr.stream] = snapshot_sparse_range(range->address, size, 0, vertex->key, 0, SPARSE_VERTEX);
        }
    }
}
static VkDescriptorBufferInfo prepare_sparse_indices(const p_draw_idx *d, uint32_t element_size) {
    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
    VkDescriptorBufferInfo binding = {0};
    if (!vk_atlas_enabled() || !d->ibuf) return binding;
    uint64_t bytes = d->ind ? 0 : (uint64_t)(uint32_t)d->count * element_size;
    uint64_t part = bytes, physical;
    int mapped = nvn_sparse_address_prefix(d->ibuf, &part, &physical);
    if (!mapped) return binding;
    if (mapped == 1 && (!bytes || part == bytes)) {
        vkpool_t *pool = vk_pool_of(physical, part);
        if (!pool) die("[RED] [vk] sparse index buffer's physical pool is missing");
        return (VkDescriptorBufferInfo){vk_pool_sparse_buffer(pool), physical - pool->lo, part};
    }
    if (!bytes || d->prim == NVN_DRAW_PRIMITIVE_QUADS)
        die("[RED] [vk] sparse indirect or quad index buffer has no contiguous backing at %#llx", (unsigned long long)d->ibuf);
    uint64_t addr = d->ibuf & ~3ull, bias = d->ibuf - addr;
    binding = snapshot_sparse_range(addr, (bytes + bias + 3) & ~3ull, 0, S.sh[0] ? S.sh[0]->key : 0, 0, SPARSE_INDEX);
    binding.offset += bias;
    binding.range = bytes;
    return binding;
}
static int can_stage_storage_texels(const vkshader_t *s, int index) {
    // A private copy cannot preserve simultaneous shader access through
    // another storage or texel descriptor that aliases the same bytes.
    for (int i = 0; i < s->nbind; i++) {
        if (i == index) continue;
        int type = s->b[i].desc;
        if (type == RD_SSBO || type == RD_STORAGE || type == RD_STORAGE_TBUF || type == RD_TBUF) return 0;
    }
    return 1;
}

// The opt-in reconstruction probe uses the exact bound views after the
// ordinary descriptor preparation, including upload and image-use bookkeeping.
typedef struct {
    VkImageView view[2];
    vkimg_t *image[2];
} oot_upscale_images;

static VkDescriptorSet stage_set(int st, vkshader_t *s, uint32_t *dofs, vk_texel_copy *texel_copy, oot_upscale_images *upscale) {
    static uint64_t profile_sequence;
    int profile = g_desc_profile && ++profile_sequence % 17 == 0;
    uint64_t profile_start = profile ? tick() : 0;
    // Validate only snapshots this stage actually uses. Both descriptor
    // caches check the epoch, so a changed snapshot goes back through vk_tex
    // before any set can refer to it.
    if (g_lazy_sparse) g_desc_sparse_epoch = vk_sparse_cpu_epoch();
    else vk_sparse_cpu_poll();
    uint64_t profile_memo = profile ? tick() : 0;
    int memo = st < 3 && !s->shadow_map && !g_x_nosetmemo && !g_tracing && !g_var_now && !g_x_nosetc && !g_x_nodrvc && !g_ubolog_key && g_td_off < 0 && set_memo_ok(s), verify = 0;
    uint32_t vd[96]; uint64_t vum = 0, vim = 0,vam=0;   // verify: what the memo gave
    int hit = memo && set_memo_get(st, s, dofs);
    if (profile) {
        g_desc_perf.samples++;
        g_desc_perf.poll_ns += profile_memo - profile_start;
        g_desc_perf.memo_ns += tick() - profile_memo;
        const set_memo_t *m = &g_smemo[st];
        if (hit) g_desc_perf.hits++;
        else if (!memo) g_desc_perf.ineligible++;
        else if (m->epoch != g_set_epoch || m->pass != g_cmd_gen) g_desc_perf.epoch++;
        else if (m->s != s) g_desc_perf.shader++;
        else if (m->bind != g_bind_gen[st]) g_desc_perf.bindings++;
        else if (m->tex != g_tex_gen) g_desc_perf.tex++;
        else if (m->samp != __atomic_load_n(&g_samp_gen, __ATOMIC_ACQUIRE)) g_desc_perf.sampler++;
        else if (m->pool != vk_pool_gen()) g_desc_perf.pool++;
        else if (m->binst != g_draw_binst) g_desc_perf.instance++;
        else if (s->setmemo == 3 && m->av != vk_atlas_version()) g_desc_perf.atlas++;
        else g_desc_perf.uniform++;
    }
    if (hit) { static unsigned nv; int target = g_x_setverify_shader && s->key == g_x_setverify_shader;
        // Coverage of the atlas key: setmemo 3 is only exercised where an atlas binding is live, so a run that never sets a mask
        // bit says nothing about vk_atlas_version() however many hits it reports (g_num_atlas is what set_memo_get restored).
        if (g_num_atlas) { g_set_memo_atlas++;
            if (g_x_setverify) { static struct { uint64_t key; int st; } seen[16]; static int ns;
                int i = 0; while (i < ns && (seen[i].key != s->key || seen[i].st != st)) i++;
                if (i == ns && ns < 16) { seen[ns].key = s->key; seen[ns++].st = st;
                    VKLOG("set memo atlas-live: stage %d shader %016llx active atlas bindings %#llx", st, (unsigned long long)s->key, (unsigned long long)g_num_atlas); } } }
        if (!g_x_setverify || (g_x_setverify < 2 && !target && ++nv % 64)) { g_set_memo++; return g_smemo[st].set; }
        if (target) { uint64_t n = ++g_x_setverify_target_checks; if (n == 1 || !(n % 128)) VKLOG("set memo targeted verify: shader %016llx checks %llu", (unsigned long long)s->key, (unsigned long long)n); }
        verify = 1; memcpy(vd, dofs, sizeof *dofs * (size_t)s->ndyn); vum = g_num_um; vim = g_num_im;vam=g_num_atlas; }
    uint64_t gtex = g_tex_gen, gsamp = __atomic_load_n(&g_samp_gen, __ATOMIC_ACQUIRE), gav = memo && s->setmemo == 3 ? vk_atlas_version() : 0; uint32_t gpool = vk_pool_gen();   // before collecting: a change racing it (game thread) leaves the memo outdated
    VkDescriptorSet set = VK_NULL_HANDLE; memo_dyn_t dp[96]; int nd = 0; uint64_t tb0 = tick();
    VkWriteDescriptorSet w[96]; VkDescriptorBufferInfo bi[96], atlas_pair[96]; VkDescriptorImageInfo ii[96 * 4]; VkBufferView bv[96]; uint8_t atlas_pair_ready[96] = {0}; uint32_t nw = 0, nii = 0;
    int ncb = 0; uint8_t mci[MEMO_CB]; VkDescriptorBufferInfo mcd[MEMO_CB];   // the constant buffers, for the memo
    g_num_um = g_num_im = g_num_atlas = 0;
    g_desc_sparse_snapshot = 0;
    for (int i = 0; i < s->nbind && nw < 96; i++) {
        const dmsv_bind *b = &s->b[i];
        VkWriteDescriptorSet *wr = &w[nw]; memset(wr, 0, sizeof *wr);
        wr->sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr->dstSet = set; wr->dstBinding = b->binding; wr->descriptorCount = 1;
        VkBuffer buf; VkDeviceSize off, len;
        switch (b->kind) {
        case RK_SHADOW_MAP: if(g_shadow[st].shader!=s)die("[RED] compact shadow descriptors were not prepared");bi[nw]=g_shadow[st].map;break;
        case RK_SHADOW_IMAGES: case RK_SHADOW_SAMPLERS:
            if(g_shadow[st].shader!=s)die("[RED] compact shadow arrays were not prepared");
            if(b->kind==RK_SHADOW_SAMPLERS) wr->pImageInfo=g_shadow[st].samplers;
            else wr->pImageInfo=(b->flags&1)?g_shadow[st].array_images:g_shadow[st].images;
            wr->descriptorCount=SHADOW_CAP;wr->descriptorType=b->kind==RK_SHADOW_IMAGES?VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:VK_DESCRIPTOR_TYPE_SAMPLER;nw++;continue;
        case RK_GMEM_MAP: case RK_GMEM_LOG: vk_gmem_descriptor(b->kind==RK_GMEM_LOG,s->gmem_entries,s->key,&bi[nw]); break;
        case RK_SUPPORT: bi[nw] = (VkDescriptorBufferInfo){vk_support_buffer(), 0, 65536}; break;
        case RK_C1: vk_shader_c1(s, &buf, &off, &len); bi[nw] = (VkDescriptorBufferInfo){buf, off, len}; break;
        case RK_CBUF: {
            uint64_t begin = profile ? tick() : 0;
            cbuf_desc(st, s, b, &bi[nw]);
            if (profile) g_desc_perf.uniform_ns += tick() - begin;
            if (ncb < MEMO_CB) { mci[ncb] = (uint8_t)i; mcd[ncb++] = bi[nw]; }
            break;
        }
        case RK_DRV: { VkBuffer sb; VkDeviceSize so; drv_shared(st, b->reg, &sb, &so); bi[nw] = (VkDescriptorBufferInfo){sb, so, 0x1000}; break; }
        case RK_WORKGROUP: {
            if(st!=5 || !s->workgroup_spill)die("[RED] workgroup spill binding outside a compute dispatch");
            uint64_t bytes=s->workgroup_spill;
            for(unsigned axis=0;axis<3;axis++){if(g_dispatch[axis] && bytes>UINT64_MAX/g_dispatch[axis])die("[RED] workgroup spill size overflow");bytes*=g_dispatch[axis];}
            if(bytes>V.props.limits.maxStorageBufferRange)die("[RED] workgroup spill exceeds device storage-buffer range (%llu bytes)",(unsigned long long)bytes);
            if(!bytes)bytes=16;vk_scratch(bytes,V.props.limits.minStorageBufferOffsetAlignment,&buf,&off);bi[nw]=(VkDescriptorBufferInfo){buf,off,bytes};break;
        }
        case RK_SBUF: case RK_UBO_PTR: case RK_SBUF_UBO: case RK_SBUF_PUSH: {
            uint64_t a = 0, n = 0;
            int sparse = 0;
            if (b->kind == RK_SBUF && b->reg >= 0 && b->reg < 16) { a = S.ssbo[st][b->reg].addr; n = S.ssbo[st][b->reg].size; }
            else if (b->kind == RK_UBO_PTR && b->reg >= 0 && b->reg < 16) { a = S.ubo[st][b->reg].addr; n = S.ubo[st][b->reg].size; }
            else if (b->kind == RK_SBUF_UBO) { a = (uint64_t)ubo_word(st, b->reg, b->off) | (uint64_t)ubo_word(st, b->reg, b->off + 4) << 32; }
            else if (b->kind == RK_SBUF_PUSH) {
                if (i < 96 && g_push_snapshots[st][i].range) { bi[nw] = g_push_snapshots[st][i]; break; }
                p_bind_buf range = pushed_storage(st, b);
                a = range.addr; n = range.size;
                if (a && vk_atlas_enabled()) {
                    int nvn_sparse_address_prefix(uint64_t address, uint64_t *bytes, uint64_t *physical_address);
                    uint64_t physical = 0;
                    uint64_t limit = n;
                    int mapped = nvn_sparse_address_prefix(a, &n, &physical);
                    if (mapped < 0 || mapped == 2 || (mapped == 1 && limit && n < limit))
                        die("[RED] [vk] pushed storage buffer at %#llx (%llu bytes) needs multiple sparse backing ranges (shader %016llx, bank %d offset %d, prefix %llu)",
                            (unsigned long long)a, (unsigned long long)limit, (unsigned long long)s->key,
                            b->reg, b->off, (unsigned long long)n);
                    if (mapped == 1) { a = physical; sparse = 1; }
                }
            }
            vkpool_t *p = a ? vk_pool_of(a, 1) : NULL;
            if (p && g_ubolog_key && getenv("DM_VK_UBO_DUMP")) ubo_log(s,st,16+b->reg,a,n);
            if(st==5 && p)cscap_cpu(b->binding,a,n);
            if (g_tracing) VKLOG("  buffer descriptor: stage %d binding %u kind %u reg %d guest %#llx size %llu", st, b->binding, b->kind, b->reg,
                                 (unsigned long long)a, (unsigned long long)n);
            if (p) { buf = sparse ? vk_pool_sparse_buffer(p) : vk_pool_buffer(p); off = a - p->lo; if (!n || off + n > p->hi - p->lo) n = p->hi - p->lo - off;
                // bound from the 256-byte boundary below it, the boundary the translator offsets every access from (shader_vk.py SB_ALIGN; a multiple of any device's minimum alignment)
                const VkDeviceSize al = SB_ALIGN; if (V.props.limits.minStorageBufferOffsetAlignment > al) VKRED_ONCE(41, "storage buffer alignment %llu above %llu", (unsigned long long)V.props.limits.minStorageBufferOffsetAlignment, (unsigned long long)al);
                if (b->kind == RK_SBUF_PUSH && n + off % al > V.props.limits.maxStorageBufferRange)
                    n = V.props.limits.maxStorageBufferRange - off % al;
                bi[nw] = (VkDescriptorBufferInfo){buf, off - off % al, n + off % al};
                if (b->flags & 64 || (st != 5 && !(b->flags & 4) && !g_snap_proven)) { int vk_mem_snap(uint64_t a, uint64_t n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off); VkBuffer sb; VkDeviceSize so;   // DM_VK_UBO_SNAP: read-only in a graphics stage
                    if (vk_mem_snap(a - off % al, n + off % al, al, &sb, &so)) bi[nw] = (VkDescriptorBufferInfo){sb, so, n + off % al}; else if (st != 5) rw_note(1, st, b->reg, a, n); }   // (64: the set's own proof that the program never stores there)
                else if (st != 5) rw_note(1, st, b->reg, a, n);
                if (st == 5 && (g_mesh_trace_writers || g_mesh_trace_binding_key) && b->kind != RK_UBO_PTR)
                    mesh_trace_binding(s, b, a, n, buf, off);
                if (((st == 5 && !(b->flags & 64)) || (b->flags&4)) && b->kind != RK_UBO_PTR) { void vk_gpu_wrote(uint64_t a, uint64_t n); vk_gpu_wrote(a, n); }   // include graphics stages whose reflection declares storage writes
            } else bi[nw] = (VkDescriptorBufferInfo){vk_zero_buffer(), 0, 65536};
            break; }
        case RK_TEX: case RK_TEX_UBO: case RK_TEX_C2A: case RK_TEX_EXPR: {
            uint64_t begin = profile ? tick() : 0;
            int cnt = b->count ? b->count : 32; if (nii + (uint32_t)cnt > sizeof ii / sizeof *ii) cnt = 1;
            int compare = i < 64 && ((s->compare_arrays >> i) & 1);
            VkDescriptorImageInfo unused = {0};
            if (compare) unused = (VkDescriptorImageInfo){vk_dummy_compare_sampler(), vk_dummy_view(1, 1, 0, 0, VK_DUMMY_DEPTH), VK_IMAGE_LAYOUT_GENERAL};
            for (int k = 0; k < cnt; k++) {
                uint64_t h = b->kind == RK_TEX_EXPR?g_expr_handles[st][i]:b->kind == RK_TEX ? (b->reg >= 0 && b->reg < 256 ? S.tex[st][b->reg] : 0) :
                             b->kind == RK_TEX_UBO ? ubo_tex_handle(st, b, k) : (b->off >= 0 ? c2_handle(st, b->off + 8 * k) : 0);
                // The paired RK_ATLAS binding needs the same metadata as this
                // image. Reusing it also keeps both descriptors on one snapshot.
                VkDescriptorBufferInfo *pair = k == 0 && (b->flags & 16) && i < 96 ? &atlas_pair[i] : NULL;
                if (compare && !(h & 0xfffff)) { ii[nii + k] = unused; continue; }
                int track = upscale && k == 0 && b->binding == 1 && cnt == 1;
                int num = tex_desc_for(st, b, h, &ii[nii + k], 0, compare, pair, track ? &upscale->image[0] : NULL);
                if (track) upscale->view[0] = ii[nii + k].imageView;
                if (compare && !ii[nii + k].imageView) ii[nii + k] = unused;
                if (pair) atlas_pair_ready[i] = 1;
                if (num && i < 64) { if (num == 1) g_num_um |= 1ull << i; else g_num_im |= 1ull << i; }
            }
            if (profile) g_desc_perf.texture_ns += tick() - begin;
            wr->pImageInfo = &ii[nii]; nii += (uint32_t)cnt; wr->descriptorCount = (uint32_t)cnt; wr->descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; nw++;
            continue; }
        case RK_ATLAS: {
            int original_index=-1;for(int j=0;j<s->nbind;j++)if(s->b[j].binding==b->off && (s->b[j].flags&16)){original_index=j;break;}
            const dmsv_bind *original=original_index<0?NULL:&s->b[original_index];
            if(!original)die("[RED] [vk] atlas metadata has no paired texture binding");
            if(original_index<96 && atlas_pair_ready[original_index])bi[nw]=atlas_pair[original_index];
            else {
                uint64_t h=original->kind==RK_TEX_EXPR?g_expr_handles[st][original_index]:original->kind==RK_TEX?(original->reg>=0 && original->reg<256?S.tex[st][original->reg]:0):
                    original->kind==RK_TEX_UBO?ubo_tex_handle(st,original,0):(original->off>=0?c2_handle(st,original->off):0);
                VkDescriptorImageInfo ignored;tex_desc_for(st,original,h,&ignored,0,0,&bi[nw],NULL);
            }
            break;
        }
        case RK_IMG: case RK_IMG_UBO:
            if (b->desc != RD_STORAGE_TBUF) {
                uint64_t h = image_handle(st, b);
                int track = upscale && b->binding == 2;
                int num=tex_desc_for(st, b, h, &ii[nii], 1, 0, NULL, track ? &upscale->image[1] : NULL);
                if (track) upscale->view[1] = ii[nii].imageView;
                if(num && i<64){if(num==1)g_num_um|=1ull<<i;else g_num_im|=1ull<<i;} wr->pImageInfo = &ii[nii++]; wr->descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; nw++;
                continue;
            }
            // Uniform-buffer handles can also point to storage texel buffers.
            __attribute__((fallthrough));
        case RK_TBUF: case RK_TBUF_UBO: case RK_IMG_TBUF: {
            int storage = b->desc == RD_STORAGE_TBUF;
            uint64_t h = storage ? image_handle(st, b) : b->kind == RK_TBUF
                ? (b->reg >= 0 && b->reg < 256 ? S.tex[st][b->reg] : 0) : ubo_tex_handle(st, b, 0);
            const view_t *v; const tex_t *t = NULL; int tid = texture_id(b, h);
            int float_view = i < 64 && (s->float_storage_texels >> i & 1);
            vk_texel_copy *copy = texel_copy && storage && can_stage_storage_texels(s, i) ? texel_copy : NULL;
            bv[nw] = tid && vk_tex_by_id(tid, &v, &t) && t && t->d.target == NVN_TEXTURE_TARGET_BUFFER
                ? vk_tbuf_view(t, float_view, storage, copy) : VK_NULL_HANDLE;
            if (t && t->d.target == NVN_TEXTURE_TARGET_BUFFER && (g_tracing || (g_ubolog_n > 0 && s->key == g_ubolog_key))) { const vkfmt_t *f = vk_fmt(t->d.format); char what[64];
                VKLOG("  texel buffer: stage %d binding %u texture id %d: %u elements, nvn format %#x, at %p", st, b->binding, tid, t->d.width, t->d.format, (const void *)t->mem);
                snprintf(what, sizeof what, "tbuf%u_id%d_f%x_n%u", b->binding, tid, t->d.format, t->d.width);
                if (!g_tracing) ubo_dump_bytes(s->key, what, (const void *)t->mem, (uint64_t)t->d.width * (f ? f->bpb : 4)); }
            if (!bv[nw]) bv[nw] = vk_dummy_tbuf(storage);
            else if (!storage && i < 64) { int num = view_num(t, NULL); if (num == 1) g_num_um |= 1ull << i; else if (num == 2) g_num_im |= 1ull << i; }   // texel buffers read their words alike
            wr->pTexelBufferView = &bv[nw]; wr->descriptorType = storage ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER; nw++;
            continue; }
        default: {   // unknown: the descriptor type it was declared with, filled with what reads zero
            if (b->desc == RD_UBO || b->desc == RD_SSBO) bi[nw] = (VkDescriptorBufferInfo){vk_zero_buffer(), 0, 65536};
            else if (b->desc == RD_SAMPLED || b->desc == RD_STORAGE) {
                ii[nii] = (VkDescriptorImageInfo){b->desc == RD_SAMPLED ? vk_dummy_sampler() : VK_NULL_HANDLE, vk_dummy_view(b->dim == 0xff ? 1 : b->dim, b->flags & 1, (b->flags & 2) != 0, b->desc == RD_STORAGE, 0), VK_IMAGE_LAYOUT_GENERAL};
                int cnt = b->count ? b->count : 32; for (int k = 1; k < cnt && nii + k < sizeof ii / sizeof *ii; k++) ii[nii + k] = ii[nii];
                wr->pImageInfo = &ii[nii]; nii += (uint32_t)cnt; wr->descriptorCount = (uint32_t)cnt;
                wr->descriptorType = b->desc == RD_SAMPLED ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; nw++; continue;
            } else if (b->desc == RD_TBUF || b->desc == RD_STORAGE_TBUF) { bv[nw] = vk_dummy_tbuf(b->desc == RD_STORAGE_TBUF); wr->pTexelBufferView = &bv[nw];
                wr->descriptorType = b->desc == RD_TBUF ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER; nw++; continue; }
            else continue;
        }
        }
        wr->pBufferInfo = &bi[nw]; wr->descriptorType = b->desc == RD_SSBO ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        if(st==5)cscap_buffer(b->binding,wr->descriptorType,&bi[nw]);
        if (g_mesh_isolate == MESH_ISOLATE_CAPTURE)
            mesh_capture_buffer(st, b->binding, wr->descriptorType, &bi[nw]);
        if (s->dyn[i]) {   // the offset goes to the bind, so the set's content (and its reuse) does not depend on it
            if (bi[nw].offset > UINT32_MAX) VKRED_ONCE(42, "dynamic uniform buffer offset past 4 GB");
            int j = nd++; while (j > 0 && dp[j - 1].b > b->binding) { dp[j] = dp[j - 1]; j--; }
            dp[j].b = b->binding; dp[j].o = (uint32_t)bi[nw].offset; dp[j].i = i; bi[nw].offset = 0; wr->descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        }
        nw++;
    }
    for (int j = 0; j < nd; j++) dofs[j] = dp[j].o;
    if (g_tracing) for (int j = 0; j < nd; j++) VKLOG("  stage %d binding %u: dynamic offset %u", st, dp[j].b, dp[j].o);
    if (g_tracing) for (uint32_t i = 0; i < nw; i++) {   // the refused draw (bisection): every descriptor it is given
        const VkWriteDescriptorSet *x = &w[i];
        if (x->pBufferInfo) VKLOG("  stage %d binding %u type %d: buffer %p +%llu size %llu", st, x->dstBinding, x->descriptorType, (void *)x->pBufferInfo->buffer, (unsigned long long)x->pBufferInfo->offset, (unsigned long long)x->pBufferInfo->range);
        else if (x->pImageInfo) for (uint32_t k = 0; k < x->descriptorCount && k < 4; k++) VKLOG("  stage %d binding %u[%u] type %d: view %p sampler %p", st, x->dstBinding, k, x->descriptorType, (void *)x->pImageInfo[k].imageView, (void *)x->pImageInfo[k].sampler);
        else if (x->pTexelBufferView) VKLOG("  stage %d binding %u type %d: texel buffer view %p", st, x->dstBinding, x->descriptorType, (void *)x->pTexelBufferView[0]);
    }
    // the set's content, then an earlier identical set of this submission or a new one
    uint64_t tb1 = tick(); g_ns_set_build += tb1 - tb0;
    uint64_t h = fnv(0xcbf29ce484222325ull, &s->dsl, sizeof s->dsl);
    for (uint32_t i = 0; i < nw; i++) {
        const VkWriteDescriptorSet *x = &w[i]; h = fnv(h, &x->dstBinding, 4); h = fnv(h, &x->descriptorType, 4); h = fnv(h, &x->descriptorCount, 4);
        if (x->pBufferInfo) {
            const VkDescriptorBufferInfo *d = x->pBufferInfo;
            h = fnv(h, &d->buffer, sizeof d->buffer);
            h = fnv(h, &d->offset, sizeof d->offset);
            h = fnv(h, &d->range, sizeof d->range);
        }
        else if (x->pImageInfo) for (uint32_t j = 0; j < x->descriptorCount; j++) {
            const VkDescriptorImageInfo *d = &x->pImageInfo[j];
            h = fnv(h, &d->sampler, sizeof d->sampler);
            h = fnv(h, &d->imageView, sizeof d->imageView);
            h = fnv(h, &d->imageLayout, sizeof d->imageLayout);
        }
        else if (x->pTexelBufferView) h = fnv(h, x->pTexelBufferView, sizeof *x->pTexelBufferView);
    }
    unsigned k = (unsigned)(h % SETC); uint64_t tb2 = tick(); g_ns_set_hash += tb2 - tb1;
    if (g_setc[k].epoch == g_set_epoch && g_setc[k].h == h && g_setc[k].l == s->dsl && !g_tracing && !g_x_nosetc) { g_set_hits++; set = g_setc[k].set; }
    else { set = vk_alloc_set(s->dsl); g_set_new++;
        for (uint32_t i = 0; i < nw; i++) w[i].dstSet = set;
        vkUpdateDescriptorSets(V.dev, nw, w, 0, NULL);
        g_setc[k].h = h; g_setc[k].epoch = g_set_epoch; g_setc[k].l = s->dsl; g_setc[k].set = set; g_ns_set_new += tick() - tb2; }
    if (g_pd_sample_collecting) pass_dump_sample_confirm_set(st, (uint32_t)s->set, set, w, nw);
    // Verify a sampled memo hit against fresh writes. A changed dynamic offset is only harmless when the bytes selected by the two offsets match.
    int offsets_differ = verify && memcmp(vd, dofs, sizeof *dofs * (size_t)s->ndyn);
    if (verify && (h != g_smemo[st].h || g_num_um != vum || g_num_im != vim || g_num_atlas != vam || offsets_differ)) {
        const set_memo_t *m = &g_smemo[st];
        int bindings_bad = h != m->h && set_memo_describe(st, s, m, w, nw, dp, nd, vd, dofs, 0);
        int offsets_bad = offsets_differ && set_memo_offsets(st, s, m, w, nw, dp, nd, vd, dofs, 0);
        int bad = bindings_bad || offsets_bad || g_num_um != vum || g_num_im != vim || g_num_atlas != vam;
        static int n, benign;
        if (!bad && benign++ < 32) VKLOG("set memo re-copy: stage %d shader %016llx, binding bytes equal", st, (unsigned long long)s->key);
        if (bad) g_set_memo_bad++;
        if (bad && n++ < 32) {
            VKLOG("[RED] descriptor set memo: stage %d shader %016llx: a fresh set differs from the memo's (hash %016llx / %016llx, um %#llx / %#llx, im %#llx / %#llx, atlas %#llx / %#llx, dynamic offsets %s)", st, (unsigned long long)s->key,
                  (unsigned long long)h, (unsigned long long)m->h, (unsigned long long)g_num_um, (unsigned long long)vum, (unsigned long long)g_num_im, (unsigned long long)vim, (unsigned long long)g_num_atlas, (unsigned long long)vam, offsets_differ ? "differ" : "same");
            VKLOG("[RED] set memo keys: atlas saved/entry/after %llu/%llu/%llu, tex %llu/%llu/%llu, sampler %llu/%llu/%llu, pool %u/%u/%u, ubd %llu/%llu", (unsigned long long)m->av, (unsigned long long)gav, (unsigned long long)(s->setmemo == 3 ? vk_atlas_version() : 0), (unsigned long long)m->tex, (unsigned long long)gtex, (unsigned long long)g_tex_gen, (unsigned long long)m->samp, (unsigned long long)gsamp, (unsigned long long)__atomic_load_n(&g_samp_gen, __ATOMIC_ACQUIRE), m->pool, gpool, vk_pool_gen(), (unsigned long long)m->ubd, (unsigned long long)g_ubd_gen);
            if (bindings_bad) set_memo_describe(st, s, m, w, nw, dp, nd, vd, dofs, 1);
            if (offsets_bad) set_memo_offsets(st, s, m, w, nw, dp, nd, vd, dofs, 1);
        } }
    if (memo && !g_feedback_used && !g_fb_draw_read) { set_memo_t *m = &g_smemo[st];   // feedback descriptors belong to one draw
        m->pass = g_cmd_gen;
        m->s = s; m->snap = g_ubo_snap ? g_snap_gen : 0; m->epoch = g_set_epoch; m->bind = g_bind_gen[st]; m->ubo = g_ubo_gen[st]; m->ubd = g_ubd_gen; m->tex = gtex; m->samp = gsamp; m->pool = gpool; m->binst = g_draw_binst; m->av = gav;
        m->sparse_snapshot = g_desc_sparse_snapshot;
        m->sparse_epoch = g_desc_sparse_epoch;
        m->h = h; m->um = g_num_um; m->im = g_num_im;m->atlas=g_num_atlas; m->set = set; memcpy(m->dofs, dofs, sizeof *dofs * (size_t)s->ndyn); m->ncb = ncb; memcpy(m->ci, mci, (size_t)ncb); memcpy(m->cd, mcd, sizeof *mcd * (size_t)ncb);
        if (g_x_setverify) set_memo_snapshot(m, w, nw); else m->nw = m->ni = 0;
        for (int c = 0; c < ncb; c++) { m->cpos[c] = 0xff; for (int j = 0; j < nd; j++) if (dp[j].i == mci[c]) m->cpos[c] = (uint8_t)j; } }
    return set;
}

// ---------------- draws ----------------
// What the draws of the command buffer being recorded set last: a draw that would set the same again records nothing. Vulkan keeps dynamic state and
// bindings for the whole command buffer, across render passes and across pipelines that declare the same dynamic state (every one of ours, build_pipeline);
// a new command buffer (g_cmd_gen, gfx_vk_core.c) starts empty. Xenoblade Chronicles 3 docked: ~1,900 draws a frame, each with 10 dynamic-state calls and
// its binds, most the same as the draw before; the driver's time grows with what is recorded (vkEndCommandBuffer too). DM_VK_X_NOBC=1: everything every draw
typedef struct { uint64_t gen; VkViewport vp; VkRect2D sc; float bc[4]; int sm[2], sw[2], sr[2], stencil_valid, line; p_poly_offset po; VkPipelineLayout lay; uint32_t nsets, ndofs;
                 VkDescriptorSet sets[5]; uint32_t dofs[DRAW_STAGES * 96]; VkBuffer vb[17]; VkDeviceSize vo[17], vsize[17]; VkBuffer ib; VkDeviceSize io; VkIndexType it; } bind_cache;
static bind_cache g_bc;

// Count successive indexed draws that could share a multi-draw call. GPU
// commands and unrecognized state changes end the run. The rebased count
// accepts offsets into the same index buffer that fit as 32-bit firstIndex.
// Shader DrawIndex and side effects still need verification before batching.
static struct {
    bind_cache bindings;
    VkPipeline pipeline;
    uint32_t instances, first_instance;
    int valid, recorded, consecutive;
} g_batch_prev;
static struct {
    uint64_t draws, exact, rebased, consecutive, boundary, pipeline, sets, offsets, vertices, dynamic, index;
} g_batch_counts;
static struct { uint64_t cmd_gen; int prim, ready; } g_index_setup;
static uint64_t g_index_reused, g_index_verified, g_index_mismatches;
static uint64_t g_index_bind_requests, g_index_bind_changes, g_index_rebased;

static int index_batch_state_op(unsigned op) {
    switch (op) {
    case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR: case OP_BIND_VSTREAM:
    case OP_BIND_VBUF: case OP_BIND_VBUF1: case OP_BIND_UBO: case OP_BIND_UBO_SMALL: case OP_BIND_SSBO:
    case OP_BIND_TEX: case OP_BIND_TEX1: case OP_BIND_SAMP: case OP_BIND_IMG:
    case OP_VIEWPORTS: case OP_SCISSOR: case OP_DEPTH_RANGE: case OP_STENCIL: case OP_POLY_OFFSET:
    case OP_BLEND_COLOR: case OP_ALPHA_REF: case OP_DEPTH_CLAMP: case OP_PRIM_RESTART: case OP_PATCH_SIZE: case OP_VP_SWIZZLE:
    case OP_SET_TEX_POOL: case OP_SET_SAMP_POOL:
        return 1;
    default:
        return 0;
    }
}

static void index_batch_note(uint32_t instances, uint32_t first_instance, uint32_t index_size) {
    const bind_cache *prev = &g_batch_prev.bindings;
    const size_t dynamic_start = offsetof(bind_cache, vp);
    const size_t dynamic_size = offsetof(bind_cache, lay) - dynamic_start;
    g_batch_counts.draws++;
    if (!g_batch_prev.valid || prev->gen != g_bc.gen) g_batch_counts.boundary++;
    else if (g_batch_prev.pipeline != S.bound_pipe || g_batch_prev.instances != instances ||
             g_batch_prev.first_instance != first_instance) g_batch_counts.pipeline++;
    else if (prev->lay != g_bc.lay || prev->nsets != g_bc.nsets ||
             memcmp(prev->sets, g_bc.sets, sizeof *g_bc.sets * g_bc.nsets)) g_batch_counts.sets++;
    else if (prev->ndofs != g_bc.ndofs ||
             memcmp(prev->dofs, g_bc.dofs, sizeof *g_bc.dofs * g_bc.ndofs)) g_batch_counts.offsets++;
    else if (memcmp(prev->vb, g_bc.vb, sizeof g_bc.vb) || memcmp(prev->vo, g_bc.vo, sizeof g_bc.vo)) g_batch_counts.vertices++;
    else if (memcmp((const char *)prev + dynamic_start, (const char *)&g_bc + dynamic_start, dynamic_size)) g_batch_counts.dynamic++;
    else {
        VkDeviceSize diff = prev->io > g_bc.io ? prev->io - g_bc.io : g_bc.io - prev->io;
        if (prev->ib != g_bc.ib || prev->it != g_bc.it || diff / index_size > UINT32_MAX) g_batch_counts.index++;
        else {
            if (diff) g_batch_counts.rebased++;
            else g_batch_counts.exact++;
            if (g_batch_prev.consecutive) g_batch_counts.consecutive++;
        }
    }
    g_batch_prev.bindings = g_bc;
    g_batch_prev.pipeline = S.bound_pipe;
    g_batch_prev.instances = instances;
    g_batch_prev.first_instance = first_instance;
    g_batch_prev.valid = g_batch_prev.recorded = g_batch_prev.consecutive = 1;
}

void vk_index_batch_report(void) {
    if (g_index_bind_requests) {
        VKLOG("indexed bindings: requests %llu, recorded %llu, rebased %llu",
              (unsigned long long)g_index_bind_requests, (unsigned long long)g_index_bind_changes,
              (unsigned long long)g_index_rebased);
        g_index_bind_requests = g_index_bind_changes = g_index_rebased = 0;
    }
    if (g_index_reused || g_index_verified) {
        VKLOG("indexed replay: setup reused %llu, verified %llu, mismatches %llu", (unsigned long long)g_index_reused,
              (unsigned long long)g_index_verified, (unsigned long long)g_index_mismatches);
        g_index_reused = g_index_verified = g_index_mismatches = 0;
    }
    if (!g_batch_counts.draws) return;
    VKLOG("indexed batch census: draws %llu, successive match %llu, match after rebase %llu, boundary %llu, pipeline or instances %llu, descriptor sets or layout %llu, dynamic offsets only %llu, vertices %llu, dynamic state %llu, index buffer %llu, compatible consecutive records %llu",
          (unsigned long long)g_batch_counts.draws, (unsigned long long)g_batch_counts.exact, (unsigned long long)g_batch_counts.rebased,
          (unsigned long long)g_batch_counts.boundary, (unsigned long long)g_batch_counts.pipeline,
          (unsigned long long)g_batch_counts.sets, (unsigned long long)g_batch_counts.offsets,
          (unsigned long long)g_batch_counts.vertices, (unsigned long long)g_batch_counts.dynamic, (unsigned long long)g_batch_counts.index,
          (unsigned long long)g_batch_counts.consecutive);
    memset(&g_batch_counts, 0, sizeof g_batch_counts);
}

static int bc_fresh(void) { if (g_bc.gen != g_cmd_gen || g_x_nobc) { memset(&g_bc, 0, sizeof g_bc); g_bc.gen = g_cmd_gen; g_bc.it = (VkIndexType)-1; return 1; } return 0; }
#define BC_SAME(field, val) (!fresh && !memcmp(&g_bc.field, &(val), sizeof g_bc.field))
static void bc_index(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkIndexType t) {
    if (g_index_bind_stats) g_index_bind_requests++;
    int fresh = bc_fresh(); if (!fresh && g_bc.ib == b && g_bc.io == o && g_bc.it == t) return;
    if (g_index_bind_stats) g_index_bind_changes++;
    vkCmdBindIndexBuffer(cb, b, o, t); g_bc.ib = b; g_bc.io = o; g_bc.it = t;
}
static VkRect2D probe_scissor(VkRect2D scissor, unsigned divisor) {
    if (divisor < 2 || !scissor.extent.width || !scissor.extent.height) return scissor;
    uint32_t width = (scissor.extent.width - 1) / divisor + 1;
    uint32_t height = (scissor.extent.height - 1) / divisor + 1;
    scissor.offset.x += (int32_t)((scissor.extent.width - width) / 2);
    scissor.offset.y += (int32_t)((scissor.extent.height - height) / 2);
    scissor.extent = (VkExtent2D){width, height};
    return scissor;
}
static void set_dynamic(VkCommandBuffer cb, int raster_discard) {
    int fresh = bc_fresh();
    float x = S.vp[0][0], y = S.vp[0][1], w = S.vp[0][2], h = S.vp[0][3];
    if (w == 0 && h == 0) { w = (float)S.pass_w; h = (float)S.pass_h; }
    VkViewport vp = {x, y, w, h, S.dnear, S.dfar};
    if (g_lower_left && !g_flipy) { vp.y = (float)S.pass_h - y; vp.height = -h; }   // lower-left viewports count y from the bottom
    else if (!g_lower_left && g_flipy) { vp.y = y + h; vp.height = -h; }        // clip space y up over the same top-left rectangle
    if (!g_depth_zero && !V.has_depth_clip_ctl) { /* GL depth convention without clip control: left as is (rare) */ }
    // Viewport swizzle (Absolum's FNA3D sets NEGATIVE_Y every frame; Advance Wars 1+2's Unity sets it too): NEGATIVE_Y negates clip y, the same as the viewport flipped about
    // its centre; facing is decided after the viewport transform in Vulkan as on NVN, so the winding stays. Other swizzles are drawn unswizzled (nvn_mtl.m does the same)
    { uint32_t sw; memcpy(&sw, S.vp_sw[0], 4);
      if (sw == 0x100) { vp.y += vp.height; vp.height = -vp.height; }
      else if (sw) VKRED_ONCE(81, "viewport swizzle %d,%d,%d,%d not implemented (drawn unswizzled)", S.vp_sw[0][0], S.vp_sw[0][1] ^ 2, S.vp_sw[0][2] ^ 4, S.vp_sw[0][3] ^ 6); }
    if (vp.minDepth < 0) vp.minDepth = 0; if (vp.maxDepth > 1) vp.maxDepth = 1;
    if (!BC_SAME(vp, vp)) { vkCmdSetViewport(cb, 0, 1, &vp); g_bc.vp = vp; }
    VkRect2D sc = scissor_rect();
    if (P_scissor_divisor) sc = probe_scissor(sc, P_scissor_divisor);
    if (!BC_SAME(sc, sc)) { vkCmdSetScissor(cb, 0, 1, &sc); g_bc.sc = sc; }
    { int32_t vx0 = (int32_t)fmaxf(vp.x, 0), vy0 = (int32_t)fmaxf(fminf(vp.y, vp.y + vp.height), 0), vx1 = (int32_t)(vp.x + vp.width), vy1 = (int32_t)fmaxf(vp.y, vp.y + vp.height);   // what this draw can touch
      int32_t x0 = sc.offset.x > vx0 ? sc.offset.x : vx0, y0 = sc.offset.y > vy0 ? sc.offset.y : vy0, x1 = sc.offset.x + (int32_t)sc.extent.width < vx1 ? sc.offset.x + (int32_t)sc.extent.width : vx1, y1 = sc.offset.y + (int32_t)sc.extent.height < vy1 ? sc.offset.y + (int32_t)sc.extent.height : vy1;
      if (x0 < g_pass_bb[0]) g_pass_bb[0] = x0; if (y0 < g_pass_bb[1]) g_pass_bb[1] = y0; if (x1 > g_pass_bb[2]) g_pass_bb[2] = x1; if (y1 > g_pass_bb[3]) g_pass_bb[3] = y1; }
    if (!BC_SAME(bc, S.blendc)) { vkCmdSetBlendConstants(cb, S.blendc); memcpy(g_bc.bc, S.blendc, sizeof g_bc.bc); }
    // Static rasterizer discard makes the depth/stencil pipeline state ignored,
    // including its dynamic declarations. Do not set stencil state after that
    // pipeline is bound (VUID-vkCmdDraw-None-08608). Keep first-use validity
    // separate so a later rasterizing draw still initializes all three states.
    if (!raster_discard) {
        if (!g_bc.stencil_valid || !BC_SAME(sm, S.smask)) { vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_BIT, (uint32_t)S.smask[0]); vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_BACK_BIT, (uint32_t)S.smask[1]); memcpy(g_bc.sm, S.smask, sizeof g_bc.sm); }
        if (!g_bc.stencil_valid || !BC_SAME(sw, S.swmask)) { vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_BIT, (uint32_t)S.swmask[0]); vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_BACK_BIT, (uint32_t)S.swmask[1]); memcpy(g_bc.sw, S.swmask, sizeof g_bc.sw); }
        if (!g_bc.stencil_valid || !BC_SAME(sr, S.sref)) { vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, (uint32_t)S.sref[0]); vkCmdSetStencilReference(cb, VK_STENCIL_FACE_BACK_BIT, (uint32_t)S.sref[1]); memcpy(g_bc.sr, S.sref, sizeof g_bc.sr); }
        g_bc.stencil_valid = 1;
    }
    if (!BC_SAME(po, S.pofs)) { vkCmdSetDepthBias(cb, S.pofs.units, S.pofs.clamp, S.pofs.factor); g_bc.po = S.pofs; }
    if (fresh || !g_bc.line) { vkCmdSetLineWidth(cb, 1.0f); g_bc.line = 1; }
}
// Does a fragment that fails the depth test change the stencil buffer? (NVN stencil ops: 1 is KEEP; a face whose write mask is 0 writes nothing)
static int zfail_writes(unsigned op_f, unsigned op_b, uint32_t mask_f, uint32_t mask_b) {
    return (op_f != 1 && mask_f) || (op_b != 1 && mask_b);
}
static int g_no_cull = -1;
// When the driver refuses a submission (vkEndCommandBuffer), the next ones find the draw it refuses: only draws below a limit are recorded, the limit
// bisected between a submission that passed and one that failed; the draw found is logged with its whole state (vk_bisect_result, gfx_vk_core.c)
int g_bis_on, g_bis_lo, g_bis_hi, g_bis_trace = -1, g_bis_var; static int g_draw_i;   // g_bis_var: the change tried on the found draw (1 depth bias values 0, 2 no depth bias, 3 dummy textures, 4 vertex offset 0, 5 zero vertex buffer, 6 a new pass)
static int draw_allowed(void) { int i = g_draw_i++; if (i == g_bis_trace) return g_bis_var == 7 ? 0 : 2;
    return !g_bis_on || i < (g_bis_lo + g_bis_hi) / 2; }
void vk_bisect_reset_count(void) { g_draw_i = 0; }
static int dbg_draw(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_DBG_DRAW"); v = e ? atoi(e) : 0; } return v; }   // debugging: 1 no draw calls, 2 no vertex buffers, 4 no descriptor sets
// a transfer read of 4 bytes of each buffer the addresses are in (outside a render pass, between barriers): see prepare_draw's runs of rasterizer discard
static void rd_read(const uint64_t *a, int n) {
    VkCommandBuffer cb = vk_cmd(); VkBuffer seen[16]; int ns = 0;
    for (int i = 0; i < n; i++) { VkBuffer b, db; VkDeviceSize o, dof; if (!vk_buf_at(a[i], 4, &b, &o)) continue;
        int dup = 0; for (int j = 0; j < ns; j++) dup |= seen[j] == b; if (dup) continue; seen[ns++] = b;
        vk_scratch(4, 4, &db, &dof); VkBufferCopy r = {o, dof, 4}; vk_img_barrier_all(cb); vkCmdCopyBuffer(cb, b, db, 1, &r); vk_img_barrier_all(cb); }
}
// everything a draw needs bound; 0 when the draw cannot be done (logged once per reason)
static VkPipelineLayout g_draw_layout;
#include "gfx_vk_missing_draw.inc"
#include "gfx_vk_pixel_history.inc"
#include "gfx_vk_isolate_draw.inc"
static int pass_dump_readonly_shader(const vkshader_t *shader) {
    if (!shader) return 1;
    if (shader->raw_writer || shader->direct_sparse_store || shader->xfb) return 0;
    for (int i = 0; i < shader->nbind; i++) {
        const dmsv_bind *b = &shader->b[i];
        if (b->desc == RD_STORAGE || b->desc == RD_STORAGE_TBUF || (b->desc == RD_SSBO && (b->flags & 4))) return 0;
    }
    return 1;
}
// A barrier of only INVALIDATE_SHADER (0x20) drops the shader caches and orders nothing (the ORDER_* bits do), so it leaves the render pass open unless a draw since the last
// full barrier could have written memory a later draw reads. Uniform updates need no pass end (draws read their shadows, vk_ubd_shadow) and dispatches and copies have barriers
// of their own. Unity 2022.3 invalidates before nearly every material: Big Buck Hunter's hunt had 1,220 of them in a frame, so 1,224 passes at 1920x1080 for 4,700 draws, each a
// store and load of the whole tile memory. DM_VK_SHADER_BARRIER_ENDS_PASS=1 (live, A/B): every barrier ends the pass, as before
static int g_draw_wrote;
static int barrier_keeps_pass(int32_t bits, int pass_open, int draw_wrote) { return bits == 0x20 && pass_open && !draw_wrote; }
static int prepare_draw_impl(int prim, int indexed, int mesh, const p_draw *draw, const p_draw_idx *elements) {
    g_pd_sample_collecting = 0; g_pd_sample_collect_n = 0;
    const int tessellated = !mesh && prim == NVN_DRAW_PRIMITIVE_PATCHES;
    const int stage_count = tessellated ? DRAW_STAGES : 3;
    const int gst[DRAW_STAGES] = {mesh ? 7 : 0, 1, mesh ? 6 : 2, 3, 4};
    vkshader_t *draw_sh[DRAW_STAGES] = {S.sh[gst[0]], S.sh[1], S.sh[gst[2]],
                                      tessellated ? S.sh[3] : NULL, tessellated ? S.sh[4] : NULL};
    // DM_VK_CB_DRAWS (read every submission, default 128, 0 = never): the replay is cut every that many draws and what is recorded goes to the GPU at once
    // (vk_cmd_split), so the GPU works on the frame while the rest is replayed instead of after all of it: NEO's Scramble Crossing 36.7 → 15.7 ms a frame
    g_cb_draws++;   // the cut itself happens between passes (begin_pass); inside one only with DM_VK_PASS_SPLIT (below): a pass cut in two stores and reloads its attachments
    g_tracing = g_draw_i == g_bis_trace && g_bis_trace >= 0;
    // the change being tried applies to the found draw and every later one (the later draws are refused too: changing one draw alone proves nothing)
    int var = g_bis_trace >= 0 && g_draw_i >= g_bis_trace ? g_bis_var : 0; if (g_bis_var) g_tracing = 0;   // full logs only the first time
    if (g_mesh_isolate) g_tracing = 1;
    g_var_now = 0;
    if (var == 6) vk_end_pass();   // a new pass for this draw
    if (tessellated && (!V.has_tess || V.props.limits.maxBoundDescriptorSets < DRAW_STAGES ||
                        S.patch_size <= 0 || (uint32_t)S.patch_size > V.props.limits.maxTessellationPatchSize ||
                        !draw_sh[3] || !draw_sh[4])) {
        static int once;
        if (!once++) VKLOG("[RED] tessellated draw skipped: device support %d, patch size %d, hull %d, domain %d",
                            V.has_tess, S.patch_size, !!draw_sh[3], !!draw_sh[4]);
        g_vkst.skip_prog++;
        return 0;
    }
    // A draw needs a vertex shader. A pixel shader is not required: without one the draw is a depth-only draw -- the vertex stage runs, the rasterizer writes
    // depth and no colour, which is what a program without a pixel shader does on the hardware and what Skyrim's depth prepass relies on (its shading pass
    // then tests depth EQUAL). Such draws used to be dropped, which left the depth buffer empty for everything the prepass covered: Skyrim's actor skin, tree
    // trunks and the player's legs never appeared, while foliage (alpha cards, no prepass) and armour did.
    if (!draw_sh[0]) {
        material_draw_debug(mesh,1);
        g_vkst.skip_prog++;
        static int once; if (!once++) VKLOG("[RED] [vk] draw skipped: no vertex shader bound");
        return 0;
    }
    if (S.failed_sh & ((1u << gst[0]) | (1u << gst[2]) | (S.rast_discard ? 0u : 2u))) {
        material_draw_debug(mesh,1);
        // A declared but unavailable fragment is not an intentional depth-only
        // program. Running it without that fragment can write invisible depth
        // (and ignores discard/depth export). Retain true no-fragment prepasses.
        g_vkst.skip_prog++;
        VKRED_ONCE(105, "draw skipped: a declared graphics shader is unavailable");
        return 0;
    }
    if (!S.rast_discard && draw_sh[1] && draw_sh[1]->attribute_bridge) {
        if (!V.has_gs || mesh || tessellated || draw_sh[2] || draw_sh[0]->xfb || draw_sh[0]->bridge_needs_builtins ||
            (prim != NVN_DRAW_PRIMITIVE_TRIANGLES && prim != NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP &&
             prim != NVN_DRAW_PRIMITIVE_TRIANGLE_FAN)) {
            VKRED_ONCE(155, "raw vertex geometry unavailable for shaders %016llx/%016llx, primitive %d",
                (unsigned long long)draw_sh[0]->key, (unsigned long long)draw_sh[1]->key, prim);
            g_vkst.skip_prog++;
            return 0;
        }
        draw_sh[2] = draw_sh[1]->attribute_bridge;
    }
    material_draw_debug(mesh,0);
    if (!draw_sh[1] && !S.rast_discard) { static int once; if (!once++) VKLOG("[vk] a draw without a pixel shader runs depth-only (a depth prepass)"); }
    if (!mesh && g_x_nogs && draw_sh[2]) return 0;   // DM_VK_X_NOGS=1 (live, A/B): draws with a geometry shader are left out
    for (int i = 0; i < g_x_nskipvs; i++) if (draw_sh[0]->key == g_x_skipvs[i]) return 0;   // DM_VK_X_SKIPVS=<key>[,<key>...] (live, up to 8): draws with these vertex shaders are left out
    if (g_every_pass) return 0;   // DM_VK_X_EVERY: the rest of a pass left out this frame
    if (S.pass_open != 1 && every_skip(draw_sh[0]->key)) { g_every_pass = 1; P_cleared = 0; return 0; }   // its first draw: not begun, or only its clears folded
    uint64_t profile_inputs = g_op_profile ? tick() : 0;
    for(int st=0;st<stage_count;st++)if(!(st==1 && S.rast_discard) && !texture_expr_prepare(gst[st],draw_sh[st]))return 0;
    for(int st=0;st<stage_count;st++)if(!(st==1 && S.rast_discard) && !shadow_pool_prepare(gst[st],draw_sh[st],draw_sh,stage_count))return 0;
    for (int st = 0; st < stage_count; st++)
        if (!(st == 1 && S.rast_discard)) prepare_pushed_storage(gst[st], draw_sh[st]);
    VkDescriptorBufferInfo sparse_vertices[16] = {0};
    int vertex_bounds = !g_bis_on && g_bis_trace < 0;
    uint64_t profile_vertex = g_op_profile ? tick() : 0;
    prepare_sparse_vertices(mesh ? NULL : draw_sh[0], sparse_vertices,
                            vertex_bounds ? draw : NULL, vertex_bounds ? elements : NULL);
    if (profile_inputs) {
        g_replay_sample.inputs += profile_vertex - profile_inputs;
        g_replay_sample.vertex += tick() - profile_vertex;
    }
    // A run of draws with rasterizer discard gets a pass of its own: the pass ends where such a run begins and where it ends (and begin_pass puts a barrier
    // before the next). They are vertex shaders that write memory the later draws read: Xenoblade Chronicles 3 transforms its meshes with point draws
    // (724ddce6 then 37d04447, cf66cef4), which share passes with its G-buffer draws. NVN's GPU runs draws in order; Adreno, a tiled GPU, runs the vertex
    // shaders of a pass's draws in its binning pass, and draws read vertices not yet written: thin black slivers over the cliffs and grass in 17-20 of
    // 361 frames, 0 with this (0 also with the draws of 37d04447 and cf66cef4 left out). A pass for each such draw instead, splitting the runs, lost
    // Noah's hair (724ddce6's draws come in pairs in one pass); the run kept together draws it. About +1 ms of replay, +0.1 ms of GPU a frame, 33.2 ms
    // frames held. DM_VK_X_RDKEEP=1 (live, A/B): they stay in the pass
    // Where a run ends, the memory its shaders wrote is read by a transfer (rd_read): with barriers alone, the draws of the next passes still met vertices the
    // run had not written yet. Xenoblade Chronicles 3 sways its grass with point draws (5f6491f9 for its depth pre-pass, c0882609 for its G-buffer) whose records
    // the grass cards draw from, the G-buffer's with depth EQUAL against the pre-pass: whole blades failed the test and stayed black, a different few each frame
    // (the grass flicker, stable on the Switch). Grass blades the G-buffer never wrote: 900-2,300 a frame, 0 with this (8 dumps); flicker on screen 4.2-7.7
    // spiking blocks a frame, 0.0-0.5. Everything the two passes read matched (records over 60 frames, instances, index data, shader code: the G-buffer's
    // vertex shader drawing the pre-pass too changed nothing), and a full GPU wait after each submission, explicit barrier bits or a barrier to vertex input
    // did not help; drawing from a copy of the records did, as did a command buffer cut or a transfer read of the written buffer at either end of the run.
    // About +0.45 ms of GPU a frame, 33.2 ms frames held. DM_VK_RD_TOUCH=0 (live, A/B): no read
    { static int prev; static uint64_t wa[16]; static int nwa; int rd = S.rast_discard; if (!g_x_rdkeep && rd != prev && S.pass_open) vk_end_pass();
      if (rd) { if (!prev) nwa = 0; for (int r = 0; r < 16 && nwa < 16; r++) { uint64_t x = S.ssbo[gst[0]][r].addr; int have = 0; for (int i = 0; i < nwa; i++) have |= wa[i] == x; if (x && !have) wa[nwa++] = x; } }
      else if (prev && g_rd_touch && !S.pass_open) rd_read(wa, nwa);
      prev = rd; }
    // DM_VK_PASS_SPLIT=n (live, 0 = off): a pass is ended after every n of its draws and begun again on the same attachments (every load op LOAD: clears folded into
    // the first part's load ops are not run again), with a cut before it (begin_pass, g_psplit_now), so its first parts reach the GPU while the replay records the rest:
    // DM_VK_CB_DRAWS cuts only between passes, and Unicorn Overlord's battle map draws ~2,030 of its ~3,546 draws in one 1280x720 pass (13.3 ms of GPU, all after its
    // replay: the 15.5 ms GPU tail). Not inside a run of rasterizer discard (it stays in one pass, see above), and only a pass without depth: a pass that goes on with a
    // depth buffer begun in an earlier command buffer meets Adreno's stale LRZ (begin_pass). DM_VK_PASS_SPLIT_DEPTH=1 (live, A/B) splits those too, with begin_pass's
    // write-back of a depth texel (lrz_touch) before the second part. The pipeline, dynamic state, sets and buffers are bound again (vk_end_pass, g_cmd_gen); deferred
    // uniform updates stay deferred (the draws read their shadows), as at any cut. Only while vk_cmd_split can still begin a part: otherwise the pass would be cut for nothing
    if (g_psplit > 0 && g_x_cbdraws > 0 && S.pass_open == 1 && g_pass_draws >= (uint64_t)g_psplit && !S.rast_discard && (!S.daspect || g_psplit_depth)) {
        int vk_cmd_parts_left(void); if (vk_cmd_parts_left() > 0) { { static int n; if (n++ < 3) VKLOG("pass split: pass %d (%ux%u) after %llu draws, depth %d", g_sub_pass - 1, S.pass_w, S.pass_h, (unsigned long long)g_pass_draws, S.dfmt); }
            vk_end_pass(); g_psplit_now = 1; } }
    else if (g_psplit > 0 && S.pass_open == 1 && g_pass_draws == (uint64_t)g_psplit && S.daspect && !g_psplit_depth) { static int n; if (n++ < 3) VKLOG("pass split: pass %d (%ux%u) has depth (format %d): not split", g_sub_pass - 1, S.pass_w, S.pass_h, S.dfmt); }
    if (!begin_pass()) { g_vkst.skip_rt++; return 0; }
    if (isolate_request) isolate_try_open();
    if (!pass_commit()) { g_vkst.skip_rt++; return 0; }
    for (int st = 0; st < stage_count && !g_draw_wrote; st++) g_draw_wrote = !pass_dump_readonly_shader(draw_sh[st]);
    if (g_x_tracepass >= 0 && g_sub_pass - 1 == g_x_tracepass) g_tracing = 1;
    uint64_t t0 = tick();
    VkCommandBuffer cb = vk_cmd();
    if (g_no_cull < 0) g_no_cull = getenv("DM_VK_NOCULL") != NULL;
    pkey k; memset(&k, 0, sizeof k); k.mesh = mesh;
    for (int i = 0; i < 3; i++) k.key[i] = draw_sh[i] ? draw_sh[i]->key : 0;
    if (tessellated) {
        k.tess.points = S.patch_size;
        k.tess.key[0] = draw_sh[3]->key;
        k.tess.key[1] = draw_sh[4]->key;
    }
    if (g_pd_state == 1 && g_pd_trace_remaining) {
        for (int st = 0; st < stage_count; st++) if (draw_sh[st] && draw_sh[st]->key == g_pd_trace_shader) {
            g_pd_trace_remaining--;
            g_pd_trace_active = 1;
            g_pd_trace_previous = g_tracing;
            g_tracing = 1;   // rebuild descriptors for this draw, with source texture identities in the log
            if (g_pd_sample_raw) {
                g_pd_sample_collecting = !mesh && !tessellated && !draw_sh[2] && !S.rast_discard && !g_tf_on && !var && !g_bis_on && !dbg_draw() &&
                    !g_mesh_isolate && ((draw && !draw->ind && draw->prim != 7) || (elements && !elements->ind && elements->prim != 7)) &&
                    pass_dump_readonly_shader(draw_sh[0]) && pass_dump_readonly_shader(draw_sh[1]);
                if (!g_pd_sample_collecting) VKLOG("pass dump sample raw: traced draw is not an ordinary direct read-only draw");
            }
            VKLOG("pass dump draw trace: present %llu submission %llu pass %d %ux%u shader %016llx",
                (unsigned long long)g_tex_frame, (unsigned long long)g_set_epoch, g_sub_pass - 1,
                S.pass_w, S.pass_h, (unsigned long long)g_pd_trace_shader);
            break;
        }
    }
    k.topo = topo(prim); k.restart = S.prim_restart && (k.topo == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP || k.topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || k.topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) && indexed;
    k.raster_discard = S.rast_discard; k.alt = g_spv_alt ? PIPE_ALT_ALL : 0; k.cull = g_no_cull ? 0 : S.poly.cull;
    // counter-clockwise front faces in Vulkan's framebuffer: Vulkan's clip space has y down, Metal's up (nvn_mtl.m: CCW when (front == CCW) != lower left), and the
    // lower-left origin mode flips the viewport again, so CCW when (front == CCW) == lower left. Taken as given, upper-left games (NEO) culled their ground and walls
    k.front = ((S.poly.front == NVN_FRONT_FACE_CCW) == (g_lower_left != 0)) != (g_flipy != 0); k.mode = S.poly.mode; k.depth_clamp = S.depth_clamp || g_x_clamp;
    k.bias_en = (S.poly.offset_en & (S.poly.mode == 0 ? 1 : S.poly.mode == 1 ? 2 : 4)) != 0;
    if (var == 2) k.bias_en = 0;
    if (var == 8 || g_mesh_isolate == MESH_ISOLATE_DISCARD) k.raster_discard = 1;   // no fragment shader in the pipeline
    // Scope alternate modules independently for vertex and fragment stages.
    // The fragment variant is part of the pipeline key so live switches can reuse prior probes.
    if (!k.alt && !tessellated) {
        if (!mesh && !draw_sh[2]) {
            for (unsigned i = 0; i < g_spv_alt_vs_count; i++)
                if (k.key[0] == g_spv_alt_vs[i]) { k.alt |= PIPE_ALT_VERTEX; break; }
        }
        // Task programs are normal members of mesh pipelines. A nonzero mesh
        // primitive mask forces the original fragment path in build_pipeline.
        for (unsigned i = 0; !k.raster_discard && (mesh || !draw_sh[2]) && i < g_spv_alt_fs_count; i++)
            if (k.key[1] == g_spv_alt_fs[i]) {
                k.alt |= PIPE_ALT_FRAGMENT | (g_spv_alt_fs_variant << PIPE_ALT_FS_VARIANT_SHIFT);
                break;
            }
    }
    int has_depth = (S.daspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0, has_stencil = (S.daspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    k.dt = has_depth && S.ds.dt; k.dw = S.ds.dw; k.df = g_x_zalways && k.dt ? 8 : S.ds.df; k.st = has_stencil && S.ds.st;   // (8: NVN's ALWAYS)
    // A depth buffer that a fragment shader wrote through gl_FragDepth: Adreno's early culling (LRZ) then rejects whole triangles of later draws that test it, in some frames
    // and not others, with the same draws, state and depth contents. Hades II downsamples its scene depth into a 640x360 D24S8 with such a shader (Blit2DDepth), then
    // draws its lights into it with the depth test on and no depth write: the lights went out in turn every 24-48 frames (whole halves of light quads missing in pass dumps),
    // and Xenoblade Chronicles 3's cloud dome (its depth downsampled the same way) lost whole triangles. The light shader rewritten to write gl_FragDepth = gl_FragCoord.z
    // (the same depth, tested after the shader) brought the pulses to 0 in 5 recordings, against 8-21; neither writing the depth image back by transfer (one texel or the
    // whole image) nor waiting for the GPU after each submission changed them. So draws that test such a buffer (written in the last two presents) use that variant.
    // Not with a depth bias (gl_FragCoord.z need not carry it). DM_VK_FDZ=0 (live): never
    { vkimg_t *dim = has_depth ? P_att[8].im : NULL; vkshader_t *fsh = k.raster_discard ? NULL : draw_sh[1];
      if (dim && fsh && fsh->depth_repl && k.dt && k.dw) dim->fdz_frame = g_tex_frame + 1;
      k.fdz = g_fdz && dim && fsh && !fsh->depth_repl && k.dt && !k.bias_en && dim->fdz_frame && g_tex_frame + 1 - dim->fdz_frame <= 2;
      // The same culling skips a stencil write on depth fail: MOUSE: P.I. For Hire marks each light's volume with an inverting depth-fail step (Unity's deferred lights), and
      // whole triangles of the volumes left no mark, straight-edged dark shapes that moved with the view. With this variant on that step alone they were gone; on the lit step
      // alone they stayed. No difference in frame work (medians 16.8 and 16.9 ms without, 17.0 and 16.4 with)
      if (g_fdz && dim && fsh && !fsh->depth_repl && k.dt && k.st && !(k.bias_en && (S.pofs.units != 0 || S.pofs.factor != 0)) &&
          zfail_writes(S.ds.zfail_f, S.ds.zfail_b, (uint32_t)S.swmask[0], (uint32_t)S.swmask[1])) k.fdz = 1; }
    k.sf[0] = S.ds.sf_f; k.sf[1] = S.ds.sf_b; k.sfail[0] = S.ds.fail_f; k.szfail[0] = S.ds.zfail_f; k.szpass[0] = S.ds.zpass_f; k.sfail[1] = S.ds.fail_b; k.szfail[1] = S.ds.zfail_b; k.szpass[1] = S.ds.zpass_b;
    // vertex input: every location the vertex shader reads
    vkshader_t *vsh = mesh ? NULL : draw_sh[0]; uint32_t in_mask = vsh ? vsh->local[0] : 0, int_mask = vsh ? vsh->local[1] | vsh->local[2] : 0, sint_mask = vsh ? vsh->local[1] : 0;
    uint32_t used_streams = 0; int need_zero = 0;
    for (int loc = 0; loc < 16; loc++) {
        if (!(in_mask >> loc & 1)) continue;
        va_st a; memcpy(&a, &S.vattr[loc], 4);
        VkFormat f = a.fmt ? vertex_format(a.fmt, int_mask >> loc & 1, sint_mask >> loc & 1) : VK_FORMAT_UNDEFINED;
        if (f == VK_FORMAT_UNDEFINED || !S.vbuf[a.stream].address) { k.attr[k.nattr++] = (typeof(k.attr[0])){(uint32_t)loc, 16, int_mask >> loc & 1 ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT, 0}; need_zero = 1; continue; }
        k.attr[k.nattr++] = (typeof(k.attr[0])){(uint32_t)loc, a.stream, f, a.offset};
        used_streams |= 1u << a.stream;
    }
    for (int s = 0; s < 16; s++) if (used_streams >> s & 1) k.bind[k.nbind++] = (typeof(k.bind[0])){(uint32_t)s, S.vstream[s].stride, S.vstream[s].divisor ? 1u : 0u, S.vstream[s].divisor};
    if (need_zero) k.bind[k.nbind++] = (typeof(k.bind[0])){16, 0, 0, 0};
    // attachments and blending
    k.ncol = (uint32_t)S.ncol; k.dfmt = S.dfmt; k.samples = S.samples ? S.samples : 1; k.a2c = S.ms.a2c;
    k.logic_op = S.color.logic_op;   // not enabled: logic ops are not on mobile render targets in version 1
    // the alpha test (gfx_vk_spv_alpha.inc); as in OpenGL, none when colour 0 goes to an integer target. DM_VK_ATEST=0 (live): never
    if (g_atest && !k.raster_discard && draw_sh[1] && S.color.alpha_func && S.color.alpha_func != NVN_ALPHA_FUNC_ALWAYS && !(S.cfmt[0] && vk_color_num(S.cfmt[0]))) {
        if (draw_sh[1]->alpha_out) k.atest = S.color.alpha_func;
        else VKRED_ONCE(147, "shader %016llx draws with alpha function %u but writes no float alpha to colour 0: drawn without the test", (unsigned long long)draw_sh[1]->key, (unsigned)S.color.alpha_func);
    }
    if (!k.raster_discard && draw_sh[1]) for (int i = 1; i < S.rt_n; i++) {
        if (P_color_slot[i] != i && (draw_sh[1]->out_locs >> i & 1) && (S.chmask.mask >> (4 * i) & 0xf))
            VKRED_ONCE(145, "fragment writes duplicate colour slot %d (same attachment as %d)", i, P_color_slot[i]);
    }
    for (int i = 0; i < S.ncol; i++) {
        k.cfmt[i] = S.cfmt[i];
        k.wmask[i] = S.cfmt[i] ? (S.chmask.mask >> (4 * i)) & 0xf : 0;
        int source_only = S.blend[i].src_rgb == NVN_BLEND_FUNC_ONE && S.blend[i].dst_rgb == NVN_BLEND_FUNC_ZERO &&
                          S.blend[i].src_a == NVN_BLEND_FUNC_ONE && S.blend[i].dst_a == NVN_BLEND_FUNC_ZERO &&
                          S.blend[i].eq_rgb == NVN_BLEND_EQUATION_ADD && S.blend[i].eq_a == NVN_BLEND_EQUATION_ADD;
        if (((S.color.blend_en >> i) & 1) && S.cfmt[i] && !vk_color_num(S.cfmt[i]) && !source_only) {
            k.blend_en |= 1u << i;
            k.bl[i].src = S.blend[i].src_rgb; k.bl[i].dst = S.blend[i].dst_rgb; k.bl[i].srca = S.blend[i].src_a; k.bl[i].dsta = S.blend[i].dst_a; k.bl[i].eq = S.blend[i].eq_rgb; k.bl[i].eqa = S.blend[i].eq_a;
        }
    }
    k.clip_neg1 = !g_depth_zero;
    k.depth_only = (!draw_sh[1] && !k.raster_discard) ? 1u : 0u;   // no pixel shader: the draw writes depth only (see build_pipeline)
    // layout and pipeline
    VkDescriptorSetLayout dsl[5] = {0}; int nsets = 0;
    for (int st = 0; st < stage_count; st++) if (draw_sh[st] && !(st == 1 && k.raster_discard)) { dsl[draw_sh[st]->set] = draw_sh[st]->dsl; if (draw_sh[st]->set + 1 > nsets) nsets = draw_sh[st]->set + 1; }
    // the last draw's set layouts and what vk_pipeline_layout made of them (it fills absent stages with the empty layout): its lock and hash took ~10% of the
    // replay thread on Unicorn Overlord's battle map. Pipeline layouts are never destroyed
    static VkDescriptorSetLayout l_in[5], l_out[5]; static int l_n = -1, l_mesh = -1, l_atest; static VkPipelineLayout l_lay; VkPipelineLayout layout;
    if (mesh == l_mesh && !!k.atest == l_atest && nsets == l_n && !memcmp(dsl, l_in, sizeof l_in)) { memcpy(dsl, l_out, sizeof l_out); layout = l_lay; }
    else { memcpy(l_in, dsl, sizeof l_in); l_n = nsets; l_mesh = mesh; l_atest = !!k.atest; layout = l_lay = vk_pipeline_layout(dsl, nsets, mesh, l_atest); memcpy(l_out, dsl, sizeof l_out); }
    // descriptor sets first: the views they are given decide which shader variants the pipeline takes (integer texels, vk_shader_module)
    g_var_now = var;
    VkDescriptorSet sets[5] = {0};
    uint32_t dofs[5][96], ndofs = 0, dall[DRAW_STAGES * 96];
    uint64_t t1d = tick();
    g_feedback_used = 0;
    g_feedback_mode = k.raster_discard ? FEEDBACK_NONE : FEEDBACK_RASTER;
    g_fb_draw_writes = g_fb_draw_read = 0;
    if (!k.raster_discard && draw_sh[1]) for (uint32_t i = 0; i < k.ncol; i++) if (k.wmask[i] && (draw_sh[1]->out_locs >> i & 1)) g_fb_draw_writes |= 1u << i;
    if (S.pass_open && (g_fb_read & g_fb_draw_writes)) vk_end_pass();   // an earlier draw of the pass read what this one changes: it must not see it in another tile
    // DM_VK_UBO_SNAP=2: note what any stage of the draw may write before the first set is made. Mario Kart World's terrain has a task program that writes the table its mesh program
    // reads; the mesh program's set is made first and was given a copy from before the write
    if (g_snap_proven) for (int st = 0; st < stage_count; st++) if (draw_sh[st] && !(st == 1 && k.raster_discard)) for (uint32_t i = 0; i < (uint32_t)draw_sh[st]->nbind; i++) {
        const dmsv_bind *b = &draw_sh[st]->b[i]; if (b->kind != RK_SBUF || b->flags & 64 || b->reg < 0 || b->reg > 15) continue;
        void vk_gpu_wrote(uint64_t a, uint64_t n); if (S.ssbo[gst[st]][b->reg].addr) vk_gpu_wrote(S.ssbo[gst[st]][b->reg].addr, S.ssbo[gst[st]][b->reg].size); }
    for (int st = 0; st < stage_count; st++) if (draw_sh[st] && !(st == 1 && k.raster_discard)) {
        sets[draw_sh[st]->set] = stage_set(gst[st], draw_sh[st], dofs[draw_sh[st]->set], NULL, NULL);
        if (st < 3) { k.um[st] = g_num_um; k.im[st] = g_num_im; k.atlas[st] = g_num_atlas; }
        else { k.tess.um[st - 3] = g_num_um; k.tess.im[st - 3] = g_num_im; k.tess.atlas[st - 3] = g_num_atlas; }
    }
    g_feedback_mode = FEEDBACK_NONE;
    // A dependency found while resolving sets can submit the previous
    // render pass so a texture upload sees its preceding buffer copies.
    if (!S.pass_open) {
        if (!begin_pass() || !pass_commit()) { g_vkst.skip_rt++; return 0; }
        cb = vk_cmd();
    }
    g_fb_wrote |= g_fb_draw_writes; g_fb_read |= g_fb_draw_read;
    if(g_mesh_recipe_only){pipeline_recipe_record(&k,0);return 0;}
    if(shader_recipe_only(&k))return 0;
    uint64_t tdesc = tick() - t1d; g_vkst.ns_desc += tdesc;
    if (g_tracing) {
        VKLOG("  pipeline: topology %u restart %u discard %u cull %u front %u mode %u clamp %u bias %u; depth test %u write %u func %u stencil %u; attributes %u bindings %u; colour %u (format %u) samples %u a2c %u; blend enable %#x logic %u; alpha test %u against %g; fragment depth variant %u (depth written by a shader at present %llu, now %llu)",
              k.topo, k.restart, k.raster_discard, k.cull, k.front, k.mode, k.depth_clamp, k.bias_en, k.dt, k.dw, k.df, k.st, k.nattr, k.nbind, k.ncol, k.cfmt[0], k.samples, k.a2c, k.blend_en, k.logic_op, k.atest, S.alpha_ref,
              k.fdz, has_depth && P_att[8].im ? (unsigned long long)P_att[8].im->fdz_frame : 0ull, (unsigned long long)g_tex_frame + 1);
        if (k.st) VKLOG("  stencil: func %u/%u fail %u/%u zfail %u/%u pass %u/%u; compare mask %#x/%#x write mask %#x/%#x reference %#x/%#x", k.sf[0], k.sf[1], k.sfail[0], k.sfail[1], k.szfail[0], k.szfail[1], k.szpass[0], k.szpass[1],
                        (unsigned)S.smask[0], (unsigned)S.smask[1], (unsigned)S.swmask[0], (unsigned)S.swmask[1], (unsigned)S.sref[0], (unsigned)S.sref[1]);
        for (uint32_t i = 0; i < k.ncol; i++) VKLOG("  blend %u: src %#x dst %#x eq %u, alpha src %#x dst %#x eq %u, write mask %#x", i, k.bl[i].src, k.bl[i].dst, k.bl[i].eq, k.bl[i].srca, k.bl[i].dsta, k.bl[i].eqa, k.wmask[i]);
        for (uint32_t i = 0; i < k.nattr; i++) VKLOG("  attribute location %u binding %u format %u offset %u", k.attr[i].loc, k.attr[i].binding, k.attr[i].fmt, k.attr[i].off);
        for (uint32_t i = 0; i < k.nbind; i++) VKLOG("  binding %u stride %u rate %u divisor %u", k.bind[i].binding, k.bind[i].stride, k.bind[i].rate, k.bind[i].divisor);
    }
    if (g_mesh_isolate == MESH_ISOLATE_CAPTURE) mesh_capture_pipeline(&k, draw_sh);
    crumb_draw(k.key[0], k.key[1], k.key[2]);
    VkPipeline p = graphics_pipeline(&k, layout, draw_sh);
    uint64_t t1 = tick(); g_vkst.ns_pipe += t1 - t0 - tdesc;
    if (!p) { g_vkst.skip_pipe++; return 0; }
    if (P_linear_colors && !k.raster_discard && draw_sh[1]) {
        unsigned outputs = P_linear_colors & draw_sh[1]->out_locs;
        for (; outputs; outputs &= outputs - 1) {
            unsigned slot = (unsigned)__builtin_ctz(outputs);
            if (k.wmask[slot]) P_linear_written |= 1u << slot;
        }
    }
    if (g_ubolog_key && g_ubolog_n > 0 && draw_sh[0] && draw_sh[0]->key == g_ubolog_key) {   // DM_VK_UBO_LOG: the pipeline the draw got, and its key's hash
        uint64_t kh = fnv(1469598103934665603ull, &k, sizeof k); VKLOG("ubo: present %llu pipeline %p key %016llx um %llx/%llx im %llx/%llx", (unsigned long long)g_tex_frame, (void *)p, (unsigned long long)kh,
              (unsigned long long)k.um[0], (unsigned long long)k.um[1], (unsigned long long)k.im[0], (unsigned long long)k.im[1]); }
    // Leave clears and pipeline selection alone. The probe deliberately reduces
    // fragment coverage for this pass while replaying the original draws.
    if (g_pass_scissor_probe.divisor && !g_pass_draws && S.pass_w == g_pass_scissor_probe.width &&
        S.pass_h == g_pass_scissor_probe.height && k.key[0] == g_pass_scissor_probe.vs && k.key[1] == g_pass_scissor_probe.fs)
        P_scissor_divisor = g_pass_scissor_probe.divisor;
    g_vkst.draws++; if (++g_pass_draws > g_vkst.max_pass_draws) g_vkst.max_pass_draws = g_pass_draws;
    pass_dump_note_draw(k.key[0], k.key[1], k.key[2]);
    if (p != S.bound_pipe) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p); S.bound_pipe = p; }
    set_dynamic(cb, (int)k.raster_discard);
    if (k.atest) vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, VK_ALPHA_PUSH_OFFSET, 4, &S.alpha_ref);
    if (var == 1) { vkCmdSetDepthBias(cb, 0, 0, 0); memset(&g_bc.po, 0xff, sizeof g_bc.po); }
    uint32_t at[6] = {0};   // where each set's dynamic offsets start in dall
    for (int i = 0; i < nsets; i++) { at[i] = ndofs; for (int st = 0; st < stage_count; st++)   // the dynamic offsets: by set, then binding
        if (draw_sh[st] && !(st == 1 && k.raster_discard) && draw_sh[st]->set == i) { memcpy(dall + ndofs, dofs[i], sizeof(uint32_t) * (size_t)draw_sh[st]->ndyn); ndofs += (uint32_t)draw_sh[st]->ndyn; } }
    at[nsets] = ndofs;
    for (int i = 0; i < nsets; i++) if (!sets[i]) sets[i] = vk_alloc_set(dsl[i]);   // an absent stage's set: from the empty layout vk_pipeline_layout filled in
    // DM_VK_SETSPLIT=1 (live): under the same layout, only the run of sets whose handle or dynamic offsets changed is bound again. Adreno's vkCmdBindDescriptorSets
    // took ~22% of the replay thread on Unicorn Overlord's battle map (one load in it), and a draw that moves only its vertex stage's offsets sent the fragment set too
    if (!(dbg_draw() & 4) && g_setsplit && !bc_fresh() && g_bc.lay == layout && g_bc.nsets == (uint32_t)nsets && g_bc.ndofs == ndofs) {
        int lo = -1, hi = -1;
        for (int i = 0; i < nsets; i++) if (g_bc.sets[i] != sets[i] || memcmp(g_bc.dofs + at[i], dall + at[i], sizeof *dall * (at[i + 1] - at[i]))) { if (lo < 0) lo = i; hi = i; }
        if (lo >= 0) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, (uint32_t)lo, (uint32_t)(hi - lo + 1), sets + lo, at[hi + 1] - at[lo], dall + at[lo]);
            memcpy(g_bc.sets + lo, sets + lo, sizeof *sets * (size_t)(hi - lo + 1)); memcpy(g_bc.dofs + at[lo], dall + at[lo], sizeof *dall * (at[hi + 1] - at[lo])); } }
    else if (!(dbg_draw() & 4)) { int fresh = bc_fresh();
        if (fresh || g_bc.lay != layout || g_bc.nsets != (uint32_t)nsets || g_bc.ndofs != ndofs || memcmp(g_bc.sets, sets, sizeof *sets * (size_t)nsets) || memcmp(g_bc.dofs, dall, sizeof *dall * ndofs)) {
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, (uint32_t)nsets, sets, ndofs, dall);
            g_bc.lay = layout; g_bc.nsets = (uint32_t)nsets; g_bc.ndofs = ndofs; memcpy(g_bc.sets, sets, sizeof *sets * (size_t)nsets); memcpy(g_bc.dofs, dall, sizeof *dall * ndofs); } }
    // vertex buffers
    for (uint32_t i = 0; i < k.nbind; i++) {
        uint32_t b = k.bind[i].binding; VkBuffer buf; VkDeviceSize off, size = 0;
        if (b == 16) { buf = vk_zero_buffer(); off = 0; }
        else if (sparse_vertices[b].range) {
            buf = sparse_vertices[b].buffer;
            off = sparse_vertices[b].offset;
            if (buf && sparse_vertices[b].range < S.vbuf[b].size) size = sparse_vertices[b].range;
        }
        else if (!vk_buf_at(S.vbuf[b].address, 1, &buf, &off)) { vk_occ_unknown();buf = vk_zero_buffer(); off = 0; VKRED_ONCE(51, "vertex buffer outside the memory pools"); }
        else if (b < 16 && g_ubo_snap && S.vbuf[b].size <= (64 << 10)) { int vk_mem_snap(uint64_t a, uint64_t n, VkDeviceSize align, VkBuffer *buf, VkDeviceSize *off); VkBuffer vb; VkDeviceSize vo;
            if (vk_mem_snap(S.vbuf[b].address, S.vbuf[b].size, 16, &vb, &vo)) { buf = vb; off = vo; size = S.vbuf[b].size; } }
        if (b < 16 && !size) rw_note(2, 0, (int)b, S.vbuf[b].address, S.vbuf[b].size);
        if (g_var_now == 5) { buf = vk_zero_buffer(); off = size = 0; }
        if (!(dbg_draw() & 2) && b < 17) {
            int fresh = bc_fresh();
            if (fresh || g_bc.vb[b] != buf || g_bc.vo[b] != off || g_bc.vsize[b] != size) {
                if (size) vkCmdBindVertexBuffers2(cb, b, 1, &buf, &off, &size, NULL);
                else vkCmdBindVertexBuffers(cb, b, 1, &buf, &off);
                g_bc.vb[b] = buf; g_bc.vo[b] = off; g_bc.vsize[b] = size;
            }
        }
    }
    g_draw_layout = layout;
    if (g_pd_sample_collecting) for (unsigned i = 0; i < g_pd_sample_collect_n; i++) {
        pdump_sample_source *source = &g_pd_sample_collect[i];
        source->bound = source->descriptor_set && g_bc.gen == g_cmd_gen && source->set_index < g_bc.nsets &&
            source->set_index < sizeof g_bc.sets / sizeof g_bc.sets[0] && g_bc.sets[source->set_index] == source->descriptor_set;
    }
    void vk_pass_program(const uint64_t keys[3]);vk_pass_program(k.key);
    (void)indexed;
    return 1;
}
// quads without an index buffer: one buffer of 0 1 2 0 2 3, 4 5 6 4 6 7, ... for up to QUAD_MAX quads (more are drawn as the first QUAD_MAX)
static void trace_draw(const char *kind, int prim, uint32_t count, uint32_t inst, int itype);
static int prepare_draw(int prim,int indexed,int mesh,const p_draw *draw,const p_draw_idx *elements){
    int ok=prepare_draw_impl(prim,indexed,mesh,draw,elements);
    g_pd_sample_collecting = 0;
    if (g_pd_trace_active) {
        if (ok && elements) trace_draw("pass dump indexed draw", elements->prim, (uint32_t)elements->count, (uint32_t)elements->instances, elements->itype);
        else if (ok && draw) trace_draw("pass dump draw", draw->prim, (uint32_t)draw->count, (uint32_t)draw->instances, -1);
        g_tracing = g_pd_trace_previous;  // subsequent dispatches and draws keep their normal trace state
        g_pd_trace_active = 0;
    }
    if (!ok) g_pd_sample_collect_n = 0;
    if(!ok || dbg_draw() || g_var_now || g_bis_on || g_mesh_isolate)vk_occ_unknown();return ok;
}
#define OCC_DRAW(CB,COMMAND) do{VkCommandBuffer oq_cb=(CB);uint32_t oq_id=vk_occ_begin(oq_cb);COMMAND;vk_occ_end(oq_cb,oq_id);}while(0)
#define QUAD_MAX 65536u
static VkBuffer quad_index_buffer(uint32_t *nq) {
    static VkBuffer b; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    if (*nq > QUAD_MAX) { vk_occ_unknown();VKRED_ONCE(58, "quad draw of %u quads: the first %u drawn", *nq, QUAD_MAX); *nq = QUAD_MAX; }
    pthread_mutex_lock(&mu);
    if (!b) {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, QUAD_MAX * 6 * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE};
        VKCHK(vkCreateBuffer(V.dev, &bi, NULL, &b)); VkMemoryRequirements req; vkGetBufferMemoryRequirements(V.dev, b, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
        VkDeviceMemory m; VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &m)); VKCHK(vkBindBufferMemory(V.dev, b, m, 0));
        uint32_t *p; VKCHK(vkMapMemory(V.dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&p));
        static const uint32_t pat[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t q = 0; q < QUAD_MAX; q++) for (int k = 0; k < 6; k++) p[q * 6 + k] = q * 4 + pat[k];
    }
    pthread_mutex_unlock(&mu);
    return b;
}
// quads: a triangle list of indices made on the CPU (from the game's index buffer for indexed draws)
static int quad_indices(uint32_t count, const uint8_t *src, int itype, int32_t first, VkBuffer *buf, VkDeviceSize *off) {
    uint32_t nq = count / 4; if (!nq) return 0;
    uint32_t *d = vk_scratch((VkDeviceSize)nq * 6 * 4, 4, buf, off);
    for (uint32_t q = 0; q < nq; q++) for (int k = 0; k < 6; k++) {
        static const int pat[6] = {0, 1, 2, 0, 2, 3}; uint32_t i = q * 4 + (uint32_t)pat[k];
        d[q * 6 + k] = !src ? (uint32_t)first + i : itype == 0 ? src[i] : itype == 1 ? ((const uint16_t *)src)[i] : ((const uint32_t *)src)[i];
    }
    return (int)(nq * 6);
}
// ---------------- transform feedback ----------------
// NVN's capture state (OP_TF_BIND / OP_TF_STATE). Each capturing draw (feedback on, a vertex shader translated with Xfb: shader_vk.py xfb_layout) is a Vulkan capture of its own:
// the buffers bound at the bytes written so far, Begin, the draw, End. So no pipeline is bound and no pass ends while a capture is active, and no counter buffer is read back:
// the host counts the bytes, as nvn_mtl.m tf_draw does (vertices the primitives emit × the buffer's stride). Xenoblade Chronicles 3 steps its GPU particles this way (8 shaders,
// up to 9 outputs interleaved in one buffer); before, those draws wrote nothing and the particles kept stale or zero state
static uint32_t xfb_verts(int prim, uint32_t n) {   // vertices a capture writes for n vertices of this primitive (strips and fans are written as lists)
    switch (topo(prim)) {
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: return n & ~1u;
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: return n >= 2 ? (n - 1) * 2 : 0;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: return n / 3 * 3;
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN: return n >= 3 ? (n - 2) * 3 : 0;
    default: return n;
    }
}
static int xfb_begin(VkCommandBuffer cb) {   // inside the pass, after the pipeline is bound; 1 when a capture began
    vkshader_t *vs = S.sh[0];
    if (!g_tf_on || !V.has_xfb || !vs || !vs->xfb || !g_xfb_on) return 0;
    VkBuffer b[4]; VkDeviceSize o[4], n[4];
    for (int k = 0; k < 4; k++) {
        vkpool_t *p = g_tf[k].addr ? vk_pool_of(g_tf[k].addr + g_tf_off[k], 4) : NULL;
        if (vs->xfb_stride[k] && p && g_tf_off[k] < g_tf[k].size && vk_buf_at(g_tf[k].addr + g_tf_off[k], 4, &b[k], &o[k])) {
            n[k] = g_tf[k].size - g_tf_off[k]; if (o[k] + n[k] > p->hi - p->lo) n[k] = p->hi - p->lo - o[k];
        } else { vk_scratch(64, 64, &b[k], &o[k]); n[k] = 64; if (vs->xfb_stride[k]) VKRED_ONCE(83, "transform feedback buffer %d unbound, full or outside the memory pools: its capture is dropped", k); }
    }
    vkCmdBindTransformFeedbackBuffersEXT(cb, 0, 4, b, o, n);
    vkCmdBeginTransformFeedbackEXT(cb, 0, 0, NULL, NULL);
    return 1;
}
static void xfb_end(VkCommandBuffer cb, int prim, uint32_t count, uint32_t inst) {   // after the draw: the capture ends and the bytes it wrote are counted
    vkCmdEndTransformFeedbackEXT(cb, 0, 0, NULL, NULL);
    uint32_t v = xfb_verts(prim, count) * (inst ? inst : 1); g_tf_in_pass = 1; g_tf_verts += v;
    for (int k = 0; k < 4; k++) {
        uint64_t m = (uint64_t)v * S.sh[0]->xfb_stride[k]; if (!m || !g_tf[k].addr) continue;
        if (g_tf_off[k] + m > g_tf[k].size) m = g_tf[k].size > g_tf_off[k] ? g_tf[k].size - g_tf_off[k] : 0;
        void vk_gpu_wrote(uint64_t a, uint64_t n); if (m) vk_gpu_wrote(g_tf[k].addr + g_tf_off[k], m);
        g_tf_off[k] += m;
    }
}
// DrawTransformFeedback draws the vertices the captures ended into one control buffer wrote: counted since Begin (g_tf_verts) and kept by control buffer address at End / Pause
// (a table by address: Xenoblade Chronicles 3 gives every particle emitter a control buffer of its own, hundreds of them, 32 bytes apart)
enum { TFC = 4096 }; static struct { uint64_t ctl; uint32_t verts; } g_tf_ctl[TFC];
static int tf_ctl_slot(uint64_t ctl, int add) {   // the entry of a control buffer; with add, a new one (the oldest in its probe range is replaced when they are all taken)
    unsigned h = (unsigned)((ctl >> 5) * 2654435761u) % TFC;
    for (int k = 0; k < 16; k++) { unsigned i = (h + (unsigned)k) % TFC; if (g_tf_ctl[i].ctl == ctl) return (int)i; if (!g_tf_ctl[i].ctl) return add ? (int)i : -1; }
    return add ? (int)h : -1;
}
static void tf_state(const p_tf_state *t) {
    switch (t->what & 3) {
    case 0: memset(g_tf_off, 0, sizeof g_tf_off); g_tf_verts = 0; g_tf_on = 1; break;   // Begin: written from the start of each buffer
    case 3: g_tf_on = 1; break;                                          // Resume: on from the bytes written
    default: g_tf_on = 0;                                                // End / Pause: what was captured is read by later draws (as vertices), after the barrier the next pass begins with
        if (g_tf_in_pass) { vk_end_pass(); g_tf_in_pass = 0; }
        int i = tf_ctl_slot(t->ctl, 1); g_tf_ctl[i].ctl = t->ctl; g_tf_ctl[i].verts = g_tf_verts;
    }
}
static int mesh_draw_supported(void) {
    vkshader_t *mesh = S.sh[7], *task = S.sh[6];
    if (!V.has_mesh || !vkCmdDrawMeshTasksEXT || !mesh || (mesh->mesh.task_input != (task != NULL)) ||
        (task && (!V.has_task || task->mesh.payload_bytes != mesh->mesh.payload_bytes))) {
        vk_occ_unknown();VKRED_ONCE(101, "mesh draw has no supported mesh stage or its task/payload interface differs"); return 0;
    }
    return 1;
}
static int draw_mesh(const p_draw_mesh *d) {
    if (!d->count || !mesh_draw_supported()) return 0;
    vkshader_t *task = S.sh[6], *mesh = S.sh[7];
    uint32_t maxx = task ? V.mesh.maxTaskWorkGroupCount[0] : V.mesh.maxMeshWorkGroupCount[0];
    uint32_t total = task ? V.mesh.maxTaskWorkGroupTotalCount : V.mesh.maxMeshWorkGroupTotalCount;
    if (d->count > maxx || d->count > total || d->first > UINT32_MAX - (d->count - 1)) {
        vk_occ_unknown();VKRED_ONCE(102, "mesh draw exceeds the device group count or first-group range"); return 0;
    }
    g_draw_binst = 0;
    if (!prepare_draw(4, 0, 1, NULL, NULL) || g_mesh_isolate == MESH_ISOLATE_CAPTURE) return 0;
    int allowed = draw_allowed();
    if (!(dbg_draw() & 1) && allowed) {
        VkShaderStageFlags flags = VK_SHADER_STAGE_MESH_BIT_EXT | (V.has_task ? VK_SHADER_STAGE_TASK_BIT_EXT : 0);
        vkCmdPushConstants(vk_cmd(), g_draw_layout, flags, 0, sizeof *d, d);
        OCC_DRAW(vk_cmd(),vkCmdDrawMeshTasksEXT(vk_cmd(), d->count, 1, 1));
        static int trace_read, traced;
        static uint64_t trace_key;
        if (!trace_read) {
            const char *key = getenv("DM_VK_TRACE_MESH");
            if (key) trace_key = strtoull(key, NULL, 16);
            trace_read = 1;
        }
        if (!traced && trace_key == mesh->key) {
            traced = 1;
            VKLOG("mesh draw issued: present %llu, mesh %016llx fragment %016llx, first %u groups %u",
                (unsigned long long)g_tex_frame, (unsigned long long)mesh->key,
                (unsigned long long)(S.sh[1] ? S.sh[1]->key : 0), d->first, d->count);
        }
        return 1;
    }
    return 0;
}
#include "gfx_vk_mesh_indirect.inc"
static void trace_mesh_indirect(const p_trace_mesh_indirect *d) {
    static unsigned samples, probe_samples;
    static uint64_t probe_key;
    static int probe_mode, probe_done;
    const char *filter = getenv("DM_VK_TRACE_MESH_INDIRECT");
    if (!filter || !*filter || !strcmp(filter, "0")) return;
    const char *start = strchr(filter, '#');
    if (start && g_tex_frame < strtoull(start + 1, NULL, 10)) return;
    const vkshader_t *mesh = S.sh[7], *pixel = S.sh[1];
    int all = !strcmp(filter, "all");
    if (!all && (!mesh || mesh->key != strtoull(filter, NULL, 16))) return;
    const char *isolate = getenv("DM_VK_MESH_ISOLATE");
    int mode = !isolate || all ? MESH_ISOLATE_OFF :
               !strcmp(isolate, "capture") ? MESH_ISOLATE_CAPTURE :
               !strcmp(isolate, "draw") ? MESH_ISOLATE_DRAW :
               !strcmp(isolate, "discard") ? MESH_ISOLATE_DISCARD : MESH_ISOLATE_OFF;
    unsigned *sample_count = &samples;
    if (mode) {
        if (probe_key != mesh->key || probe_mode != mode) {
            probe_key = mesh->key; probe_mode = mode; probe_done = 0; probe_samples = 0;
        }
        if (probe_done) return;
        sample_count = &probe_samples;
    }
    if (*sample_count >= 8) return;
    (*sample_count)++;
    VkBuffer source, staging;
    VkDeviceSize from, to;
    if ((d->args & 3) || !vk_buf_at(d->args, 16, &source, &from)) {
        VKLOG("indirect mesh trace: address %#llx has no aligned Vulkan backing", (unsigned long long)d->args);
        return;
    }
    mesh_trace_find_writers(d->args, 16);
    vk_end_pass_land();
    const uint32_t *words = vk_scratch(16, 4, &staging, &to);
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    VkBufferCopy copy = {from, to, 16};
    vkCmdCopyBuffer(cb, source, staging, 1, &copy);
    vk_img_barrier_all(cb);
    vk_cmd_sync_host();
    VKLOG("indirect mesh trace: present %llu mesh %016llx fragment %016llx address %#llx words %08x %08x %08x %08x",
        (unsigned long long)g_tex_frame, (unsigned long long)(mesh ? mesh->key : 0),
        (unsigned long long)(pixel ? pixel->key : 0), (unsigned long long)d->args,
        words[0], words[1], words[2], words[3]);
    // The observed one-dimensional records have a group count in word 0
    // and zeroes in both middle words. This opt-in replay uses the same
    // first-group-zero path as direct draws. Other records remain diagnostic.
    if (all || !words[0] || words[1] || words[2]) return;
    const uint32_t groups = words[0];
    if (mode) {
        probe_done = 1;
        if (mode == MESH_ISOLATE_CAPTURE && !mesh_capture_begin(mesh->key, words)) return;
        VKLOG("mesh isolate: preceding work complete; mode %s, shader %016llx, %u groups", isolate,
              (unsigned long long)mesh->key, groups);
        int was_tracing = g_tracing;
        g_mesh_isolate = mode;
        int issued = draw_mesh(&(p_draw_mesh){.count = groups});
        g_mesh_isolate = MESH_ISOLATE_OFF;
        g_tracing = was_tracing;
        vk_end_pass_land();
        if (mode == MESH_ISOLATE_CAPTURE) mesh_capture_finish();
        else if (issued) {
            VKLOG("mesh isolate: waiting for %s draw", isolate);
            vk_cmd_sync_host();
            VKLOG("mesh isolate: %s draw complete", isolate);
        } else VKLOG("mesh isolate: %s draw was skipped", isolate);
        return;
    }
    const char *replay = getenv("DM_VK_REPLAY_MESH_INDIRECT");
    if (replay && atoi(replay)) draw_mesh(&(p_draw_mesh){.count = groups});
}
static void draw_mesh_indirect(const p_draw_mesh_indirect *d,const uint8_t *op) {
    p_trace_mesh_indirect trace = {.args = d->args};
    trace_mesh_indirect(&trace);
    const char *isolate = getenv("DM_VK_MESH_ISOLATE"), *replay = getenv("DM_VK_REPLAY_MESH_INDIRECT");
    if ((isolate && strcmp(isolate, "0")) || (replay && atoi(replay))) {vk_occ_unknown();return;}
    if (!S.sh[7]) {vk_occ_unknown();return;}
    const tex_t *bound=S.rt_has_col[0]?&S.rt_col[0]:S.rt_has_dep?&S.rt_dep:NULL;
    mesh_indirect_stat local={.mesh=S.sh[7]->key,.pixel=S.sh[1]?S.sh[1]->key:0,.w=bound?bound->d.width:0,.h=bound?bound->d.height:0,.calls=1};
    mesh_indirect_stat *stats=mesh_indirect_metrics()?&local:NULL;
    // An interface already rejected by direct replay cannot consume arguments.
    // Check before any GPU work or readback, including on the CPU comparison.
    if(!mesh_draw_supported()){if(stats){stats->rejected=1;mesh_indirect_add(stats);}return;}
    // NV's one-dimensional indirect command is {count, first}; words after
    // those eight bytes belong to the game's own buffer, not the draw ABI.
    // EXT draws take {x,y,z} and expose no first-group operand. Prefer a GPU
    // snapshot and conversion; keep ordered readback for unsupported devices
    // or push layouts, and for the explicit CPU comparison switch.
    VkBuffer source, staging;
    VkDeviceSize from, to;
    if ((d->args & 3) || !vk_buf_at(d->args, 8, &source, &from)) {
        vk_occ_unknown();VKRED_ONCE(104, "indirect mesh arguments outside an aligned buffer"); return;
    }
    uint64_t start=stats?tick():0;
    const char *cpu=VK_LIVE_ENV("DM_VK_MESH_INDIRECT_CPU");
    if(!(cpu&&atoi(cpu)) && draw_mesh_indirect_gpu(op,d->args,source,from)){
        if(stats){stats->gpu=1;stats->draw_ns=tick()-start;mesh_indirect_add(stats);}return;
    }
    vk_end_pass_land();
    const uint32_t *words = vk_scratch(8, 4, &staging, &to);
    VkCommandBuffer cb = vk_cmd();
    vk_img_barrier_all(cb);
    VkBufferCopy copy = {from, to, 8};
    vkCmdCopyBuffer(cb, source, staging, 1, &copy);
    vk_img_barrier_all(cb);
    uint64_t wait_start=stats?tick():0;
    vk_cmd_sync_host();
    uint64_t draw_start=stats?tick():0;
    p_draw_mesh draw = {.first = words[1], .count = words[0]};
    const char *recipes=getenv("DM_VK_CAPTURE_MESH_INDIRECT_PIPELINES");
    if(recipes&&atoi(recipes)){
        // Diagnostic only: resolve the same state for the GPU variant, even
        // for a zero count, but never compile or issue its draw. The actual
        // draw below still uses the ordered CPU path and its real arguments.
        g_mesh_recipe_only=1;prepare_draw(4,0,3,NULL,NULL);g_mesh_recipe_only=0;
    }
    draw_mesh(&draw);
    if(stats){stats->land_ns+=wait_start-start;stats->wait_ns+=draw_start-wait_start;stats->draw_ns+=tick()-draw_start;stats->zero+=!draw.count;stats->groups+=draw.count;mesh_indirect_add(stats);}
}
static void draw(const p_draw *d,unsigned max_draws,unsigned stride);
static void draw_tf(const p_draw_tf *t) {
    int i = tf_ctl_slot(t->ctl, 0);
    if (i < 0) { VKRED_ONCE(86, "DrawTransformFeedback with a control buffer no capture ended into (%#llx): nothing drawn", (unsigned long long)t->ctl); return; }
    p_draw d = {t->prim, 0, (int32_t)g_tf_ctl[i].verts, 1, 0, 0, 0, 0, 0};
    if (d.count) draw(&d,1,16);
}
static void trace_draw(const char *kind, int prim, uint32_t count, uint32_t inst, int itype) {
    VKLOG("draw: %s prim %d count %u instances %u itype %d; shaders %016llx %016llx %016llx; targets %d (formats %d %d %d %d) depth format %d samples %u, pass %ux%u; viewport %.0f %.0f %.0f %.0f; streams:",
          kind, prim, count, inst, itype, (unsigned long long)(S.sh[0] ? S.sh[0]->key : 0), (unsigned long long)(S.sh[1] ? S.sh[1]->key : 0), (unsigned long long)(S.sh[2] ? S.sh[2]->key : 0),
          S.ncol, S.cfmt[0], S.cfmt[1], S.cfmt[2], S.cfmt[3], S.dfmt, S.samples, S.pass_w, S.pass_h, S.vp[0][0], S.vp[0][1], S.vp[0][2], S.vp[0][3]);
    for (int i = 0; i < S.rt_n; i++) if (S.rt_bad[i]) VKLOG("  colour target %d: not a texture object (first word %#x): left out", i, S.rt_bad[i]);
    for (int i = 0; i < S.rt_n; i++) if (S.rt_has_col[i]) { vkimg_t *im = vk_tex(&S.rt_col[i]); const tex_t *t = &S.rt_col[i];
        VKLOG("  colour target %d: serial %llu → image %p: %ux%ux%u layers %u levels %u samples %u fmt %d vtype %d; nvn target %d format %#x flags %#x stride %u size %llu pool %p+%#llx",
              i, (unsigned long long)t->serial, (void *)im, im ? im->w : 0, im ? im->h : 0, im ? im->d : 0, im ? im->layers : 0, im ? im->levels : 0, im ? im->samples : 0, im ? im->fmt : 0, im ? im->vtype : 0,
              t->d.target, t->d.format, t->d.flags, t->d.stride, (unsigned long long)t->L.size, (const void *)t->pool, (unsigned long long)t->off);
        if (S.rt_has_cview[i]) { const view_t *v = &S.rt_cview[i]; VKLOG("  its view: levels %d (%u+%u) layers %d (%u+%u) target %d (%u) format %d (%#x)",
              v->set_levels, v->base_level, v->nlevels, v->set_layers, v->min_layer, v->nlayers, v->set_target, v->target, v->set_format, v->format); } }
    if (S.rt_has_dep) { vkimg_t *im = vk_tex(&S.rt_dep); const tex_t *t = &S.rt_dep;
        VKLOG("  depth target: serial %llu → image %p: %ux%u fmt %d; nvn format %#x flags %#x size %llu pool %p+%#llx", (unsigned long long)t->serial, (void *)im, im ? im->w : 0, im ? im->h : 0,
              im ? im->fmt : 0, t->d.format, t->d.flags, (unsigned long long)t->L.size, (const void *)t->pool, (unsigned long long)t->off); }
    VKLOG("  scissor set %d: %d %d %d %d; depth range %.3f %.3f; viewport count first %.1f %.1f %.1f %.1f; depth test %u write %u func %u, stencil %u, clamp %d, cull %d",
          S.sc_set, S.sc.x, S.sc.y, S.sc.w, S.sc.h, S.dnear, S.dfar, S.vp[0][0], S.vp[0][1], S.vp[0][2], S.vp[0][3], (unsigned)S.ds.dt, (unsigned)S.ds.dw, (unsigned)S.ds.df, (unsigned)S.ds.st, (int)S.depth_clamp, (int)S.poly.cull);
    vkshader_t *vsh = S.sh[0]; uint32_t in_mask = vsh ? vsh->local[0] : 0;
    for (int l = 0; l < 16; l++) if (in_mask >> l & 1) { uint32_t a = S.vattr[l]; VKLOG("  location %d: attrib state %#x (stream %u) stride %d divisor %d buffer %#llx +%llu", l, a, a >> 27,   // va_st: the stream is the top five bits
        S.vstream[(a >> 27) & 0xf].stride, S.vstream[(a >> 27) & 0xf].divisor, (unsigned long long)S.vbuf[(a >> 27) & 0xf].address, (unsigned long long)S.vbuf[(a >> 27) & 0xf].size); }
}
static void draw(const p_draw *d,unsigned max_draws,unsigned stride) {
    int prim = d->prim;
    // before prepare_draw, whose driver segment carries it (c0 + 0x644): set after it, each draw's segment had the draw before's. An indirect draw's is in GPU memory: 0
    g_draw_binst = d->ind ? 0 : (uint32_t)d->base_instance;
    if (!prepare_draw(prim == 7 ? 4 : prim, prim == 7, 0, d, NULL)) return;
    VkCommandBuffer cb = vk_cmd();
    int g_ok = draw_allowed(); if (g_ok == 2 || (g_tracing && g_x_tracepass >= 0)) trace_draw("draw", d->prim, (uint32_t)d->count, (uint32_t)d->instances, -1);
    if (g_var_now == 10 && prim == 7) g_ok = 0; if (g_var_now == 11 && prim != 7) g_ok = 0;   // bisection: quads from the found draw on, or the rest
    { static int nq, nn; if (g_var_now) { if (prim == 7) nq++; else nn++; if ((nq + nn) % 50 == 1) VKLOG("draws from the found one on: %d quads, %d others", nq, nn); } }
    uint32_t inst = d->instances ? (uint32_t)d->instances : 1;
    { static int n; if (n < 12 && (d->ind || (uint32_t)d->count > (1u << 20) || inst > (1u << 16))) { n++;
        VKLOG("unusual draw: count %u instances %u indirect %#llx prim %d first %d", (unsigned)d->count, inst, (unsigned long long)d->ind, d->prim, d->first); } }
    if (d->ind) {
        VkBuffer b; VkDeviceSize o;
        if (g_tf_on && S.sh[0] && S.sh[0]->xfb) VKRED_ONCE(84, "indirect draw under transform feedback: not captured");
        if(d->mdi_cnt){VkBuffer count;VkDeviceSize co;
            if(!V.has_indirect_count || d->mdi_i || !vk_buf_at(d->mdi_cnt,4,&count,&co) || co%4 || !vk_buf_at(d->ind,(uint64_t)(max_draws-1)*stride+16,&b,&o) || o%4)die("[RED] invalid or unsupported indirect-count draw buffers");
            if(!(dbg_draw()&1) && g_ok)OCC_DRAW(cb,vkCmdDrawIndirectCount(cb,b,o,count,co,max_draws,stride));
        }else if (vk_buf_at(d->ind, 16, &b, &o)) {if (!(dbg_draw() & 1) && g_ok) OCC_DRAW(cb,vkCmdDrawIndirect(cb, b, o, 1, 16));} else {vk_occ_unknown();VKRED_ONCE(53, "indirect draw arguments outside the memory pools");}
        return;
    }
    if (prim == 7) {   // quads: the triangle list indices of one static buffer (built once), the first vertex as the vertex offset
        uint32_t nq = (uint32_t)d->count / 4; if (!nq) return;
        if (g_tf_on && S.sh[0] && S.sh[0]->xfb) VKRED_ONCE(85, "quads under transform feedback: not captured");
        VkBuffer qb = quad_index_buffer(&nq);
        bc_index(cb, qb, 0, VK_INDEX_TYPE_UINT32); if (!(dbg_draw() & 1) && g_ok) OCC_DRAW(cb,vkCmdDrawIndexed(cb, nq * 6, inst, 0, g_var_now == 4 ? 0 : d->first, (uint32_t)d->base_instance)); return; }
    if (prim == 2) {vk_occ_unknown();VKRED_ONCE(54, "line loops drawn as line strips");}
    if (!(dbg_draw() & 1) && g_ok) { int xf = xfb_begin(cb); OCC_DRAW(cb,vkCmdDraw(cb, (uint32_t)d->count, inst, (uint32_t)d->first, (uint32_t)d->base_instance)); if (xf) xfb_end(cb, prim, (uint32_t)d->count, inst); else if (g_pd_sample_collect_n) pass_dump_sample_issued(); }
}
// A run of consecutive direct indexed records can use an already bound
// classic graphics pipeline. Check the same generations as stage_set, and
// stop before anything that could end the pass or require a resource update.
static int index_setup_reusable(const p_draw_idx *d) {
    if (!g_index_setup.ready || g_index_setup.cmd_gen != g_cmd_gen || g_index_setup.prim != d->prim ||
        d->ind || S.pass_open != 1 || g_tf_on || vk_occ_enabled() || g_x_setverify || g_ubolog_key ||
        g_x_racewatch || g_spv_alt || g_spv_alt_vs_count || g_spv_alt_fs_count || g_tracing || g_x_tracepass >= 0 || g_bis_on || g_bis_trace >= 0 ||
        g_mesh_isolate || g_x_nobc || (g_pd_state == 1 && g_pd_trace_remaining) || dbg_draw()) return 0;
    if (g_psplit > 0 && g_x_cbdraws > 0 && g_pass_draws >= (uint64_t)g_psplit && (!S.daspect || g_psplit_depth))
        return 0;
    for (int st = 0; st < 2; st++) if (S.sh[st]) {
        if (!g_lazy_sparse) vk_sparse_cpu_poll();
        if (!set_memo_matches(st, S.sh[st]) || g_smemo[st].ubo != g_ubo_gen[st] || g_smemo[st].ubd != g_ubd_gen) return 0;
    }
    return 1;
}

#include "gfx_vk_geometry_census.inc"

static void draw_idx(const p_draw_idx *d,unsigned max_draws,unsigned stride) {
    g_pd_sample_collect_n = 0;
    int prim = d->prim;
    uint32_t isz = d->itype == 0 ? 1 : d->itype == 1 ? 2 : 4;
    uint64_t profile_index = g_op_profile ? tick() : 0;
    VkDescriptorBufferInfo sparse_index = prepare_sparse_indices(d, isz);
    if (profile_index) g_replay_sample.index += tick() - profile_index;
    g_draw_binst = d->ind ? 0 : (uint32_t)d->base_instance;   // before prepare_draw (see draw)
    int reuse = g_index_replay && index_setup_reusable(d);
    g_index_setup.ready = 0;
    if (reuse && g_index_replay == 1) {
        g_cb_draws++;
        g_vkst.draws++;
        if (++g_pass_draws > g_vkst.max_pass_draws) g_vkst.max_pass_draws = g_pass_draws;
        crumb_draw(S.sh[0]->key, S.sh[1] ? S.sh[1]->key : 0, 0);
        pass_dump_note_draw(S.sh[0]->key, S.sh[1] ? S.sh[1]->key : 0, 0);
        g_index_reused++;
    } else {
        bind_cache previous;
        VkPipeline pipeline = S.bound_pipe;
        if (reuse) previous = g_bc;
        if (!prepare_draw(prim == 7 ? 4 : prim, 1, 0, NULL, d)) return;
        if (reuse) {
            g_index_verified++;
            if (pipeline != S.bound_pipe || memcmp(&previous, &g_bc, sizeof previous)) {
                if (!g_index_mismatches++) VKLOG("[RED] consecutive indexed replay verification changed bindings");
            }
        }
    }
    VkCommandBuffer cb = vk_cmd();
    int g_ok = draw_allowed(); if (g_ok == 2 || (g_tracing && g_x_tracepass >= 0)) trace_draw("indexed draw", d->prim, (uint32_t)d->count, (uint32_t)d->instances, d->itype);
    if (g_var_now == 11) g_ok = 0;
    VkIndexType it = d->itype == 0 ? VK_INDEX_TYPE_UINT8_EXT : d->itype == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    VkBuffer ib = sparse_index.buffer; VkDeviceSize io = sparse_index.offset;
    if (!ib && !vk_buf_at(d->ibuf, 1, &ib, &io)) { vk_occ_unknown();VKRED_ONCE(56, "index buffer outside the memory pools"); return; }
    rw_note(3, 0, d->itype, d->ibuf, (uint64_t)(uint32_t)d->count * isz);
    if (g_ubolog_key && S.sh[0] && S.sh[0]->key == g_ubolog_key && g_ubolog_n > 0) {   // DM_VK_UBO_LOG: the index data the draw reads (CPU view at replay)
        const uint8_t *ix = (const uint8_t *)(uintptr_t)d->ibuf; uint64_t h = 1469598103934665603ull; uint32_t mn = ~0u, mx = 0;
        for (uint32_t i = 0; i < (uint32_t)d->count; i++) { uint32_t v = isz == 1 ? ix[i] : isz == 2 ? ((const uint16_t *)ix)[i] : ((const uint32_t *)ix)[i]; h = (h ^ v) * 1099511628211ull; if (v < mn) mn = v; if (v > mx) mx = v; }
        VKLOG("ubo: present %llu index buffer %#llx count %d base vertex %d indirect %#llx hash %016llx range %u..%u", (unsigned long long)g_tex_frame, (unsigned long long)d->ibuf, d->count, d->base_vertex,
              (unsigned long long)d->ind, (unsigned long long)h, mn, mx);
        if (getenv("DM_VK_UBO_DUMP") && mn != ~0u) { char what[64]; snprintf(what, sizeof what, "idx_t%u_c%d", (unsigned)isz, d->count); ubo_dump_bytes(g_ubolog_key, what, ix, (uint64_t)(uint32_t)d->count * isz);
            for (int s = 0; s < 16; s++) if (S.vbuf[s].address) { uint32_t st = S.vstream[s].stride; uint64_t o = (uint64_t)((int64_t)d->base_vertex + mn) * st, n = st ? (uint64_t)(mx - mn + 1) * st : 16;
                snprintf(what, sizeof what, "vtx_s%d_st%u_v%u_n%u", s, st, mn, mx - mn + 1);
                if (o + n <= S.vbuf[s].size) ubo_dump_bytes(g_ubolog_key, what, (const void *)(uintptr_t)(S.vbuf[s].address + o), n); } }
        if (S.vbuf[0].address && mn != ~0u) { uint32_t st = S.vstream[0].stride ? S.vstream[0].stride : 12; uint64_t v0 = (uint64_t)(int64_t)d->base_vertex + mn;   // the first vertex this draw reads, every word
            if ((v0 + 1) * st <= S.vbuf[0].size) { const float *vf = (const float *)(uintptr_t)(S.vbuf[0].address + v0 * st); char t[512]; int k = 0;
                for (uint32_t i = 0; i < st / 4 && i < 24; i++) k += snprintf(t + k, sizeof t - k, " %g", vf[i]);
                VKLOG("ubo: present %llu first vertex read (%llu):%s", (unsigned long long)g_tex_frame, (unsigned long long)v0, t); } }
        static uint64_t dumped; if (dumped != h && S.vbuf[0].address && d->count <= 4096) { dumped = h; char t[1024]; int k = 0; uint32_t i0 = 0;   // once per index data: every index,
            for (uint32_t i = 0; i < (uint32_t)d->count; i++) { uint32_t v = isz == 1 ? ix[i] : isz == 2 ? ((const uint16_t *)ix)[i] : ((const uint32_t *)ix)[i];   // then every word of stream 0's vertices
                k += snprintf(t + k, sizeof t - k, " %u", v); if (k > 900 || i + 1 == (uint32_t)d->count) { VKLOG("ubo: indices from %u:%s", i0, t); k = 0; i0 = i + 1; } }
            uint32_t st = S.vstream[0].stride ? S.vstream[0].stride : 12, nv = (uint32_t)(S.vbuf[0].size / st);
            for (uint32_t i = 0; i < nv && i <= mx; i++) { const float *vf = (const float *)(uintptr_t)(S.vbuf[0].address + (uint64_t)i * st);   // every word of stream 0's vertex (up to 8)
                for (uint32_t w = 0; w < st / 4 && w < 8; w++) k += snprintf(t + k, sizeof t - k, "%s%g", w ? "," : " ", vf[w]);
                if (k > 800 || i + 1 == nv || i == mx) { VKLOG("ubo: vertices to %u:%s", i, t); k = 0; } } } }
    uint32_t inst = d->instances ? (uint32_t)d->instances : 1;
    { static int n; if (n < 12 && (d->itype == 0 || d->ind || (uint32_t)d->count > (1u << 20) || inst > (1u << 16))) { n++;
        VKLOG("unusual indexed draw: itype %d count %u instances %u indirect %#llx prim %d base vertex %d", d->itype, (unsigned)d->count, inst, (unsigned long long)d->ind, d->prim, d->base_vertex); } }
    if (d->ind) { VkBuffer b; VkDeviceSize o; bc_index(cb, ib, io, it);
        if(d->mdi_cnt){VkBuffer count;VkDeviceSize co;
            if(!V.has_indirect_count || d->mdi_i || !vk_indirect_buf_at(d->mdi_cnt,4,&count,&co) || co%4 || !vk_indirect_buf_at(d->ind,(uint64_t)(max_draws-1)*stride+20,&b,&o) || o%4)die("[RED] invalid or unsupported indexed indirect-count draw buffers");
            if(!(dbg_draw()&1) && g_ok)OCC_DRAW(cb,vkCmdDrawIndexedIndirectCount(cb,b,o,count,co,max_draws,stride));
        }else if (vk_indirect_buf_at(d->ind, 20, &b, &o)) {if (!(dbg_draw() & 1) && g_ok) OCC_DRAW(cb,vkCmdDrawIndexedIndirect(cb, b, o, 1, 20));}else vk_occ_unknown();return; }
    if (prim == 7) { VkBuffer b; VkDeviceSize o; int n = quad_indices((uint32_t)d->count, (const uint8_t *)(uintptr_t)d->ibuf, d->itype, 0, &b, &o); if (!n) return;
        bc_index(cb, b, o, VK_INDEX_TYPE_UINT32); if (!(dbg_draw() & 1) && g_ok) OCC_DRAW(cb,vkCmdDrawIndexed(cb, (uint32_t)n, inst, 0, d->base_vertex, (uint32_t)d->base_instance)); return; }
    if (io % isz) { vk_occ_unknown();VKRED_ONCE(57, "index buffer offset not aligned to its index size"); return; }
    // Direct pool-backed draws can bind the entire buffer and select the
    // same index bytes with firstIndex. Leave sparse snapshots, indirect
    // arguments and generated indices on their original binding path.
    uint32_t first_index = 0;
    if (g_index_rebase && !sparse_index.buffer && io / isz <= UINT32_MAX - (uint32_t)d->count) {
        first_index = (uint32_t)(io / isz);
        io = 0;
        if (first_index && g_index_bind_stats) g_index_rebased++;
    }
    bc_index(cb, ib, io, it);
    if (!(dbg_draw() & 1) && g_ok) {
        int xf = xfb_begin(cb);
        if (g_index_batch_census && !xf && !g_tf_on && !S.rast_discard && !vk_occ_enabled())
            index_batch_note(inst, (uint32_t)d->base_instance, isz);
        if (g_geometry_census) geometry_census_draw(d, inst, isz);
        OCC_DRAW(cb,vkCmdDrawIndexed(cb, (uint32_t)d->count, inst, first_index, d->base_vertex, (uint32_t)d->base_instance));
        if (xf) xfb_end(cb, prim, (uint32_t)d->count, inst);
        else if (g_pd_sample_collect_n) pass_dump_sample_issued();
        if (g_index_replay && !xf && !S.rast_discard && prim != NVN_DRAW_PRIMITIVE_PATCHES && !S.sh[2] &&
            S.sh[0]->direct_reuse && (!S.sh[1] || S.sh[1]->direct_reuse)) {
            g_index_setup.ready = 1;
            g_index_setup.prim = prim;
            g_index_setup.cmd_gen = g_cmd_gen;
        }
    }
}
static nvn_hmap g_cpipes = {.klen = 48};   // {shader, integer views, active atlas modes, coherent raw map, alternative code}
// Pipeline creation only, before loading the guest: isolates native compiler
// failures from game allocations, dispatch results, and frame scheduling.
// Uses the base descriptor and module ABI with dense texture specialization.
int vk_compute_probe_tool(void) {
    const char *keys = getenv("DM_VK_COMPUTE_PROBE");
    if (!keys || !*keys) die("DM_VK_COMPUTE_PROBE requires comma-separated shader keys");
    void crash_install(void); void crash_thread_init(void);
    crash_install(); crash_thread_init(); vk_init();
    while (*keys) {
        char *end; uint64_t key = strtoull(keys, &end, 16);
        if (end == keys || (*end && *end != ',')) die("invalid compute probe key: %s", keys);
        vkshader_t *cs = vk_shader(key, 5);
        if (!cs) die("compute probe shader %016llx is unavailable", (unsigned long long)key);
        VkDescriptorSetLayout dsl[5] = {cs->dsl}; VkPipelineLayout layout = vk_pipeline_layout(dsl, 1, 0, 0);
        const char *coherent=getenv("DM_VK_COMPUTE_PROBE_COHERENT");int no_log=coherent && atoi(coherent);
        VkSpecializationInfo specialization;
        VkSpecializationMapEntry entries[64];
        uint32_t values[64];
        vk_shader_atlas_info(cs, 0, &specialization, entries, values);
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT,
             vk_shader_compute_module(cs,0,0,no_log), "main", cs->atlas_specs ? &specialization : NULL}, layout, VK_NULL_HANDLE, -1};
        const char *noopt = getenv("DM_VK_COMPUTE_PROBE_NOOPT");
        if (noopt && atoi(noopt)) ci.flags |= VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;
        VkPipelineCreationFeedback feedback = {0};
        VkPipelineCreationFeedbackCreateInfo fci = {.sType=VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, .pPipelineCreationFeedback=&feedback};
        if (V.has_cache_feedback) ci.pNext = &fci;
        VKLOG("compute probe begin shader=%016llx local=%ux%ux%u flags=%#x", (unsigned long long)key, cs->local[0], cs->local[1], cs->local[2], ci.flags);
        uint64_t start = tick(); VkPipeline pipeline = VK_NULL_HANDLE;
        VkResult result = vkCreateComputePipelines(V.dev, V.pcache, 1, &ci, NULL, &pipeline);
        VKLOG("compute probe end shader=%016llx result=%d ms=%.2f feedback=%#x", (unsigned long long)key, result, (tick()-start)/1e6, feedback.flags);
        if (result != VK_SUCCESS) die("compute probe pipeline creation failed: %d", result);
        vk_pipeline_cache_compiled(V.has_cache_feedback ? &feedback : NULL);
        vk_pipeline_cache_save();
        vkDestroyPipeline(V.dev, pipeline, NULL);
        keys = *end ? end + 1 : end;
        if (*end && !*keys) die("empty trailing compute probe key");
    }
    return 1;
}
static int trace_compute_resources(uint64_t key, const p_dispatch *d) {
    if (!key || g_cstrace_key != key || g_cstrace_n <= 0) return 0;
    g_cstrace_n--;
    VKLOG("compute resources: present %llu shader %016llx groups %dx%dx%d%s",
          (unsigned long long)g_tex_frame, (unsigned long long)key, d->x, d->y, d->z,
          d->ind ? " (indirect)" : "");
    for (int slot = 0; slot < 16; slot++) {
        const p_bind_buf *u = &S.ubo[5][slot], *s = &S.ssbo[5][slot];
        if (u->addr || s->addr) VKLOG("  NVN buffer slot %d: uniform %#llx +%#llx, storage %#llx +%#llx", slot,
            (unsigned long long)u->addr, (unsigned long long)u->size, (unsigned long long)s->addr, (unsigned long long)s->size);
    }
    for (int slot = 0; slot < 32; slot++) {
        uint64_t handle = S.img[5][slot];
        if (!handle) continue;
        const tex_t *t = NULL;
        vk_tex_by_id((int)(handle & 0xfffff), NULL, &t);
        VKLOG("  NVN image slot %d: handle %#llx, target %d, backing %p +%#llx", slot,
            (unsigned long long)handle, t ? t->d.target : -1, t ? t->mem : NULL, t ? (unsigned long long)t->L.size : 0);
    }
    const char *root = getenv("DM_ROOT");
    if (!root) return 1;
    static unsigned sequence;
    unsigned sample = sequence++;
    char path[1200];
    snprintf(path, sizeof path, "%s/cs_%016llx_%u.push.bin", root, (unsigned long long)key, sample);
    FILE *file = fopen(path, "wb");
    if (file) { fwrite(S.push[0][1], 1, DMSH_PUSH_SIZE, file); fclose(file); VKLOG("compute push constants: %s", path); }
    const char *inputs = getenv("DM_VK_TRACE_CS_INPUTS");
    if (!inputs || !atoi(inputs)) return 1;

    char dir[1024];
    int length = snprintf(dir, sizeof dir, "%s/cs_%016llx_%u", root, (unsigned long long)key, sample);
    if (length < 0 || (size_t)length >= sizeof dir ||
        (mkdir(dir, 0755) && errno != EEXIST)) return 1;
    snprintf(path, sizeof path, "%s/bindings.tsv", dir);
    file = fopen(path, "w");
    if (!file) return 1;
    fprintf(file, "# texture base %d count %d sampler base %d count %d\n", S.tex_base, S.tex_pool ? S.tex_pool->n : 0,
            S.samp_base, S.samp_pool ? S.samp_pool->n : 0);
    vk_registry_dump(dir);
    vk_end_pass_land();
    for (unsigned slot = 0; slot < 16; slot++) {
        const p_bind_buf *u = &S.ubo[5][slot];
        uint8_t bytes[4096];
        uint64_t size = (u->size < sizeof bytes ? u->size : sizeof bytes) & ~3ull;
        vkpool_t *pool = size && u->addr ? vk_pool_of(u->addr, size) : NULL;
        if (!pool) continue;
        if (vk_pool_cpu_exact(pool, u->addr, size)) {
            vk_ubd_read(u->addr, size, bytes);
        } else {
            VkBuffer from, to;
            VkDeviceSize src, dst;
            if (!vk_buf_at(u->addr, size, &from, &src) || src % 4) continue;
            const void *snapshot = vk_scratch(size, 4, &to, &dst);
            VkCommandBuffer cb = vk_cmd();
            VkBufferCopy copy = {src, dst, size};
            vk_img_barrier_all(cb);
            vkCmdCopyBuffer(cb, from, to, 1, &copy);
            vk_img_barrier_all(cb);
            vk_cmd_sync_host();
            memcpy(bytes, snapshot, size);
        }
        snprintf(path, sizeof path, "%s/ubo%u.bin", dir, slot);
        FILE *buffer = fopen(path, "wb");
        if (!buffer) continue;
        fwrite(bytes, 1, size, buffer);
        fclose(buffer);
        fprintf(file, "%u\t%#llx\t%llu\tubo%u.bin\n", slot, (unsigned long long)u->addr, (unsigned long long)size, slot);
    }
    fclose(file);
    VKLOG("compute uniform inputs captured: %s", dir);
    return 1;
}

#include "gfx_vk_npu.inc"

enum oot_upscale_mode { OOT_NDSR, OOT_NPU, OOT_FSR, OOT_AUTO };
static const char *const oot_upscale_names[] = {"ndsr", "npu", "fsr", "auto"};
static int oot_upscale_requested(const vkshader_t *shader) {
    if (shader->key != UINT64_C(0x7c511cc23ff85d14)) return -1;
    const char *mode = getenv("DM_OOT_UPSCALE");
    if (!mode || !*mode) return -1;
    if (!strcmp(mode, "cycle")) {
        const char *first = getenv("DM_OOT_UPSCALE_FIRST"), *block = getenv("DM_OOT_UPSCALE_BLOCK");
        uint64_t start = first ? strtoull(first, NULL, 10) : 4200;
        uint64_t span = block ? strtoull(block, NULL, 10) : 120;
        if (!span) span = 120;
        return g_tex_frame < start ? OOT_NDSR : (int)(((g_tex_frame - start) / span) % 3);
    }
    for (int i = OOT_NDSR; i <= OOT_AUTO; i++) if (!strcmp(mode, oot_upscale_names[i])) return i;
    static int warned;
    if (!warned++) VKLOG("unknown DM_OOT_UPSCALE value, using original NDSR");
    return OOT_NDSR;
}

// Stable preference for auto. FSR won the interactive mean FPS comparison;
// NPU can be selected for its measured tail frame pacing.
static int oot_upscale_plan(int requested, int valid, int modes[3]) {
    int count = 0;
    if (valid) {
        if (requested == OOT_AUTO) {
            const char *prefer = getenv("DM_OOT_UPSCALE_PREFER");
            int npu_first = prefer && !strcmp(prefer, "npu");
            modes[count++] = npu_first ? OOT_NPU : OOT_FSR;
            modes[count++] = npu_first ? OOT_FSR : OOT_NPU;
        } else if (requested == OOT_NPU || requested == OOT_FSR) {
            modes[count++] = requested;
        }
    }
    modes[count++] = OOT_NDSR;
    return count;
}

// The alternate reconstruction was validated for this exact NDSR shader,
// its dispatch grid and two packed views. Keep any other dispatch unchanged.
static int oot_upscale_reflection(const vkshader_t *shader, const p_dispatch *d) {
    if (shader->key != UINT64_C(0x7c511cc23ff85d14) || d->ind ||
        d->x != 43 || d->y != 24 || d->z != 1 || shader->workgroup_spill ||
        shader->raw_writer || shader->atlas_specs) return 0;
    unsigned found = 0;
    for (int i = 0; i < shader->nbind; i++) {
        const dmsv_bind *b = &shader->b[i];
        if (b->binding == 1 && b->kind == RK_TEX && b->desc == RD_SAMPLED && b->reg == 0 &&
            b->count == 1 && b->dim == 1 && !b->flags) found |= 1;
        if (b->binding == 2 && b->kind == RK_IMG && b->desc == RD_STORAGE &&
            b->count == 1 && b->dim == 1 && !b->flags) found |= 2;
    }
    return found == 3;
}

static int oot_upscale_view(vkimg_t *image, VkImageView view, unsigned w, unsigned h,
                            VkFormat format, int storage) {
    if (!image || !view || image->w != w || image->h != h || image->d != 1 ||
        image->target != NVN_TEXTURE_TARGET_2D || image->samples != 1 ||
        image->levels != 1 || image->layers != 1 || image->sparse_snapshot ||
        image->layout != VK_IMAGE_LAYOUT_GENERAL ||
        !(image->usage & (storage ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT))) return 0;
    VkImageViewCreateInfo desc;
    if (!vk_tex_view_description(image, view, &desc) || desc.format != format ||
        desc.viewType != VK_IMAGE_VIEW_TYPE_2D || desc.subresourceRange.aspectMask != VK_IMAGE_ASPECT_COLOR_BIT ||
        desc.subresourceRange.baseMipLevel != 0 || desc.subresourceRange.levelCount != 1 ||
        desc.subresourceRange.baseArrayLayer != 0 || desc.subresourceRange.layerCount != 1) return 0;
    return (desc.components.r == VK_COMPONENT_SWIZZLE_IDENTITY || desc.components.r == VK_COMPONENT_SWIZZLE_R) &&
           (desc.components.g == VK_COMPONENT_SWIZZLE_IDENTITY || desc.components.g == VK_COMPONENT_SWIZZLE_G) &&
           (desc.components.b == VK_COMPONENT_SWIZZLE_IDENTITY || desc.components.b == VK_COMPONENT_SWIZZLE_B);
}

static int oot_upscale_valid(const oot_upscale_images *images) {
    return !g_num_um && !g_num_im && !g_num_atlas && !g_feedback_used &&
        oot_upscale_view(images->image[0], images->view[0], 854, 480, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 0) &&
        oot_upscale_view(images->image[1], images->view[1], 1920, 1080, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1) &&
        images->image[0]->img != images->image[1]->img;
}

// Report actual selections, so an initialization failure or unsupported view
// cannot silently turn an NPU/FSR benchmark into the original GPU workload.
static void oot_upscale_record(int requested, int actual, uint64_t elapsed) {
    static int last_requested = -1, last_actual = -1;
    static uint64_t last_present, calls, ns;
    if (requested < 0) return;
    if (requested != last_requested || actual != last_actual || g_tex_frame - last_present >= 120) {
        if (calls) VKLOG("OOT upscale summary from present %llu requested=%s actual=%s calls=%llu synchronous_ms=%.3f",
                         (unsigned long long)last_present, oot_upscale_names[last_requested],
                         oot_upscale_names[last_actual], (unsigned long long)calls, ns / (double)calls / 1e6);
        VKLOG("OOT upscale at present %llu requested=%s actual=%s",
              (unsigned long long)g_tex_frame, oot_upscale_names[requested], oot_upscale_names[actual]);
        last_requested = requested;
        last_actual = actual;
        last_present = g_tex_frame;
        calls = ns = 0;
    }
    calls++;
    ns += elapsed;
}

// Cache each actual module under its own key. In particular, a failed FSR
// pipeline must not cache the guest fallback under the alternate key.
static VkPipeline dispatch_pipeline(vkshader_t *cs, VkPipelineLayout layout, uint64_t ck[6], VkShaderModule alternative) {
    VkPipeline p = nvn_hm_get(&g_cpipes, ck);
    if (!p) {
        uint64_t started=vk_pace_compile_start();
        VkSpecializationInfo info;VkSpecializationMapEntry entries[64];uint32_t values[64];vk_shader_atlas_info(cs,ck[3],&info,entries,values);
        VkShaderModule module = alternative ? alternative : vk_shader_compute_module(cs, ck[1], ck[2], (int)ck[4]);
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", cs->atlas_specs?&info:NULL}, layout, VK_NULL_HANDLE, -1};
        VkPipelineCreationFeedback feedback={0};
        VkPipelineCreationFeedbackCreateInfo feedback_ci={.sType=VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO,.pNext=ci.pNext,.pPipelineCreationFeedback=&feedback};
        if(V.has_cache_feedback)ci.pNext=&feedback_ci;
        int trace_compile=getenv("DM_VK_PIPE_TIMING") && atoi(getenv("DM_VK_PIPE_TIMING"));
        if(trace_compile)VKLOG("compute pipeline begin shader=%016llx groups=%ux%ux%u spill=%u um=%#llx im=%#llx atlas=%#llx",
            (unsigned long long)cs->key,g_dispatch[0],g_dispatch[1],g_dispatch[2],cs->workgroup_spill,
            (unsigned long long)ck[1],(unsigned long long)ck[2],(unsigned long long)ck[3]);
        uint64_t driver_start = trace_compile ? tnow() : 0;
        uint64_t compile_start=tick();VkResult result=vkCreateComputePipelines(V.dev,V.pcache,1,&ci,NULL,&p);
        uint64_t compile_ns=tick()-compile_start;
        if (driver_start) {
            uint64_t end = tnow();
            if (end - driver_start >= 4000000)
                DM_REPORT_LOG("[pipeline compile] kind=compute shader=%016llx tid=%d begin_ns=%llu end_ns=%llu ms=%.3f",
                    (unsigned long long)cs->key, (int)gettid(), (unsigned long long)driver_start,
                    (unsigned long long)end, (end - driver_start) / 1e6);
        }
        if(started)vk_pace_compile_end(started);
        if(result==VK_SUCCESS)crash_watch_work_completed();
        if(compile_ns>50000000ull || trace_compile)VKLOG("compute pipeline end result=%d ms=%.2f shader=%016llx",result,compile_ns/1e6,(unsigned long long)cs->key);
        if (result) {
            if (alternative && ck[5] == 2) VKLOG("scoped compute alternative %016llx pipeline refused (%d), using original", (unsigned long long)cs->key, result);
            else if (alternative) VKLOG("OOT FSR pipeline refused (%d), trying reconstruction fallback", result);
            else LOG("[RED] [vk] compute pipeline failed: %016llx", (unsigned long long)cs->key);
            p = (VkPipeline)1;
        } else {
            vk_pipeline_cache_compiled(V.has_cache_feedback ? &feedback : NULL);
            if (compile_ns >= 2000000000ull) vk_pipeline_cache_schedule();
        }
        nvn_hm_put(&g_cpipes, ck, p);
    }
    return p;
}

// Each selection reports actual execution or each distinct refusal once.
static int spv_alt_cs_report_once(unsigned index, unsigned flag) {
    if (g_spv_alt_cs_reported[index] & flag) return 0;
    g_spv_alt_cs_reported[index] |= flag;
    return 1;
}

static VkPipeline scoped_compute_pipeline(vkshader_t *cs, VkPipelineLayout layout, int requested, int tracing, int scratch) {
    for (unsigned i = 0; i < g_spv_alt_cs_count; i++) {
        if (g_spv_alt_cs[i] != cs->key) continue;
        // A prepared alternative has the ordinary module's bindings and resource ABI.
        // Preserve reconstruction, captures and all runtime module adaptations.
        if (requested >= 0 || cs->key == UINT64_C(0x7c511cc23ff85d14) || tracing ||
            g_num_um || g_num_im || g_num_atlas || g_feedback_used || scratch ||
            cs->atlas_specs || cs->workgroup_spill || cs->raw_writer) {
            if (spv_alt_cs_report_once(i, 1))
                VKLOG("scoped compute alternative %016llx skipped: upscale=%d trace=%d integer=%#llx/%#llx atlas=%#llx/%#llx feedback=%u scratch=%d spill=%u raw_writer=%d",
                    (unsigned long long)cs->key, requested, tracing, (unsigned long long)g_num_um,
                    (unsigned long long)g_num_im, (unsigned long long)g_num_atlas, (unsigned long long)cs->atlas_specs,
                    g_feedback_used, scratch, cs->workgroup_spill, cs->raw_writer);
            return VK_NULL_HANDLE;
        }
        VkShaderModule alternative = vk_shader_module(cs, 0, 0, 1u << 31, 0, 0, 0, 0, 0, 0);
        if (!alternative || alternative == cs->mod) {
            if (spv_alt_cs_report_once(i, 2))
                VKLOG("scoped compute alternative %016llx module unavailable, using original", (unsigned long long)cs->key);
            return VK_NULL_HANDLE;
        }
        uint64_t ck[6] = {cs->key, 0, 0, 0, 0, 2};  // separate from original (0) and FSR (1)
        VkPipeline p = dispatch_pipeline(cs, layout, ck, alternative);
        if (!p || p == (VkPipeline)1) {
            if (spv_alt_cs_report_once(i, 4))
                VKLOG("scoped compute alternative %016llx pipeline unavailable, using original", (unsigned long long)cs->key);
            return VK_NULL_HANDLE;
        }
        if (spv_alt_cs_report_once(i, 8))
            VKLOG("scoped compute alternative %016llx actual=alternate present=%llu", (unsigned long long)cs->key, (unsigned long long)g_tex_frame);
        return p;
    }
    return VK_NULL_HANDLE;
}

static void dispatch(const p_dispatch *d) {
    vkshader_t *cs = S.sh[5];
    if (!cs) {
        trace_compute_resources(S.declared_sh[5], d);
        if (g_x_tracepass == -2 || g_pd_state == 1)
            VKLOG("--- missing dispatch %016llx %dx%dx%d%s after pass %d (present %llu)",
                (unsigned long long)S.declared_sh[5], d->x, d->y, d->z, d->ind ? " (indirect)" : "",
                g_sub_pass - 1, (unsigned long long)g_tex_frame);
        if (g_mesh_trace_writers) {
            uint8_t key[8];
            uint64_t first = S.prog && prog_key(S.prog, 0, key) ? key64(key) : 0;
            for (unsigned i = 0; i < 16; i++)
                mesh_trace_record("missing compute program, NVN slot", first, i, 0, S.ssbo[5][i].addr, S.ssbo[5][i].size);
        }
        VKRED_ONCE(60, "dispatch with no compute shader in the bundle: skipped"); return;
    }
    if(d->ind){VkBuffer b;VkDeviceSize o;if(!vk_buf_at(d->ind,12,&b,&o) || o%4)die("[RED] [vk] indirect dispatch arguments outside a valid aligned buffer");}
    else if(d->x<0 || d->y<0 || d->z<0 || (uint32_t)d->x>V.props.limits.maxComputeWorkGroupCount[0] || (uint32_t)d->y>V.props.limits.maxComputeWorkGroupCount[1] || (uint32_t)d->z>V.props.limits.maxComputeWorkGroupCount[2])die("[RED] [vk] dispatch group count exceeds device limits");
    g_vkst.dispatches++;
    // DM_VK_CSKIP skips compute dispatches: 1 (or "all") skips every one, otherwise a comma list of shader keys skips just those. A title's compute
    // pipelines cost the Adreno driver up to a minute each to create (Ocarina of Time: 45.9 s for one), which a run cannot pay before the draws behind
    // it can be looked at. The buffers a skipped dispatch would have filled keep whatever they held, so the picture is a diagnostic, not a frame.
    static char cskip[512] = {0}; static int cskip_on = -1;
    if (cskip_on < 0) { const char *e = getenv("DM_VK_CSKIP"); cskip_on = e && *e && strcmp(e, "0"); if (cskip_on) snprintf(cskip, sizeof cskip, "%s", e); }
    if (cskip_on) {
        int match = !strcmp(cskip, "1") || !strcmp(cskip, "all");
        if (!match) { char k[20]; snprintf(k, sizeof k, "%016llx", (unsigned long long)cs->key);
            for (const char *f = cskip; !match && f && *f;) { const char *c = strchr(f, ','); size_t n = c ? (size_t)(c - f) : strlen(f);
                match = n == 16 && !strncmp(f, k, 16); f = c ? c + 1 : NULL; } }
        if (match) {
            g_vkst.skip_cs++;
            if (g_mesh_trace_writers) for (unsigned i = 0; i < 16; i++)
                mesh_trace_record("skipped compute program, NVN slot", cs->key, i, 0, S.ssbo[5][i].addr, S.ssbo[5][i].size);
            static _Atomic int shown;
            if (atomic_fetch_add(&shown, 1) < 12) VKLOG("dispatch %016llx %dx%dx%d%s skipped (DM_VK_CSKIP)", (unsigned long long)cs->key, d->x, d->y, d->z, d->ind ? " (indirect)" : "");
            return;
        }
    }
    if (every_skip(cs->key)) { g_vkst.skip_cs++; return; }   // DM_VK_X_EVERY: this frame keeps the program's last output
    vk_end_pass_land();
    VkDescriptorSetLayout dsl[5] = {cs->dsl}; VkPipelineLayout layout = vk_pipeline_layout(dsl, 1, 0, 0);
    g_dispatch_ind=d->ind;g_dispatch[0]=(uint32_t)d->x;g_dispatch[1]=(uint32_t)d->y;g_dispatch[2]=(uint32_t)d->z;
    if(cs->workgroup_spill && d->ind){
        // A GPU-produced count is needed to size per-group storage. This slow
        // path waits for the actual arguments; ordinary dispatches stay async.
        vk_cmd_sync_host();vkpool_t *arguments=vk_pool_of(d->ind,12);if(!arguments)die("[RED] workgroup spill indirect arguments have no pool");
        const uint8_t *source=arguments->shadow?arguments->shadow+(d->ind-arguments->lo):(const uint8_t *)(uintptr_t)d->ind;
        memcpy(g_dispatch,source,12);for(unsigned axis=0;axis<3;axis++)if(g_dispatch[axis]>V.props.limits.maxComputeWorkGroupCount[axis])die("[RED] indirect workgroup spill group count exceeds device limits");
    }
    int trace = trace_compute_resources(cs->key, d);
    VkCommandBuffer cb = vk_cmd();
    int capture=cscap_begin(cs,d);
    int was_tracing = g_tracing;if(capture || trace)g_tracing=1;
    g_mesh_dispatch_watch = 0;
    g_mesh_bind_count = 0;
    if(!texture_expr_prepare(5,cs))return;
    prepare_pushed_storage(5, cs);
    compute_feedback_prepare(cs);
    vk_texel_copy texels = {0};
    int requested = oot_upscale_requested(cs);
    int candidate = requested > OOT_NDSR && !capture && !trace && !was_tracing &&
                    !g_mesh_trace_writers && !g_mesh_dispatch_watch && oot_upscale_reflection(cs, d);
    oot_upscale_images images = {0};
    uint32_t dofs[96]; VkDescriptorSet set = stage_set(5, cs, dofs, &texels, candidate ? &images : NULL);
    g_feedback_mode = FEEDBACK_NONE;
    cb = vk_cmd();
    g_tracing = was_tracing;
    if(capture){
        if(!cscap_complete(cs) || g_num_um || g_num_im || g_num_atlas)die("[RED] compute capture has unsupported or missing descriptors");
        cscap_prepare_pools();cscap_copy(0);cb=vk_cmd();
    }
    int valid = candidate && !texels.scratch && oot_upscale_valid(&images);
    if (requested > OOT_NDSR && !trace && !capture && !valid) {
        static int warned;
        if (warned++ < 3) VKLOG("OOT upscale guard declined present %llu: candidate=%d grid=%dx%dx%d views=%p/%p images=%ux%u/%ux%u integer=%#llx/%#llx atlas=%#llx feedback=%u",
            (unsigned long long)g_tex_frame, candidate, d->x, d->y, d->z,
            (void *)images.view[0], (void *)images.view[1],
            images.image[0] ? images.image[0]->w : 0, images.image[0] ? images.image[0]->h : 0,
            images.image[1] ? images.image[1]->w : 0, images.image[1] ? images.image[1]->h : 0,
            (unsigned long long)g_num_um, (unsigned long long)g_num_im,
            (unsigned long long)g_num_atlas, g_feedback_used);
    }
    int scoped_trace = capture || trace || was_tracing || g_mesh_trace_writers || g_mesh_dispatch_watch;
    VkPipeline scoped = scoped_compute_pipeline(cs, layout, requested, scoped_trace, !!texels.scratch);
    static int fsr_disabled;
    uint64_t ck[6] = {cs->key, g_num_um, g_num_im,g_num_atlas,(uint64_t)(cs->raw_writer && cs->cooperative && vk_gmem_coherent()), 0};
    VkPipeline p = scoped;
    int actual = OOT_NDSR, modes[3];
    int count = p ? 0 : oot_upscale_plan(requested, valid, modes);
    for (int i = 0; i < count; i++) {
        int mode = modes[i];
        if (mode == OOT_NPU) {
            if (!npu_init_bridge()) continue;
            uint64_t started = tick();
            vk_compute_ts(0, cs->key, g_dispatch[0], g_dispatch[1], g_dispatch[2]);
            int completed = vk_npu_dispatch(images.view[0], images.view[1]);
            vk_compute_ts(1, cs->key, g_dispatch[0], g_dispatch[1], g_dispatch[2]);
            cb = vk_cmd();  // the synchronous bridge may have submitted and reset the main buffer
            if (completed) {
                oot_upscale_record(requested, OOT_NPU, tick() - started);
                crumb_mark(cs->key, g_dispatch, 0);
                return;
            }
            continue;
        }
        VkShaderModule alternative = VK_NULL_HANDLE;
        if (mode == OOT_FSR) {
            if (fsr_disabled) continue;
            alternative = vk_shader_module(cs, 0, 0, 1u << 31, 0, 0, 0, 0, 0, 0);
            if (!alternative || alternative == cs->mod) {
                // The alternative-module cache retains a missing or
                // rejected override for the life of the renderer.
                if (requested == OOT_AUTO) {
                    fsr_disabled = 1;
                    VKLOG("OOT FSR module unavailable, trying reconstruction fallback");
                }
                continue;
            }
        }
        ck[5] = mode == OOT_FSR;
        p = dispatch_pipeline(cs, layout, ck, alternative);
        if (mode == OOT_FSR && p == (VkPipeline)1) {
            fsr_disabled = 1;
            continue;
        }
        actual = mode;
        break;
    }
    if (p == (void *)1) { if(capture)die("[RED] captured compute pipeline failed");return; }
    oot_upscale_record(requested, actual, 0);
    if(capture){
        const vkshader_t *actual=ck[4] && cs->coherent?cs->coherent:cs;
        cscap_write("spv",actual->spv,(size_t)actual->nspv*4);
    }
    if (g_x_csbar < 3) vk_img_barrier_all(cb);
    if (texels.scratch) {
        VkBufferCopy copy = {texels.copy.dstOffset, texels.copy.srcOffset, texels.copy.size};
        vkCmdCopyBuffer(cb, texels.backing, texels.scratch, 1, &copy);
        vk_img_barrier_all(cb);
    }
    const uint32_t *mesh_before[MESH_TRACE_RECORDS] = {0};
    const uint32_t *mesh_groups = NULL;
    if (g_mesh_trace_writers && g_mesh_trace_raw_key == cs->key) mesh_trace_raw_bindings();
    if (g_mesh_dispatch_watch) {
        mesh_trace_copy(cb, mesh_before);
        mesh_groups = mesh_trace_group_copy(cb, d->ind);
    }
    vk_compute_ts(0,cs->key,g_dispatch[0],g_dispatch[1],g_dispatch[2]);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, (uint32_t)cs->ndyn, dofs);
    if (d->ind) { VkBuffer b; VkDeviceSize o; if (vk_buf_at(d->ind, 12, &b, &o)) vkCmdDispatchIndirect(cb, b, o); }
    else vkCmdDispatch(cb, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    if (!g_x_csbar) vk_img_barrier_all(cb);
    else if (g_x_csbar == 1) { VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL); }
    if (texels.scratch) {
        void vk_gpu_wrote(uint64_t, uint64_t);
        vkCmdCopyBuffer(cb, texels.scratch, texels.backing, 1, &texels.copy);
        vk_gpu_wrote(texels.address, texels.copy.size);
        vk_img_barrier_all(cb);
    }
    vk_compute_ts(1,cs->key,g_dispatch[0],g_dispatch[1],g_dispatch[2]);
    if (g_mesh_dispatch_watch) mesh_trace_dispatch_end(cb, cs, mesh_before, mesh_groups);
    if(capture)cscap_copy(1);
    crumb_mark(cs->key, g_dispatch, d->ind != 0);
    if (g_x_tracepass == -2) VKLOG("--- dispatch %016llx %dx%dx%d%s after pass %d", (unsigned long long)cs->key, d->x, d->y, d->z, d->ind ? " (indirect)" : "", g_sub_pass - 1);   // (DM_VK_TRACE_PASS=-2 lists the dispatches too)
}

// ---------------- copies and clears ----------------
static VkImageSubresourceLayers sub_of(vkimg_t *im, const view_t *v, int has_v, int z) {
    uint32_t lv = has_v && v->set_levels ? v->base_level : 0, ly = has_v && v->set_layers ? v->min_layer : 0;
    int layered = im->layers > 1;
    return (VkImageSubresourceLayers){im->aspect & VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : (im->aspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT), lv, ly + (layered ? (uint32_t)z : 0), 1};
}
static VkDeviceSize copy_span(uint32_t w, uint32_t h, uint32_t depth, uint32_t rowlen, uint32_t imgh, uint32_t bw, uint32_t bh, uint32_t bpb) {
    VkDeviceSize row = (VkDeviceSize)(((rowlen ? rowlen : w) + bw - 1) / bw) * bpb, rows = (h + bh - 1) / bh, slice = (VkDeviceSize)(((imgh ? imgh : h) + bh - 1) / bh) * row;
    return (VkDeviceSize)(depth - 1) * slice + (rows - 1) * row + (VkDeviceSize)((w + bw - 1) / bw) * bpb;
}
// DM_VK_B2T_SNAP (live): a buffer → texture copy's source bytes are taken at encode time instead of being left for the
// GPU to read from the guest's buffer (see copy_b2t). It costs one memcpy of the copied span per upload
// A static upload changes the original NVN pool as well as the Vulkan image.
// The next texture object can use a buffer copy of that pool storage, as
// Skywalker Saga does when moving its first language-menu atlas.
static void mirror_compressed_upload(const p_copy_b2t *copy, const vkimg_t *img, const vkfmt_t *format,
                                     const VkBufferImageCopy *region, const uint8_t *snapshot) {
    const char *enabled = getenv("DM_VK_B2T_MIRROR");
    if (!enabled || !atoi(enabled) || !snapshot || !format->compressed || format->bc) return;
    const tex_t *t = copy->tex;
    if (!t->mem || !t->pool || (t->pool->flags & NVN_MEMORY_POOL_FLAGS_VIRTUAL) || region->imageOffset.x || region->imageOffset.y ||
        region->imageOffset.z < 0 || region->imageSubresource.layerCount != 1 ||
        region->bufferRowLength || region->bufferImageHeight) return;
    unsigned level = region->imageSubresource.mipLevel, layer = region->imageSubresource.baseArrayLayer;
    uint32_t width = img->w >> level, height = img->h >> level;
    if (region->imageExtent.width != (width ? width : 1) || region->imageExtent.height != (height ? height : 1)) return;
    uint32_t row_bytes, rows, slices, block_bytes;
    uint64_t base;
    unsigned tile_h, tile_d;
    if (nvn_deswizzle_geom(&t->d, level, layer, &row_bytes, &rows, &slices, &base, &tile_h, &tile_d, &block_bytes) ||
        block_bytes != format->bpb) return;
    uint32_t z_start = (uint32_t)region->imageOffset.z, z_count = region->imageExtent.depth;
    if (z_start >= slices || z_count > slices - z_start) return;
    uint64_t gobs = nvn_tex_level_gobs(&t->d, level), block = 512ull << (tile_h + tile_d);
    uint64_t block_rows = ((uint64_t)rows + (8ull << tile_h) - 1) >> (3 + tile_h);
    uint64_t block_slices = ((uint64_t)slices + (1ull << tile_d) - 1) >> tile_d;
    uint64_t span = gobs * block_rows * block_slices * block;
    if (!span || base > t->L.size || span > t->L.size - base) return;
    uint64_t address = (uintptr_t)t->mem + base;
    vkpool_t *pool = vk_pool_of(address, span);
    if (!pool || !vk_pool_cpu_exact(pool, address, span)) return;
    dm_guest_write_prepare((void *)(uintptr_t)address, span);
    if (!z_start && z_count == slices) {
        if (nvn_swizzle(&t->d, level, layer, snapshot, row_bytes, t->mem)) return;
    } else {
        // The source starts at the copied plane, but guest GOBs interleave
        // those planes according to the full level's block depth.
        uint8_t *destination = t->mem + base;
        uint32_t padded_row = (uint32_t)(64 * gobs);
        for (uint32_t z = 0; z < z_count; z++) {
            for (uint32_t row = 0; row < rows; row++) {
                const uint8_t *from = snapshot + ((size_t)z * rows + row) * row_bytes;
                for (uint32_t x = 0; x < row_bytes; x += 16) {
                    uint64_t offset = nvn_bl_offset(x, row, z_start + z, padded_row, rows, tile_h, tile_d);
                    uint32_t count = row_bytes - x < 16 ? row_bytes - x : 16;
                    memcpy(destination + offset, from + x, count);
                }
            }
        }
        static unsigned shown;
        if (shown++ < 12) VKLOG("mirrored compressed volume upload: serial %llu level %u slices %u..%u of %u",
            (unsigned long long)t->serial, level, z_start, z_start + z_count - 1, slices);
    }
    static unsigned mirrored;
    if (mirrored++ < 20) VKLOG("mirrored compressed upload: serial %llu level %u %#llx +%llu",
        (unsigned long long)t->serial, level, (unsigned long long)address, (unsigned long long)span);
}
static int b2t_snap_on(void) { const char *e = getenv("DM_VK_B2T_SNAP"); return e && atoi(e); }
static uint64_t g_b2t_snap_n, g_b2t_snap_bytes;
static void copy_b2t(const p_copy_b2t *c, int to_texture) {
    vk_end_pass_land();
    vkimg_t *im = vk_tex(c->tex); const vkfmt_t *f = vk_fmt(c->tex->d.format);
    if (!im || !f) return;
    VkBuffer b; VkDeviceSize o;
    if (!vk_buf_at(c->src, 1, &b, &o)) { VKRED_ONCE(70, "buffer of a buffer ↔ texture copy outside the memory pools"); return; }
    VkCommandBuffer cb = vk_cmd(); vk_tex_prepare(cb, im); vk_img_barrier_all(cb);
    unsigned bw = f->bw ? f->bw : 1, bh = f->bh ? f->bh : 1;
    // DM_VK_B2TDUMP=<serial>: the guest buffer of a buffer → texture copy, saved when the copy runs (a later dump finds the memory reused).
    // For a compressed destination the question is whether NVN's copy de-tiles: block-linear source or row-major blocks
    if (to_texture && c->tex) { static long want = -2, taken; if (want == -2) { const char *e = getenv("DM_VK_B2TDUMP"); want = !e ? -1 : !strcasecmp(e, "all") ? -3 : atol(e); }
        int take = want >= 0 ? (long)c->tex->serial == want : want == -3 && f->compressed && c->r.width >= 256 && taken++ < 4;
        if (take) { char path[512]; snprintf(path, sizeof path, "%s/b2t_%llu.raw", getenv("DM_ROOT") ? getenv("DM_ROOT") : "/tmp", (unsigned long long)c->tex->serial);
            size_t n = (size_t)c->r.width * (size_t)(c->r.height ? c->r.height : 1) / (bw * bh) * f->bpb;
            FILE *fp = fopen(path, "wb"); if (fp) { fwrite((const void *)(uintptr_t)c->src, 1, n, fp); fclose(fp);
                VKLOG("[vk] b2t dump: serial %llu %ux%u nvn format %#x → %s, %zu bytes as %s", (unsigned long long)c->tex->serial, c->r.width, c->r.height, c->tex->d.format, path, n, f->compressed ? "blocks" : "texels"); } } }
    { static int lg = -1; if (lg < 0) { const char *e = getenv("DM_VK_B2TLOG"); lg = e && atoi(e); }   // every buffer → texture copy: which levels the engine fills
      if (lg) VKLOG("[vk] b2t serial %llu level %u %ux%u at %d,%d nvn format %#x levels %u", (unsigned long long)c->tex->serial,
                    (unsigned)c->has_view && c->view.set_levels ? c->view.base_level : 0, (unsigned)c->r.width, (unsigned)(c->r.height ? c->r.height : 1),
                    (int)c->r.xoffset, (int)c->r.yoffset, c->tex->d.format, (unsigned)c->tex->d.levels); }
    uint32_t rowlen = S.row_stride > 0 && f->bpb ? (uint32_t)(S.row_stride / f->bpb) * bw : 0;
    uint32_t imgh = S.image_stride > 0 && S.row_stride > 0 ? (uint32_t)(S.image_stride / S.row_stride) * bh : 0;
    int layered = im->layers > 1, depth = c->r.depth ? c->r.depth : 1;
    VkBufferImageCopy r = {o, rowlen, imgh, sub_of(im, &c->view, c->has_view, c->r.zoffset), {c->r.xoffset, c->r.yoffset, layered ? 0 : c->r.zoffset},
                           {(uint32_t)c->r.width, (uint32_t)(c->r.height ? c->r.height : 1), layered ? 1 : (uint32_t)depth}};
    if (layered) r.imageSubresource.layerCount = (uint32_t)depth;
    // Vulkan wants bufferOffset on a texel block (4 for depth/stencil), NVN does not: Persona 4 Golden had 315 of 658 BC7 copies 8 bytes off, and the image read back shifted by those 8.
    // Staged with GPU copies, so a GPU write to the buffer earlier in this submission still counts
    VkDeviceSize need = f->depth || f->stencil ? 4 : f->bpb, span = 0, go = 0; VkBuffer gb = b; int staged = need && o % need;
    uint32_t tb = f->depth || f->stencil ? (r.imageSubresource.aspectMask == VK_IMAGE_ASPECT_STENCIL_BIT ? 1 : f->vk == VK_FORMAT_D16_UNORM ? 2 : 4) : f->bpb;   // what Vulkan lays out for this aspect, not NVN's size
    int snap = 0;
    const uint8_t *snapshot = NULL;
    if (to_texture && need && !rowlen && !imgh && b2t_snap_on()) {
        // DM_VK_B2T_SNAP: the source bytes as the recording left them, taken into scratch now, so the GPU reads what the
        // copy was recorded from rather than what the guest has put in that memory by the time the queue reaches the copy.
        // A title streams a whole set of textures through one staging block and rewrites it as soon as the copy is recorded
        // (Persona 5 Royal's GFD uploader uses three blocks for 438 textures; Catherine: Full Body's subtitle band was the
        // same fault), and on the Switch the GPU has consumed the bytes by then: read at execution the copy gets the next
        // texture's blocks. A source the GPU wrote in work that may still be running is not in guest memory, and is read
        // from the buffer as before (vk_gpu_pending). Row and image strides are the guest's layout, not this snapshot's
        VkDeviceSize n = copy_span(r.imageExtent.width, r.imageExtent.height, (uint32_t)depth, rowlen, imgh, bw, bh, tb);
        if (n && n <= (64u << 20) && !vk_gpu_pending(c->src, n)) {
            VkDeviceSize so0, so; uint8_t *sp = vk_scratch(n + need, 16, &b, &so0);
            so = so0 + (need - so0 % need) % need; memcpy(sp + (so - so0), (const void *)(uintptr_t)c->src, n);
            snapshot = sp + (so - so0);
            o = so; r.bufferOffset = so; snap = 1; g_b2t_snap_n++; g_b2t_snap_bytes += n;
            if (g_b2t_snap_n < 5 || !(g_b2t_snap_n & 511)) VKLOG("b2t snapshot %llu: serial %llu %ux%u %#x, %.2f MB of the source copied at encode (%llu copies, %.1f MB)",
                (unsigned long long)g_b2t_snap_n, (unsigned long long)c->tex->serial, r.imageExtent.width, r.imageExtent.height, c->tex->d.format, n / 1048576.0,
                (unsigned long long)g_b2t_snap_n, g_b2t_snap_bytes / 1048576.0);
        }
    }
    if (!snap && staged) {
        span = copy_span(r.imageExtent.width, r.imageExtent.height, (uint32_t)depth, rowlen, imgh, bw, bh, tb);
        if (!vk_buf_at(c->src, span, &gb, &go)) { VKRED_ONCE(77, "buffer ↔ texture copy at an unaligned offset runs past its memory pool, skipped (buffer %#llx, %llu bytes)", (unsigned long long)c->src, (unsigned long long)span); return; }
        VkDeviceSize so; vk_scratch(span + need, 16, &b, &so); so += (need - so % need) % need; r.bufferOffset = so;
        // Seeded in both directions: an image to buffer copy leaves the row and slice gaps alone, so the copy back returns the guest's own bytes there
        VkBufferCopy in = {go, so, span}; vkCmdCopyBuffer(cb, gb, b, 1, &in); vk_img_barrier_all(cb);
    }
    if (g_watch_off >= 0) { char w[96]; snprintf(w, sizeof w, "buffer copy %s (buffer %#llx, %dx%d)", to_texture ? "destination" : "source", (unsigned long long)c->src, c->r.width, c->r.height); vk_watch(im, w); }
    if (to_texture) { mirror_compressed_upload(c, im, f, &r, snapshot); vkCmdCopyBufferToImage(cb, b, im->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r); vk_tex_mark_gpu_write(im); vk_texraw_dump(im, c->tex->serial);
        // DM_VK_TEXPAINT=all (or a serial): right after its copy, a compressed image is cleared to magenta, so the player can say which surfaces draw *this* image.
        // A surface that turns magenta is bound to the image the copy filled; one that stays confetti is drawn from something else
        { const char *pt = getenv("DM_VK_TEXPAINT"); if (pt && (!strcasecmp(pt, "all") || strtoull(pt, NULL, 10) == c->tex->serial) && f->compressed) {
            VkClearColorValue mag = {{1.0f, 0.0f, 1.0f, 1.0f}};
            VkImageSubresourceRange rg = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            vkCmdClearColorImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, &mag, 1, &rg); } }
        char d[192]; snprintf(d, sizeof d, "level %u %ux%u at %d,%d buffer %#llx row %lld image %lld rowlen %u imgh %u spat %d staged %d snap %d",
                              r.imageSubresource.mipLevel, r.imageExtent.width, r.imageExtent.height, r.imageOffset.x, r.imageOffset.y,
                              (unsigned long long)c->src, (long long)S.row_stride, (long long)S.image_stride, rowlen, imgh, f->bc != 0, staged, snap);
        vk_tex_wrote(im, c->tex, 3, d); }
    else { vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, b, 1, &r);
        if (staged) { vk_img_barrier_all(cb); VkBufferCopy back = {r.bufferOffset, go, span}; vkCmdCopyBuffer(cb, b, gb, 1, &back); }
        void vk_gpu_wrote(uint64_t a, uint64_t n); vk_gpu_wrote(c->src, copy_span(r.imageExtent.width, r.imageExtent.height, (uint32_t)depth, rowlen, imgh, bw, bh, tb)); }   // (what the copy covers: to the pool's end, the bindings behind it got no copies of their own)
    vk_img_barrier_all(cb);
}
#include "depth_stencil_scale_comp.spv.h"

static int scale_depth(VkCommandBuffer cb, const vkimg_t *src, const vkimg_t *dst,
                       VkImageSubresourceLayers ss, VkImageSubresourceLayers ds, const p_copy_t2t *c) {
    // Some Adreno depth formats support transfers but lack scaled blits.
    // Keep the depth bits and, when present, the corresponding stencil texel.
    int stencil = src->fmt == VK_FORMAT_D24_UNORM_S8_UINT || src->fmt == VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (src->fmt != dst->fmt || (!stencil && src->fmt != VK_FORMAT_D32_SFLOAT) ||
        src->samples != VK_SAMPLE_COUNT_1_BIT || dst->samples != VK_SAMPLE_COUNT_1_BIT || src->d > 1 || dst->d > 1 ||
        c->sr.depth > 1 || c->dr.depth > 1 || c->sr.zoffset < 0 || c->dr.zoffset < 0 ||
        ss.baseArrayLayer >= src->layers || ds.baseArrayLayer >= dst->layers ||
        !(src->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !(dst->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        (c->flags & ~(NVN_COPY_FLAGS_LINEAR_FILTER_BIT | NVN_COPY_FLAGS_ENGINE_2D_BIT))) return 0;
    const char *enabled = getenv("DM_VK_DEPTH_SCALE");
    if (enabled && !atoi(enabled)) return 0;

    uint32_t sw = c->sr.width, sh = c->sr.height, dw = c->dr.width, dh = c->dr.height;
    uint32_t src_stride = (sw + 3) / 4, dst_stride = (dw + 3) / 4;
    uint64_t src_depth_words = (uint64_t)sw * sh;
    uint64_t dst_depth = src_depth_words + (stencil ? (uint64_t)src_stride * sh : 0);
    uint64_t dst_depth_end = dst_depth + (uint64_t)dw * dh;
    VkDeviceSize bytes = (dst_depth_end + (stencil ? (uint64_t)dst_stride * dh : 0)) * sizeof(uint32_t);
    if (bytes > V.props.limits.maxStorageBufferRange) return 0;
    uint32_t params[] = {sw, sh, dw, dh, stencil ? src_depth_words : 0, dst_depth, stencil ? dst_depth_end : 0};

    static VkDescriptorSetLayout set_layout;
    static VkPipelineLayout layout;
    static VkPipeline pipeline;
    if (!pipeline) {
        VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo si = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &binding};
        VKCHK(vkCreateDescriptorSetLayout(V.dev, &si, NULL, &set_layout));
        VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params)};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout, 1, &range};
        VKCHK(vkCreatePipelineLayout(V.dev, &li, NULL, &layout));
        VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0,
            sizeof(depth_stencil_scale_comp_spv), depth_stencil_scale_comp_spv};
        VkShaderModule shader;
        VKCHK(vkCreateShaderModule(V.dev, &mi, NULL, &shader));
        VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
            .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", NULL}};
        VKCHK(vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipeline));
        vkDestroyShaderModule(V.dev, shader, NULL);
    }
    static unsigned logged;
    unsigned kind = stencil ? 2 : 1;
    if (!(logged & kind)) {
        logged |= kind;
        VKLOG("scaled depth copy: format %d, %ux%u to %ux%u", src->fmt, sw, sh, dw, dh);
    }

    VkBuffer buffer;
    VkDeviceSize offset, align = V.props.limits.minStorageBufferOffsetAlignment;
    vk_scratch(bytes, align < 4 ? 4 : align, &buffer, &offset);
    VkBufferImageCopy in[] = {
        {offset, 0, 0, ss, {c->sr.xoffset, c->sr.yoffset, 0}, {sw, sh, 1}},
        {offset + src_depth_words * 4, src_stride * 4, 0, ss, {c->sr.xoffset, c->sr.yoffset, 0}, {sw, sh, 1}},
    };
    VkBufferImageCopy out[] = {
        {offset + dst_depth * 4, 0, 0, ds, {c->dr.xoffset, c->dr.yoffset, 0}, {dw, dh, 1}},
        {offset + dst_depth_end * 4, dst_stride * 4, 0, ds, {c->dr.xoffset, c->dr.yoffset, 0}, {dw, dh, 1}},
    };
    in[1].imageSubresource.aspectMask = out[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    vkCmdCopyImageToBuffer(cb, src->img, VK_IMAGE_LAYOUT_GENERAL, buffer, stencil ? 2 : 1, in);
    vk_img_barrier_all(cb);
    VkDescriptorSet set = vk_alloc_set(set_layout);
    VkDescriptorBufferInfo bi = {buffer, offset, bytes};
    VkWriteDescriptorSet write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL};
    vkUpdateDescriptorSets(V.dev, 1, &write, 0, NULL);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(params), params);
    vkCmdDispatch(cb, (dst_stride + 15) / 16, (dh + 3) / 4, 1);
    vk_img_barrier_all(cb);
    vkCmdCopyBufferToImage(cb, buffer, dst->img, VK_IMAGE_LAYOUT_GENERAL, stencil ? 2 : 1, out);
    vk_img_barrier_all(cb);
    return 1;
}

static void copy_t2t(const p_copy_t2t *c) {
    vk_end_pass();
    // Compressed atlas texels live in the native physical page storage. A
    // texture copy changes those bytes, then the next descriptor builds only
    // changed atlas tiles. Allocating the logical 68-layer image here defeats
    // the atlas and, on a GPU without BC, also loses the original block bytes.
    if(c->src && c->dst && (vk_atlas_candidate(c->src) || vk_atlas_candidate(c->dst))) {
        const vkfmt_t *sf=vk_fmt(c->src->d.format),*df=vk_fmt(c->dst->d.format);
        int flags=NVN_COPY_FLAGS_ENGINE_2D_BIT|NVN_COPY_FLAGS_LINEAR_FILTER_BIT;
        if(sf && df && sf->compressed && df->compressed && !mtl_tex_gpu_owned(c->src->serial)
            && c->src->d.format==c->dst->d.format && c->sr.width==c->dr.width && c->sr.height==c->dr.height
            && (c->sr.depth?c->sr.depth:1)==(c->dr.depth?c->dr.depth:1) && !(c->flags&~flags)) {
            extern int nvn_tex_mirror_t2t(const tex_t *,unsigned,unsigned,const NVNcopyRegion *,const tex_t *,unsigned,unsigned,const NVNcopyRegion *);
            unsigned sl=c->has_sv && c->sv.set_levels?c->sv.base_level:0,dl=c->has_dv && c->dv.set_levels?c->dv.base_level:0;
            unsigned ss=c->has_sv && c->sv.set_layers?c->sv.min_layer:0,ds=c->has_dv && c->dv.set_layers?c->dv.min_layer:0;
            if(!nvn_tex_mirror_t2t(c->src,sl,ss,&c->sr,c->dst,dl,ds,&c->dr)){g_exec_serial++;mtl_tex_cpu_written(c->dst);__atomic_add_fetch(&g_tex_gen,1,__ATOMIC_RELEASE);return;}
        }
        die("[RED] compressed sparse copy needs ordered storage transfer: source serial=%llu format=%#x %ux%ux%u GPU-owned=%d destination serial=%llu format=%#x %ux%ux%u flags=%#x",(unsigned long long)c->src->serial,c->src->d.format,c->src->d.width,c->src->d.height,c->src->d.depth,mtl_tex_gpu_owned(c->src->serial),(unsigned long long)c->dst->serial,c->dst->d.format,c->dst->d.width,c->dst->d.height,c->dst->d.depth,c->flags);
    }
    vkimg_t *s = vk_tex(c->src), *d = vk_tex(c->dst);
    if (!s || !d) return;
    vk_watch(s, "copy source"); vk_watch(d, "copy destination");
    VkCommandBuffer cb = vk_cmd(); vk_tex_prepare(cb, s); vk_tex_prepare(cb, d); vk_img_barrier_all(cb);
    VkImageSubresourceLayers ss = sub_of(s, &c->sv, c->has_sv, c->sr.zoffset), ds = sub_of(d, &c->dv, c->has_dv, c->dr.zoffset);
    // Vulkan refuses (vkEndCommandBuffer fails for the whole submission) a region outside either image or a blit the format cannot do: regions are clipped
    // to both images' levels, a copy with nothing left is skipped
    int32_t sw = (int32_t)(s->w >> ss.mipLevel ? s->w >> ss.mipLevel : 1), sh = (int32_t)(s->h >> ss.mipLevel ? s->h >> ss.mipLevel : 1);
    int32_t dw = (int32_t)(d->w >> ds.mipLevel ? d->w >> ds.mipLevel : 1), dh = (int32_t)(d->h >> ds.mipLevel ? d->h >> ds.mipLevel : 1);
    p_copy_t2t k = *c; c = &k; vk_tex_mark_gpu_write(d); vk_tex_wrote(d, c->dst, 4, NULL);
    if (k.sr.height <= 0) k.sr.height = 1; if (k.dr.height <= 0) k.dr.height = 1;
    if (ss.mipLevel >= s->levels || ds.mipLevel >= d->levels || k.sr.xoffset < 0 || k.sr.yoffset < 0 || k.dr.xoffset < 0 || k.dr.yoffset < 0 || k.sr.xoffset >= sw || k.sr.yoffset >= sh || k.dr.xoffset >= dw || k.dr.yoffset >= dh) {
        VKRED_ONCE(72, "texture copy outside its images (src %dx%d @%d,%d of %dx%d level %u, dst %dx%d @%d,%d of %dx%d level %u): skipped", c->sr.width, c->sr.height, c->sr.xoffset, c->sr.yoffset, sw, sh, ss.mipLevel,
                   c->dr.width, c->dr.height, c->dr.xoffset, c->dr.yoffset, dw, dh, ds.mipLevel); vk_img_barrier_all(cb); return; }
    int same = k.sr.width == k.dr.width && k.sr.height == k.dr.height;
    if (k.sr.xoffset + k.sr.width > sw) { VKRED_ONCE(73, "texture copy source region clipped to its image"); k.sr.width = sw - k.sr.xoffset; if (same) k.dr.width = k.sr.width; }
    if (k.sr.yoffset + k.sr.height > sh) { VKRED_ONCE(73, "texture copy source region clipped to its image"); k.sr.height = sh - k.sr.yoffset; if (same) k.dr.height = k.sr.height; }
    if (k.dr.xoffset + k.dr.width > dw) { VKRED_ONCE(74, "texture copy destination region clipped to its image"); k.dr.width = dw - k.dr.xoffset; if (same) k.sr.width = k.dr.width; }
    if (k.dr.yoffset + k.dr.height > dh) { VKRED_ONCE(74, "texture copy destination region clipped to its image"); k.dr.height = dh - k.dr.yoffset; if (same) k.sr.height = k.dr.height; }
    if (k.sr.width <= 0 || k.sr.height <= 0 || k.dr.width <= 0 || k.dr.height <= 0) { vk_img_barrier_all(cb); return; }
    if (!(c->flags & DM_COPY_RESOLVE) && !(k.sr.width == k.dr.width && k.sr.height == k.dr.height && s->fmt == d->fmt)) {   // a blit: both formats must allow it (and linear filtering)
        VkFormatProperties sp, dp; vkGetPhysicalDeviceFormatProperties(V.pd, s->fmt, &sp); vkGetPhysicalDeviceFormatProperties(V.pd, d->fmt, &dp);
        if (!(sp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || !(dp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) || (s->aspect != d->aspect)) {
            if (scale_depth(cb, s, d, ss, ds, c)) return;
            VKRED_ONCE(75, "texture blit between formats %d → %d that cannot be blitted: skipped", s->fmt, d->fmt); vk_img_barrier_all(cb); return; }
        if (!(sp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) || (s->aspect & ~VK_IMAGE_ASPECT_COLOR_BIT)) k.flags &= ~1u;   // nearest where linear is not allowed
    }
    if (s == d && !memcmp(&ss, &ds, sizeof ss) && k.sr.xoffset == k.dr.xoffset && k.sr.yoffset == k.dr.yoffset && k.sr.width == k.dr.width && k.sr.height == k.dr.height && k.sr.zoffset == k.dr.zoffset) {
        vk_img_barrier_all(cb); return; }   // a copy of a region onto itself (two textures over the same storage): nothing to do, and Vulkan forbids overlapping copies
    if (c->flags & DM_COPY_RESOLVE) {
        VkImageResolve r = {ss, {c->sr.xoffset, c->sr.yoffset, 0}, ds, {c->dr.xoffset, c->dr.yoffset, 0}, {(uint32_t)c->sr.width, (uint32_t)c->sr.height, 1}};
        vkCmdResolveImage(cb, s->img, VK_IMAGE_LAYOUT_GENERAL, d->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    } else if (c->sr.width == c->dr.width && c->sr.height == c->dr.height && s->fmt == d->fmt) {
        VkImageCopy r = {ss, {c->sr.xoffset, c->sr.yoffset, s->layers > 1 ? 0 : c->sr.zoffset}, ds, {c->dr.xoffset, c->dr.yoffset, d->layers > 1 ? 0 : c->dr.zoffset},
                         {(uint32_t)c->sr.width, (uint32_t)(c->sr.height ? c->sr.height : 1), s->layers > 1 ? 1 : (uint32_t)(c->sr.depth ? c->sr.depth : 1)}};
        vkCmdCopyImage(cb, s->img, VK_IMAGE_LAYOUT_GENERAL, d->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    } else {
        VkImageBlit r = {ss, {{c->sr.xoffset, c->sr.yoffset, 0}, {c->sr.xoffset + c->sr.width, c->sr.yoffset + (c->sr.height ? c->sr.height : 1), 1}},
                         ds, {{c->dr.xoffset, c->dr.yoffset, 0}, {c->dr.xoffset + c->dr.width, c->dr.yoffset + (c->dr.height ? c->dr.height : 1), 1}}};
        vkCmdBlitImage(cb, s->img, VK_IMAGE_LAYOUT_GENERAL, d->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r, (c->flags & 1) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    // Fallout 4 copies its save preview into a CPU-visible linear texture.
    // The saved pixels come from the destination pool bytes.
    if (c->dst->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET))
        vk_tex_writeback_linear(d, c->dst, 1);
    vk_img_barrier_all(cb);
}
#include "dlss_temporal_comp.spv.h"

// What shaders/dlss_temporal.comp keeps for one DLSS network, at the output's size: two histories, read and written in turn, the picture, and two images of what it saw of each place
// (how the samples drifted from the history, and the depth), read and written with the histories
enum { DLSS_IMAGES = 5 };
typedef struct { uint64_t net, used; int w, h, now, valid; float pre_exposure; VkImage img[DLSS_IMAGES]; VkDeviceMemory mem[DLSS_IMAGES]; VkImageView view[DLSS_IMAGES]; } dlss_history;
static dlss_history g_dlss[4];

static dlss_history *dlss_history_for(VkCommandBuffer cb, uint64_t net, int w, int h) {
    static uint64_t use;
    dlss_history *e = NULL;
    for (int i = 0; i < 4 && !e; i++) if (g_dlss[i].used && g_dlss[i].net == net) e = &g_dlss[i];
    if (!e) { e = g_dlss; for (int i = 1; i < 4; i++) if (g_dlss[i].used < e->used) e = &g_dlss[i]; e->valid = 0; }
    e->net = net; e->used = ++use;
    if (e->w == w && e->h == h) return e;
    for (int i = 0; i < DLSS_IMAGES; i++) {
        if (e->view[i]) vk_defer_free_view(e->view[i]);
        if (e->img[i]) vk_defer_free_image(e->img[i], e->mem[i]);
        VkFormat fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, fmt, {(uint32_t)w, (uint32_t)h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_STORAGE_BIT | (i != 2 ? VK_IMAGE_USAGE_SAMPLED_BIT : VK_IMAGE_USAGE_TRANSFER_SRC_BIT), VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
        VKCHK(vkCreateImage(V.dev, &ii, NULL, &e->img[i]));
        VkMemoryRequirements req; vkGetImageMemoryRequirements(V.dev, e->img[i], &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vk_mem_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
        VKCHK(vk_memory_allocate(V.dev, &ai, NULL, &e->mem[i])); VKCHK(vkBindImageMemory(V.dev, e->img[i], e->mem[i], 0));
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, e->img[i], VK_IMAGE_VIEW_TYPE_2D, fmt, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VKCHK(vkCreateImageView(V.dev, &vi, NULL, &e->view[i]));
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, e->img[i], {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    e->w = w; e->h = h; e->valid = 0;
    return e;
}

static int dlss_inside(const tex_t *t, int x, int y, int w, int h) { return x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= (int)t->d.width && y + h <= (int)t->d.height; }

// A game that calls DLSS draws every frame at the input's size with another sub-pixel offset. Scaled up frame by frame the picture shakes by it: in Stellar Blade's first fight (640x360
// to 1280x720) 50 to 56% of the pixels changed by more than 8 levels a frame. The shader takes the offset out, follows the motion vectors and averages over frames. 0: not done, the
// caller scales the frame by itself. DM_VK_DLSS=0 (live) does that for a comparison.
// The depth tells which places something else covered a frame ago. Without one the shader can read at the input's size only the colours tell.
// shortcut: the motion vectors are read undilated, dilate them by the depth when a game passes raw input-size ones (Stellar Blade's are dilated and at the output's size).
static int dlss_temporal(const p_dlss *c, const p_copy_t2t *r) {
    enum { MV_LOW_RES = 1 << 1, MV_JITTERED = 1 << 2, DEPTH_REVERSED = 1 << 3 };   // the network's flags (NGX's)
    const tex_t *mot = c->tex[DLSS_MOTION], *dep = c->tex[DLSS_DEPTH];
    const char *on = getenv("DM_VK_DLSS");
    int bx = c->base[DLSS_MOTION][0], by = c->base[DLSS_MOTION][1], mw = r->dr.width, mh = r->dr.height;
    int low = mot && ((c->flags & MV_LOW_RES) || (int)mot->d.width - bx < mw || (int)mot->d.height - by < mh);
    if (low) { mw = r->sr.width; mh = r->sr.height; }
    const char *why = on && !atoi(on) ? "DM_VK_DLSS=0" : !mot ? "no motion vectors" : mot->d.target != NVN_TEXTURE_TARGET_2D || mot->d.samples > 1 ? "motion vectors not in a single-sample 2D texture" :
        !dlss_inside(mot, bx, by, mw, mh) ? "motion vectors smaller than the input" :
        !dlss_inside(r->src, r->sr.xoffset, r->sr.yoffset, r->sr.width, r->sr.height) || !dlss_inside(r->dst, r->dr.xoffset, r->dr.yoffset, r->dr.width, r->dr.height) ? "a rectangle outside its texture" :
        r->dst->d.flags & (NVN_TEXTURE_FLAGS_LINEAR | NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET) ? "a linear output texture" : NULL;
    vkimg_t *ci = NULL, *mi = NULL, *oi = why ? NULL : vk_tex(r->dst);
    VkImageView cv = why ? VK_NULL_HANDLE : vk_tex_view(r->src, NULL, 1, 0, 0, &ci), mv = why ? VK_NULL_HANDLE : vk_tex_view(mot, NULL, 1, 0, 0, &mi);
    VkFormatProperties fp = {0}; if (oi) vkGetPhysicalDeviceFormatProperties(V.pd, oi->fmt, &fp);
    if (!why && (!oi || !cv || !mv || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))) why = "a texture the device cannot read or write this way";
    if (why) {
        for (int i = 0; i < 4; i++) if (g_dlss[i].net == c->net) g_dlss[i].valid = 0;   // it misses a frame now
        static const char *said; if (said != why) VKLOG("%sDLSS without history: %s", on && !atoi(on) ? "" : "[RED] ", said = why);
        return 0;
    }
    if (c->flags & MV_JITTERED) VKRED_ONCE(157, "DLSS: motion vectors that contain the jitter are used as they are");
    if (c->tex[DLSS_BIAS]) VKRED_ONCE(158, "DLSS: the game's bias mask is not used");
    int zx = c->base[DLSS_DEPTH][0], zy = c->base[DLSS_DEPTH][1]; vkimg_t *di = NULL;
    VkImageView dv = dep && dep->d.target == NVN_TEXTURE_TARGET_2D && dep->d.samples <= 1 && dlss_inside(dep, zx, zy, r->sr.width, r->sr.height) ? vk_tex_view(dep, NULL, 1, 0, 0, &di) : VK_NULL_HANDLE;
    if (!dv) { VKRED_ONCE(159, "DLSS: no depth to find uncovered places by"); di = NULL; }

    struct { int32_t color_base[2], in_size[2], out_size[2], motion_base[2], motion_size[2], depth_base[2]; float jitter[2], motion_jitter[2], motion_scale[2], exposure, history_valid, depth_far; } k = {
        {r->sr.xoffset, r->sr.yoffset}, {r->sr.width, r->sr.height}, {r->dr.width, r->dr.height}, {bx, by}, {mw, mh}, {zx, zy}, {c->jitter[0], c->jitter[1]},
        {low ? c->jitter[0] : 0, low ? c->jitter[1] : 0}, {c->mv[0], c->mv[1]}, 1, 0, !dv ? -1 : c->flags & DEPTH_REVERSED ? 0 : 1};
    enum { BINDINGS = 8 };
    static VkDescriptorSetLayout set_layout; static VkPipelineLayout layout; static VkPipeline pipeline; static VkSampler sampler;
    if (!pipeline) {
        VkDescriptorSetLayoutBinding b[BINDINGS];
        for (uint32_t i = 0; i < BINDINGS; i++) b[i] = (VkDescriptorSetLayoutBinding){i, i < 3 || i == 5 || i == 6 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo si = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, BINDINGS, b};
        VKCHK(vkCreateDescriptorSetLayout(V.dev, &si, NULL, &set_layout));
        void vk_dsl_register(VkDescriptorSetLayout l, const VkDescriptorSetLayoutBinding *b, uint32_t n); vk_dsl_register(set_layout, b, BINDINGS);
        VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout, 1, &range};
        VKCHK(vkCreatePipelineLayout(V.dev, &li, NULL, &layout));
        VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
        VKCHK(vkCreateSampler(V.dev, &sc, NULL, &sampler));
        VkShaderModuleCreateInfo mci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(dlss_temporal_comp_spv), dlss_temporal_comp_spv}; VkShaderModule shader;
        VKCHK(vkCreateShaderModule(V.dev, &mci, NULL, &shader));
        VkComputePipelineCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
            .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", NULL}};
        VKCHK(vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &pi, NULL, &pipeline));
        vkDestroyShaderModule(V.dev, shader, NULL);
    }

    VkCommandBuffer cb = vk_cmd(); vk_tex_prepare(cb, ci); vk_tex_prepare(cb, mi); vk_tex_prepare(cb, oi); if (di) vk_tex_prepare(cb, di);
    dlss_history *e = dlss_history_for(cb, c->net, r->dr.width, r->dr.height);
    if (c->reset) e->valid = 0;
    k.history_valid = (float)e->valid;
    if (e->valid && e->pre_exposure > 0 && c->pre_exposure > 0) k.exposure = c->pre_exposure / e->pre_exposure;
    static unsigned logged;
    if (logged++ < 8) VKLOG("DLSS temporal: net %#llx %dx%d (format %#x) to %dx%d (format %#x), motion %dx%d (format %#x) scale %g,%g, jitter %g,%g, pre-exposure %g, flags %#x, reset %u, history %d, depth %s",
        (unsigned long long)c->net, r->sr.width, r->sr.height, r->src->d.format, r->dr.width, r->dr.height, r->dst->d.format, mw, mh, mot->d.format, c->mv[0], c->mv[1], c->jitter[0], c->jitter[1],
        c->pre_exposure, c->flags, c->reset, e->valid, !dv ? "none" : c->flags & DEPTH_REVERSED ? "reversed" : "not reversed");

    VkDescriptorImageInfo ii[BINDINGS] = {{sampler, cv, VK_IMAGE_LAYOUT_GENERAL}, {sampler, mv, VK_IMAGE_LAYOUT_GENERAL}, {sampler, e->view[e->now], VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, e->view[!e->now], VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, e->view[2], VK_IMAGE_LAYOUT_GENERAL}, {sampler, dv ? dv : cv, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, e->view[3 + e->now], VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, e->view[3 + !e->now], VK_IMAGE_LAYOUT_GENERAL}};   // (without a depth the colour stands in at its binding, unread)
    VkDescriptorSet set = vk_alloc_set(set_layout); VkWriteDescriptorSet w[BINDINGS];
    for (uint32_t i = 0; i < BINDINGS; i++) w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, i, 0, 1, i < 3 || i == 5 || i == 6 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i], NULL, NULL};
    vkUpdateDescriptorSets(V.dev, BINDINGS, w, 0, NULL);
    vk_img_barrier_all(cb);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof k, &k);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdDispatch(cb, (uint32_t)(r->dr.width + 7) / 8, (uint32_t)(r->dr.height + 7) / 8, 1);
    vk_img_barrier_all(cb);
    // A blit, not a storage write into the game's texture: it converts to whatever format that has
    VkImageBlit out = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {r->dr.width, r->dr.height, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        {{r->dr.xoffset, r->dr.yoffset, 0}, {r->dr.xoffset + r->dr.width, r->dr.yoffset + r->dr.height, 1}}};
    vkCmdBlitImage(cb, e->img[2], VK_IMAGE_LAYOUT_GENERAL, oi->img, VK_IMAGE_LAYOUT_GENERAL, 1, &out, VK_FILTER_NEAREST);
    vk_tex_mark_gpu_write(oi); vk_tex_wrote(oi, r->dst, 4, "DLSS");
    vk_img_barrier_all(cb);
    e->now = !e->now; e->valid = 1; e->pre_exposure = c->pre_exposure;
    return 1;
}

static void dlss(const p_dlss *c) {
    const tex_t *src = c->tex[DLSS_COLOR], *dst = c->tex[DLSS_OUTPUT];
    if (!src || !dst || src->d.target != NVN_TEXTURE_TARGET_2D || dst->d.target != NVN_TEXTURE_TARGET_2D ||
        src->d.samples > 1 || dst->d.samples > 1) {
        VKRED_ONCE(156, "DLSS requires two single-sample 2D color textures");
        return;
    }
    int sx = c->base[DLSS_COLOR][0], sy = c->base[DLSS_COLOR][1];
    int dx = c->base[DLSS_OUTPUT][0], dy = c->base[DLSS_OUTPUT][1];
    int sw = c->iw > 0 ? c->iw : (int)src->d.width - sx;
    int sh = c->ih > 0 ? c->ih : (int)src->d.height - sy;
    int dw = c->ow > 0 ? c->ow : (int)dst->d.width - dx;
    int dh = c->oh > 0 ? c->oh : (int)dst->d.height - dy;
    p_copy_t2t copy = {
        .src = src, .dst = dst,
        .sr = {sx, sy, 0, sw, sh, 1}, .dr = {dx, dy, 0, dw, dh, 1},
        .flags = NVN_COPY_FLAGS_LINEAR_FILTER_BIT,
    };
    vk_end_pass_land();
    if (dlss_temporal(c, &copy)) return;
    static unsigned logged;
    if (logged++ < 4) VKLOG("DLSS spatial fallback: %dx%d at %d,%d (format %#x) to %dx%d at %d,%d (format %#x)",
        sw, sh, sx, sy, src->d.format, dw, dh, dx, dy, dst->d.format);
    copy_t2t(&copy);
}
// nvnCommandBufferDrawTexture: a rectangle of one texture into each bound colour target. Skyrim draws its menu and its movie frames this way (Streets of Rage 4's movie frames on
// the Metal backend); without it its first frame was the clear colour alone. The source view and the target view give the levels and layers; the destination rectangle is in
// pixels (either corner order) and the source in texels. Replayed as a blit: scaling and format conversion work, the sampler's filter becomes linear (nearest at 1:1) and the
// source's mirroring, a channel mask other than all four or blending is reported and not applied.
static void draw_tex(const p_draw_tex *c) {
    if (g_rc_skip || !S.rt_n) return;
    int tid = (int)(c->h & 0xfffff), sid = (int)(c->h >> 20);
    const view_t *sv = NULL; const tex_t *st = NULL; vkimg_t *s = tid ? vk_tex_by_id(tid, &sv, &st) : NULL;
    if (!s || !(s->aspect & VK_IMAGE_ASPECT_COLOR_BIT)) { VKRED_ONCE(122, "DrawTexture: texture handle %#llx has no colour texture", (unsigned long long)c->h); return; }
    if (!sid || !vk_samp_by_id(sid)) { VKRED_ONCE(123, "DrawTexture: sampler handle %#llx has no sampler", (unsigned long long)c->h); return; }
    float sx0 = fminf(c->s.x0, c->s.x1), sx1 = fmaxf(c->s.x0, c->s.x1), sy0 = fminf(c->s.y0, c->s.y1), sy1 = fmaxf(c->s.y0, c->s.y1);
    if (sx1 <= sx0 || sy1 <= sy0) return;
    if (c->s.x1 < c->s.x0 || c->s.y1 < c->s.y0) VKRED_ONCE(124, "DrawTexture of a mirrored source region: not mirrored");
    vk_end_pass();
    VkCommandBuffer cb = vk_cmd(); vk_tex_prepare(cb, s);
    int drawn = 0;
    for (int k = 0; k < S.rt_n && k < 8; k++) {
        if (!S.rt_has_col[k]) continue;
        uint32_t wm = (S.chmask.mask >> (4 * k)) & 0xf; if (!wm) continue;
        if ((S.color.blend_en >> k) & 1) VKRED_ONCE(125, "DrawTexture with blending on: drawn without it");
        if (wm != 0xf) VKRED_ONCE(126, "DrawTexture with channel mask %#x: all four channels are written", wm);
        vkimg_t *d = vk_tex(&S.rt_col[k]); if (!d || !(d->aspect & VK_IMAGE_ASPECT_COLOR_BIT)) continue;
        VkImageSubresourceLayers ss = sub_of(s, sv, sv != NULL, 0), ds = sub_of(d, S.rt_has_cview[k] ? &S.rt_cview[k] : NULL, S.rt_has_cview[k], 0);
        if (ss.mipLevel >= s->levels || ds.mipLevel >= d->levels) continue;
        int32_t sw = (int32_t)(s->w >> ss.mipLevel ? s->w >> ss.mipLevel : 1), sh = (int32_t)(s->h >> ss.mipLevel ? s->h >> ss.mipLevel : 1);
        int32_t dw = (int32_t)(d->w >> ds.mipLevel ? d->w >> ds.mipLevel : 1), dh = (int32_t)(d->h >> ds.mipLevel ? d->h >> ds.mipLevel : 1);
        float x0 = fminf(c->d.x0, c->d.x1), x1 = fmaxf(c->d.x0, c->d.x1), y0 = fminf(c->d.y0, c->d.y1), y1 = fmaxf(c->d.y0, c->d.y1);
        if (S.sc_set) { x0 = fmaxf(x0, (float)S.sc.x); y0 = fmaxf(y0, (float)S.sc.y); x1 = fminf(x1, (float)(S.sc.x + S.sc.w)); y1 = fminf(y1, (float)(S.sc.y + S.sc.h)); }
        x0 = fmaxf(x0, 0); y0 = fmaxf(y0, 0); x1 = fminf(x1, (float)dw); y1 = fminf(y1, (float)dh);
        int32_t dx0 = (int32_t)ceilf(x0 - 0.5f), dy0 = (int32_t)ceilf(y0 - 0.5f), dx1 = (int32_t)ceilf(x1 - 0.5f), dy1 = (int32_t)ceilf(y1 - 0.5f);   // pixels whose centres are inside
        if (dx1 <= dx0 || dy1 <= dy0) continue;
        VkFormatProperties sf, df; vkGetPhysicalDeviceFormatProperties(V.pd, s->fmt, &sf); vkGetPhysicalDeviceFormatProperties(V.pd, d->fmt, &df);
        if (!(sf.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || !(df.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) { VKRED_ONCE(127, "DrawTexture between formats %d -> %d that cannot be blitted: skipped", s->fmt, d->fmt); continue; }
        VkFilter flt = (dx1 - dx0 == (int32_t)(sx1 - sx0) && dy1 - dy0 == (int32_t)(sy1 - sy0)) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        if (flt == VK_FILTER_LINEAR && !(sf.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) flt = VK_FILTER_NEAREST;
        VkImageBlit r = {ss, {{(int32_t)floorf(sx0), (int32_t)floorf(sy0), 0}, {(int32_t)ceilf(sx1), (int32_t)ceilf(sy1), 1}},
                         ds, {{dx0, dy0, 0}, {dx1, dy1, 1}}};
        if (r.srcOffsets[0].x < 0) r.srcOffsets[0].x = 0; if (r.srcOffsets[0].y < 0) r.srcOffsets[0].y = 0;   // Vulkan refuses a region outside either image
        if (r.srcOffsets[1].x > sw) r.srcOffsets[1].x = sw; if (r.srcOffsets[1].y > sh) r.srcOffsets[1].y = sh;
        if (r.srcOffsets[0].x >= r.srcOffsets[1].x || r.srcOffsets[0].y >= r.srcOffsets[1].y) continue;
        vk_tex_prepare(cb, d); vk_img_barrier_all(cb);
        vkCmdBlitImage(cb, s->img, VK_IMAGE_LAYOUT_GENERAL, d->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r, flt);
        vk_tex_mark_gpu_write(d); drawn++;
    }
    if (drawn) vk_img_barrier_all(cb);
}
#include "gfx_vk_clear_tex.inc"

static void clear_tex(const p_clear_tex *c) {
    vk_end_pass();
    vkimg_t *im = vk_tex(c->tex); if (!im) return;
    VkCommandBuffer cb = vk_cmd();
    if (im->aspect & VK_IMAGE_ASPECT_COLOR_BIT) {
        unsigned mask = (unsigned)c->mask & 0xf;
        if (mask) clear_color_texture(c, im, cb, mask);
        return;
    }
    vk_tex_prepare(cb, im); vk_img_barrier_all(cb); vk_tex_mark_gpu_write(im); vk_tex_wrote(im, c->tex, 5, NULL);
    VkImageSubresourceLayers l = sub_of(im, &c->view, c->has_view, c->r.zoffset);
    VkImageSubresourceRange rg = {im->aspect, l.mipLevel, 1, l.baseArrayLayer, im->layers > 1 ? (uint32_t)(c->r.depth ? c->r.depth : 1) : 1};
    if (c->r.xoffset || c->r.yoffset || (uint32_t)c->r.width < (im->w >> l.mipLevel) || (uint32_t)c->r.height < (im->h >> l.mipLevel)) VKRED_ONCE(71, "partial texture clear: the whole level is cleared");
    VkClearDepthStencilValue v = {c->c.f[0], c->c.u[1]};
    vkCmdClearDepthStencilImage(cb, im->img, VK_IMAGE_LAYOUT_GENERAL, &v, 1, &rg);
    vk_img_barrier_all(cb);
}

// ---------------- the record walker ----------------
static int rt_same(const p_set_rt *r) {   // the targets the open pass draws into already
    int n = r->n > 8 ? 8 : r->n; if (n != S.rt_n) return 0;
    for (int i = 0; i < n; i++) {
        int has = r->color[i] != NULL && r->color[i]->magic == MAGIC('T', 'E', 'X', 0);
        if (has != S.rt_has_col[i] || (!has && (r->color[i] != NULL) != (S.rt_bad[i] != 0)) ||
            (has && memcmp(r->color[i], &S.rt_col[i], sizeof S.rt_col[i]))) return 0;
        if (r->has_cview[i] != S.rt_has_cview[i] || (r->has_cview[i] && memcmp(&r->cview[i], &S.rt_cview[i], sizeof S.rt_cview[i]))) return 0;
    }
    int hd = r->depth != NULL && r->depth->magic == MAGIC('T', 'E', 'X', 0);
    if (hd != S.rt_has_dep || (!hd && (r->depth != NULL) != S.rt_bad_dep) ||
        (hd && memcmp(r->depth, &S.rt_dep, sizeof S.rt_dep))) return 0;
    if (r->has_dview != S.rt_has_dview || (r->has_dview && memcmp(&r->dview, &S.rt_dview, sizeof S.rt_dview))) return 0;
    return 1;
}
static void set_rt(const p_set_rt *r) {
    if (S.pass_open && !g_x_nokeep && rt_same(r)) { g_vkst.rt_kept++; return; }   // the same targets again (Unity sets them before many draws): the pass goes on
    vk_end_pass();
    S.rt_set = 1;
    S.rt_n = r->n > 8 ? 8 : r->n;
    for (int i = 0; i < S.rt_n; i++) {
        S.rt_has_col[i] = r->color[i] != NULL && r->color[i]->magic == MAGIC('T', 'E', 'X', 0); if (S.rt_has_col[i]) S.rt_col[i] = *r->color[i];
        S.rt_bad[i] = r->color[i] && !S.rt_has_col[i] ? r->color[i]->magic | 1u : 0;
        S.rt_has_cview[i] = r->has_cview[i]; if (r->has_cview[i]) S.rt_cview[i] = r->cview[i];
    }
    S.rt_has_dep = r->depth != NULL && r->depth->magic == MAGIC('T', 'E', 'X', 0); if (S.rt_has_dep) S.rt_dep = *r->depth;
    S.rt_bad_dep = r->depth && !S.rt_has_dep;
    S.rt_has_dview = r->has_dview; if (r->has_dview) S.rt_dview = r->dview;
}
static void set_memo_handle_changed(int st, uint32_t op, unsigned slot) {
    // The memo must still match its shader and every other generation at use.
    // Preserve all updates in S so a different shader sees the new bindings.
    const set_memo_t *m = &g_smemo[st];
    if (m->epoch == g_set_epoch && m->pass == g_cmd_gen && m->s && m->s->setmemo_tracks_slots && op != OP_BIND_IMG) {
        const uint64_t *mask = op == OP_BIND_SAMP ? m->s->setmemo_samp_slots : m->s->setmemo_tex_slots;
        if (!(mask[slot / 64] & (1ull << (slot % 64)))) {
            g_setmemo_unused_changes++;
            return;
        }
    }
    g_bind_gen[st]++;
}
static void drv_c2_invalidate(int st, uint32_t op, unsigned slot) {
    if (op == OP_BIND_SAMP || (op == OP_BIND_IMG ? slot < 8 : slot < 32 || slot >= 128))
        g_drv_c2[st].epoch = 0;
}
static void bind_handles_rec(uint32_t op, const void *a) {
    p_bind_handles tmp; const p_bind_handles *b = bind_rec(op, a, &tmp);
    if (b->defer && b->src && b->n > 0 && b->n <= 32) memcpy((void *)b->h, (const void *)(uintptr_t)b->src, 8 * (size_t)b->n);
    int st = b->stage; if (st < 0 || st > 7) return;
    for (int i = 0; i < b->n; i++) {
        int slot = b->first + i;
        uint64_t *d = NULL;
        if (op == OP_BIND_TEX || op == OP_BIND_TEX1) { if (slot >= 0 && slot < 256) d = &S.tex[st][slot]; }
        else if (op == OP_BIND_SAMP) { if (slot >= 0 && slot < 128) d = &S.samp[st][slot]; }
        else if (op == OP_BIND_IMG) { if (slot >= 0 && slot < 32) d = &S.img[st][slot]; }
        if (d && *d != b->h[i]) {
            *d = b->h[i];
            if (g_drv_c2_reuse) drv_c2_invalidate(st, op, (unsigned)slot);
            if (g_setmemo_used_bindings) set_memo_handle_changed(st, op, (unsigned)slot);
            else g_bind_gen[st]++;
        }
    }
}
uint32_t g_sub_ops[64];   // record ops replayed in the open submission, by op (logged when the driver refuses it)
static void exec_ops(const uint8_t *p);
// NVN recording expands one indirect-count call into adjacent draw records.
// Recover its array here so Vulkan reads the count on the GPU exactly once.
// Reading a GPU-generated count on the CPU, or drawing each record while count
// is merely nonzero, incorrectly draws records beyond the actual count.
static size_t indirect_span(const uint8_t *p,int indexed,uint32_t *count,uint32_t *stride) {
    op_hdr h;memcpy(&h,p,8);*count=1;*stride=indexed?20:16;size_t bytes=h.size;
    p_draw a={0};p_draw_idx ai={0};uint64_t address,buffer;
    if(indexed){ai=*draw_idx_rec(p+8,h.size,&ai);address=ai.ind;buffer=ai.mdi_cnt;if(!buffer)return bytes;if(ai.mdi_i)die("[RED] indexed indirect-count record starts inside an array");ai.ind=0;ai.mdi_i=0;}
    else{a=*draw_rec(p+8,h.size,&a);address=a.ind;buffer=a.mdi_cnt;if(!buffer)return bytes;if(a.mdi_i)die("[RED] indirect-count record starts inside an array");a.ind=0;a.mdi_i=0;}
    if(!address)die("[RED] indirect-count record has no arguments");
    while(*count<V.props.limits.maxDrawIndirectCount){op_hdr next;memcpy(&next,p+bytes,8);if(next.op!=h.op || next.size!=h.size)break;uint64_t at;
        if(indexed){p_draw_idx b,tmp;b=*draw_idx_rec(p+bytes+8,next.size,&tmp);at=b.ind;if(b.mdi_i!=(int32_t)*count)break;b.ind=0;b.mdi_i=0;if(memcmp(&ai,&b,sizeof b))break;}
        else{p_draw b,tmp;b=*draw_rec(p+bytes+8,next.size,&tmp);at=b.ind;if(b.mdi_i!=(int32_t)*count)break;b.ind=0;b.mdi_i=0;if(memcmp(&a,&b,sizeof b))break;}
        if(*count==1){uint64_t step=at-address;if(at<=address || step<*stride || step>UINT32_MAX || step%4)die("[RED] invalid indirect-count argument stride");*stride=(uint32_t)step;}
        if(address>UINT64_MAX-(uint64_t)*count**stride || at!=address+(uint64_t)*count**stride)break;
        (*count)++;bytes+=next.size;
    }
    return bytes;
}
// DM_VK_PROF=1 (start-up): a 1 ms CPU-time timer on the replay thread samples where it is; every 20 s the most frequent places are logged: offsets in this library,
// time in other libraries charged to the first caller of ours ("via:"), or with =2 the place itself (libc, the driver). Resolve offsets with llvm-symbolizer
// on the debug build's libdmhost.so. Simpleperf is refused on retail devices; this found the command pool resets and render pass begins that took half the replay
#include <signal.h>
#include <sys/syscall.h>
void crash_thread_init(void);   // crash.c: the thread's alternate signal stack (freed with the thread)
static _Atomic uint64_t g_prof_pc[16384], g_prof_leaf[16384], g_prof_lr[16384], g_prof_st[16384][6]; static _Atomic uint32_t g_prof_n; static uintptr_t g_prof_lo, g_prof_hi;   // this library's text, for the first frame of ours
uintptr_t vk_prof_text_end(uintptr_t base);
static void prof_sig(int sig, siginfo_t *si, void *ucv) { (void)sig; (void)si; ucontext_t *u = ucv; uint64_t pc = u->uc_mcontext.pc;
    if (pc < g_prof_lo || pc >= g_prof_hi) {   // outside this library: charge it to our first caller on the frame chain (marked with bit 63)
        uint64_t lr = u->uc_mcontext.regs[30] & 0x7fffffffffull, fp = u->uc_mcontext.regs[29], sp = u->uc_mcontext.sp, c = 0;
        if (lr >= g_prof_lo && lr < g_prof_hi) c = lr;
        for (int k = 0; k < 12 && !c && fp && !(fp & 7) && fp >= sp && fp - sp < 0x400000; k++) { uint64_t r = ((const uint64_t *)(uintptr_t)fp)[1] & 0x7fffffffffull; if (r >= g_prof_lo && r < g_prof_hi) c = r; fp = ((const uint64_t *)(uintptr_t)fp)[0]; }
        if (c) pc = c | (1ull << 63); }
    uint32_t i = atomic_fetch_add(&g_prof_n, 1); if (i < 16384) { atomic_store(&g_prof_pc[i], pc); atomic_store(&g_prof_leaf[i], u->uc_mcontext.pc); atomic_store(&g_prof_lr[i], u->uc_mcontext.regs[30]);
        uint64_t fp = u->uc_mcontext.regs[29], sp = u->uc_mcontext.sp;   // the frame chain's return addresses (DM_VK_PROF_OUT)
        for (int k = 0; k < 6; k++) { uint64_t r = 0; if (fp && !(fp & 7) && fp >= sp && fp - sp < 0x400000) { r = ((const uint64_t *)(uintptr_t)fp)[1] & 0x7fffffffffull; fp = ((const uint64_t *)(uintptr_t)fp)[0]; } else fp = 0; atomic_store(&g_prof_st[i][k], r); } } }
static void prof_tick(void) {
    // armed by the first DM_VK_PROF=1 it sees, read every 64 frames: a ctl.txt env line can start it after loading (Xenoblade Chronicles 3 crashed loading a save with it on from start-up)
    static int on; static unsigned chk; static uint64_t last; if (!on && !(chk++ & 63)) { const char *e = getenv("DM_VK_PROF"); on = e && atoi(e);
        if (on) { Dl_info d0; if (dladdr((void *)prof_tick, &d0)) { g_prof_lo = (uintptr_t)d0.dli_fbase;g_prof_hi=vk_prof_text_end(g_prof_lo); }
            // SA_ONSTACK: the sampled thread is the one that called into the replay, a guest thread, so the SIGPROF frame must not be
            // written below its sp. Guest code keeps live registers in the 16 bytes below sp (the rewriter's x18 stubs do), and arm64
            // Linux puts the frame there -- without an alternate stack the stub then restores garbage: two crashes (Skyrim's tavern
            // crash and a save load) happened in guest code with a wild pointer while this profiler was armed, and never without it
            crash_thread_init();
            struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = prof_sig; sa.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK; sigaction(SIGPROF, &sa, NULL);
            // DM_VK_PROF_TID=<tid>: sample that thread of the process instead (its CPU-time clock; e.g. the game's main thread), and DM_VK_PROF_OUT=<file>: append the raw samples (leaf pc, lr) there
            const char *tt = getenv("DM_VK_PROF_TID"); pid_t tid = tt && atoi(tt) > 0 ? (pid_t)atoi(tt) : (pid_t)syscall(SYS_gettid);
            clockid_t clk = tt && atoi(tt) > 0 ? (clockid_t)((~(unsigned)tid << 3) | 6) : CLOCK_THREAD_CPUTIME_ID;   // Linux MAKE_THREAD_CPUCLOCK(tid, CPUCLOCK_SCHED)
            struct sigevent ev; memset(&ev, 0, sizeof ev); ev.sigev_notify = SIGEV_THREAD_ID; ev.sigev_signo = SIGPROF; ev._sigev_un._tid = tid;
            timer_t tm; if (!timer_create(clk, &ev, &tm)) { struct itimerspec it = {{0, 1000000}, {0, 1000000}}; timer_settime(tm, 0, &it, NULL); VKLOG("[prof] sampling thread %d every 1 ms of its CPU time", (int)tid); } else VKLOG("[RED] [prof] timer_create for thread %d failed", (int)tid); } }
    if (!on) return; uint64_t now = tnow(); if (!last) last = now; if (now - last < 20000000000ull) return; last = now;
    uint32_t n = atomic_exchange(&g_prof_n, 0); if (n > 16384) n = 16384;
    { const char *po = getenv("DM_VK_PROF_OUT"); FILE *pf = po ? fopen(po, "ab") : NULL;
      if (pf) { for (uint32_t i = 0; i < n; i++) { uint64_t v[8] = {atomic_load(&g_prof_leaf[i]), atomic_load(&g_prof_lr[i])}; for (int k = 0; k < 6; k++) v[2 + k] = atomic_load(&g_prof_st[i][k]); fwrite(v, sizeof v, 1, pf); } fclose(pf); } }
    Dl_info di; uintptr_t base = dladdr((void *)prof_tick, &di) ? (uintptr_t)di.dli_fbase : 0;
    static uint64_t pcs[16384]; static uint32_t cnt[16384]; int np = 0;
    static int leaves = -1; if (leaves < 0) { const char *e = getenv("DM_VK_PROF"); leaves = e && atoi(e) == 2; }   // DM_VK_PROF=2: where the time is, not who called
    for (uint32_t i = 0; i < n; i++) { uint64_t pc = atomic_load(leaves ? &g_prof_leaf[i] : &g_prof_pc[i]); int k = 0; for (; k < np; k++) if (pcs[k] == pc) break; if (k == np) { pcs[np] = pc; cnt[np++] = 0; } cnt[k]++; }
    char line[4000]; int o = snprintf(line, sizeof line, "[prof] %u samples, top pcs (library offset:count):", n);
    for (int t = 0; t < 40 && o < (int)sizeof line - 40; t++) { int b = -1; for (int k = 0; k < np; k++) if (cnt[k] && (b < 0 || cnt[k] > cnt[b])) b = k; if (b < 0) break;
        uint64_t pc = pcs[b]; Dl_info d2;
        if (pc >> 63) o += snprintf(line + o, sizeof line - o, " via:%llx:%u", (unsigned long long)((pc & ~(1ull << 63)) - base), cnt[b]);
        else if (pc >= g_prof_lo && pc < g_prof_hi) o += snprintf(line + o, sizeof line - o, " %llx:%u", (unsigned long long)(pc - base), cnt[b]);
        else if (dladdr((void *)(uintptr_t)pc, &d2) && d2.dli_fname) o += snprintf(line + o, sizeof line - o, " %s(%s)+%llx:%u", strrchr(d2.dli_fname, '/') ? strrchr(d2.dli_fname, '/') + 1 : d2.dli_fname, d2.dli_sname ? d2.dli_sname : "?", (unsigned long long)(pc - (uintptr_t)(d2.dli_saddr ? d2.dli_saddr : d2.dli_fbase)), cnt[b]);
        else o += snprintf(line + o, sizeof line - o, " ?%llx:%u", (unsigned long long)pc, cnt[b]);
        cnt[b] = 0; }
    VKLOG("%s", line);
}
uint64_t g_exec_serial;
void mtl_exec(const uint8_t *p) {   // timed at the top level only (OP_CALL nests)
    static int depth; uint64_t t0 = depth ? 0 : tnow(); depth++; if (depth == 1) { mesh_batch_stream_begin(); prof_tick(); }
    exec_ops(p);
    if (!--depth) g_vkst.ns_exec += tnow() - t0;
}
void vk_replay_hitch_report(uint64_t fence, uint64_t cpu) {
    if (!g_op_profile) return;
    uint64_t totals[OP_COUNT_];
    memcpy(totals, g_op_time, sizeof totals);
    char line[384];
    size_t offset = (size_t)snprintf(line, sizeof line, "[replay hitch] fence=%llu cpu_ms=%.3f op(total_ms/peak_ms)",
        (unsigned long long)fence, cpu / 1e6);
    for (int rank = 0; rank < 6 && offset + 45 < sizeof line; rank++) {
        unsigned best = 0;
        for (unsigned i = 1; i < OP_COUNT_; i++) if (totals[i] > totals[best]) best = i;
        if (!totals[best]) break;
        offset += (size_t)snprintf(line + offset, sizeof line - offset, " %u:%.3f/%.3f",
            best, totals[best] / 1e6, g_op_peak[best] / 1e6);
        totals[best] = 0;
    }
    DM_REPORT_LOG("%s", line);
    DM_REPORT_LOG("[replay phases] fence=%llu desc_ms=%.3f pipe_ms=%.3f inputs_ms=%.3f vertex_ms=%.3f index_ms=%.3f packaged=%llu packaged_mib=%.2f packaged_ms=%.3f",
        (unsigned long long)fence, (g_vkst.ns_desc - g_replay_sample.desc) / 1e6,
        (g_vkst.ns_pipe - g_replay_sample.pipe) / 1e6, g_replay_sample.inputs / 1e6,
        g_replay_sample.vertex / 1e6, g_replay_sample.index / 1e6,
        (unsigned long long)(g_pkg_n - g_replay_sample.pkg_n),
        (g_pkg_bytes - g_replay_sample.pkg_bytes) / 1048576.0, (g_pkg_ns - g_replay_sample.pkg_ns) / 1e6);
}
static void exec_ops(const uint8_t *p) {
    static uint64_t sync_from = UINT64_MAX, sync_seq;
    static int sync_configured;
    if (!sync_configured) {
        const char *start = getenv("DM_VK_SYNC_REPLAY_FROM");
        if (start && *start) sync_from = strtoull(start, NULL, 0);
        sync_configured = 1;
    }
    for (;;) {
        op_hdr h; memcpy(&h, p, sizeof h);
        if (g_index_replay && h.op != OP_DRAW_IDX) g_index_setup.ready = 0;
        if (h.op < 64) g_sub_ops[h.op]++;
        static uint64_t skip = ~0ull; if (skip == ~0ull) { skip = 0; const char *e = getenv("DM_VK_SKIP_OPS"); for (const char *q = e; q && *q;) { char *n; long v = strtol(q, &n, 10); if (n == q) break; if (v > 0 && v < 64) skip |= 1ull << v; q = *n ? n + 1 : n; } }   // debugging: record ops not replayed
        if (h.op < 64 && h.op > 3 && (skip >> h.op & 1)) { p += h.size; continue; }
        uint64_t profile_start = g_op_profile && h.op > OP_CALL && h.op < OP_COUNT_ ? tick() : 0;
        const uint8_t *a = p + 8;
        if (g_geometry_census) geometry_census_op(h.op, a);
        mesh_batch_step(h.op);
        if (g_index_batch_census && h.op != OP_DRAW_IDX) {
            g_batch_prev.consecutive = 0;
            if (!index_batch_state_op(h.op)) g_batch_prev.valid = 0;
        }
        switch (h.op) {
        case OP_END: return;
        case OP_BEGIN: break;
        case OP_JUMP: { const uint8_t *t; memcpy(&t, a, 8); p = t; continue; }
        case OP_CALL: { uint64_t t; memcpy(&t, a, 8); mesh_batch_call_begin(p+h.size);exec_ops((const uint8_t *)(uintptr_t)t);mesh_batch_call_end();break; }
        case OP_SIGNAL_EVENT: { volatile uint32_t *val; uint32_t m, v; memcpy(&val, a, 8); memcpy(&m, a + 8, 4); memcpy(&v, a + 12, 4); mtl_sub_event(val, m, v); break; }
        case OP_REPORT_COUNTER: { uint64_t t, ad; memcpy(&t, a, 8); memcpy(&ad, a + 8, 8);
            counter_metric(t,0);
            if (g_x_tracepass == -2) { const volatile uint64_t *m = (const volatile uint64_t *)(uintptr_t)ad; VKLOG("--- report type %llu at %#llx (holds %#llx %#llx) after pass %d", (unsigned long long)t, (unsigned long long)ad, (unsigned long long)m[0], (unsigned long long)m[1], g_sub_pass - 1); }
            mtl_sub_counter(ad, (uint32_t)t);if(DM_GAME_RENDER_COND)rc_note(ad,t==0 || t==0x10?1:2);break; }
        case OP_RESET_COUNTER: { uint64_t t;memcpy(&t,a,8);counter_metric(t,1);if(t==NVN_COUNTER_TYPE_SAMPLES_PASSED)vk_occ_reset();if(g_x_tracepass==-2)VKLOG("--- reset type %llu after pass %d",(unsigned long long)t,g_sub_pass-1);break; }
        case OP_FENCE_SYNC: { sync_t *s; memcpy(&s, a, 8); s->fence = mtl_last_fence() + 1; s->fenced = 1; break; }
        case OP_COPY_B2B: { uint64_t s_, d, n; memcpy(&s_, a, 8); memcpy(&d, a + 8, 8); memcpy(&n, a + 16, 8); mesh_trace_record("buffer copy", 0, 0, 1, d, n); mtl_sub_copy(s_, d, n); break; }
        case OP_CLEAR_BUF: { const p_clear_buf *c = (const p_clear_buf *)a; mesh_trace_record("buffer clear", 0, 0, 1, c->addr, c->size & ~3ull); mtl_sub_fill(c->addr, c->size, c->value); break; }
        case OP_UPDATE_UB: { uint64_t d, n; memcpy(&d, a, 8); memcpy(&n, a + 8, 8); mesh_trace_record("inline update", 0, 0, 1, d, n); vk_sub_update(d, a + 16, n); break; }
        case OP_PUSH_CONST: {
            if(h.size<8+sizeof(p_push_const))die("[RED] [vk] truncated push constant record");const p_push_const *b=(const p_push_const*)a;
            if(b->block>=2*DMSH_PUSH_BANKS || b->offset>DMSH_PUSH_SIZE || b->size>DMSH_PUSH_SIZE-b->offset || b->size>h.size-8-sizeof*b)die("[RED] [vk] invalid push constant record");
            int compute=b->block&1;
            uint8_t *p=S.push[b->block>>1][compute]+b->offset;
            if(memcmp(p,b->data,b->size)){memcpy(p,b->data,b->size);for(int st=0;st<8;st++)if((st==5)==compute)g_bind_gen[st]++;}break;
        }
        case OP_SET_RT: set_rt((const p_set_rt *)a); break;
        case OP_CLEAR_COLOR: if (!g_rc_skip && !g_every_pass) clear_color((const p_clear_color *)a); break;
        case OP_CLEAR_DS: if (!g_rc_skip && !g_every_pass) clear_ds((const p_clear_ds *)a); break;
        case OP_VIEWPORTS: { const p_viewports *v = (const p_viewports *)a; for (int i = 0; i < v->n && v->first + i < 16; i++) memcpy(S.vp[v->first + i], v->v[i], 16); break; }
        case OP_SCISSOR: S.sc = *(const p_scissor *)a; S.sc_set = 1; break;
        case OP_DEPTH_RANGE: { const p_depth_range *d = (const p_depth_range *)a; S.dnear = d->n; S.dfar = d->f; break; }
        case OP_BIND_PROGRAM: bind_program((const p_bind_program *)a); break;
        case OP_BIND_STATE: { const p_bind_state *s = (const p_bind_state *)a;
            switch (s->kind) {
            case 0: { blend_st b; memcpy(&b, s->bytes, sizeof b); if (b.target < 8) S.blend[b.target] = b; break; }
            case 1: memcpy(&S.color, s->bytes, sizeof S.color); break;
            case 2: memcpy(&S.chmask, s->bytes, sizeof S.chmask); break;
            case 3: memcpy(&S.ms, s->bytes, sizeof S.ms); break;
            case 4: memcpy(&S.poly, s->bytes, sizeof S.poly); break;
            case 5: memcpy(&S.ds, s->bytes, sizeof S.ds); break;
            }
            break; }
        case OP_BIND_VATTR: { const p_bind_vattr *v = (const p_bind_vattr *)a; memset(S.vattr, 0, sizeof S.vattr); for (int i = 0; i < v->n && i < 16; i++) S.vattr[v->first + i] = v->st[i]; break; }
        case OP_BIND_VSTREAM: { const p_bind_vstream *v = (const p_bind_vstream *)a; for (int i = 0; i < v->n && v->first + i < 16; i++) S.vstream[v->first + i] = v->st[i]; break; }
        case OP_BIND_VBUF: case OP_BIND_VBUF1: { p_bind_vbuf tmp; const p_bind_vbuf *v = vbuf_rec(h.op, a, &tmp); for (int i = 0; i < v->n && v->first + i < 16; i++) S.vbuf[v->first + i] = v->r[i]; break; }   // VBUF1: the 24-byte binding of a game that sizes its heaps by GetCommandMemoryUsed (Skyrim)
        case OP_BIND_UBO: case OP_BIND_UBO_SMALL: {
            p_bind_buf tmp;
            p_bind_buf binding = *bind_buf_rec(h.op, a, &tmp);
            if ((unsigned)binding.stage >= 8 || (unsigned)binding.index >= 16) break;
            // NVN programs the hardware's constant-buffer size in 256-byte
            // units, rounded up. Fallout 4 binds 16 bytes and reads all 64
            // bytes of a model matrix. Replay still bounds reads to the pool.
            if (binding.size < 65536) binding.size = (binding.size + 255) & ~255ull;
            p_bind_buf *current = &S.ubo[binding.stage][binding.index];
            if (memcmp(current, &binding, sizeof binding)) {
                *current = binding;
                g_ubo_gen[binding.stage]++;
            }
            break;
        }
        case OP_BIND_SSBO: { const p_bind_buf *b = (const p_bind_buf *)a; if (b->stage >= 0 && b->stage < 8 && b->index >= 0 && b->index < 16 && memcmp(&S.ssbo[b->stage][b->index], b, sizeof *b)) { S.ssbo[b->stage][b->index] = *b; g_bind_gen[b->stage]++; } break; }
        case OP_BIND_TEX: case OP_BIND_SAMP: case OP_BIND_IMG: case OP_BIND_TEX1: bind_handles_rec(h.op, a); break;
        case OP_STENCIL: { const p_stencil *s = (const p_stencil *)a;
            for (int f = 0; f < 2; f++) if (s->face & (1 << f)) { if (s->which == 0) S.smask[f] = s->value_mask; else if (s->which == 1) S.swmask[f] = s->mask; else S.sref[f] = s->ref; }
            break; }
        case OP_POLY_OFFSET: S.pofs = *(const p_poly_offset *)a; break;
        case OP_BLEND_COLOR: memcpy(S.blendc, ((const p_blend_color *)a)->rgba, 16); break;
        case OP_ALPHA_REF: S.alpha_ref = ((const p_alpha_ref *)a)->ref; break;
        case OP_DEPTH_CLAMP: S.depth_clamp = ((const p_depth_clamp *)a)->on;
            if (g_x_tracepass == -2) VKLOG("--- depth clamp %d after pass %d", S.depth_clamp, g_sub_pass - 1);   // (listed with the passes, as dispatches are)
            break;
        case OP_RAST_DISCARD: S.rast_discard = ((const p_rast_discard *)a)->on; break;
        case OP_PATCH_SIZE: S.patch_size = ((const p_patch_size *)a)->n; break;
        case OP_PRIM_RESTART: S.prim_restart = ((const p_prim_restart *)a)->on; break;
        case OP_DRAW: { if (g_rc_skip) break; p_draw t;uint32_t count,stride;size_t bytes=indirect_span(p,0,&count,&stride);const p_draw *d=draw_rec(a,h.size,&t);draw(d,count,stride);pixel_history(0,d->ind?"indirect":"draw",(uint32_t)d->count);p+=bytes-h.size;break; }
        case OP_DRAW_IDX: {
            if (g_rc_skip) { if (g_index_batch_census) g_batch_prev.valid = 0; g_index_setup.ready = 0; break; }
            p_draw_idx tmp;
            uint32_t count, stride;
            size_t bytes = indirect_span(p, 1, &count, &stride);
            const p_draw_idx *d = draw_idx_rec(a, h.size, &tmp);
            if (g_index_batch_census) g_batch_prev.recorded = 0;
            draw_idx(d, count, stride);
            if (g_index_batch_census && !g_batch_prev.recorded) g_batch_prev.valid = 0;
            pixel_history(0, d->ind ? "indexed-indirect" : "indexed", (uint32_t)d->count);
            p += bytes - h.size;
            break;
        }
        case OP_DRAW_MESH: if (!g_rc_skip) { draw_mesh((const p_draw_mesh *)a); pixel_history(1,"mesh",((const p_draw_mesh*)a)->count); } break;
        case OP_TRACE_MESH_INDIRECT: if (!g_rc_skip) {vk_occ_unknown();trace_mesh_indirect((const p_trace_mesh_indirect *)a);}break;
        case OP_DRAW_MESH_INDIRECT: if (!g_rc_skip) { g_material_indirect_args=((const p_draw_mesh_indirect *)a)->args;draw_mesh_indirect((const p_draw_mesh_indirect *)a,p);g_material_indirect_args=0;pixel_history(1,"mesh-indirect",0); } break;
        case OP_DRAW_TEX: if(!g_rc_skip)vk_occ_unknown();draw_tex((const p_draw_tex *)a);break;
        case OP_DISPATCH: g_fb_epoch++; dispatch((const p_dispatch *)a); break;
        case OP_BARRIER: g_fb_epoch++;   // the pass ends at every barrier that orders work: kept across XC3's fragment- and primitive-order barriers (0x1 0x2 0x4) its characters drew torn in some frames
            if (g_x_listpasses) VKLOG("    barrier %#x", *(const int32_t *)a);
            if (!g_shbar_ends && barrier_keeps_pass(*(const int32_t *)a, S.pass_open, g_draw_wrote)) break;
            vk_end_pass(); vk_img_barrier_all(vk_cmd()); g_draw_wrote = 0; break;
        case OP_SET_TEX_POOL: case OP_SET_SAMP_POOL: {const dpool_t *pool=((const p_set_pool*)a)->pool;extern int nvn_dpool_base(const void*,int);
            if(h.op==OP_SET_TEX_POOL){S.tex_pool=pool;S.tex_base=pool?nvn_dpool_base(pool,1):0;}else{S.samp_pool=pool;S.samp_base=pool?nvn_dpool_base(pool,0):0;}break;}
        case OP_COPY_STRIDE: { const p_copy_stride *c = (const p_copy_stride *)a; if (c->image) S.image_stride = c->stride; else S.row_stride = c->stride; break; }
        case OP_COPY_B2T: g_fb_epoch++; copy_b2t((const p_copy_b2t *)a, 1); break;
        case OP_COPY_T2B: copy_b2t((const p_copy_b2t *)a, 0); break;
        case OP_COPY_T2T: g_fb_epoch++; copy_t2t((const p_copy_t2t *)a); break;
        case OP_DLSS: g_fb_epoch++; dlss((const p_dlss *)a); break;
        case OP_CLEAR_TEX: g_fb_epoch++; clear_tex((const p_clear_tex *)a); break;
        case OP_RENDER_COND: render_cond((const p_render_cond *)a); break;   // recorded only with the profile key render_cond (hle_nvn.c)
        case OP_TF_BIND: { const p_tf_bind *b = (const p_tf_bind *)a; if (b->index >= 0 && b->index < 4) g_tf[b->index] = *b; break; }
        case OP_TF_STATE: if (!V.has_xfb) VKRED_ONCE(80, "transform feedback: the device has none, its draws write nothing"); tf_state((const p_tf_state *)a); break;
        case OP_VP_SWIZZLE: { const p_vp_swizzle *b = (const p_vp_swizzle *)a; memcpy(S.vp_sw[b->first], b->sw, 4 * (size_t)b->n); break; }
        default: { static uint64_t seen; if (h.op < 64 && !(seen >> h.op & 1)) { seen |= 1ull << h.op; VKLOG("[RED] [vk] unknown record op %u", h.op); } break; }   // each op named once, not the first only: a new game then lists all the records it uses that this layer does not know
        }
        finish_sparse_storage();
        vk_gmem_finish();
        if (g_sparse_scratch_in_use) {
            vk_scratch_gpu_rewind();
            g_sparse_scratch_in_use = 0;
        }
        if (g_tex_frame >= sync_from &&
            (h.op == OP_DRAW || h.op == OP_DRAW_IDX || h.op == OP_DISPATCH ||
             h.op == OP_DRAW_MESH || h.op == OP_DRAW_MESH_INDIRECT || h.op == OP_DRAW_TEX ||
             h.op == OP_COPY_B2B || h.op == OP_COPY_B2T || h.op == OP_COPY_T2B ||
             h.op == OP_COPY_T2T || h.op == OP_CLEAR_TEX || h.op == OP_CLEAR_BUF)) {
            const vkshader_t *shader = S.sh[h.op == OP_DISPATCH ? 5 : 0];
            uint64_t key = shader ? shader->key : 0;
            uint64_t frag = h.op != OP_DISPATCH && S.sh[1] ? S.sh[1]->key : 0;
            VKLOG("replay sync %llu: present %llu op %u shaders %016llx/%016llx",
                (unsigned long long)++sync_seq, (unsigned long long)g_tex_frame, h.op,
                (unsigned long long)key, (unsigned long long)frag);
            vk_end_pass_land();
            vk_cmd_sync_host();
        }
        if (profile_start) {
            uint64_t elapsed = tick() - profile_start;
            g_op_time[h.op] += elapsed;
            if (elapsed > g_op_peak[h.op]) g_op_peak[h.op] = elapsed;
        }
        p += h.size;
    }
}
