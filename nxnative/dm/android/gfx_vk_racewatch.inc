// DM_VK_X_RACEWATCH=1 (live, a measurement): what a draw reads from the game's memory in place (constant buffers no shadow covers, storage buffers, the start of
// each vertex stream, index data) is hashed when the draw is replayed and again when the GPU has finished its submission. A difference is memory rewritten while
// the GPU could still read it, which a tile renderer may read twice (binning, then rendering). Every 20,000 ranges the log says how many changed, by kind and by
// stage and register, with the first 24 cases (vertex shader, address, size, present), and how many had changed
// already when the submission was committed (written while the game's submit call was still being replayed). Up to 16 KB of a range is hashed; a range whose pool has gone is left out.
// The completion thread checks before it publishes the fence, so no game thread waiting on that fence has been let go yet. Ocarina of Time (TB323FU, six
// slots, 2026-11-23): 1.8% of constant and 1.7% of storage ranges changed, nine in ten of them before the commit; no vertex stream or index data did.
static int g_x_racewatch;
enum { RW_N = 1 << 16, RW_CAP = 16384 };
typedef struct { uint64_t a, h, fence, vs; uint32_t n, frame; uint8_t kind, st, reg, early; } rw_rec;   // early: changed before its submission was committed
static rw_rec g_rw[RW_N]; static uint32_t g_rw_head, g_rw_open, g_rw_tail;   // ring: [tail, open) committed, [open, head) the submission being replayed
static pthread_mutex_t g_rw_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_rw_checked[4], g_rw_changed[4], g_rw_early[4], g_rw_reg[4][8][17][2], g_rw_lost, g_rw_gone, g_rw_batch = 1; static int g_rw_cases;
static const char *const g_rw_kind[4] = {"constant buffer", "storage buffer", "vertex stream", "index data"};
static uint64_t rw_hash(const uint8_t *b, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    for (; n >= 8; b += 8, n -= 8) { uint64_t w; memcpy(&w, b, 8); h = (h ^ w) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    while (n--) h = (h ^ *b++) * 0x100000001b3ull;
    return h;
}
static void rw_note(int kind, int st, int reg, uint64_t a, uint64_t n) {
    if (!g_x_racewatch || !a || !n) return;
    if (n > RW_CAP) n = RW_CAP;
    static struct { uint64_t a, batch; uint32_t n; uint8_t kind; } seen[4096];   // one record per range and submission
    unsigned k = (unsigned)((a ^ n * 0x9E3779B97F4A7C15ull) >> 5) % 4096;
    if (seen[k].a == a && seen[k].n == n && seen[k].kind == kind && seen[k].batch == g_rw_batch) return;
    if (!vk_pool_of(a, n)) return;
    seen[k].a = a; seen[k].n = (uint32_t)n; seen[k].kind = (uint8_t)kind; seen[k].batch = g_rw_batch;
    uint64_t h = rw_hash((const uint8_t *)(uintptr_t)a, n);
    pthread_mutex_lock(&g_rw_mu);
    if (g_rw_head - g_rw_tail >= RW_N) g_rw_lost++;
    else g_rw[g_rw_head++ % RW_N] = (rw_rec){a, h, 0, S.sh[0] ? S.sh[0]->key : 0, (uint32_t)n, (uint32_t)g_tex_frame, (uint8_t)kind, (uint8_t)(st & 7), (uint8_t)(reg < 0 || reg > 16 ? 16 : reg)};
    pthread_mutex_unlock(&g_rw_mu);
}
void vk_racewatch_commit(uint64_t fence) {   // the submission is committed: its ranges wait for this fence
    if (g_rw_open == g_rw_head) return;
    pthread_mutex_lock(&g_rw_mu);
    for (uint32_t i = g_rw_open; i != g_rw_head; i++) { rw_rec *r = &g_rw[i % RW_N]; r->fence = fence;   // changed already: written while the submit call was replaying
        r->early = vk_pool_of(r->a, r->n) && rw_hash((const uint8_t *)(uintptr_t)r->a, r->n) != r->h; }
    g_rw_open = g_rw_head; g_rw_batch++;
    pthread_mutex_unlock(&g_rw_mu);
}
void vk_racewatch_done(uint64_t fence) {   // the completion thread: the GPU has finished this fence's work
    if (g_rw_tail == g_rw_open) return;
    pthread_mutex_lock(&g_rw_mu);
    while (g_rw_tail != g_rw_open && g_rw[g_rw_tail % RW_N].fence <= fence) {
        rw_rec *r = &g_rw[g_rw_tail++ % RW_N];
        if (!vk_pool_of(r->a, r->n)) { g_rw_gone++; continue; }
        int changed = r->early || rw_hash((const uint8_t *)(uintptr_t)r->a, r->n) != r->h; if (r->early) g_rw_early[r->kind]++;
        g_rw_checked[r->kind]++; g_rw_reg[r->kind][r->st][r->reg][0]++;
        if (changed) { g_rw_changed[r->kind]++; g_rw_reg[r->kind][r->st][r->reg][1]++;
            if (g_rw_cases < 24) { g_rw_cases++; VKLOG("race watch: %s stage %d register %d at %#llx +%u changed %s (vertex shader %016llx, present %u, now %llu)",
                g_rw_kind[r->kind], r->st, r->reg, (unsigned long long)r->a, r->n, r->early ? "while its submit call was replaying" : "after the commit, before the GPU finished", (unsigned long long)r->vs, r->frame, (unsigned long long)g_tex_frame); } }
        uint64_t all = g_rw_checked[0] + g_rw_checked[1] + g_rw_checked[2] + g_rw_checked[3];
        if (all % 20000 == 0) {
            char b[1500]; int o = 0;
            for (int k = 0; k < 4; k++) o += snprintf(b + o, sizeof b - (size_t)o, " %s %llu of %llu (%llu of them before the submission was committed);", g_rw_kind[k], (unsigned long long)g_rw_changed[k], (unsigned long long)g_rw_checked[k], (unsigned long long)g_rw_early[k]);
            for (int k = 0; k < 2; k++) for (int st = 0; st < 8; st++) for (int reg = 0; reg < 17; reg++) if (g_rw_reg[k][st][reg][1] && o < (int)sizeof b - 80)
                o += snprintf(b + o, sizeof b - (size_t)o, " %s stage %d register %d: %llu of %llu;", k ? "storage" : "constant", st, reg, (unsigned long long)g_rw_reg[k][st][reg][1], (unsigned long long)g_rw_reg[k][st][reg][0]);
            VKLOG("race watch, ranges changed while in flight:%s not recorded %llu (ring full), pool gone %llu", b, (unsigned long long)g_rw_lost, (unsigned long long)g_rw_gone);
        }
    }
    pthread_mutex_unlock(&g_rw_mu);
}
