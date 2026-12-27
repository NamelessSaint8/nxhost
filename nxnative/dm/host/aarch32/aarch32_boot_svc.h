#ifndef DM_AARCH32_BOOT_SVC_H
#define DM_AARCH32_BOOT_SVC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum dm_a32_svc_status {
    DM_A32_SVC_ERROR = -1,
    DM_A32_SVC_RESUME = 0,
    DM_A32_SVC_EXIT = 1,
    DM_A32_SVC_THREAD_EXIT = 2,
    DM_A32_SVC_THREAD_BLOCK = 3,
    DM_A32_SVC_THREAD_YIELD = 4,
};

enum dm_a32_thread_svc_number {
    DM_A32_SVC_CREATE_THREAD = 0x08,
    DM_A32_SVC_START_THREAD = 0x09,
    DM_A32_SVC_EXIT_THREAD = 0x0a,
    DM_A32_SVC_SLEEP_THREAD = 0x0b,
    DM_A32_SVC_GET_THREAD_PRIORITY = 0x0c,
    DM_A32_SVC_SET_THREAD_PRIORITY = 0x0d,
    DM_A32_SVC_GET_THREAD_CORE_MASK = 0x0e,
    DM_A32_SVC_SET_THREAD_CORE_MASK = 0x0f,
    DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER = 0x10,
    DM_A32_SVC_CLEAR_EVENT = 0x12,
    DM_A32_SVC_RESET_SIGNAL = 0x17,
    DM_A32_SVC_WAIT_SYNCHRONIZATION = 0x18,
    DM_A32_SVC_CANCEL_SYNCHRONIZATION = 0x19,
    DM_A32_SVC_ARBITRATE_LOCK = 0x1a,
    DM_A32_SVC_ARBITRATE_UNLOCK = 0x1b,
    DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC = 0x1c,
    DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY = 0x1d,
    DM_A32_SVC_GET_THREAD_ID = 0x25,
    DM_A32_SVC_WAIT_FOR_ADDRESS = 0x34,
    DM_A32_SVC_SIGNAL_TO_ADDRESS = 0x35,
    DM_A32_SVC_FLUSH_PROCESS_DATA_CACHE = 0x5f,
};

enum dm_a32_svc_error {
    DM_A32_SVC_NO_ERROR,
    DM_A32_SVC_UNSUPPORTED,
    DM_A32_SVC_MISSING_CALLBACK,
    DM_A32_SVC_BAD_MAPPING,
    DM_A32_SVC_UNKNOWN_INFO,
    DM_A32_SVC_GUEST_BREAK,
    DM_A32_SVC_HEAP_ERROR,
    DM_A32_SVC_MAP_ERROR,
    DM_A32_SVC_THREAD_ERROR,
};

struct dm_a32_memory_info {
    uint64_t base, size;
    uint32_t state, attributes, permission, ipc_refcount, device_refcount;
};

struct dm_a32_transfer_memory {
    uint32_t source, destination, size;
    uint8_t permission, mapped;
};

struct dm_a32_boot_svc {
    void *context;
    /* Return 0 on success. QueryMemory must describe holes as well as mappings. */
    int (*query_memory)(void *, uint32_t, struct dm_a32_memory_info *);
    int (*read_memory)(void *, uint32_t, void *, size_t);
    int (*write_memory)(void *, uint32_t, const void *, size_t);
    int (*get_info)(void *, uint32_t id, uint32_t handle, uint64_t subtype, uint64_t *);
    /* Return 0 on success, a positive Horizon Result, or a negative host error. */
    int (*set_heap_size)(void *, uint32_t size, uint32_t *heap_base);
    int (*map_memory)(void *, uint32_t dst, uint32_t src, uint64_t size, int unmap);
    int (*map_transfer_memory)(void *, uint32_t dst, uint32_t src, uint64_t size, int unmap);
    /* Implements thread SVCs against the current thread context. Return a
       dm_a32_svc_status and write Horizon outputs to the guest register bank. */
    int (*thread_svc)(void *, uint32_t immediate, uint32_t regs[16]);
    /* Optional, length-delimited output. A string can arrive in several chunks. */
    void (*debug_output)(void *, const char *, size_t);
    uint32_t main_thread_handle, main_thread_priority;
    uint64_t main_thread_id;
    uint64_t transfer_memory_handles;
    uint32_t next_transfer_memory;
    struct dm_a32_transfer_memory transfer_memory[64];
    uint32_t last_error;
};

int dm_a32_boot_handle_svc(struct dm_a32_boot_svc *, uint32_t immediate, uint32_t regs[16]);
int dm_a32_boot_svc_owns_transfer_memory(const struct dm_a32_boot_svc *, uint32_t handle);
const char *dm_a32_boot_svc_error_name(uint32_t error);

#ifdef __cplusplus
}
#endif

#endif
