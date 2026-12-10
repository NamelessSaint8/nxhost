#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_cpu_context;
struct dm_a32_threads;

enum {
    DM_A32_MAIN_THREAD_HANDLE = 0x1001,
    DM_A32_THREAD_CAPACITY = 96,
    DM_A32_PROCESS_CORE_COUNT = 4,
    DM_A32_PROCESS_CORE_MASK = (1 << DM_A32_PROCESS_CORE_COUNT) - 1,
};

struct dm_a32_thread_ops {
    void *context;
    int (*read_memory)(void *, uint32_t address, void *out, size_t size);
    int (*write_memory)(void *, uint32_t address, const void *in, size_t size);
    int (*check_entry_stack)(void *, uint32_t entry, uint32_t stack);
    int (*allocate_tls)(void *, uint32_t *address);
    void (*free_tls)(void *, uint32_t address);
    uint64_t (*now_ns)(void *);
};

struct dm_a32_threads *dm_a32_threads_create(const struct dm_a32_thread_ops *ops,
                                             uint32_t entry, uint32_t stack,
                                             uint32_t tls, uint32_t priority);
void dm_a32_threads_destroy(struct dm_a32_threads *threads);

struct dm_a32_cpu_context *dm_a32_threads_current(struct dm_a32_threads *threads);
uint32_t dm_a32_threads_handle(const struct dm_a32_threads *threads);
int dm_a32_threads_owns_handle(const struct dm_a32_threads *threads, uint32_t handle);

// Create a guest readable event. Return 0 if no slot or handle is available.
// A nonzero poll result latches a new signal. Polling runs on the guest's
// owning host thread, and ClearEvent or ResetSignal consumes the latch.
uint32_t dm_a32_threads_create_event(struct dm_a32_threads *threads, int initially_signaled,
                                    int (*poll_signal)(void *), void *opaque);
void dm_a32_threads_close_event(struct dm_a32_threads *threads, uint32_t handle);
// A closed event remains alive until its existing waits release it.
int dm_a32_threads_has_event(const struct dm_a32_threads *threads, uint32_t handle);

// Keep the current runnable thread unless rotate is set. Return 1 for a
// runnable thread, 0 to wait sleep_ns (UINT64_MAX for no deadline), -1 when
// all started threads finished, or -2 for a notification poll error.
// The boot loop owns the host wait.
int dm_a32_threads_select(struct dm_a32_threads *threads, int rotate, uint64_t *sleep_ns);

// The callback returns 1 with a message, 0 for an empty queue, or -1 on error.
// A message becomes the current thread's r0, either now or when it wakes.
int dm_a32_threads_wait_notification(struct dm_a32_threads *threads,
                                     int (*poll)(void *, uint32_t *), void *opaque);

// Operates on the current thread. Pass its saved registers so a blocking
// operation can later place results in the same saved context.
int dm_a32_threads_svc(struct dm_a32_threads *threads, uint32_t immediate, uint32_t regs[16]);

#ifdef __cplusplus
}
#endif
