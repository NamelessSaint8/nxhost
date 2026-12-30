// DM_VK_BIG_SNAP=1 (live): versions of the large tables (over vk_mem_snap's limit) the game rewrites a few pages of. Mario Kart World keeps two copies of a 17 MB object
// table and rewrites six pages of the older one once its sync says the GPU is done with it. DM_NVN_SYNC_LAG lets that wait return one picture early, so the GPU can read
// entries of the next picture (the only range a CPU write hit in flight). A draw gets a version no write reaches,
// refreshed page by page (nvn_dirty). A table stays in place until its first CPU write, and for good once the GPU writes it.
enum { BIG_SLOTS = 16, BIG_VERSIONS = 6, BIG_PAGE = 4096 };
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; uint64_t stamp, used; } big_ver;
static struct { uint64_t a, n, pool, sub, ubd, stamp; int gpu, live, cur, nv; const void *span; big_ver v[BIG_VERSIONS]; } g_big[BIG_SLOTS]; static int g_nbig;
int g_big_snap; static uint64_t g_big_ns, g_big_pages, g_big_full, g_big_new, g_big_none;
static void big_wrote(uint64_t a, uint64_t n) {   // a GPU write: its bytes reach memory without a page fault
    for (int i = 0; i < g_nbig; i++) if (!g_big[i].gpu && g_big[i].a < a + n && a < g_big[i].a + g_big[i].n) {
        g_big[i].gpu = 1; if (g_big[i].live) VKLOG("[RED] big snapshot: the GPU writes the table at %#llx +%llu, read in place from now on", (unsigned long long)g_big[i].a, (unsigned long long)g_big[i].n); }
}
static int big_version(big_ver *v, uint64_t n) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, n, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE};
    if (vkCreateBuffer(V.dev, &bi, NULL, &v->b)) return 0;
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(V.dev, v->b, &rq); void *m;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, rq.size, vk_mem_type(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
    if (vk_memory_allocate(V.dev, &ai, NULL, &v->m)) { vkDestroyBuffer(V.dev, v->b, NULL); v->b = VK_NULL_HANDLE; return 0; }
    VKCHK(vkBindBufferMemory(V.dev, v->b, v->m, 0)); VKCHK(vkMapMemory(V.dev, v->m, 0, VK_WHOLE_SIZE, 0, &m)); v->p = m; v->stamp = v->used = 0; return 1;
}
static int big_snap(uint64_t a, uint64_t n, VkBuffer *buf, VkDeviceSize *off) {
    int i = 0; while (i < g_nbig && (g_big[i].a != a || g_big[i].n != n)) i++;
    if (i == BIG_SLOTS) { static int said; if (!said++) VKLOG("[RED] big snapshot: more than %d tables, the others are read in place", BIG_SLOTS); return 0; }
    typeof(&g_big[0]) e = &g_big[i]; const uint64_t sub = g_fence + 1; void *mem = (void *)(uintptr_t)a;
    if (i < g_nbig && e->sub == sub && e->ubd == g_ubd_gen) { if (!e->live || e->gpu || e->cur < 0) return 0; *buf = e->v[e->cur].b; *off = 0; return 1; }   // (one version per submission)
    const vkpool_t *p = vk_pool_of(a, n);
    if (p && i < g_nbig && e->pool != p->serial) {   // another pool at the old address: nothing of the old table holds
        e->pool = p->serial; e->live = 0; e->cur = -1; e->stamp = nvn_dirty_now(); for (int j = 0; j < e->nv; j++) e->v[j].stamp = 0;
        e->span = nvn_dirty_span(mem, n); e->gpu = !e->span;
    }
    if ((i < g_nbig && e->gpu) || !p || !vk_pool_cpu_exact(p, a, n)) return 0;
    uint64_t t0 = vk_monotonic_ns(), now = nvn_dirty_now();
    if (i == g_nbig) { memset(e, 0, sizeof *e); e->a = a; e->n = n; e->pool = p->serial; e->cur = -1; e->stamp = now; if (!(e->span = nvn_dirty_span(mem, n))) return 0; g_nbig++; }
    e->sub = sub; e->ubd = g_ubd_gen; nvn_dirty_protect(mem, n);
    if (!e->live) { if (!nvn_dirty_since_span(e->span, mem, n, e->stamp)) { g_big_ns += vk_monotonic_ns() - t0; return 0; }
        e->live = 1; VKLOG("big snapshot: the game rewrites the table at %#llx +%llu, drawn from versions from now on", (unsigned long long)a, (unsigned long long)n); }
    if (e->cur < 0 || nvn_dirty_since_span(e->span, mem, n, e->v[e->cur].stamp)) {
        uint64_t done = vk_fence_done(); int k = -1;
        for (int j = 0; j < e->nv; j++) if (e->v[j].used <= done && (k < 0 || e->v[j].stamp > e->v[k].stamp)) k = j;   // the newest version the GPU is done with: fewest pages to refresh
        if (k < 0 && e->nv < BIG_VERSIONS && big_version(&e->v[e->nv], n)) k = e->nv++;
        if (k < 0) { e->cur = -1; g_big_none++; return 0; }
        big_ver *v = &e->v[k]; g_big_new++;
        if (!v->stamp) { memcpy(v->p, mem, n); g_big_full++; }
        else for (uint64_t o = 0; o < n;) { uint64_t c = BIG_PAGE - ((a + o) & (BIG_PAGE - 1)); if (c > n - o) c = n - o;
            if (nvn_dirty_since_span(e->span, (uint8_t *)mem + o, c, v->stamp)) { memcpy(v->p + o, (uint8_t *)mem + o, c); g_big_pages++; } o += c; }
        v->stamp = now; e->cur = k;
        if (!(g_big_new & 1023)) VKLOG("big snapshot: %llu versions made (%llu whole), %llu pages refreshed, %.3f ms each, none free %llu times", (unsigned long long)g_big_new,
            (unsigned long long)g_big_full, (unsigned long long)g_big_pages, g_big_ns / 1e6 / g_big_new, (unsigned long long)g_big_none);
    }
    e->v[e->cur].used = sub; *buf = e->v[e->cur].b; *off = 0; g_big_ns += vk_monotonic_ns() - t0; return 1;
}
