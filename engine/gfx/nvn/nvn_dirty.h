// Write-protect dirty-page tracking for guest memory (nvn_dirty.c)
#pragma once
#include <stddef.h>
#include <stdint.h>

// Android arm64 heap pointers may carry a top-byte tag. Virtual memory mappings
// and kernel-reported fault addresses use the canonical address.
static inline uintptr_t nvn_vm_address(const void *mem) {
    uintptr_t address = (uintptr_t)mem;
#if (defined(__ANDROID__) && defined(__aarch64__)) || defined(DM_TEST_TAGGED_POOL)
    address &= UINT64_C(0x00ffffffffffffff);
#endif
    return address;
}

void nvn_dirty_add_range(const void *mem, size_t size);           // Register a memory pool as a tracked range (the first call registers the page-fault hook and the host pre-write hook)
void nvn_dirty_stat(int *live, int *peak, int *cap);                // number of registered memory pools, peak, tracking table capacity (for the memory readout line)
void nvn_dirty_remove_range(const void *mem);                     // Pool destruction: restore protected pages to writable and mark invalid
int nvn_dirty_tracked(const void *addr, size_t len);
void nvn_dirty_protect(const void *addr, size_t len);              // Set the covered pages read-only
void nvn_dirty_release(const void *addr, size_t len);              // Make the covered pages writable again and stamp them as written (a span no longer watched)
uint64_t nvn_dirty_released(void);                                 // Cumulative: pages unprotected by nvn_dirty_release
int nvn_dirty_runs(void);                                          // Runs of protected pages now (each a mapping of the process)
enum { NVN_DIRTY_REMAP_UNCHANGED = -1, NVN_DIRTY_REMAP_COMPLETE = 0, NVN_DIRTY_REMAP_PARTIAL = 1, NVN_DIRTY_REMAP_ALREADY_COMPACT = 2 };
// Coalesce fragmented mappings over the same backing bytes. ALREADY_COMPACT clears the maintenance count
// without restoring permissions or dirtying pages. Returns the number remapped.
int nvn_dirty_defrag(int (*remap)(void *mem, size_t len));
int nvn_dirty_sliced(void);
int nvn_dirty_defrag_slice(int (*remap)(void *mem, size_t size, size_t offset, size_t len));
void nvn_dirty_gpu_written(const void *addr, size_t len);
uint64_t nvn_dirty_gpu_count(void);
uint64_t nvn_dirty_now(void);                                      // Current generation: take the content's stamp before nvn_dirty_protect and before reading it
// Replace a tracked pool's backing, keeping each run's current permissions.
// On failure the callback leaves that run mapped with its original contents.
typedef int (*nvn_dirty_replace_fn)(void *, size_t offset, size_t size, int read_only);
int nvn_dirty_replace_mapping(void *address, size_t size, nvn_dirty_replace_fn replace, void *context);
int nvn_dirty_since(const void *addr, size_t len, uint64_t stamp); // Covered pages were written after the stamp -> 1
const void *nvn_dirty_span(const void *addr, size_t len);          // The tracked range holding the span (a handle to keep; NULL = untracked)
int nvn_dirty_since_span(const void *span, const void *addr, size_t len, uint64_t stamp);   // nvn_dirty_since through a kept handle (rechecked, scanned again only if it no longer holds the span)
void nvn_dirty_stats(uint64_t *faults, uint64_t *preps);           // Cumulative: number of page faults triggered by game writes, number of pages unprotected before host writes
void nvn_dirty_mp_stats(uint64_t *calls, uint64_t *pages, uint64_t *ns);   // Cumulative: this module's mprotect call count, pages covered, time spent
void nvn_dirty_slot_stats(int *live, int *used_slots, uint64_t *adds_total); // Currently live slots, slot table high-water mark, total number of registrations
