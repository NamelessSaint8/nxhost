// Write-protect dirty-page tracking for guest memory: pool pages of packaged textures (CPU writes, GPU reads) are set read-only after upload, and as soon as the game writes it faults -> mark dirty, unprotect;
// before use, check the write generation of the covered pages and re-upload if newer than at upload time. NVN semantics: a texture descriptor points to pool memory, and the GPU reads the current content every time
// (measured: the game writes streamed assets into texture storage that is still being sampled, without re-registering).
// Signal handler constraint: the page-fault path uses only atomic operations and mprotect, no allocation, no locks.
#include "nvn_dirty.h"
#include "../../host/dm.h"
#include <stdatomic.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <mach/mach_time.h>
#include <sched.h>

// Order of page state and mprotect: the side changing protection first sets the state to BUSY and sets the final state only after mprotect has landed; other threads wait when they see BUSY.
//   set read-only: NONE -> BUSY -> mprotect(read-only) -> PROT; unprotect: PROT -> BUSY -> mprotect(writable) -> NONE.
// Invariant: a page whose state is NONE is always writable, one whose state is PROT is always read-only. Setting read-only used to be "record PROT, then mprotect"; in between, another thread's unprotect-before-write
// (the movie decoder thread writing a frame into texture storage, a disk read into a guest buffer) could set the state back to NONE, then the mprotect landed => the page read-only with state NONE: a game thread writing it got only
// "re-execute" from the fault handler and spun forever; a host system call reading into it saw NONE in prep_write, skipped, and failed with EFAULT (reproduced by t_dirty_race).
// BUSY lasts at most one mprotect (plus a few atomic writes when setting read-only). The wait is capped at BUSY_WAIT_MS and reports red beyond it: in the fault handler it then returns "not our page" so the crash handler reports truthfully
enum { PG_NONE = 0, PG_PROT = 1, PG_BUSY = 2 };
enum { BUSY_WAIT_MS = 2000 };
// Tracked ranges = the memory pools (registered by MemoryPoolInitialize). After a pool is destroyed its live=0 slot is reused; the signal handler scans without locks.
// The table grows in blocks of 1,024 slots, up to 262,144; a block is never moved or freed, so the signal handler reads it without locks. A pool past the end goes untracked: its textures count
// as dirty and are re-uploaded at every use. The table was a fixed 256 slots (Zelda has about 300 pools at the title), then a fixed 4,096, and Breath of the Wild reaches 4,006 pools in its first
// shrine. The scans only cover slots in use, so the capacity itself costs nothing
enum { BLK_SHIFT = 10, BLK = 1 << BLK_SHIFT, NBLK = 256, MAX_RANGE = BLK * NBLK };
// Ranges are rounded to host pages (16 KB) but guest memory pools are only 4 KB aligned: adjacent pools share their first / last pages, so one address can fall in several registered ranges.
// So: "is this texture tracked" looks for a range that holds its whole span; a fault / host pre-write unprotects and stamps every range covering that page; pool destruction identifies its range by the pool's exact start mem.
// (Previously the first range containing the address was always taken: two SMBW ASTC 6x5 textures whose pool's first page is shared with a small preceding pool were judged untracked and re-uploaded on every use, about 6 MB per frame)
// span: bounds of the protected run this page belongs to, first page in the
// high half and exclusive end in the low half. Zero means no grouped fault.
// last: the highest generation of any page of the range (a check of a range nothing was written in since its stamp scans no page)
// nmp: this module's mprotect calls on the range since it was registered or defragmented (nvn_dirty_defrag)
// prep: when the host last made pages of the range writable for a write of its own (prep_write; mach time)
typedef struct {
    uintptr_t base, end, mem;
    _Atomic uint8_t *state;
    _Atomic uint64_t *gen, *group_gen, *span;
    _Atomic uint32_t *slices;
    size_t cap, slice_cap;
    _Atomic int live, batch_allowed;
    _Atomic unsigned batch_inflight;
    _Atomic uint32_t nmp;
    _Atomic uint64_t prep, last;
} range_t;
static _Atomic(range_t *) g_blk[NBLK];
static inline range_t *rg(int i) { return &atomic_load_explicit(&g_blk[i >> BLK_SHIFT], memory_order_acquire)[i & (BLK - 1)]; }
static _Atomic int g_nr;
static _Atomic uint64_t g_lookup_epoch=1;   // registrations / retirements invalidate per-thread lookup hints, including overlapping reused slots
static uintptr_t g_pg, g_shift;
static int g_slice_compaction, g_batch_faults;
enum { DEFRAG_SLICE_SHIFT = 24, DIRTY_GROUP_SHIFT = 6, DIRTY_GROUP_PAGES = 1 << DIRTY_GROUP_SHIFT, FAULT_BATCH_PAGES = 64 };
int nvn_dirty_sliced(void) { return g_slice_compaction; }
static void note_protection_change(range_t *r, uintptr_t first, uintptr_t last) {
    atomic_fetch_add(&r->nmp, 1);
    if (!r->slices) return;
    size_t lo = (first << g_shift) >> DEFRAG_SLICE_SHIFT;
    size_t hi = (last << g_shift) >> DEFRAG_SLICE_SHIFT;
    atomic_fetch_add_explicit(&r->slices[lo], 1, memory_order_relaxed);
    if (hi != lo) atomic_fetch_add_explicit(&r->slices[hi], 1, memory_order_relaxed);
}
enum { DIRTY_INITIAL_STAMP = 1 };
static _Atomic uint64_t g_now = DIRTY_INITIAL_STAMP;
static _Atomic uint64_t g_faults, g_preps, g_released;
static _Atomic uint64_t g_adds_total;
static _Atomic int g_live, g_live_peak;   // number of registered pools and peak (for the memory readout line)
void nvn_dirty_stat(int *live, int *peak, int *cap) { *live = atomic_load(&g_live); *peak = atomic_load(&g_live_peak); *cap = MAX_RANGE; }
static _Atomic int g_overflow_logged;
static pthread_mutex_t g_slot_mu = PTHREAD_MUTEX_INITIALIZER;   // Pool creation, retirement and protection serialize descriptor lifetime; the page-fault path does not touch this mutex
static _Atomic uint64_t g_mp_calls, g_mp_pages, g_mp_ticks;   // This module's mprotect: call count, pages covered, time spent (mach timebase, safe in the page-fault path too)
static _Atomic int g_mp_red;
static int mp(uintptr_t a, size_t len, int prot) {
    uint64_t t = mach_absolute_time(); int rc = mprotect((void *)a, len, prot);
    atomic_fetch_add(&g_mp_ticks, mach_absolute_time() - t); atomic_fetch_add(&g_mp_calls, 1); atomic_fetch_add(&g_mp_pages, len >> g_shift);
    if (rc && !atomic_exchange(&g_mp_red, 1)) LOG("[RED] dirty-page tracking: mprotect %p +%#zx failed (the process's mapping limit?)", (void *)a, len);
    return rc;
}

static mach_timebase_info_data_t g_tb;   // obtained when the first pool is registered (the fault path only multiplies and divides)
static _Atomic int g_busy_red;
// Wait for this page to leave BUSY. Returns 1 = it has left; 0 = waited past the limit (reported red once). Usable in a signal handler: only atomic reads, mach_absolute_time and sched_yield
static int busy_wait(range_t *r, uintptr_t p) {
    uint64_t t0 = 0;
    for (unsigned n = 1; atomic_load(&r->state[p]) == PG_BUSY; n++) {
        if (n & 0x3ff) continue;
        uint64_t now = mach_absolute_time(); if (!t0) t0 = now;
        if ((now - t0) * g_tb.numer / g_tb.denom > (uint64_t)BUSY_WAIT_MS * 1000000ull) {
            if (!atomic_exchange(&g_busy_red, 1)) LOG("[RED] dirty-page tracking: page %p stuck 'busy' for over %d ms (the thread changing its protection has not finished), no longer waiting", (void *)(r->base + (p << g_shift)), BUSY_WAIT_MS);
            return 0; }
        sched_yield();
    }
    return 1;
}
static int live_at(int i) { return atomic_load_explicit(&rg(i)->live, memory_order_acquire); }
// The registered range that holds all of [a, a+len) (used for a texture's tracking / protection / dirty check)
static range_t *find_span(uintptr_t a, size_t len) {
    static _Thread_local struct { range_t *range; uint64_t epoch; uintptr_t lo,hi,a; size_t len; int exact; } hint;
    uint64_t epoch=atomic_load_explicit(&g_lookup_epoch,memory_order_acquire);
    if(hint.range && hint.epoch==epoch && atomic_load_explicit(&hint.range->live,memory_order_acquire) &&
       (hint.exact ? a==hint.a && len==hint.len : a>=hint.lo && a+len<=hint.hi))return hint.range;
    // and the answers for the last spans asked about, by address: a sparse texture's check asks for each of its physical runs in turn, always the same ones, spread over
    // thousands of pools (Mario Kart World: 13% of the replay thread)
    static _Thread_local struct { range_t *range; uint64_t epoch; uintptr_t a; size_t len; } known[1024];
    typeof(known[0]) *k = &known[((a >> 12) ^ (a >> 22) ^ (len >> 12) * 31) & 1023];
    if (k->range && k->epoch == epoch && k->a == a && k->len == len && atomic_load_explicit(&k->range->live, memory_order_acquire)) return k->range;
    // An earlier range that overlaps only part of this query must still win a later smaller query.
    // Cache a broad interval only where no earlier live range can match; otherwise cache this exact query.
    uintptr_t lo=0,hi=UINTPTR_MAX;int exact=0;
    int n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) { range_t *r = rg(i);if(!live_at(i))continue;
        if(a>=r->base && a+len<=r->end){hint.range=r;hint.epoch=epoch;hint.lo=lo>r->base?lo:r->base;hint.hi=hi<r->end?hi:r->end;hint.a=a;hint.len=len;hint.exact=exact;k->range=r;k->epoch=epoch;k->a=a;k->len=len;return r;}
        if(r->end<=a){if(r->end>lo)lo=r->end;}else if(r->base>=a+len){if(r->base<hi)hi=r->base;}else exact=1;
    }
    return NULL;
}
static void stamp_max(_Atomic uint64_t *slot, uint64_t value) {
    uint64_t old = atomic_load(slot);
    while (old < value && !atomic_compare_exchange_weak(slot, &old, value)) {}
}
static void stamp_pages(range_t *r, uintptr_t first, uintptr_t end) {
    // Pages released by one protection change share a generation. Publish
    // their group and range maxima after writing the individual entries.
    uint64_t generation = atomic_fetch_add(&g_now, 1) + 1;
    for (uintptr_t p = first; p < end; p++) atomic_store(&r->gen[p], generation);
    for (uintptr_t i = first >> DIRTY_GROUP_SHIFT; i <= (end - 1) >> DIRTY_GROUP_SHIFT; i++)
        stamp_max(&r->group_gen[i], generation);
    stamp_max(&r->last, generation);
    // Publish completion after the generation: a checker may have cached "clean" using the incremented clock before the generation store. Both fault and host-write paths
    // must invalidate that cached clock, as the page stays writable until the next upload protects it again.
    atomic_fetch_add(&g_now, 1);
}
static void stamp_page(range_t *r, uintptr_t p) { stamp_pages(r, p, p + 1); }
static int unprotect_page(range_t *r, uintptr_t p) {   // The caller has already changed the state from PROT to BUSY. 0 = unprotected; else it stays protected
    note_protection_change(r, p, p);
    if (mp(r->base + (p << g_shift), g_pg, PROT_READ | PROT_WRITE)) { atomic_store(&r->state[p], PG_PROT); return -1; }
    stamp_page(r, p);
    if (g_batch_faults) atomic_store(&r->span[p], 0);
    atomic_store(&r->state[p], PG_NONE);
    return 0;
}
// Unprotect one page of a range: if protected, unprotect and stamp it; if another thread is changing its protection, wait for it to finish and look again -- if the other side was setting read-only, the page is PROT after the wait and still has to be unprotected
// (an unprotect-before-write never reaches the fault handler, so it must be done here). Returns 1 = this page is managed by this module; 0 = it is not, or the wait on BUSY timed out
static int release_page(range_t *r, uintptr_t p, _Atomic uint64_t *count) {
    for (;;) {
        uint8_t st = PG_PROT;
        if (atomic_compare_exchange_strong(&r->state[p], &st, PG_BUSY)) { if (unprotect_page(r, p)) return 0;   // a write let through is the only way on: not ours, the crash handler reports it
            if (count) atomic_fetch_add(count, 1); return 1; }
        if (st != PG_BUSY) return atomic_load(&r->gen[p]) != 0;   // already NONE: just unprotected by another thread (the fault happened before the unprotect) -> re-execute; pages never protected are not ours
        if (!busy_wait(r, p)) return 0;
    }
}
static void release_pages(range_t *r, uintptr_t p, uintptr_t q, _Atomic uint64_t *count);
static void release_fault_batch(range_t *r, uintptr_t page, uint64_t epoch) {
    if (!g_batch_faults || !atomic_load(&r->batch_allowed)) return;
    atomic_fetch_add(&r->batch_inflight, 1);
    if (atomic_load(&r->batch_allowed) && epoch == atomic_load(&g_lookup_epoch)) {
        uint64_t span = atomic_load(&r->span[page]);
        uintptr_t first = span >> 32, end = (uint32_t)span;
        if (first <= page && page < end) {
            uintptr_t lo = page, hi = page + 1;
            while (lo > first && atomic_load(&r->span[lo - 1]) == span) lo--;
            while (hi < end && atomic_load(&r->span[hi]) == span) hi++;
            if (hi - lo > 1) release_pages(r, lo, hi - 1, &g_faults);
        }
    }
    atomic_fetch_sub(&r->batch_inflight, 1);
}
static int on_fault(void *addr, int is_write, void *uc) {
    (void)uc;
    if (!is_write) return 0;
    uintptr_t a = nvn_vm_address(addr); int ours = 0, n = atomic_load(&g_nr);
    uint64_t epoch = g_batch_faults ? atomic_load(&g_lookup_epoch) : 0;
    for (int i = 0; i < n; i++) {   // Every range sharing the page must be released: releasing only one leaves the other range's state at "protected", and later writes no longer fault and are missed
        range_t *r = rg(i); if (!live_at(i) || a < r->base || a >= r->end) continue;
        uintptr_t pg = (a - r->base) >> g_shift;
        // Group adjacent pages before releasing the faulting page alone.
        release_fault_batch(r, pg, epoch);
        ours |= release_page(r, pg, &g_faults);
    }
    return ours;
}
// Unprotect pages p..q of a range with one mprotect per run of protected pages (a host write over a whole texture, e.g. WriteTexels, used to make one system call per 16 KB page:
// Link's Awakening, about 275 a frame). Pages another thread is changing are handled one by one after the run so far is finished, so no BUSY page is held while waiting
static void release_pages(range_t *r, uintptr_t p, uintptr_t q, _Atomic uint64_t *count) {
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = PG_PROT; int took = i <= q && atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY);
        if (took) { if (!open) { run = i; open = 1; } continue; }
        if (open) {
            note_protection_change(r, run, i - 1);
            if (mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ | PROT_WRITE)) {
                for (uintptr_t k = run; k < i; k++) atomic_store(&r->state[k], PG_PROT);
            } else {
                stamp_pages(r, run, i);
                for (uintptr_t k = run; k < i; k++) {
                    if (g_batch_faults) atomic_store(&r->span[k], 0);
                    atomic_store(&r->state[k], PG_NONE);
                }
                if (count) atomic_fetch_add(count, i - run);
            }
            open = 0;
        }
        if (i <= q && st == PG_BUSY) release_page(r, i, count);   // another thread is changing it: wait, then unprotect it if it ended up protected
    }
}
static void release_range(const void *addr, size_t len, _Atomic uint64_t *count) {
    uintptr_t a = nvn_vm_address(addr), e = a + len; int n = atomic_load(&g_nr);
    if (!len) return;
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i);
        if (!live_at(i) || e <= r->base || a >= r->end) continue;
        uintptr_t lo = a > r->base ? a : r->base, hi = e < r->end ? e : r->end;
        if (count == &g_preps) atomic_store(&r->prep, mach_absolute_time());
        release_pages(r, (lo - r->base) >> g_shift, (hi - 1 - r->base) >> g_shift, count);
    }
}
static void prep_write(void *addr, size_t len) { release_range(addr, len, &g_preps); }
// A caller that no longer needs a span watched (a packaged texture not drawn for a while, gfx_vk_tex.c vk_tex_sweep) gives up its protection: the pages are stamped as written, so
// the texture is uploaded and protected again when it is drawn. Textures stay protected until the game writes them, so the protected runs, each splitting its pool's mapping,
// would grow with every place the player has seen
void nvn_dirty_release(const void *addr, size_t len) { if (len) release_range(addr, len, &g_released); }
uint64_t nvn_dirty_released(void) { return atomic_load(&g_released); }
// Defragmenting: the pools' pages are a dma-buf's (gfx_vk_core.c zero copy), and the kernel never merges such mappings again, so every protect or unprotect boundary
// ever made stayed a mapping of its own whatever the protection was now (Xenoblade Chronicles 3: 10,600 read-only mappings with 475 runs of pages protected, 43,000 in
// all after 25 minutes of walking, toward the kernel's limit of 65,530). A range with more than DEFRAG_MP mprotect calls since the last time is mapped again in one piece:
// every page is made BUSY (a game write faulting on one waits), remap() maps the whole range read-only in one call, the runs that were writable are made writable again
// and the protected pages keep their protection. A delayed fault on a restored writable page still belongs to this tracker. The mappings are then about twice the
// runs. Run on the thread that protects textures (the replay's).
// A range the host prepared a write into in the last DEFRAG_QUIET_MS is left for later: the host's own writes (a file read into a pool, which the game does for its
// streaming) are system calls the kernel fails with EFAULT on a page made read-only under them; Xenoblade Chronicles 3 then inflated a short read and crashed in zlib
enum { DEFRAG_MP = 4000, DEFRAG_QUIET_MS = 1000 };
static size_t range_slices(const range_t *r) {
    return ((r->end - r->base - 1) >> DEFRAG_SLICE_SHIFT) + 1;
}
static int compact_succeeded(int result) {
    return result == NVN_DIRTY_REMAP_COMPLETE || result == NVN_DIRTY_REMAP_ALREADY_COMPACT;
}
static void compact_clear_counts(range_t *r) {
    atomic_store(&r->nmp, 0);
    if (r->slices)
        for (size_t i = 0; i < range_slices(r); i++) atomic_store_explicit(&r->slices[i], 0, memory_order_relaxed);
}
static int compact_pages(range_t *r, size_t first, size_t np,
                         int (*whole)(void *, size_t), int (*part)(void *, size_t, size_t, size_t)) {
    size_t offset = first << g_shift, len = np << g_shift;
    uint8_t *was = malloc(np);
    if (!was) return NVN_DIRTY_REMAP_UNCHANGED;
    size_t acquired = 0;
    while (acquired < np) {
        size_t page = first + acquired;
        uint8_t state = atomic_load(&r->state[page]);
        if (state == PG_BUSY) {
            if (!busy_wait(r, page)) break;
        } else if (atomic_compare_exchange_strong(&r->state[page], &state, PG_BUSY)) {
            was[acquired++] = state;
        }
    }
    int result = NVN_DIRTY_REMAP_UNCHANGED;
    if (acquired == np)
        result = whole ? whole((void *)r->mem, len) : part((void *)r->mem, r->end - r->base, offset, len);
    int changed = result == NVN_DIRTY_REMAP_COMPLETE || result == NVN_DIRTY_REMAP_PARTIAL;
    int release_all = 0;
    // Restore writable runs before releasing BUSY, including after a partial remap.
    for (size_t p = 0; changed && p < np;) {
        if (was[p] != PG_NONE) { p++; continue; }
        size_t q = p;
        while (q < np && was[q] == PG_NONE) q++;
        if (mp(r->base + offset + (p << g_shift), (q - p) << g_shift, PROT_READ | PROT_WRITE)) {
            if (mp(r->base + offset, len, PROT_READ | PROT_WRITE))
                die("dirty-page defrag could not restore writable pool mappings");
            release_all = 1;
            break;
        }
        p = q;
    }
    if (compact_succeeded(result)) {
        if (!offset && len == r->end - r->base) compact_clear_counts(r);
        else atomic_store_explicit(&r->slices[offset >> DEFRAG_SLICE_SHIFT], 0, memory_order_relaxed);
    }
    if (release_all) stamp_pages(r, first, first + acquired);
    for (size_t p = 0; p < acquired; p++) {
        size_t page = first + p;
        // A transient write fault is handled on a page whose original writable
        // permissions have returned. Its backing bytes have not changed.
        if (!release_all && changed && was[p] == PG_NONE && !atomic_load(&r->gen[page]))
            atomic_store(&r->gen[page], DIRTY_INITIAL_STAMP);
        if (release_all && g_batch_faults) atomic_store(&r->span[page], 0);
        atomic_store(&r->state[page], release_all ? PG_NONE : was[p]);
    }
    free(was);
    return result;
}

static int compact_range_ready(int i, range_t *r) {
    return live_at(i) && nvn_vm_address((void *)r->mem) == r->base &&
        (mach_absolute_time() - atomic_load(&r->prep)) * g_tb.numer / g_tb.denom >= (uint64_t)DEFRAG_QUIET_MS * 1000000ull;
}
int nvn_dirty_defrag(int (*remap)(void *mem, size_t len)) {
    pthread_mutex_lock(&g_slot_mu);   // keep ranges live and exclude concurrent protection while remapping
    int done = 0, n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i);
        if (atomic_load(&r->nmp) < DEFRAG_MP || !compact_range_ready(i, r)) continue;
        int result = compact_pages(r, 0, (r->end - r->base) >> g_shift, remap, NULL);
        done += result == NVN_DIRTY_REMAP_COMPLETE;
    }
    pthread_mutex_unlock(&g_slot_mu);
    return done;
}
int nvn_dirty_defrag_slice(int (*remap)(void *mem, size_t size, size_t offset, size_t len)) {
    enum { SLICE_CHANGES = 448, PRESSURE_CHANGES = 2400, RANGE_CHANGES = 6000 };
    pthread_mutex_lock(&g_slot_mu);
    int n = atomic_load(&g_nr);
    range_t *selected = NULL;
    size_t slice = 0;
    uint32_t most = 0;
    uint64_t selected_pressure = 0;
    int full = 0;
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i);
        if (atomic_load(&r->nmp) < SLICE_CHANGES || !compact_range_ready(i, r)) continue;
        if (!r->slices || range_slices(r) == 1) {
            if (atomic_load(&r->nmp) >= DEFRAG_MP) { selected = r; full = 1; break; }
            continue;
        }
        uint64_t changes = 0;
        uint32_t hottest = 0;
        size_t hot_slice = 0;
        for (size_t s = 0; s < range_slices(r); s++) {
            uint32_t count = atomic_load_explicit(&r->slices[s], memory_order_relaxed);
            changes += count;
            if (count > hottest) { hottest = count; hot_slice = s; }
        }
        // If changes arrive faster than slices can be reclaimed, retain the
        // full-pool path to keep the process from accumulating mappings.
        if (changes >= RANGE_CHANGES) { selected = r; full = 1; break; }
        uint64_t pressure = changes >= PRESSURE_CHANGES ? changes : 0;
        if (pressure > selected_pressure || (pressure == selected_pressure && hottest >= SLICE_CHANGES && hottest > most)) {
            selected = r;
            slice = hot_slice;
            selected_pressure = pressure;
            most = hottest;
        }
    }
    int result = NVN_DIRTY_REMAP_UNCHANGED;
    if (selected) {
        size_t offset = full ? 0 : slice << DEFRAG_SLICE_SHIFT;
        size_t bytes = selected->end - selected->base - offset;
        if (!full && bytes > (1u << DEFRAG_SLICE_SHIFT)) bytes = 1u << DEFRAG_SLICE_SHIFT;
        result = compact_pages(selected, offset >> g_shift, bytes >> g_shift, NULL, remap);
    }
    pthread_mutex_unlock(&g_slot_mu);
    return result == NVN_DIRTY_REMAP_COMPLETE;
}
// Runs of protected pages over every live range: each is a mapping of its own (at most two with the writable pieces around it)
int nvn_dirty_runs(void) {
    int n = atomic_load(&g_nr), runs = 0;
    for (int i = 0; i < n; i++) {
        range_t *r = rg(i); if (!live_at(i)) continue;
        size_t np = (r->end - r->base) >> g_shift; int prev = 0;
        for (size_t p = 0; p < np; p++) { int pr = atomic_load_explicit(&r->state[p], memory_order_relaxed) != PG_NONE; runs += pr && !prev; prev = pr; }
    }
    return runs;
}

static void stop_fault_batches(range_t *r) {
    atomic_store(&r->batch_allowed, 0);
    while (atomic_load(&r->batch_inflight)) sched_yield();
}

void nvn_dirty_add_range(const void *mem, size_t size) {
    static int inited;
    if (!inited) {
        inited = 1; g_pg = (uintptr_t)getpagesize(); g_shift = __builtin_ctzl(g_pg); mach_timebase_info(&g_tb);
        const char *slices = getenv("DM_NVN_DIRTY_SLICE");
        g_slice_compaction = slices && atoi(slices);
        const char *batch = getenv("DM_NVN_DIRTY_BATCH_FAULTS");
        g_batch_faults = batch && atoi(batch);
        dm_fault_hook_register(on_fault); dm_guest_write_prep_register(prep_write);
    }
    atomic_fetch_add(&g_adds_total, 1);
    pthread_mutex_lock(&g_slot_mu);
    int n = atomic_load(&g_nr);
    int slot = -1;
    for (int i = 0; i < n; i++) if (!live_at(i)) { slot = i; break; }
    if (slot < 0) {
        if (n >= MAX_RANGE) {
            int expected = 0;
            if (atomic_compare_exchange_strong(&g_overflow_logged, &expected, 1)) LOG("[RED] dirty-page tracking ranges are full (%d), pool %p not tracked", MAX_RANGE, mem);
            pthread_mutex_unlock(&g_slot_mu); return;
        }
        slot = n;
        if (!atomic_load_explicit(&g_blk[n >> BLK_SHIFT], memory_order_acquire)) {   // published before g_nr counts the slot (the scans read g_nr first)
            range_t *b = calloc(BLK, sizeof *b); if (!b) die("dirty-page tracking range table allocation failed (block %d)", n >> BLK_SHIFT);
            atomic_store_explicit(&g_blk[n >> BLK_SHIFT], b, memory_order_release);
        }
    }
    { int lv = atomic_fetch_add(&g_live, 1) + 1, pk = atomic_load(&g_live_peak); while (lv > pk && !atomic_compare_exchange_weak(&g_live_peak, &pk, lv)) {} }
    range_t *r = rg(slot);
    uintptr_t address = nvn_vm_address(mem);
    uintptr_t base = address & ~(g_pg - 1), end = (address + size + g_pg - 1) & ~(g_pg - 1);
    size_t np = (end - base) >> g_shift;
    _Atomic uint8_t *state = r->state;
    _Atomic uint64_t *gen = r->gen, *group_gen = r->group_gen;
    size_t groups = (np + DIRTY_GROUP_PAGES - 1) >> DIRTY_GROUP_SHIFT;
    if (r->cap < np) {
        state = calloc(np, 1); gen = calloc(np, sizeof *gen); r->span = calloc(np, sizeof *r->span);
        group_gen = calloc(groups, sizeof *group_gen);
        if (!state || !gen || !r->span || !group_gen) die("dirty-page table allocation failed (%zu pages)", np);
        // The old array is not freed: the signal handler may still have a very brief stale reader; leak = 9 bytes per page.
        r->cap = np;
    } else {
        memset((void *)state, 0, np); memset((void *)gen, 0, np * sizeof *gen); memset((void *)r->span, 0, np * sizeof *r->span);
        memset((void *)group_gen, 0, groups * sizeof *group_gen);
    }
    r->base = base; r->end = end; r->mem = (uintptr_t)mem; r->state = state; r->gen = gen; atomic_store(&r->nmp, 0); atomic_store(&r->prep, 0); atomic_store(&r->last, 0);
    r->group_gen = group_gen;
    if (g_batch_faults) {
        int disjoint = 1;
        for (int i = 0; i < n; i++) {
            if (!live_at(i)) continue;
            range_t *other = rg(i);
            if (end <= other->base || base >= other->end) continue;
            // On a shared page, retain the scalar handler that checks every
            // registration. Wait for any already-started batch to finish.
            stop_fault_batches(other);
            disjoint = 0;
        }
        atomic_store(&r->batch_allowed, disjoint);
    }
    if (g_slice_compaction && end > base) {
        size_t slices = range_slices(r);
        if (slices > r->slice_cap) {
            // A returning fault can still hold the old range allocation.
            r->slices = calloc(slices, sizeof *r->slices);
            if (!r->slices) die("dirty-page slice table allocation failed");
            r->slice_cap = slices;
        }
        for (size_t i = 0; i < slices; i++) atomic_store_explicit(&r->slices[i], 0, memory_order_relaxed);
    }
    if (slot == n) atomic_store(&g_nr, n + 1);
    atomic_store_explicit(&r->live, 1, memory_order_release);
    atomic_fetch_add_explicit(&g_lookup_epoch,1,memory_order_release);
    pthread_mutex_unlock(&g_slot_mu);
}
// Pool destruction: first restore still-protected pages to writable (the pool memory may be reused for something else once returned to the game), then mark invalid
void nvn_dirty_remove_range(const void *mem) {
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = NULL; int n = atomic_load(&g_nr);
    for (int i = 0; i < n && !r; i++) if (live_at(i) && rg(i)->mem == (uintptr_t)mem) r = rg(i);   // Match by the pool's exact start: an adjacent pool sharing a page may have the same rounded base
    if (r) { if (g_batch_faults) stop_fault_batches(r); prep_write((void *)r->base, r->end - r->base); atomic_store_explicit(&r->live, 0, memory_order_release); atomic_fetch_sub(&g_live, 1); atomic_fetch_add_explicit(&g_lookup_epoch,1,memory_order_release); }
    pthread_mutex_unlock(&g_slot_mu);
}
int nvn_dirty_tracked(const void *addr, size_t len) {
    return find_span(nvn_vm_address(addr), len) != NULL;
}
// The tracked range holding [addr, addr+len), as a handle a caller keeps (packaged textures: the scan over every range ran twice per texture lookup). NULL = untracked
const void *nvn_dirty_span(const void *addr, size_t len) { return len ? find_span(nvn_vm_address(addr), len) : NULL; }
// Set read-only: mark the pages BUSY first and mark them PROT only after mprotect has landed (for the order and the invariant see the state notes at the top of the file)
void nvn_dirty_protect(const void *addr, size_t len) {
    // Keep this descriptor live through the last mprotect. Retirement restores
    // RW under this same mutex; it must not finish between lookup and PG_BUSY.
    pthread_mutex_lock(&g_slot_mu);
    uintptr_t a = nvn_vm_address(addr);
    range_t *r = len ? find_span(a, len) : NULL;
    if (!r) { pthread_mutex_unlock(&g_slot_mu); return; }
    uintptr_t p = (a - r->base) >> g_shift, q = (a + len - 1 - r->base) >> g_shift;
    // Consecutive pages are merged into one mprotect (per-page calls reach thousands per frame on the first upload of large textures; character select page startup frame 5: 4888 calls).
    // Pages already PROT / BUSY break the consecutive run: do not protect again, and do not touch pages another thread is changing.
    // A BUSY page is waited out (the run so far is protected first, so none of ours is BUSY meanwhile) and looked at again: an unprotect in progress leaves the page writable
    // with a generation the caller's stamp may cover, so skipped, its later writes never faulted and the texture stayed stale (MacNativeGames a166602)
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = i <= q ? atomic_load_explicit(&r->state[i], memory_order_acquire) : PG_NONE;
        int took = i <= q && st == PG_NONE && atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY);
        if (took && !open) { run = i; open = 1; }
        if (!took && open) {
            note_protection_change(r, run, i - 1);
            int protected = !mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ);
            if (!protected) stamp_pages(r, run, i);
            int batch = protected && g_batch_faults && i <= UINT32_MAX && atomic_load(&r->batch_allowed);
            for (uintptr_t lo = run; lo < i;) {
                uintptr_t end = batch && i - lo > FAULT_BATCH_PAGES ? lo + FAULT_BATCH_PAGES : i;
                uint64_t span = batch ? ((uint64_t)lo << 32) | end : 0;
                for (uintptr_t k = lo; k < end; k++) {
                    if (g_batch_faults) atomic_store(&r->span[k], span);
                    atomic_store(&r->state[k], protected ? PG_PROT : PG_NONE);
                }
                lo = end;
            }
            open = 0;
        }
        if (!took && i <= q && st == PG_BUSY && busy_wait(r, i)) i--;   // this page again
    }
    pthread_mutex_unlock(&g_slot_mu);
}
int nvn_dirty_replace_mapping(void *address, size_t size, nvn_dirty_replace_fn replace, void *context) {
    uintptr_t lo = nvn_vm_address(address), hi = lo + size;
    if (!g_pg || !size || hi < lo || ((lo | size) & (g_pg - 1))) return -1;
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = NULL;
    int n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) {
        range_t *candidate = rg(i);
        if (!live_at(i) || hi <= candidate->base || lo >= candidate->end) continue;
        if (r || lo < candidate->base || hi > candidate->end) {
            pthread_mutex_unlock(&g_slot_mu);
            return -1;
        }
        r = candidate;
    }
    if (!r) { pthread_mutex_unlock(&g_slot_mu); return -1; }
    size_t count = size >> g_shift, start = (lo - r->base) >> g_shift;
    uint8_t *was = malloc(count);
    if (!was) { pthread_mutex_unlock(&g_slot_mu); return -1; }
    size_t acquired = 0;
    while (acquired < count) {
        size_t p = start + acquired;
        uint8_t state = atomic_load(&r->state[p]);
        if (state == PG_BUSY) {
            if (!busy_wait(r, p)) break;
            continue;
        }
        if (atomic_compare_exchange_strong(&r->state[p], &state, PG_BUSY)) was[acquired++] = state;
    }
    int result = acquired == count ? 0 : -1;
    for (size_t p = 0; !result && p < count;) {
        size_t end = p + 1;
        while (end < count && was[end] == was[p]) end++;
        result = replace(context, p << g_shift, (end - p) << g_shift, was[p] == PG_PROT);
        p = end;
    }
    for (size_t p = 0; p < acquired; p++) atomic_store(&r->state[start + p], was[p]);
    free(was);
    pthread_mutex_unlock(&g_slot_mu);
    return result;
}
static _Atomic uint64_t g_gpu_written;
uint64_t nvn_dirty_gpu_count(void) { return atomic_load(&g_gpu_written); }   // GPU writes stamped so far
// Buffer copies on the GPU do not fault on CPU-protected texture pages.
void nvn_dirty_gpu_written(const void *address, size_t size) {
    uintptr_t lo = nvn_vm_address(address), hi = lo + size;
    if (!size || hi < lo || !g_pg) return;
    pthread_mutex_lock(&g_slot_mu);
    int count = atomic_load(&g_nr), stamped = 0;
    for (int i = 0; i < count; i++) {
        range_t *r = rg(i);
        if (!live_at(i) || lo >= r->end || hi <= r->base) continue;
        uintptr_t from = lo > r->base ? lo : r->base;
        uintptr_t to = hi < r->end ? hi : r->end;
        uintptr_t first = (from - r->base) >> g_shift;
        uintptr_t last = (to - 1 - r->base) >> g_shift;
        for (uintptr_t page = first; page <= last;) {
            if (atomic_load(&r->state[page]) != PG_PROT) { page++; continue; }
            uintptr_t end = page + 1;
            while (end <= last && atomic_load(&r->state[end]) == PG_PROT) end++;
            stamp_pages(r, page, end); stamped = 1;
            page = end;
        }
    }
    if (stamped) atomic_fetch_add(&g_gpu_written, 1);
    pthread_mutex_unlock(&g_slot_mu);
}
uint64_t nvn_dirty_now(void) { return atomic_load(&g_now); }
int nvn_dirty_since_span(const void *span, const void *addr, size_t len, uint64_t stamp) {
    if (!len) return 0;
    range_t *r = (range_t *)span; uintptr_t a = nvn_vm_address(addr);   // the kept handle still holds the span (a slot reused by another pool over the same memory is as good): no scan
    if (!r || !atomic_load_explicit(&r->live, memory_order_acquire) || a < r->base || a + len > r->end) r = find_span(a, len);
    if (!r) return 1;   // When untracked, conservatively treat as dirty: better to upload more than to show stale content
    if (atomic_load(&r->last) <= stamp) return 0;
    uintptr_t p = (a - r->base) >> g_shift, q = (a + len - 1 - r->base) >> g_shift;
    while (p <= q) {
        uintptr_t group = p >> DIRTY_GROUP_SHIFT;
        uintptr_t end = (group + 1) << DIRTY_GROUP_SHIFT;
        if (end > q + 1) end = q + 1;
        if (atomic_load(&r->group_gen[group]) > stamp) {
            for (uintptr_t i = p; i < end; i++)
                if (atomic_load(&r->gen[i]) > stamp) return 1;
        }
        p = end;
    }
    return 0;
}
int nvn_dirty_since(const void *addr, size_t len, uint64_t stamp) { return nvn_dirty_since_span(NULL, addr, len, stamp); }
void nvn_dirty_slot_stats(int *live, int *used_slots, uint64_t *adds_total) {
    int n = atomic_load(&g_nr), active = 0;
    for (int i = 0; i < n; i++) active += live_at(i) != 0;
    *live = active; *used_slots = n; *adds_total = atomic_load(&g_adds_total);
}
void nvn_dirty_stats(uint64_t *faults, uint64_t *preps) { *faults = atomic_load(&g_faults); *preps = atomic_load(&g_preps); }
void nvn_dirty_mp_stats(uint64_t *calls, uint64_t *pages, uint64_t *ns) {
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    *calls = atomic_load(&g_mp_calls); *pages = atomic_load(&g_mp_pages); *ns = atomic_load(&g_mp_ticks) * tb.numer / tb.denom;
}
