#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_cpu;
struct dm_a32_nvn;

struct dm_a32_nvn *dm_a32_nvn_create(uint32_t veneer_base, struct dm_a32_cpu *cpu, uint32_t *code);
void dm_a32_nvn_destroy(struct dm_a32_nvn *nvn);
void dm_a32_nvn_set_window(struct dm_a32_nvn *nvn, uint32_t guest_handle, void *host_window);
unsigned dm_a32_nvn_entry_count(void);
unsigned dm_a32_nvn_hook_count(const struct dm_a32_nvn *nvn);
void *dm_a32_nvn_movie_texture(struct dm_a32_nvn *nvn, uint32_t address);
void *dm_a32_nvn_movie_sync(struct dm_a32_nvn *nvn, uint32_t address);
// Each supported name maps to an ARM entry at veneer_base + 4 * index.
uint32_t dm_a32_nvn_lookup(struct dm_a32_nvn *nvn, const char *name);
int dm_a32_nvn_dispatch(struct dm_a32_nvn *nvn, struct dm_a32_cpu *cpu,
                        unsigned entry, uint32_t regs[16], const uint32_t fp_regs[64]);

// Provided by the native NVN implementation. This address never enters guest state.
void *dm_a32_nvn_native_proc(const char *name);

#ifdef __cplusplus
}
#endif
