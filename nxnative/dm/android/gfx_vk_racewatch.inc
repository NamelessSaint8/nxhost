// DM_VK_X_RACEWATCH=1 (live, a measurement): what a draw reads from the game's memory in place (constant buffers no shadow covers, storage buffers, the start of
// each vertex stream, index data) is hashed when the draw is replayed and again when the GPU has finished its submission. A difference is memory rewritten while
// the GPU could still read it, which a tile renderer may read twice (binning, then rendering). Every 20,000 ranges the log says how many changed, by kind and by
// stage and register, with the first 24 cases (vertex shader, address, size, present), and how many had changed
// already when the submission was committed (written while the game's submit call was still being replayed). Up to 16 KB of a range is hashed; a range whose pool has gone is left out.
// The completion thread checks before it publishes the fence, so no game thread waiting on that fence has been let go yet. Ocarina of Time (TB323FU, six
// slots, 2026-11-23): 1.8% of constant and 1.7% of storage ranges changed, nine in ten of them before the commit; no vertex stream or index data did.
// DM_VK_X_RACEWATCH=2: who wrote. The whole pages inside a range of 8 KB or more are set read-only as it is recorded (the dirty-page tracker, nvn_dirty.c), so
// a CPU write faults and is stamped while a GPU write is not: a changed range then says "a CPU write hit its pages" or not, and whether a GPU write the host
// knows of was pending when it was recorded. A fifth kind too: each word the replay itself reads on the CPU to choose a texture (gfx_vk_texture_expr.inc),
// with its page; one that changes before the GPU has finished chose the texture from other bytes than the draw's constants hold when the GPU reads them.
// A buffer copy the host replays stamps the pages as a CPU write does, so each case also says what the host knew: a GPU write pending at the read, one queued
// by the commit, and whether the submission's own GPU work wrote at or near the range (its list merges writes within 64 KB). A CPU write with none of the
// three is a thread of the game.
// shortcut: page granularity, a write to another part of the page counts; narrow it with a copy of the bytes if a case needs it
static int g_x_racewatch;
uint64_t nvn_dirty_now(void); void nvn_dirty_protect(const void *addr, size_t len); int nvn_dirty_since(const void *addr, size_t len, uint64_t stamp); int nvn_dirty_tracked(const void *addr, size_t len);
enum { RW_N = 1 << 16, RW_CAP = 16384, RW_KINDS = 5, RW_WORD = 4 };
typedef struct { uint64_t a, h, fence, vs, stamp; uint32_t n, frame; uint8_t kind, st, reg, early, pend; } rw_rec;   // early: changed before its submission was committed; stamp: its pages are watched for CPU writes (0: not); pend: a known GPU write was pending
static uint64_t rw_pages(const rw_rec *r, uint64_t *lo) {   // the pages watched for a record: the word's page, or the whole pages inside a range
    uint64_t hi; if (r->kind == RW_WORD) { *lo = r->a & ~4095ull; hi = *lo + 4096; } else { *lo = (r->a + 4095) & ~4095ull; hi = (r->a + r->n) & ~4095ull; }
    return hi > *lo ? hi - *lo : 0;
}
static rw_rec g_rw[RW_N]; static uint32_t g_rw_head, g_rw_open, g_rw_tail;   // ring: [tail, open) committed, [open, head) the submission being replayed
static pthread_mutex_t g_rw_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_rw_checked[RW_KINDS], g_rw_changed[RW_KINDS], g_rw_early[RW_KINDS], g_rw_cpu[RW_KINDS][2], g_rw_game[RW_KINDS], g_rw_reg[RW_KINDS][8][17][2], g_rw_lost, g_rw_gone, g_rw_batch = 1; static int g_rw_cases;   // g_rw_cpu: changed and watched, [1] a CPU write hit its pages
static const char *const g_rw_kind[RW_KINDS] = {"constant buffer", "storage buffer", "vertex stream", "index data", "word read by the replay"};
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
    rw_rec rec = {a, 0, 0, S.sh[0] ? S.sh[0]->key : 0, 0, (uint32_t)n, (uint32_t)g_tex_frame, (uint8_t)kind, (uint8_t)(st & 7), (uint8_t)(reg < 0 || reg > 16 ? 16 : reg)};
    uint64_t lo, len = g_x_racewatch >= 2 && (n >= 8192 || kind == RW_WORD) ? rw_pages(&rec, &lo) : 0;
    if (len && nvn_dirty_tracked((const void *)(uintptr_t)lo, len)) { rec.stamp = nvn_dirty_now(); nvn_dirty_protect((const void *)(uintptr_t)lo, len); rec.pend = (uint8_t)vk_gpu_pending(a, n); }   // the stamp before the protection and the read
    rec.h = rw_hash((const uint8_t *)(uintptr_t)a, n);
    pthread_mutex_lock(&g_rw_mu);
    if (g_rw_head - g_rw_tail >= RW_N) g_rw_lost++;
    else g_rw[g_rw_head++ % RW_N] = rec;
    pthread_mutex_unlock(&g_rw_mu);
}
void vk_racewatch_commit(uint64_t fence) {   // the submission is committed: its ranges wait for this fence
    if (g_rw_open == g_rw_head) return;
    pthread_mutex_lock(&g_rw_mu);
    int vk_sub_gpu_wrote_any(uint64_t a, uint64_t n);
    for (uint32_t i = g_rw_open; i != g_rw_head; i++) { rw_rec *r = &g_rw[i % RW_N]; r->fence = fence;   // changed already: written while the submit call was replaying
        if (r->stamp) r->pend |= (vk_gpu_pending(r->a, r->n) ? 2 : 0) | (vk_sub_gpu_wrote_any(r->a, r->n) ? 4 : 0);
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
            uint64_t lo, len = r->stamp ? rw_pages(r, &lo) : 0; int cpu = len ? nvn_dirty_since((const void *)(uintptr_t)lo, len, r->stamp) : -1; if (cpu >= 0) g_rw_cpu[r->kind][cpu]++; if (cpu > 0 && !r->pend) g_rw_game[r->kind]++;
            if (g_rw_cases < 24) { g_rw_cases++; VKLOG("race watch: %s stage %d register %d at %#llx +%u changed %s (vertex shader %016llx, present %u, now %llu)%s%s%s%s",
                g_rw_kind[r->kind], r->st, r->reg, (unsigned long long)r->a, r->n, r->early ? "while its submit call was replaying" : "after the commit, before the GPU finished", (unsigned long long)r->vs, r->frame, (unsigned long long)g_tex_frame,
                cpu < 0 ? "" : cpu ? "; a CPU write hit its pages" : "; no CPU write hit its pages", r->pend & 1 ? "; a known GPU write was pending at the read" : "",
                r->pend & 2 ? "; a GPU write was queued over it by the commit" : "", r->pend & 4 ? "; the submission's own GPU work wrote at or near it" : ""); } }
        uint64_t all = 0; for (int k = 0; k < RW_KINDS; k++) all += g_rw_checked[k];
        if (all % 20000 == 0) {
            char b[2400]; int o = 0;
            for (int k = 0; k < RW_KINDS && o < (int)sizeof b - 200; k++) o += snprintf(b + o, sizeof b - (size_t)o, " %s %llu of %llu (%llu before the commit; CPU write %llu, of them with no GPU write known %llu, none %llu);", g_rw_kind[k], (unsigned long long)g_rw_changed[k], (unsigned long long)g_rw_checked[k], (unsigned long long)g_rw_early[k], (unsigned long long)g_rw_cpu[k][1], (unsigned long long)g_rw_game[k], (unsigned long long)g_rw_cpu[k][0]);
            for (int k = 0; k < 2; k++) for (int st = 0; st < 8; st++) for (int reg = 0; reg < 17; reg++) if (g_rw_reg[k][st][reg][1] && o < (int)sizeof b - 80)
                o += snprintf(b + o, sizeof b - (size_t)o, " %s stage %d register %d: %llu of %llu;", k ? "storage" : "constant", st, reg, (unsigned long long)g_rw_reg[k][st][reg][1], (unsigned long long)g_rw_reg[k][st][reg][0]);
            VKLOG("race watch, ranges changed while in flight:%s not recorded %llu (ring full), pool gone %llu", b, (unsigned long long)g_rw_lost, (unsigned long long)g_rw_gone);
        }
    }
    pthread_mutex_unlock(&g_rw_mu);
}
