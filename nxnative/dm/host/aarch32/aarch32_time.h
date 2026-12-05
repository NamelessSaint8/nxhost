#pragma once

#include <stdint.h>

struct dm_a32_cpu;

enum dm_a32_time_call {
    DM_A32_TIME_SNAPSHOT,
    DM_A32_TIME_CURRENT,
    DM_A32_TIME_USER_DIFF,
};

enum { DM_A32_CLOCK_SNAPSHOT_SIZE = 0xd0 };

// Returns zero on a handled hook and nonzero on invalid guest memory.
int dm_a32_time_dispatch(struct dm_a32_cpu *cpu, enum dm_a32_time_call call, uint32_t regs[16]);

uint32_t dm_a32_time_host_snapshot(uint8_t snapshot[DM_A32_CLOCK_SNAPSHOT_SIZE]);
uint32_t dm_a32_time_host_current(int64_t *seconds);
int64_t dm_a32_time_host_user_diff(const uint8_t earlier[DM_A32_CLOCK_SNAPSHOT_SIZE],
                                 const uint8_t later[DM_A32_CLOCK_SNAPSHOT_SIZE]);
