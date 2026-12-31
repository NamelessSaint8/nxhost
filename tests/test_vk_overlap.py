"""Parts of the Vulkan backend that let the CPU and the GPU work on two pictures at once, compiled from the real source with the host cc."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ANDROID = Path(__file__).resolve().parents[1] / 'engine/android'
HEAD = '#include <assert.h>\n#include <pthread.h>\n#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n'


def cut(name, first, last):
    """The source from `first` up to the line end behind the next `last`."""
    src = (ANDROID / name).read_text(encoding='utf-8')
    a = src.index(first)
    return src[a:src.index(last, a) + len(last)] + '\n'


@unittest.skipIf(os.name == 'nt' or not shutil.which('cc'), 'a POSIX host C compiler is required')
class Overlap(unittest.TestCase):
    def run_c(self, code):
        with tempfile.TemporaryDirectory() as d:
            c, exe = Path(d) / 't.c', Path(d) / 't'
            c.write_text(HEAD + code, encoding='utf-8')
            subprocess.run(['cc', '-std=gnu11', '-O1', '-pthread', '-fsanitize=address,undefined', str(c), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_write_list_matches_a_byte_map(self):
        # One submission's list held 1,024 ranges for all of them once: past that every range counted as pending and nothing got its copy
        lists = cut('gfx_vk_core.c', 'typedef struct { uint64_t lo, hi; } gw_range;', 's->n += 1 - (j - i); return 1;\n}')
        self.run_c('#define die(m) abort()\nenum { MAX_SUBMISSION_SLOTS = 24 };\n' + lists + r'''
int main(void) {
    static uint8_t bit[40][4096]; srand(7);
    for (uint64_t f = 1; f <= 4000; f++) {
        uint8_t *b = bit[f % 40]; memset(b, 0, 4096); int k = (int)(f % 25);
        for (int i = 0; i < 60; i++) {
            uint64_t a = rand() % 4000, n = 1 + rand() % (i & 1 ? 8 : 90); int full = 1, any = 0;
            for (uint64_t x = a; x < a + n; x++) full &= b[x];
            assert(gws_add(f, a, n) == !full); memset(b + a, 1, n);
            for (int j = 1; j < g_gws[k].n; j++) assert(g_gws[k].r[j - 1].hi < g_gws[k].r[j].lo);
            uint64_t q = rand() % 4000, m = 1 + rand() % 40; for (uint64_t x = q; x < q + m; x++) any |= b[x];
            assert(gws_hit(k, q, m) == any);
        }
    }
    for (uint64_t i = 0; i < 5000; i++) assert(gws_add(5000, i * 16, 8));   // more ranges than the old list held
    assert(gws_hit(0, 4999 * 16, 1) && !gws_hit(0, 4999 * 16 + 8, 8));
    for (int k = 0; k < 25; k++) free(g_gws[k].r);
    return 0;
}
''')

    def test_timestamps_wait_for_their_picture(self):
        held = cut('gfx_vk_core.c', 'static struct { uint64_t fence, addr, rec[2]; } g_held[512];', 'pthread_mutex_unlock(&g_held_mu); return held;\n}')
        self.run_c(held + r'''
int main(void) {
    static uint64_t mem[2][2]; const uint64_t rec[2] = {1, 2};
    assert(!hold_timestamp(1, (uint64_t)mem[0], rec));   // off: the caller writes it itself
    mtl_hold_timestamps(1, 0);
    assert(hold_timestamp(1, (uint64_t)mem[0], rec) && hold_timestamp(2, (uint64_t)mem[1], rec) && !mem[0][1] && !mem[1][1]);
    mtl_hold_timestamps(1, 1); assert(mem[0][1] == 2 && !mem[1][1]);
    mtl_hold_timestamps(0, ~0ull); assert(mem[1][1] == 2 && !hold_timestamp(3, (uint64_t)mem[0], rec));
    memset(mem, 0, sizeof mem); mtl_hold_timestamps(1, 3);
    assert(hold_timestamp(4, (uint64_t)mem[0], rec) && hold_timestamp(4, (uint64_t)mem[1], rec));
    mtl_held_timestamps_in((uint64_t)mem[1], 16); assert(mem[1][1] == 2 && !mem[0][1]);   // the memory of one goes away
    assert(!hold_timestamp(100, (uint64_t)mem[1], rec) && mem[0][1] == 2);   // nobody waited for a long time: all delivered, no longer kept
    return 0;
}
''')

    def test_a_draws_writes_are_noted_before_its_first_set(self):
        # Stage 0 (mesh) reads the table that stage 2 (task) of the same draw writes: noted too late, stage 0 is given a copy from before the write
        draw = cut('gfx_vk_exec.c', '    // DM_VK_UBO_SNAP=2: note what any stage', 'NULL, NULL);')
        self.run_c(r'''
enum { RK_CBUF = 1, RK_SBUF = 4 };
typedef struct { uint8_t kind, flags; int16_t reg; } dmsv_bind;
typedef struct { int set, nbind; dmsv_bind b[4]; } shader;
static struct { struct { uint64_t addr, size; } ssbo[8][16]; } S;
static int g_snap_proven; static uint64_t wrote[8]; static int nw, at_set[3], nset;
void vk_gpu_wrote(uint64_t a, uint64_t n) { assert(n == 64); wrote[nw++] = a; }
static int stage_set(int st, const shader *s, void *d, void *x, void *y) { (void)st; (void)s; (void)d; (void)x; (void)y; at_set[nset++] = nw; return 1; }
static void draw(const shader *const *draw_sh, int discard) {
    const int stage_count = 3, gst[3] = {7, 1, 6}; struct { int raster_discard; } k = {discard}; int sets[3], dofs[3][1]; nw = nset = 0;
''' + draw + r'''    }
}
int main(void) {
    for (int st = 0; st < 8; st++) for (int r = 0; r < 16; r++) { S.ssbo[st][r].addr = 0x1000 * st + 0x100 * r + 0x100; S.ssbo[st][r].size = 64; }
    S.ssbo[6][3].addr = 0;
    const shader mesh = {0, 1, {{RK_SBUF, 64, 2}}}, pixel = {1, 1, {{RK_SBUF, 0, 5}}};   // 64: proven read-only
    const shader task = {2, 4, {{RK_SBUF, 0, 1}, {RK_SBUF, 64, 2}, {RK_CBUF, 0, 4}, {RK_SBUF, 0, 3}}};   // register 3: nothing bound
    const shader *sh[3] = {&mesh, &pixel, &task};
    g_snap_proven = 1; draw(sh, 0); assert(nset == 3 && at_set[0] == 2 && nw == 2 && wrote[0] == 0x1600 && wrote[1] == 0x6200);
    draw(sh, 1); assert(nset == 2 && at_set[0] == 1 && nw == 1 && wrote[0] == 0x6200);   // no pixel stage
    g_snap_proven = 0; draw(sh, 0); assert(nset == 3 && !nw);
    return 0;
}
''')

    def test_tile_digest_sees_every_byte_and_its_place(self):
        digest = cut('gfx_vk_atlas.c', 'static void tile_digest_block(', 'memcpy(out,h,32);\n}')
        self.run_c(digest + r'''
int main(void) {
    static uint8_t p[4100]; uint8_t a[32], b[32]; for (int i = 0; i < 4100; i++) p[i] = (uint8_t)(i * 7);
    tile_digest(p, sizeof p, a);
    for (int i = 0; i < 4100; i++) { p[i] ^= 1 << (i & 7); tile_digest(p, sizeof p, b); assert(memcmp(a, b, 32)); p[i] ^= 1 << (i & 7); }
    tile_digest(p, sizeof p, b); assert(!memcmp(a, b, 32));
    uint8_t t[64]; memcpy(t, p, 64); memcpy(p, p + 64, 64); memcpy(p + 64, t, 64); tile_digest(p, sizeof p, b); assert(memcmp(a, b, 32));   // two blocks changed places
    memset(p, 0, sizeof p); tile_digest(p, 64, a); tile_digest(p, 128, b); assert(memcmp(a, b, 32));   // the length counts too
    return 0;
}
''')


if __name__ == '__main__':
    unittest.main()
