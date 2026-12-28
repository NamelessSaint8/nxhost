// Raw guest pointers use the translator's sorted pool table (dmsh_abi.h).
// Included by gfx_vk_core.c: allocations stay in submission scratch, and pool
// buffers retire through the existing deferred-free queue.
static struct {
    uint64_t map_builds, map_ns, waits, wait_ns, publish_ns, coherent_waits, logged_pages, skipped;
} g_gmem_timing;

void vk_gmem_report(uint64_t frame) {
    static uint64_t previous_frame;
    uint64_t frames = frame - previous_frame;
    if (!frames) return;
    previous_frame = frame;
    if (g_gmem_timing.waits || g_gmem_timing.map_builds) {
        double frame_ns_per_ms = frames * 1000000.0;
        VKLOG("raw global memory over %llu frames ending at %llu: %.2f map builds/frame (%.2f ms/frame), %.2f host waits/frame (%.2f ms/frame), %.2f ms/frame publishing; %llu of %llu waits used coherent maps, %llu logged pages, %llu waits skipped",
              (unsigned long long)frames, (unsigned long long)frame,
              (double)g_gmem_timing.map_builds / frames, g_gmem_timing.map_ns / frame_ns_per_ms,
              (double)g_gmem_timing.waits / frames, g_gmem_timing.wait_ns / frame_ns_per_ms,
              g_gmem_timing.publish_ns / frame_ns_per_ms,
              (unsigned long long)g_gmem_timing.coherent_waits, (unsigned long long)g_gmem_timing.waits,
              (unsigned long long)g_gmem_timing.logged_pages, (unsigned long long)g_gmem_timing.skipped);
        memset(&g_gmem_timing, 0, sizeof g_gmem_timing);
    }
}

static int gmem_entry_order(const void *left, const void *right) {
    uint64_t a = *(const uint64_t *)left, b = *(const uint64_t *)right;
    return (a > b) - (a < b);
}

static void gmem_index_buckets(uint64_t (*table)[4], unsigned count, unsigned capacity, unsigned flag) {
    enum { BUCKETS = 1 << DMSH_GMEM_BUCKET_LOG2 };
    if (count > capacity - BUCKETS) return;
    unsigned first = capacity - BUCKETS;
    for (unsigned i = 1; i < count; i++) {
        uint64_t start = table[i][0] >> 21, end = (table[i][1] - 1) >> 21;
        for (uint64_t page = start; page <= end; page++) {
            uint32_t hash = (uint32_t)page * 0x9e3779b1u;
            unsigned slot = first + (hash >> (32 - DMSH_GMEM_BUCKET_LOG2));
            unsigned previous = (unsigned)table[slot][3];
            if (!previous || table[i][1] - table[i][0] > table[previous][1] - table[previous][0])
                table[slot][3] = i;
        }
    }
    table[0][3] |= flag;
}

static vkpool_t *gmem_physical_pool(const nvn_sparse_gpu_range *range) {
    int lo = 0, hi = g_npool;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (g_pool[mid]->lo <= range->physical) lo = mid + 1;
        else hi = mid;
    }
    for (int i = lo - 1; i >= 0; i--) {
        vkpool_t *pool = g_pool[i];
        if ((pool->flags & NVN_MEMORY_POOL_FLAGS_PHYSICAL) && range->physical < pool->hi &&
            range->bytes <= pool->hi - range->physical) return pool;
    }
    return NULL;
}

// Live diagnostics (gfx_vk_exec.c x_read; default off).
// DM_VK_X_GMEM_NOWAIT=1: a raw writer whose map is coherent (every destination zero-copy: nothing to publish) is not waited for. Ocarina of
// Time's first compute dispatch of a frame waits about 11 ms in vk_gmem_finish for the frame before (TB323FU, 2026-12-19).
// shortcut: a later replay operation that reads on the CPU what the writer stored gets the bytes from before it; a default needs a dependency model
// DM_VK_X_GMEM_PAGES=1: zero-copy pools are write-logged too and the first 16 finishes list the pages stored (low 44 address bits); the wait stays
int g_x_gmem_nowait, g_x_gmem_pages;
void vk_gmem_descriptor(int log, unsigned entries, uint64_t key, VkDescriptorBufferInfo *out) {
    if(!V.has_bda || !vkGetBufferDeviceAddress)die("[RED] raw global memory requires Vulkan buffer device addresses");
    vksub_t *s=cur();
    if(log){
        const size_t bytes=4*(1+(1u<<DMSH_GMEM_LOG_LOG2));
        uint32_t *words=vk_scratch(bytes,V.props.limits.minStorageBufferOffsetAlignment,&out->buffer,&out->offset);
        out->range=bytes;memset(words,0,bytes);
        if(s->ngmem_logs==s->capgmem_logs){
            unsigned capacity=s->capgmem_logs?s->capgmem_logs*2:8;
            const uint32_t **logs=realloc(s->gmem_logs,capacity*sizeof *logs);
            if(!logs)die("[RED] global-memory log registry allocation failed");
            s->gmem_logs=logs;s->capgmem_logs=capacity;
        }
        s->gmem_logs[s->ngmem_logs++]=words;
        return;
    }
    size_t map_bytes=entries*DMSH_GMEM_MAP_ENTRY;
    static int sparse = -1;
    if (sparse < 0) {
        const char *option = getenv("DM_VK_GMEM_SPARSE");
        sparse = option && atoi(option) && vk_atlas_enabled();
    }
    uint64_t nvn_sparse_gen(void);
    uint64_t mapping = sparse ? nvn_sparse_gen() : 0;
    if(!s->gmem_valid || s->gmem_gen!=vk_pool_gen() || s->gmem_mapping!=mapping || s->gmem_map.range<map_bytes){
        uint64_t build_start = g_pass_stride ? vk_monotonic_ns() : 0;
        uint64_t (*table)[4]=vk_scratch(map_bytes,
            V.props.limits.minStorageBufferOffsetAlignment,&s->gmem_map.buffer,&s->gmem_map.offset);
        s->gmem_map.range=map_bytes;
        static nvn_sparse_gpu_range ranges[VK_GMEM_WIDE_ENTRIES];
        static uint64_t ranges_generation = UINT64_MAX;
        static size_t range_count;
        if (sparse && ranges_generation != mapping) {
            range_count = nvn_sparse_gpu_ranges(ranges, VK_GMEM_WIDE_ENTRIES);
            if (range_count > VK_GMEM_WIDE_ENTRIES) die("[RED] too many mapped sparse address ranges for raw global memory");
            ranges_generation = mapping;
        }
        s->ngmem_sparse_writes = 0;
        pthread_rwlock_wrlock(&g_pool_mu);
        // An indirect address can reach any GPU-accessible pool, including one
        // not bound directly yet. Physical backing is GPU-accessible here only
        // when it has a full linear virtual mapping.
        unsigned count=1;uint64_t end=0;s->gmem_coherent=1;
        for(int i=0;i<g_npool;i++){
            vkpool_t *p=g_pool[i];
            if (!pool_has_gpu_access(p)) continue;
            uint64_t lo=p->lo;
            if(lo>=p->hi)continue;
            if(count==entries)die("[RED] raw global-memory pool table capacity exceeded (shader %016llx, %u usable ranges)",(unsigned long long)key,entries-1);
            if(lo<end)die("[RED] overlapping GPU pools need alias resolution before raw global-memory access");
            pool_use_locked(p);
            VkBufferDeviceAddressInfo info={VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,NULL,p->buf};
            uint64_t address=vkGetBufferDeviceAddress(V.dev,&info);
            if(!address)die("[RED] global-memory pool has no Vulkan device address");
            table[count][0]=lo;table[count][1]=p->hi;table[count][2]=address-p->lo;
            // finish still waits for every raw writer. It consumes logged
            // pages only for copied pools; coherent zero-copy stores need no
            // page publication. This immutable per-pool flag avoids millions
            // of redundant CAS probes without weakening copied-pool tracking.
            table[count++][3]=p->zero_copy && !g_x_gmem_pages?DMSH_GMEM_MAP_NO_WRITE_LOG:0;
            if(!p->zero_copy)s->gmem_coherent=0;
            end=p->hi;
        }
        unsigned dense_count = count;
        for (size_t i = 0; sparse && i < range_count; i++) {
            const nvn_sparse_gpu_range *range = &ranges[i];
            vkpool_t *p = gmem_physical_pool(range);
            if (!p) die("[RED] raw sparse address %#llx has no physical buffer", (unsigned long long)range->address);
            if (count == entries)
                die("[RED] raw global-memory map needs %zu ranges for shader %016llx, capacity %u",
                    range_count + dense_count - 1, (unsigned long long)key, entries - 1);
            pool_use_locked_mode(p, 1);
            VkBufferDeviceAddressInfo info = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, p->buf};
            uint64_t gpu = vkGetBufferDeviceAddress(V.dev, &info);
            if (!gpu) die("[RED] raw sparse address has no Vulkan device address");
            table[count][0] = range->address;
            table[count][1] = range->address + range->bytes;
            table[count][2] = gpu + range->physical - p->lo - range->address;
            table[count++][3] = p->zero_copy ? DMSH_GMEM_MAP_NO_WRITE_LOG : 0;
            if (p->zero_copy) continue;
            s->gmem_coherent = 0;
            if (s->ngmem_sparse_writes == s->capgmem_sparse_writes) {
                size_t capacity = s->capgmem_sparse_writes ? s->capgmem_sparse_writes * 2 : 32;
                nvn_sparse_gpu_range *next = realloc(s->gmem_sparse_writes, capacity * sizeof *next);
                if (!next) die("[RED] raw sparse writeback range allocation failed");
                s->gmem_sparse_writes = next;
                s->capgmem_sparse_writes = capacity;
            }
            s->gmem_sparse_writes[s->ngmem_sparse_writes++] = *range;
        }
        if (count != dense_count) {
            qsort(table + 1, count - 1, sizeof *table, gmem_entry_order);
            for (unsigned i = 2; i < count; i++) if (table[i - 1][1] > table[i][0])
                die("[RED] overlapping virtual and direct GPU addresses in the raw global-memory map");
        }
        for(unsigned i=count;i<entries;i++){
            table[i][0]=UINT64_MAX;table[i][1]=table[i][2]=table[i][3]=0;
        }
        memset(table[0],0,sizeof table[0]);
        if (sparse) {
            gmem_index_buckets(table, count, DMSH_GMEM_MAP_ENTRIES, DMSH_GMEM_BUCKET_NARROW);
            if (entries == VK_GMEM_WIDE_ENTRIES)
                gmem_index_buckets(table, count, VK_GMEM_WIDE_ENTRIES, DMSH_GMEM_BUCKET_WIDE);
        }
        s->gmem_gen=vk_pool_gen();s->gmem_mapping=mapping;s->gmem_count=count;s->gmem_valid=1;
        pthread_rwlock_unlock(&g_pool_mu);
        if (build_start) {
            g_gmem_timing.map_builds++;
            g_gmem_timing.map_ns += vk_monotonic_ns() - build_start;
        }
        static int said;if(!said++)VKLOG("raw global memory: %u address ranges; indirect writes publish their logged pages before the next replay operation",count-1);
        static size_t said_sparse;
        if (count != dense_count && (!said_sparse || range_count > said_sparse + 128)) {
            said_sparse = range_count;
            VKLOG("raw global memory: %zu mapped sparse ranges (%zu require copy-back)", range_count, s->ngmem_sparse_writes);
        }
        static int said_wide;if(count>DMSH_GMEM_MAP_ENTRIES && !said_wide++)VKLOG("raw global memory: %u address ranges in the wide table",count-1);
    }
    // A legacy shader can share the wide map's prefix only when the entire
    // registry fits in the prefix it searches.
    if(s->gmem_count>entries)die("[RED] raw global-memory pool table capacity exceeded (shader %016llx, %u usable ranges)",(unsigned long long)key,entries-1);
    *out=s->gmem_map;
    out->range=map_bytes;
}

int vk_gmem_coherent(void) {
    if(g_cur<0)return 0;vksub_t *s=cur();
    return s->gmem_valid && s->gmem_gen==vk_pool_gen() && s->gmem_coherent;
}

void vk_gmem_finish(void) {
    if(g_cur<0 || !g_slot[g_cur].ngmem_logs)return;
    g_vk_sparse_write_epoch++;
    vksub_t *s=cur();
    static unsigned listed;if(!g_x_gmem_pages)listed=0;
    // DM_VK_GMEM_WAIT=0, or DM_VK_X_GMEM_NOWAIT=1 (the same switch, both live, an experiment, may draw wrong): no wait when the map is coherent. Every pool is then zero-copy, the stores land in guest memory in
    // queue order and nothing is copied back, so the wait only puts them before the replay's later CPU reads (handle words, CPU copies). Stellar Blade on the
    // Adreno 840 waits here 4 to 13 times for each scene it draws, 40 to 50 ms of the 71 ms the scene's replay takes. Skipping takes its still
    // beach from 14 to 30 scenes a second (the game's cap) and its first fight from 12 to 25, with the same picture in both. Right only while no CPU read depends
    // on a raw store still in flight, which nothing checks yet: the default waits. Not while DM_VK_X_GMEM_PAGES logs the pages.
    if (g_x_gmem_nowait && !g_x_gmem_pages && vk_gmem_coherent()) {
        static int said; if (!said++) VKLOG("raw global writes: host wait skipped for coherent maps (DM_VK_GMEM_WAIT=0 / DM_VK_X_GMEM_NOWAIT=1, an experiment)");
        s->ngmem_logs = 0; g_gmem_timing.skipped++; return;
    }
    // The destinations are GPU data. Until we have a proven dependency model,
    // resolve them before another replay operation can take a CPU shadow or
    // read a handle. This conservative path deliberately waits; no prediction
    // of future write pools is used. Timestamps still bracket the GPU shader.
    uint64_t wait_start = g_pass_stride ? vk_monotonic_ns() : 0;
    int coherent = wait_start && vk_gmem_coherent();
    vk_end_pass_land();vk_cmd_sync_host();
    uint64_t wait_end = wait_start ? vk_monotonic_ns() : 0;
    for(unsigned j=0;g_x_gmem_pages && j<s->ngmem_logs && listed<16;j++,listed++){
        const uint32_t *w=s->gmem_logs[j];char line[1200];int n=0,stored=0;
        for(unsigned k=1;k<=1u<<DMSH_GMEM_LOG_LOG2;k++)if(w[k] && stored++<64)n+=snprintf(line+n,sizeof line-(size_t)n," %#llx",(unsigned long long)w[k]<<12);
        VKLOG("raw writer pages (fence %llu): %d%s:%s",(unsigned long long)(g_fence+1),stored,w[0]?", log overflowed":"",n?line:" none");
    }
    uint64_t pages=0,bytes=0;unsigned overflow=0;
    pthread_rwlock_rdlock(&g_pool_mu);
    for(unsigned j=0;j<s->ngmem_logs;j++){
        const uint32_t *words=s->gmem_logs[j];overflow+=words[0]!=0;
        for(int i=0;i<g_npool;i++){
            vkpool_t *p=g_pool[i];if(!p->shadow || !p->synced)continue;
            if(words[0]){
                // The hash set overflowed, so no precise page list is known.
                // Preserve writes by publishing every accessible copied pool.
                sub_gpu_wrote(p->lo,p->hi-p->lo);continue;
            }
            for(unsigned k=1;k<=1u<<DMSH_GMEM_LOG_LOG2;k++)if(words[k]){
                // The ABI logs the low 32 bits of address>>12. Reconstruct
                // each possible matching page in this pool, including hosts
                // whose pointers occupy more than 44 bits.
                const uint64_t period=1ull<<44;
                uint64_t a=(p->lo&~(period-1))|((uint64_t)words[k]<<12);
                if(a+4096<=p->lo)a+=period;
                for(;a<p->hi;a+=period){
                    uint64_t lo=a>p->lo?a:p->lo,hi=a+4096<p->hi?a+4096:p->hi;
                    sub_gpu_wrote(lo,hi-lo);
                }
            }
        }
        if (!words[0]) for (size_t i = 0; i < s->ngmem_sparse_writes; i++) {
            const nvn_sparse_gpu_range *range = &s->gmem_sparse_writes[i];
            const uint64_t period = 1ull << 44, end = range->address + range->bytes;
            for (unsigned k = 1; k <= 1u << DMSH_GMEM_LOG_LOG2; k++) if (words[k]) {
                uint64_t a = (range->address & ~(period - 1)) | (uint64_t)words[k] << 12;
                if (a + 4096 <= range->address) a += period;
                for (; a < end; a += period) {
                    uint64_t lo = a > range->address ? a : range->address, hi = a + 4096 < end ? a + 4096 : end;
                    sub_gpu_wrote(range->physical + lo - range->address, hi - lo);
                }
            }
        }
        for(unsigned k=1;k<=1u<<DMSH_GMEM_LOG_LOG2;k++)pages+=words[k]!=0;
    }
    // Publish ordinary bound outputs as well: a CPU handle read after this
    // synchronization must see all completed writes, not just the indirect
    // destinations. Limit copies to recorded ranges, retaining unrelated CPU
    // bytes even in cached pools.
    for(int i=0;i<g_npool;i++){
        vkpool_t *p=g_pool[i];if(!p->shadow || !p->synced)continue;
        for(int k=0;k<s->ngw;k++){
            uint64_t lo=s->gw[k].lo>p->lo?s->gw[k].lo:p->lo,hi=s->gw[k].hi<p->hi?s->gw[k].hi:p->hi;
            if(lo<hi){memcpy((void *)(uintptr_t)lo,p->shadow+lo-p->lo,(size_t)(hi-lo));bytes+=hi-lo;}
        }
    }
    pthread_rwlock_unlock(&g_pool_mu);
    s->ngmem_logs=0;
    if (wait_start) {
        g_gmem_timing.waits++;
        g_gmem_timing.wait_ns += wait_end - wait_start;
        g_gmem_timing.publish_ns += vk_monotonic_ns() - wait_end;
        g_gmem_timing.coherent_waits += coherent;
        g_gmem_timing.logged_pages += pages;
    }
    static uint64_t calls;if(++calls<=4 || !(calls%1024))VKLOG("raw global writes: %llu logged pages, %llu copied bytes, %u overflowing logs (conservative full copy-back)",
        (unsigned long long)pages,(unsigned long long)bytes,overflow);
}
