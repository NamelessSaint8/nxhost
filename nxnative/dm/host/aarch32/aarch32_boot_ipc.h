#ifndef DM_AARCH32_BOOT_IPC_H
#define DM_AARCH32_BOOT_IPC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { DM_A32_BOOT_IPC_SESSIONS = 16 };
struct dm_a32_memory_info;

struct dm_a32_boot_ipc_session {
    uint8_t service, registered, domain;
    uint32_t child_objects;
};

struct dm_a32_boot_ipc {
    void *context;
    int (*read_memory)(void *, uint32_t, void *, size_t);
    int (*write_memory)(void *, uint32_t, const void *, size_t);
    int (*query_memory)(void *, uint32_t, struct dm_a32_memory_info *);
    uint32_t (*create_audio_event)(void *);
    uint32_t tls_address;
    struct dm_a32_boot_ipc_session sessions[DM_A32_BOOT_IPC_SESSIONS];
    uint32_t performance_mode, performance_configurations[2];
    char last_error[96];
};

/* Bootstrap IPC on a single guest thread. Call for SVC 0x1f, 0x21 or 0x16.
   Return 0 after writing the guest result, or -1 with a reason for stopping. */
int dm_a32_boot_ipc_handle(struct dm_a32_boot_ipc *, uint32_t immediate, uint32_t regs[16]);
const char *dm_a32_boot_ipc_error(const struct dm_a32_boot_ipc *);

#ifdef __cplusplus
}
#endif

#endif
