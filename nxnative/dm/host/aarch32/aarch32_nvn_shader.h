#pragma once

#include "nvn.h"

#ifdef __cplusplus
extern "C" {
#endif

struct dm_a32_cpu;

struct dm_a32_nvn_shader_data {
    NVNshaderData stages[6];
    uint8_t controls[6][0x880];
    void *owners[6];
    uint8_t *code_copies[6];
};

// Resolve the entire code range in a live, pinned shader pool. This borrows
// the backing and returns the pool owner without changing the pool's lifetime.
typedef void *(*dm_a32_nvn_shader_code_fn)(void *opaque, uint32_t address, uint32_t size, void **owner);

// Keep a successful result at a stable address while NVN can access its
// controls. The caller keeps the returned pool owners alive for that period.
// Returns zero on success and clears out on failure.
int dm_a32_nvn_read_shader_data(struct dm_a32_cpu *cpu, uint32_t array, unsigned count,
                              dm_a32_nvn_shader_code_fn resolve_code, void *opaque,
                              struct dm_a32_nvn_shader_data *out);
int dm_a32_nvn_read_shader_data_ext(struct dm_a32_cpu *cpu, uint32_t array, unsigned count,
                                  dm_a32_nvn_shader_code_fn resolve_code, void *opaque,
                                  struct dm_a32_nvn_shader_data *out);

#ifdef __cplusplus
}
#endif
