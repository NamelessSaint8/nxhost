#include "aarch32_time.h"
#include "aarch32_cpu.h"

int dm_a32_time_dispatch(struct dm_a32_cpu *cpu, enum dm_a32_time_call call, uint32_t regs[16])
{
    const uint32_t output = regs[0];
    if (!output) return 1;

    switch (call) {
    case DM_A32_TIME_SNAPSHOT: {
        _Alignas(int64_t) uint8_t snapshot[DM_A32_CLOCK_SNAPSHOT_SIZE];
        const uint32_t result = dm_a32_time_host_snapshot(snapshot);
        if (!result && dm_a32_cpu_write(cpu, output, snapshot, sizeof snapshot)) return 1;
        regs[0] = result;
        return 0;
    }
    case DM_A32_TIME_CURRENT: {
        int64_t seconds;
        const uint32_t result = dm_a32_time_host_current(&seconds);
        if (!result && dm_a32_cpu_write(cpu, output, &seconds, sizeof seconds)) return 1;
        regs[0] = result;
        return 0;
    }
    case DM_A32_TIME_USER_DIFF: {
        uint8_t earlier[DM_A32_CLOCK_SNAPSHOT_SIZE], later[DM_A32_CLOCK_SNAPSHOT_SIZE];
        if (!regs[1] || !regs[2] || dm_a32_cpu_read(cpu, regs[1], earlier, sizeof earlier) ||
            dm_a32_cpu_read(cpu, regs[2], later, sizeof later)) return 1;

        // A32 returns the TimeSpan aggregate through the address in r0.
        const int64_t nanoseconds = dm_a32_time_host_user_diff(earlier, later);
        if (dm_a32_cpu_write(cpu, output, &nanoseconds, sizeof nanoseconds)) return 1;
        const uint64_t bits = (uint64_t)nanoseconds;
        regs[0] = (uint32_t)bits;
        regs[1] = (uint32_t)(bits >> 32);
        return 0;
    }
    }
    return 1;
}
