// Ordering race between "set read-only" and "unprotect before write" in dirty-page tracking (originally a test of the host this one started as, stubs adapted to this repository's tracking table).
// Scene: thread A, in nvn_dirty_protect, has already recorded the page state as "protected" while its mprotect has not landed yet; thread B now arrives with prep_write (the unprotect done before the host writes into guest memory,
// for example the movie decoder thread writing a frame into texture storage, or a disk read into a guest buffer). Old implementation: B sets the state back to "none", then A's mprotect lands => the page is read-only while its state is "none" --
//   when the host reads a file into it again: prep_write sees state "none" and skips, the system call does not go through the page-fault handler and fails with EFAULT; when a game thread writes directly: the page-fault handler only returns "re-execute" and spins forever.
// How it is staged: the mprotect in nvn_dirty.c is replaced by t_mprotect here -- before the call with which A sets read-only lands, B is let in and given 100 ms, so the order is deterministic.
// Expected values do not depend on the implementation under test: after B's prep_write returns, this page must really be writable (reading 16 bytes into it gives 16; writing one byte directly does not hang and reads back as written),
// and this write must be recorded as dirty (nvn_dirty_since returns 1 for a stamp taken before the page was set read-only).
#include <stdatomic.h>
static void t_before_store(const volatile void *object);
// Observe the clock increment before its value reaches the page generation, at the real publication seam in both unprotect paths.
#undef atomic_store
#define atomic_store(object, desired) do { \
    __auto_type object_ = (object); \
    __auto_type desired_ = (desired); \
    t_before_store(object_); \
    __c11_atomic_store(object_, desired_, __ATOMIC_SEQ_CST); \
} while (0)
#define mprotect t_mprotect
#define DM_TEST_TAGGED_POOL 1
#include "../nvn/nvn_dirty.c"
#undef mprotect
int mprotect(void *, size_t, int);
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>

module_t *g_mod;
int g_nmod;
module_t *module_of(const void *p) { (void)p; return NULL; }
void crash_install(void);

static int g_fail;
#define EXPECT(name, want, got) do { \
    long long want_ = (long long)(want), got_ = (long long)(got); \
    printf("%-58s expected %-4lld → got %-4lld %s\n", name, want_, got_, want_ == got_ ? "✓" : "✗"); \
    if (want_ != got_) g_fail++; \
} while (0)

static uint8_t *g_page; static _Atomic int g_armed, g_go, g_b_done;
static int g_publish_armed, g_observed_clean, g_fail_writable_protect;
static uint8_t *g_publish_page;
static const volatile void *g_publish_gen;
static size_t g_publish_len;
static uint64_t g_publish_stamp, g_observed_now;
static void t_before_store(const volatile void *object) {
    if (!g_publish_armed || object != g_publish_gen) return;
    g_publish_armed = 0;
    g_observed_now = nvn_dirty_now();
    g_observed_clean = !nvn_dirty_since(g_publish_page, g_publish_len, g_publish_stamp);
}
static void *thread_b(void *arg) { (void)arg; while (!atomic_load(&g_go)) usleep(200); prep_write(g_page, 16); atomic_store(&g_b_done, 1); return NULL; }
int t_mprotect(void *a, size_t n, int prot) {
    if (prot == PROT_READ && atomic_exchange(&g_armed, 0)) { atomic_store(&g_go, 1); usleep(100000); }   // Before A's mprotect lands: let B in and wait until it runs to the end or gets stuck waiting
    if (prot == (PROT_READ | PROT_WRITE) && g_fail_writable_protect) {
        g_fail_writable_protect = 0;
        errno = ENOMEM;
        return -1;
    }
    return mprotect(a, n, prot);
}

// A page another thread is unprotecting (its mprotect to writable done and the new generation stored, the state still BUSY) must be waited out by nvn_dirty_protect and
// protected again: skipped, it stayed writable with a generation the caller's stamp covers, and later writes to it were never seen (MacNativeGames a166602, missing letters
// in a glyph cache). Thread C plays the last step of that unprotect 50 ms late
static _Atomic uint8_t *g_c_state;
static void *thread_c(void *arg) { (void)arg; usleep(50000); atomic_store(g_c_state, PG_NONE); return NULL; }
static void busy_protect(size_t pg) {
    uint8_t *page = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) { perror("mmap"); g_fail++; return; }
    nvn_dirty_add_range(page, pg);
    range_t *r = find_span((uintptr_t)page, 1); uintptr_t i = r ? ((uintptr_t)page - r->base) >> g_shift : 0;
    nvn_dirty_protect(page, pg);
    uint8_t st = PG_PROT;
    if (!r || !atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY)) { printf("busy page: not protected\n"); g_fail++; return; }
    mprotect(page, pg, PROT_READ | PROT_WRITE);   // what unprotect_page does before it stores the generation
    atomic_store(&r->gen[i], atomic_fetch_add(&g_now, 1) + 1);
    g_c_state = &r->state[i];
    pthread_t tc; pthread_create(&tc, NULL, thread_c, NULL);
    uint64_t stamp = nvn_dirty_now();   // an uploader's stamp, then its protect
    nvn_dirty_protect(page, pg);
    pthread_join(tc, NULL);
    EXPECT("protect waits out a page being unprotected (state PROT)", PG_PROT, atomic_load(&r->state[i]));
    EXPECT("no write after the stamp yet: clean", 0, nvn_dirty_since(page, 16, stamp));
    page[0] = 7;
    EXPECT("a later write to that page is seen", 1, nvn_dirty_since(page, 16, stamp));
}
// Why the uploads take their stamp before nvn_dirty_protect: a write that faults while the pages are protected or read gets a generation above a stamp taken before and
// leaves its page writable; a stamp taken after covers it, so that write and every later one are missed (the second check is the old order, expected to miss)
static void stamp_order(size_t pg) {
    uint8_t *page = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) { perror("mmap"); g_fail++; return; }
    nvn_dirty_add_range(page, pg);
    uint64_t before = nvn_dirty_now();
    nvn_dirty_protect(page, pg);
    page[0] = 1;   // faults during the upload
    uint64_t after = nvn_dirty_now();
    page[0] = 2;   // after the read: no fault, the page is writable
    EXPECT("stamp before protect: the writes are seen", 1, nvn_dirty_since(page, 16, before));
    EXPECT("stamp after protect (the old order): the writes are missed", 0, nvn_dirty_since(page, 16, after));
}

// A lookup can see the new clock before the page generation is stored and cache a clean result. Completing either unprotect path must invalidate that cached result.
static void generation_publish(size_t pg, int batch) {
    size_t len = batch ? 2 * pg : pg;
    uint8_t *page = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) { perror("mmap"); g_fail++; return; }
    nvn_dirty_add_range(page, len);
    g_publish_page = page + len - pg; g_publish_len = pg; g_publish_stamp = nvn_dirty_now();
    range_t *r = find_span((uintptr_t)page, len);
    g_publish_gen = &r->gen[((uintptr_t)g_publish_page - r->base) >> g_shift];
    nvn_dirty_protect(page, len);
    g_observed_clean = 0; g_publish_armed = 1;
    if (batch) prep_write(page, len); else on_fault(page, 1, NULL);
    page[0] = 3;
    if (batch) page[pg] = 4;
    printf("generation publication (%s):\n", batch ? "host pre-write, batched pages" : "page fault");
    EXPECT("observer ran before the generation was stored", 1, g_observed_clean);
    EXPECT("publication invalidates the observer's cached clock", 1, nvn_dirty_now() != g_observed_now);
    EXPECT("lookup using the cached clock detects the write", 0,
           nvn_dirty_now() == g_observed_now || !nvn_dirty_since(g_publish_page, pg, g_publish_stamp));
    nvn_dirty_remove_range(page); munmap(page, len);
}

typedef struct { uint8_t *address, *copy; int fd; } replacement;
static int replace_run(void *context, size_t offset, size_t size, int read_only) {
    replacement *r = context;
    uint8_t *address = r->address + offset;
    memcpy(r->copy + offset, address, size);
    return mmap(address, size, read_only ? PROT_READ : PROT_READ | PROT_WRITE,
                MAP_SHARED | MAP_FIXED, r->fd, (off_t)offset) == address ? 0 : -1;
}
static void *g_remap_identity;
static int remap_protected_pool(void *mem, size_t len) {
    g_remap_identity = mem;
    return mprotect((void *)nvn_vm_address(mem), len, PROT_READ);
}
static int already_compact(void *mem, size_t len) {
    (void)mem; (void)len;
    return NVN_DIRTY_REMAP_ALREADY_COMPACT;
}
static int g_remap_fd, g_remap_partial;
static int remap_first_chunk(void *mem, size_t len) {
    void *address = (void *)nvn_vm_address(mem);
    g_remap_partial = mmap(address, len / 2, PROT_READ, MAP_SHARED | MAP_FIXED, g_remap_fd, 0) == address;
    return g_remap_partial ? NVN_DIRTY_REMAP_PARTIAL : NVN_DIRTY_REMAP_UNCHANGED;
}
static void same_bytes_replacement(size_t pg, int tagged) {
    char name[] = "/tmp/nvn-dirty-replacement-XXXXXX";
    int fd = mkstemp(name);
    if (fd < 0) { perror("mkstemp"); g_fail++; return; }
    unlink(name);
    size_t len = 2 * pg;
    if (ftruncate(fd, (off_t)len)) { perror("ftruncate"); close(fd); g_fail++; return; }
    uint8_t *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    uint8_t *copy = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED || copy == MAP_FAILED) {
        perror("mmap"); g_fail++;
    } else {
        void *guest = (void *)((uintptr_t)p | (tagged ? UINT64_C(0xb400000000000000) : 0));
        p[0] = 19; p[pg] = 31;
        nvn_dirty_add_range(guest, len);
        nvn_dirty_protect(guest, pg);
        uint64_t stamp = nvn_dirty_now();
        replacement r = {p, copy, fd};
        EXPECT("backing replacement succeeds", 0, nvn_dirty_replace_mapping(guest, len, replace_run, &r));
        EXPECT("byte contents survive", 50, p[0] + p[pg]);
        EXPECT("same bytes do not increment the dirty clock", stamp, nvn_dirty_now());
        p[pg] = 47;
        EXPECT("previously writable page is writable", 47, p[pg]);
        EXPECT("writable page still has its original generation", 0, nvn_dirty_since(p + pg, 1, stamp));
        p[0] = 89;
        EXPECT("protected page remains tracked after replacement", 1, nvn_dirty_since(guest, 1, stamp));
        EXPECT("writes reach the replacement's shared backing", 89, copy[0]);
        if (tagged) {
            range_t *range = find_span((uintptr_t)p, len);
            g_remap_identity = NULL;
            stamp = nvn_dirty_now();
            EXPECT("the writable page has never been protected", 0, atomic_load(&range->gen[1]));
            atomic_store(&range->nmp, DEFRAG_MP);
            EXPECT("a tagged region can be defragmented", 1, nvn_dirty_defrag(remap_protected_pool));
            EXPECT("defrag preserves the original pool identity", 1, g_remap_identity == guest);
            EXPECT("remapping the same backing preserves the dirty clock", stamp, nvn_dirty_now());
            EXPECT("a delayed defrag write fault can retry the writable page", 1, on_fault(p+pg, 1, NULL));
            EXPECT("a transient remap fault leaves existing contents clean", 0, nvn_dirty_since(p+pg, 1, stamp));

            stamp = nvn_dirty_now();
            atomic_store(&range->nmp, DEFRAG_MP);
            EXPECT("an already compact range is not counted as remapped", 0, nvn_dirty_defrag(already_compact));
            EXPECT("an already compact range keeps its dirty generation", stamp, nvn_dirty_now());
            EXPECT("an already compact range clears its maintenance count", 0, atomic_load(&range->nmp));

            nvn_dirty_protect((uint8_t *)guest + pg, pg);
            g_remap_fd = fd;
            atomic_store(&range->nmp, DEFRAG_MP);
            EXPECT("a partial remap does not count as defragmented", 0, nvn_dirty_defrag(remap_first_chunk));
            EXPECT("the first chunk really became read-only", 1, g_remap_partial);
            EXPECT("restoring a partial remap keeps the dirty generation", stamp, nvn_dirty_now());
            int zero = open("/dev/zero", O_RDONLY);
            EXPECT("the remapped writable page accepts a kernel write", 1, read(zero, p, 1));
            EXPECT("the previously protected page remains read-only", -1, read(zero, p + pg, 1));
            stamp = nvn_dirty_now();
            p[pg] = 123;
            EXPECT("the protected page's next CPU write is tracked", 1, nvn_dirty_since(p + pg, 1, stamp));

            stamp = nvn_dirty_now();
            nvn_dirty_protect((uint8_t *)guest + pg, pg);
            g_fail_writable_protect = 1;
            atomic_store(&range->nmp, DEFRAG_MP);
            EXPECT("a writable-run restoration failure still returns partial", 0, nvn_dirty_defrag(remap_first_chunk));
            EXPECT("whole-range recovery lets the kernel write both pages", 2, read(zero, p + pg - 1, 2));
            EXPECT("whole-range recovery invalidates previously protected data", 1, nvn_dirty_since(p + pg, 1, stamp));
            close(zero);
        }
        nvn_dirty_remove_range(guest);
        EXPECT("pool removal clears the canonical range", 0, nvn_dirty_tracked(p, len));
    }
    if (p != MAP_FAILED) munmap(p, len);
    if (copy != MAP_FAILED) munmap(copy, len);
    close(fd);
}

static size_t g_slice_offset, g_slice_len;
static int remap_test_slice(void *memory, size_t size, size_t offset, size_t len) {
    if (offset > size || len > size - offset) return NVN_DIRTY_REMAP_UNCHANGED;
    g_slice_offset = offset;
    g_slice_len = len;
    uint8_t *target = (uint8_t *)memory + offset;
    return mmap(target, len, PROT_READ, MAP_SHARED | MAP_FIXED, g_remap_fd, (off_t)offset) == target
        ? NVN_DIRTY_REMAP_COMPLETE : NVN_DIRTY_REMAP_UNCHANGED;
}
static void sliced_remap(size_t pg) {
    const size_t slice = 1u << DEFRAG_SLICE_SHIFT, bytes = 2 * slice;
    char path[] = "/tmp/nvn-dirty-slice.XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) { perror("mkstemp"); g_fail++; return; }
    unlink(path);
    if (ftruncate(fd, (off_t)bytes)) { perror("ftruncate"); g_fail++; close(fd); return; }
    uint8_t *memory = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) { perror("mmap"); g_fail++; close(fd); return; }
    g_slice_compaction = 1;
    nvn_dirty_add_range(memory, bytes);
    range_t *range = find_span((uintptr_t)memory, bytes);
    memory[0] = 11;
    memory[slice] = 29;
    memory[slice + pg] = 41;
    nvn_dirty_protect(memory, pg);
    nvn_dirty_protect(memory + slice, pg);
    atomic_store(&range->nmp, 600);
    atomic_store(&range->slices[0], 100);
    atomic_store(&range->slices[1], 500);
    uint64_t stamp = nvn_dirty_now();
    g_remap_fd = fd;
    EXPECT("slice compaction remaps a single section", 1, nvn_dirty_defrag_slice(remap_test_slice));
    EXPECT("slice compaction chooses the section with more changes", slice, g_slice_offset);
    EXPECT("slice compaction leaves a neighboring section untouched", slice, g_slice_len);
    EXPECT("slice compaction preserves backing bytes and offset", 81, memory[0] + memory[slice] + memory[slice + pg]);
    EXPECT("slice compaction does not publish a texture write", stamp, nvn_dirty_now());
    EXPECT("slice compaction keeps neighboring section's change count", 100, atomic_load(&range->slices[0]));
    EXPECT("slice compaction clears the remapped section's change count", 0, atomic_load(&range->slices[1]));
    memory[slice + pg] = 61;
    EXPECT("slice compaction restores previous writable pages", 61, memory[slice + pg]);
    memory[slice] = 63;
    EXPECT("slice compaction preserves write fault detection", 1, nvn_dirty_since(memory + slice, 1, stamp));
    EXPECT("slice compaction preserves adjacent clean pages", 0, nvn_dirty_since(memory, 1, stamp));
    size_t boundary = DIRTY_GROUP_PAGES * pg;
    stamp = nvn_dirty_now();
    nvn_dirty_protect(memory + boundary, pg);
    memory[boundary] = 71;
    EXPECT("dirty query crosses into the next group", 1, nvn_dirty_since(memory + boundary - 1, 2, stamp));
    EXPECT("dirty query excludes a write just outside its range", 0, nvn_dirty_since(memory, boundary, stamp));
    EXPECT("dirty query excludes other pages within the dirty group", 0, nvn_dirty_since(memory + boundary + pg, 1, stamp));
    nvn_dirty_remove_range(memory);
    munmap(memory, bytes);
    close(fd);
}

static void batched_faults(size_t pg) {
    uint8_t *memory = mmap(NULL, 4 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) { perror("mmap"); g_fail++; return; }
    g_batch_faults = 1;
    nvn_dirty_add_range(memory, 4 * pg);
    uint64_t stamp = nvn_dirty_now();
    nvn_dirty_protect(memory, 3 * pg);
    uint64_t calls = atomic_load(&g_mp_calls);
    memory[pg] = 53;
    EXPECT("one write fault restores the whole protected run at once", 1, atomic_load(&g_mp_calls) - calls);
    EXPECT("the protected run's first page is invalidated", 1, nvn_dirty_since(memory, 1, stamp));
    EXPECT("the protected run's last page is invalidated", 1, nvn_dirty_since(memory + 2 * pg, 1, stamp));
    EXPECT("a page outside the run remains clean", 0, nvn_dirty_since(memory + 3 * pg, 1, stamp));
    nvn_dirty_add_range(memory + pg, pg);
    nvn_dirty_protect(memory, 3 * pg);
    memory[0] = 71;
    int fd = open("/dev/zero", O_RDONLY);
    EXPECT("a pool with overlapping registrations keeps its neighbor protected", -1, read(fd, memory + pg, 1));
    close(fd);
    nvn_dirty_remove_range(memory + pg);
    nvn_dirty_remove_range(memory);
    munmap(memory, 4 * pg);
}

int main(void) {
    crash_install();
    size_t pg = (size_t)getpagesize();
    g_page = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (g_page == MAP_FAILED) { perror("mmap"); return 2; }
    nvn_dirty_add_range(g_page, 2 * pg);
    uint64_t stamp = nvn_dirty_now();
    pthread_t tb; pthread_create(&tb, NULL, thread_b, NULL);
    atomic_store(&g_armed, 1);
    nvn_dirty_protect(g_page, 2 * pg);                       // A: set the state -> (B cuts in) -> mprotect lands
    for (int i = 0; i < 2000 && !atomic_load(&g_b_done); i++) usleep(1000);
    EXPECT("B's unprotect-before-write returns within 2 seconds", 1, atomic_load(&g_b_done));
    if (!atomic_load(&g_b_done)) { printf("t_dirty_race: B did not return, skipping the remaining checks\n"); return 1; }
    pthread_join(tb, NULL);
    int fd = open("/dev/zero", O_RDONLY); g_page[pg] = 0;     // Nobody has unprotected the second page, so this write goes through the page-fault handler (control: the normal path works)
    ssize_t r = read(fd, g_page, 16);                        // The host write that B is about to make: a system call writing straight into the page
    EXPECT("file read into the page after B unprotects it: bytes read = the 16 requested", 16, r);
    if (r == 16) { ((volatile uint8_t *)g_page)[1] = 0x5a; EXPECT("direct write to the page does not hang and reads back as written", 0x5a, g_page[1]); }
    else { printf("  (read failed errno=%d; the page is read-only while its state is 'none', a direct write would spin in the page-fault handler, so this check is skipped)\n", errno); g_fail++; }
    EXPECT("this write is recorded as dirty (against a stamp from before set-read-only)", 1, nvn_dirty_since(g_page, 16, stamp));
    close(fd);
    busy_protect(pg);
    stamp_order(pg);
    generation_publish(pg, 0);
    generation_publish(pg, 1);
    same_bytes_replacement(pg, 0);
    same_bytes_replacement(pg, 1);
    sliced_remap(pg);
    batched_faults(pg);
    printf("t_dirty_race: %s\n", g_fail ? "FAILED" : "all passed"); return g_fail != 0;
}
