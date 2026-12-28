"""Exercise the opted-in Ocarina upscaler selection without a Vulkan device."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


DM = Path(__file__).resolve().parents[1] / 'nxnative/dm'


class NpuUpscale(unittest.TestCase):
    @unittest.skipIf(os.name == 'nt', 'the harness is POSIX-only (setenv, unsetenv)')
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_mode_and_dispatch_guard(self):
        source = (DM / 'android/gfx_vk_exec.c').read_text()
        header = (DM / 'android/gfx_vk.h').read_text()
        bindings = header[header.index('enum { RK_SUPPORT'):
                          header.index('_Static_assert(sizeof(dmsv_bind)')]

        def function(signature):
            start = source.index(signature)
            return source[start:source.index('\n}', start) + 2]

        selection = source[source.index('enum oot_upscale_mode {'):
                           source.index('static int oot_upscale_requested(')]
        npu_source = (DM / 'android/gfx_vk_npu.inc').read_text()
        mode_start = npu_source.index('int vk_npu_mode_requested(')
        npu_mode = npu_source[mode_start:npu_source.index('\n}', mode_start) + 2]
        dispatch = source.index('    int requested = oot_upscale_requested(cs);')
        candidate = source[source.index('    int candidate =', dispatch):
                           source.index(';', source.index('    int candidate =', dispatch)) + 1]

        code = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VKLOG(...) ((void)0)
static uint64_t g_tex_frame;
static int g_mesh_trace_writers, g_mesh_dispatch_watch;
''' + bindings + r'''
typedef struct {
    uint64_t key, atlas_specs;
    uint32_t workgroup_spill;
    int raw_writer, nbind;
    const dmsv_bind *b;
} vkshader_t;
typedef struct { int32_t x, y, z; uint64_t caller, ind; } p_dispatch;
''' + selection + npu_mode + '\n' + function('static int oot_upscale_requested(') + '\n' + \
            function('static int oot_upscale_plan(') + '\n' + \
            function('static int oot_upscale_reflection(') + r'''

static int eligible(vkshader_t *cs, p_dispatch *d, int capture, int trace, int was_tracing) {
    int requested = oot_upscale_requested(cs);
''' + candidate + r'''
    return candidate;
}

int main(void) {
    const uint64_t key = UINT64_C(0x7c511cc23ff85d14);
    dmsv_bind bindings[] = {
        {.kind = RK_SUPPORT, .desc = RD_UBO, .binding = 0, .count = 1},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 1, .count = 1, .dim = 1, .reg = 0},
        {.kind = RK_IMG, .desc = RD_STORAGE, .binding = 2, .count = 1, .dim = 1, .reg = 1},
        {.kind = RK_SBUF, .desc = RD_SSBO, .binding = 3, .count = 1, .reg = 2},
        {.kind = RK_DRV, .desc = RD_UBO, .binding = 4, .count = 1, .reg = 24},
        {.kind = RK_DRV, .desc = RD_UBO, .binding = 5, .count = 1, .reg = 0},
    };
    vkshader_t shader = {.key = key, .nbind = 6, .b = bindings};
    p_dispatch grid = {.x = 43, .y = 24, .z = 1};
    assert(oot_upscale_reflection(&shader, &grid));

    unsetenv("DM_OOT_UPSCALE");
    unsetenv("DM_OOT_UPSCALE_FIRST");
    unsetenv("DM_OOT_UPSCALE_BLOCK");
    assert(!vk_npu_mode_requested());
    assert(oot_upscale_requested(&shader) == -1);
    assert(!eligible(&shader, &grid, 0, 0, 0));
    assert(!setenv("DM_OOT_UPSCALE", "", 1));
    assert(!vk_npu_mode_requested());
    assert(oot_upscale_requested(&shader) == -1);
    assert(!eligible(&shader, &grid, 0, 0, 0));
    assert(!setenv("DM_OOT_UPSCALE", "ndsr", 1));
    assert(!vk_npu_mode_requested());
    assert(oot_upscale_requested(&shader) == OOT_NDSR);
    assert(!eligible(&shader, &grid, 0, 0, 0));
    assert(!setenv("DM_OOT_UPSCALE", "unknown", 1));
    assert(!vk_npu_mode_requested());
    assert(oot_upscale_requested(&shader) == OOT_NDSR);
    assert(!eligible(&shader, &grid, 0, 0, 0));

    for (int mode = OOT_NPU; mode <= OOT_AUTO; mode++) {
        assert(!setenv("DM_OOT_UPSCALE", oot_upscale_names[mode], 1));
        assert(vk_npu_mode_requested() == (mode == OOT_NPU || mode == OOT_AUTO));
        assert(oot_upscale_requested(&shader) == mode);
        assert(eligible(&shader, &grid, 0, 0, 0));
        assert(!eligible(&shader, &grid, 1, 0, 0));
        assert(!eligible(&shader, &grid, 0, 1, 0));
        assert(!eligible(&shader, &grid, 0, 0, 1));
        g_mesh_trace_writers = 1;
        assert(!eligible(&shader, &grid, 0, 0, 0));
        g_mesh_trace_writers = 0;
        g_mesh_dispatch_watch = 1;
        assert(!eligible(&shader, &grid, 0, 0, 0));
        g_mesh_dispatch_watch = 0;
        shader.key = key + 1;
        assert(oot_upscale_requested(&shader) == -1);
        assert(!eligible(&shader, &grid, 0, 0, 0));
        shader.key = key;
    }

    int modes[3];
    assert(!setenv("DM_OOT_UPSCALE", "auto", 1));
    unsetenv("DM_OOT_UPSCALE_PREFER");
    assert(oot_upscale_plan(oot_upscale_requested(&shader), 1, modes) == 3);
    assert(modes[0] == OOT_FSR && modes[1] == OOT_NPU && modes[2] == OOT_NDSR);
    assert(!setenv("DM_OOT_UPSCALE_PREFER", "npu", 1));
    assert(oot_upscale_plan(oot_upscale_requested(&shader), 1, modes) == 3);
    assert(modes[0] == OOT_NPU && modes[1] == OOT_FSR && modes[2] == OOT_NDSR);
    g_tex_frame += 1234;
    assert(oot_upscale_plan(oot_upscale_requested(&shader), 1, modes) == 3);
    assert(modes[0] == OOT_NPU && modes[1] == OOT_FSR && modes[2] == OOT_NDSR);
    assert(!setenv("DM_OOT_UPSCALE_PREFER", "fsr", 1));
    assert(oot_upscale_plan(OOT_AUTO, 1, modes) == 3);
    assert(modes[0] == OOT_FSR && modes[1] == OOT_NPU && modes[2] == OOT_NDSR);
    assert(!setenv("DM_OOT_UPSCALE_PREFER", "unknown", 1));
    assert(oot_upscale_plan(OOT_AUTO, 1, modes) == 3);
    assert(modes[0] == OOT_FSR && modes[1] == OOT_NPU && modes[2] == OOT_NDSR);
    assert(oot_upscale_plan(OOT_AUTO, 0, modes) == 1 && modes[0] == OOT_NDSR);
    assert(oot_upscale_plan(OOT_NPU, 1, modes) == 2);
    assert(modes[0] == OOT_NPU && modes[1] == OOT_NDSR);
    assert(oot_upscale_plan(OOT_FSR, 1, modes) == 2);
    assert(modes[0] == OOT_FSR && modes[1] == OOT_NDSR);
    assert(oot_upscale_plan(OOT_NDSR, 1, modes) == 1 && modes[0] == OOT_NDSR);
    assert(oot_upscale_plan(-1, 0, modes) == 1 && modes[0] == OOT_NDSR);

    assert(!setenv("DM_OOT_UPSCALE", "cycle", 1));
    assert(vk_npu_mode_requested());
    const struct { uint64_t frame; int mode; } schedule[] = {
        {0, OOT_NDSR}, {4199, OOT_NDSR}, {4200, OOT_NDSR}, {4319, OOT_NDSR},
        {4320, OOT_NPU}, {4439, OOT_NPU}, {4440, OOT_FSR}, {4559, OOT_FSR},
        {4560, OOT_NDSR}, {4680, OOT_NPU}
    };
    for (unsigned i = 0; i < sizeof schedule / sizeof schedule[0]; i++) {
        g_tex_frame = schedule[i].frame;
        assert(oot_upscale_requested(&shader) == schedule[i].mode);
        assert(eligible(&shader, &grid, 0, 0, 0) == (schedule[i].mode != OOT_NDSR));
    }

    assert(!setenv("DM_OOT_UPSCALE_FIRST", "100", 1));
    assert(!setenv("DM_OOT_UPSCALE_BLOCK", "10", 1));
    g_tex_frame = 99;
    assert(oot_upscale_requested(&shader) == OOT_NDSR);
    g_tex_frame = 110;
    assert(oot_upscale_requested(&shader) == OOT_NPU);
    g_tex_frame = 120;
    assert(oot_upscale_requested(&shader) == OOT_FSR);
    g_tex_frame = 130;
    assert(oot_upscale_requested(&shader) == OOT_NDSR);
    assert(!setenv("DM_OOT_UPSCALE_BLOCK", "0", 1));
    g_tex_frame = 220;
    assert(oot_upscale_requested(&shader) == OOT_NPU);

    assert(!setenv("DM_OOT_UPSCALE", "npu", 1));
    grid.ind = 1;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    grid.ind = 0;
    grid.x = 44;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    grid.x = 43;
    grid.y = 25;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    grid.y = 24;
    grid.z = 2;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    grid.z = 1;

    shader.workgroup_spill = 1;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    shader.workgroup_spill = 0;
    shader.raw_writer = 1;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    shader.raw_writer = 0;
    shader.atlas_specs = 1;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    shader.atlas_specs = 0;

    dmsv_bind input = bindings[1], output = bindings[2];
    const dmsv_bind wrong_inputs[] = {
        {.kind = RK_IMG, .desc = RD_SAMPLED, .binding = 1, .count = 1, .dim = 1},
        {.kind = RK_TEX, .desc = RD_STORAGE, .binding = 1, .count = 1, .dim = 1},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 7, .count = 1, .dim = 1},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 1, .count = 2, .dim = 1},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 1, .count = 1, .dim = 2},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 1, .count = 1, .dim = 1, .flags = 1},
        {.kind = RK_TEX, .desc = RD_SAMPLED, .binding = 1, .count = 1, .dim = 1, .reg = 1},
    };
    for (unsigned i = 0; i < sizeof wrong_inputs / sizeof wrong_inputs[0]; i++) {
        bindings[1] = wrong_inputs[i];
        assert(!eligible(&shader, &grid, 0, 0, 0));
    }
    bindings[1] = input;
    bindings[2].kind = RK_TEX;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    bindings[2] = output;
    bindings[2].desc = RD_SAMPLED;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    bindings[2] = output;
    bindings[2].count = 2;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    bindings[2] = output;
    bindings[2].dim = 2;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    bindings[2] = output;
    bindings[2].flags = 1;
    assert(!eligible(&shader, &grid, 0, 0, 0));
    bindings[2] = output;
    assert(eligible(&shader, &grid, 0, 0, 0));
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-npu-upscale-') as temp:
            cfile, exe = Path(temp) / 'upscale.c', Path(temp) / 'upscale'
            cfile.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            str(cfile), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    @unittest.skipIf(os.name == 'nt', 'the harness is POSIX-only (setenv, unsetenv)')
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_backend_execution_and_fallback_order(self):
        source = (DM / 'android/gfx_vk_exec.c').read_text()
        selection = source[source.index('enum oot_upscale_mode {'):
                           source.index('static int oot_upscale_requested(')]
        plan = source.index('static int oot_upscale_plan(')
        plan = source[plan:source.index('\n}', plan) + 2]
        start = source.index('    static int fsr_disabled;', source.index('static void dispatch('))
        end = source.index('    oot_upscale_record(requested, actual, 0);', start)
        loop = source[start:end] + '    oot_upscale_record(requested, actual, 0);\n'
        code = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define VKLOG(...) ((void)0)
#define die(...) assert(0)
#define VK_NULL_HANDLE NULL
''' + selection + plan + r'''
typedef void *VkPipeline, *VkShaderModule, *VkCommandBuffer, *VkPipelineLayout;
typedef struct { uint64_t key; int raw_writer, cooperative; VkShaderModule mod; } vkshader_t;
static uint64_t g_num_um, g_num_im, g_num_atlas;
static int g_dispatch[3] = {43, 24, 1};
static int npu_ready, npu_ok, fsr_ready, fsr_ok;
static int recorded, recorded_mode, gpu_dispatches, npu_runs, timestamps, crumbs;
static char attempts[8];
static int nattempts;
static VkCommandBuffer current_cb = (void *)4;
static vkshader_t shader = {.key = 42, .mod = (void *)2};

static void attempt(char marker) {
    assert(nattempts < 7);
    attempts[nattempts++] = marker;
    attempts[nattempts] = 0;
}
static int vk_gmem_coherent(void) { return 0; }
static uint64_t tick(void) { return 0; }
static VkCommandBuffer vk_cmd(void) { return current_cb; }
static int npu_init_bridge(void) { attempt('n'); return npu_ready; }
static int vk_npu_dispatch(void *input, void *output) {
    assert(input && output);
    npu_runs++;
    current_cb = (void *)5;  // bridge submitted and resumed recording
    return npu_ok;
}
static void vk_compute_ts(int end, uint64_t key, int x, int y, int z) {
    assert(key == shader.key && x == 43 && y == 24 && z == 1);
    assert(end == (timestamps % 2));
    timestamps++;
}
static void crumb_mark(uint64_t key, const int *grid, int indirect) {
    assert(key == shader.key && grid == g_dispatch && !indirect);
    crumbs++;
}
static void oot_upscale_record(int requested, int actual, uint64_t elapsed) {
    (void)elapsed;
    assert(requested >= OOT_NDSR && requested <= OOT_AUTO);
    assert(actual >= OOT_NDSR && actual <= OOT_FSR);
    recorded++; recorded_mode = actual;
}
static VkShaderModule vk_shader_module(vkshader_t *s, ...) {
    attempt('f');
    return fsr_ready ? (void *)3 : s->mod;
}
static VkPipeline dispatch_pipeline(vkshader_t *cs, VkPipelineLayout layout, uint64_t ck[6], VkShaderModule alternative) {
    (void)layout;
    assert(cs == &shader && ck[0] == cs->key);
    assert(ck[5] == (alternative != NULL));
    if (alternative) return fsr_ok ? (void *)6 : (void *)1;
    attempt('o');
    return (void *)7;
}

static void run_dispatch(vkshader_t *cs, int requested, int valid) {
    VkCommandBuffer cb = vk_cmd();
    VkPipelineLayout layout = NULL;
    struct { void *view[2]; } images = {{(void *)8, (void *)9}};
    int capture = 0;
    VkPipeline scoped = NULL;
''' + loop + r'''
    // Only the actual GPU path reaches the ordinary dispatch below the loop.
    assert(cb == vk_cmd());
    assert(p == (recorded_mode == OOT_FSR ? (void *)6 : (void *)7));
    gpu_dispatches++;
}

int main(int argc, char **argv) {
    const struct {
        int requested, valid, prefer_npu, npu_ready, npu_ok, fsr_ready, fsr_ok;
        const char *attempts;
        int actual, npu_runs;
    } cases[] = {
        {OOT_AUTO, 1, 0, 1, 1, 1, 1, "f", OOT_FSR, 0},
        {OOT_AUTO, 1, 0, 1, 1, 0, 0, "fn", OOT_NPU, 1},
        {OOT_AUTO, 1, 0, 1, 1, 1, 0, "fn", OOT_NPU, 1},
        {OOT_AUTO, 1, 0, 1, 0, 1, 0, "fno", OOT_NDSR, 1},
        {OOT_AUTO, 1, 1, 1, 1, 1, 1, "n", OOT_NPU, 1},
        {OOT_AUTO, 1, 1, 0, 0, 1, 1, "nf", OOT_FSR, 0},
        {OOT_AUTO, 1, 1, 1, 0, 1, 1, "nf", OOT_FSR, 1},
        {OOT_AUTO, 1, 1, 1, 0, 1, 0, "nfo", OOT_NDSR, 1},
        {OOT_AUTO, 0, 1, 1, 1, 1, 1, "o", OOT_NDSR, 0},
        {OOT_NPU, 1, 0, 1, 0, 1, 1, "no", OOT_NDSR, 1},
        {OOT_FSR, 1, 1, 1, 1, 1, 0, "fo", OOT_NDSR, 0},
        {OOT_NDSR, 0, 1, 1, 1, 1, 1, "o", OOT_NDSR, 0},
    };
    assert(argc == 2);
    unsigned i = (unsigned)atoi(argv[1]);
    assert(i < sizeof cases / sizeof cases[0]);
    assert(!strcmp(oot_upscale_names[OOT_AUTO], "auto"));
    assert(!setenv("DM_OOT_UPSCALE_PREFER", cases[i].prefer_npu ? "npu" : "fsr", 1));
    npu_ready = cases[i].npu_ready;
    npu_ok = cases[i].npu_ok;
    fsr_ready = cases[i].fsr_ready;
    fsr_ok = cases[i].fsr_ok;
    run_dispatch(&shader, cases[i].requested, cases[i].valid);
    assert(!strcmp(attempts, cases[i].attempts));
    assert(recorded == 1 && recorded_mode == cases[i].actual);
    assert(npu_runs == cases[i].npu_runs && timestamps == npu_runs * 2);
    assert(gpu_dispatches + crumbs == 1);
    assert(crumbs == (recorded_mode == OOT_NPU));
    // Auto disables a missing or refused FSR for subsequent frames, avoiding
    // repeated attempts that might change the reconstructed image mid-scene.
    if (i == 1 || i == 2) {
        nattempts = 0; attempts[0] = 0;
        fsr_ready = fsr_ok = 1;
        run_dispatch(&shader, OOT_AUTO, 1);
        assert(!strcmp(attempts, "n"));
        assert(recorded == 2 && recorded_mode == OOT_NPU && crumbs == 2);
    }
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-npu-fallback-') as temp:
            cfile, exe = Path(temp) / 'fallback.c', Path(temp) / 'fallback'
            cfile.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            str(cfile), '-o', str(exe)], check=True)
            for case in range(12):
                subprocess.run([str(exe), str(case)], check=True)

    @unittest.skipIf(os.name == 'nt', 'the harness is POSIX-only (setenv, unsetenv)')
    @unittest.skipUnless(shutil.which('cc'), 'a host C compiler is required')
    def test_scoped_compute_selection_and_guards(self):
        source = (DM / 'android/gfx_vk_exec.c').read_text()
        keys = source[source.index('static unsigned spv_alt_keys('):
                      source.index('static void x_read(')]
        scoped = source[source.index('static int spv_alt_cs_report_once('):
                        source.index('static void dispatch(')]
        code = r'''
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define VK_NULL_HANDLE NULL
static void VKLOG(const char *format, ...) { (void)format; }
typedef void *VkPipeline, *VkShaderModule, *VkPipelineLayout;
typedef struct {
    uint64_t key, atlas_specs;
    uint32_t workgroup_spill;
    int raw_writer;
    VkShaderModule mod;
} vkshader_t;
static uint64_t g_spv_alt_cs[8], g_num_um, g_num_im, g_num_atlas, g_tex_frame;
static unsigned g_spv_alt_cs_count, g_spv_alt_cs_reported[8], g_feedback_used;
static unsigned module_calls, pipeline_calls;
static VkShaderModule loaded;
static VkPipeline compiled;
static VkShaderModule vk_shader_module(vkshader_t *s, ...) {
    module_calls++;
    (void)s;
    return loaded;
}
static VkPipeline dispatch_pipeline(vkshader_t *cs, VkPipelineLayout layout, uint64_t ck[6], VkShaderModule alt) {
    (void)layout;
    assert(alt && ck[0] == cs->key && !ck[1] && !ck[2] && !ck[3] && !ck[4] && ck[5] == 2);
    pipeline_calls++;
    return compiled;
}
''' + keys + scoped + r'''
int main(void) {
    vkshader_t shader = {.key = 0x42, .mod = (void *)2};
    loaded = (void *)3;
    compiled = (void *)4;
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0));
    assert(!module_calls && !pipeline_calls);
    assert(!setenv("DM_VK_SPV_ALT_CS", "43,44,45,46,47,48,49,42,50", 1));
    spv_alt_cs_read();
    assert(g_spv_alt_cs_count == 8 && g_spv_alt_cs[7] == shader.key);
    assert(scoped_compute_pipeline(&shader, NULL, -1, 0, 0) == compiled);
    assert(module_calls == 1 && pipeline_calls == 1 && g_spv_alt_cs_reported[7] == 8);
    spv_alt_cs_read();
    assert(g_spv_alt_cs_reported[7] == 8);
    assert(!setenv("DM_VK_SPV_ALT_CS", "42", 1));
    spv_alt_cs_read();
    assert(g_spv_alt_cs_count == 1 && !g_spv_alt_cs_reported[0]);
    assert(!scoped_compute_pipeline(&shader, NULL, 0, 0, 0));
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 1, 0));
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 1));
    g_num_um = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); g_num_um = 0;
    g_num_im = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); g_num_im = 0;
    g_num_atlas = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); g_num_atlas = 0;
    g_feedback_used = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); g_feedback_used = 0;
    shader.atlas_specs = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); shader.atlas_specs = 0;
    shader.workgroup_spill = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); shader.workgroup_spill = 0;
    shader.raw_writer = 1; assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0)); shader.raw_writer = 0;
    assert(module_calls == 1 && pipeline_calls == 1 && g_spv_alt_cs_reported[0] == 1);
    loaded = shader.mod;
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0));
    assert(module_calls == 2 && pipeline_calls == 1 && g_spv_alt_cs_reported[0] == 3);
    loaded = (void *)3; compiled = (void *)1;
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0));
    assert(module_calls == 3 && pipeline_calls == 2 && g_spv_alt_cs_reported[0] == 7);
    assert(!setenv("DM_VK_SPV_ALT_CS", "7c511cc23ff85d14", 1));
    spv_alt_cs_read(); shader.key = UINT64_C(0x7c511cc23ff85d14);
    assert(!scoped_compute_pipeline(&shader, NULL, -1, 0, 0));
    assert(module_calls == 3 && pipeline_calls == 2);
    assert(!setenv("DM_VK_SPV_ALT_CS", "0", 1));
    spv_alt_cs_read();
    assert(!g_spv_alt_cs_count && !g_spv_alt_cs_reported[0]);
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='vk-scoped-compute-') as temp:
            cfile, exe = Path(temp) / 'scope.c', Path(temp) / 'scope'
            cfile.write_text(code)
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            str(cfile), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    unittest.main()
