#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_memory_info;
struct dm_a32_cpu;

// Architectural state of one AArch32 guest thread. The boot scheduler runs
// one thread at a time over the same JIT and process address space.
struct dm_a32_cpu_context {
    uint32_t regs[16], fp_regs[64];
    uint32_t cpsr, fpscr;
    uint32_t tls_readonly, tls_readwrite;
};

enum dm_a32_stop {
    DM_A32_BUDGET,
    DM_A32_SVC,
    DM_A32_MEMORY_FAULT,
    DM_A32_EXCEPTION,
    DM_A32_UNTRANSLATED,
    DM_A32_HOSTCALL,
};

struct dm_a32_event {
    enum dm_a32_stop reason;
    uint32_t pc;
    uint32_t detail;  // SVC immediate, fault address or Dynarmic exception number
    uint64_t ticks;
};

// One guest CPU and its address space. All operations are on its owning thread.
struct dm_a32_cpu *dm_a32_cpu_create(void);
void dm_a32_cpu_destroy(struct dm_a32_cpu *cpu);
// From the host's SIGSEGV handler: 1 when the fault was translated code touching memory the guest does not own, and the
// translator has taken it; 0 when it is someone else's (a page under the graphics layer's watch, a host bug).
int dm_a32_cpu_fault(struct dm_a32_cpu *cpu, void *host, int is_write, void *context);
// Notify the renderer before a write to pinned guest backing.
void dm_a32_cpu_set_write_prepare(struct dm_a32_cpu *cpu, void (*prepare)(void *, size_t));
// Host calls from id `first` up are answered without ending the slice: a game makes thousands of graphics
// calls a frame. They must not switch guest threads. A nonzero result ends the slice with the host call's event.
typedef int (*dm_a32_hostcall)(void *context, uint32_t id, uint32_t regs[16], const uint32_t fp_regs[64]);
void dm_a32_cpu_set_inline_hostcall(struct dm_a32_cpu *cpu, uint32_t first, dm_a32_hostcall call, void *context);

// Map zero-filled, page-aligned guest memory. The returned pointer is for loading
// the initial contents. Guest permissions use Horizon's R=1, W=2, X=4 bits.
void *dm_a32_cpu_map(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size,
                     uint32_t permission, uint32_t state);
// The guest's time: what its counter register reads and its waits are measured with. It is the host's monotonic clock less what
// dm_a32_cpu_skip_ns took out, the time the pause menu held the game (aarch32_boot.c), so nothing in the game jumps by the pause.
uint64_t dm_a32_cpu_now_ns(void);
void dm_a32_cpu_skip_ns(uint64_t ns);
int dm_a32_cpu_resize_heap(struct dm_a32_cpu *cpu, uint32_t address, uint32_t capacity, uint32_t size);
int dm_a32_cpu_move_memory(struct dm_a32_cpu *cpu, uint32_t dst, uint32_t src, uint32_t size, int unmap);
int dm_a32_cpu_query(void *cpu, uint32_t address, struct dm_a32_memory_info *out);
int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size);
int dm_a32_cpu_write(void *cpu, uint32_t address, const void *in, size_t size);
int dm_a32_cpu_fill(struct dm_a32_cpu *cpu, uint32_t address, uint8_t value, size_t size);
// Borrow contiguous writable guest backing for the duration of a host call.
void *dm_a32_cpu_writable_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size);
// Retain guest-page-aligned writable backing until the native owner releases it.
// Guest heap shrink and stack loans cannot overlap a pinned span.
void *dm_a32_cpu_pin_writable_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size);
void dm_a32_cpu_unpin_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size);
int dm_a32_cpu_can_execute(struct dm_a32_cpu *cpu, uint32_t entry);
int dm_a32_cpu_add_hook(struct dm_a32_cpu *cpu, uint32_t address, uint32_t expected,
                       uint32_t id, int return_to_caller);
void dm_a32_cpu_remove_hook(struct dm_a32_cpu *cpu, uint32_t address);

void dm_a32_cpu_start(struct dm_a32_cpu *cpu, uint32_t entry, uint32_t stack,
                      uint32_t thread_handle, uint32_t tls);
uint32_t *dm_a32_cpu_regs(struct dm_a32_cpu *cpu);
void dm_a32_cpu_save(struct dm_a32_cpu *cpu, struct dm_a32_cpu_context *context);
void dm_a32_cpu_restore(struct dm_a32_cpu *cpu, const struct dm_a32_cpu_context *context, int thread_switched);
struct dm_a32_event dm_a32_cpu_run(struct dm_a32_cpu *cpu, uint64_t ticks);

#ifdef __cplusplus
}
#endif
