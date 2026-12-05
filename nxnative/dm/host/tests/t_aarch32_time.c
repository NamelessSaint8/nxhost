#include "../aarch32/aarch32_cpu.h"
#include "../aarch32/aarch32_time.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { BASE = 0x1000, SNAPSHOT = 0x1020, LATER = 0x1120, OUTPUT = 0x1250 };
struct dm_a32_cpu { uint8_t memory[0x300]; };

static uint8_t *guest_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size)
{
    if (address < BASE || size > sizeof cpu->memory) return NULL;
    size_t offset = address - BASE;
    return offset <= sizeof cpu->memory - size ? cpu->memory + offset : NULL;
}

int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size)
{
    const void *source = guest_span(cpu, address, size);
    if (!source) return -1;
    memcpy(out, source, size);
    return 0;
}

int dm_a32_cpu_write(void *cpu, uint32_t address, const void *in, size_t size)
{
    void *destination = guest_span(cpu, address, size);
    if (!destination) return -1;
    memcpy(destination, in, size);
    return 0;
}

uint64_t guest_ns(void) { return 12000000000; }

static int64_t read_i64(struct dm_a32_cpu *cpu, uint32_t address)
{
    int64_t value;
    assert(!dm_a32_cpu_read(cpu, address, &value, sizeof value));
    return value;
}

static void compare_snapshots(struct dm_a32_cpu *cpu, int64_t expected)
{
    uint32_t regs[16] = {OUTPUT, SNAPSHOT, LATER};
    assert(!dm_a32_time_dispatch(cpu, DM_A32_TIME_USER_DIFF, regs));
    assert(read_i64(cpu, OUTPUT) == expected);
    assert(((uint64_t)regs[0] | (uint64_t)regs[1] << 32) == (uint64_t)expected);
}

int main(void)
{
    assert(!setenv("DM_FIXED_TIME", "1700000000", 1));
    assert(!setenv("TZ", "UTC", 1));
    struct dm_a32_cpu cpu;
    memset(&cpu, 0x5a, sizeof cpu);

    uint32_t regs[16] = {SNAPSHOT};
    assert(!dm_a32_time_dispatch(&cpu, DM_A32_TIME_SNAPSHOT, regs) && !regs[0]);
    assert(*guest_span(&cpu, SNAPSHOT - 1, 1) == 0x5a);
    assert(*guest_span(&cpu, SNAPSHOT + DM_A32_CLOCK_SNAPSHOT_SIZE, 1) == 0x5a);
    assert(read_i64(&cpu, SNAPSHOT + 0x40) == 1700000000);
    assert(read_i64(&cpu, SNAPSHOT + 0x48) == 0);
    assert(*guest_span(&cpu, SNAPSHOT + 0xcd, 1) == 1);

    regs[0] = LATER;
    assert(!dm_a32_time_dispatch(&cpu, DM_A32_TIME_SNAPSHOT, regs) && !regs[0]);
    compare_snapshots(&cpu, 0);
    int64_t adjusted = read_i64(&cpu, SNAPSHOT) - 3600;
    assert(!dm_a32_cpu_write(&cpu, LATER, &adjusted, sizeof adjusted));
    compare_snapshots(&cpu, -3600000000000);
    *guest_span(&cpu, LATER + 0x10, 1) ^= 1;
    compare_snapshots(&cpu, 0);
    *guest_span(&cpu, LATER + 0x10, 1) ^= 1;
    adjusted = INT64_MIN;
    assert(!dm_a32_cpu_write(&cpu, LATER, &adjusted, sizeof adjusted));
    compare_snapshots(&cpu, 0);

    regs[0] = OUTPUT;
    assert(!dm_a32_time_dispatch(&cpu, DM_A32_TIME_CURRENT, regs) && !regs[0]);
    assert(read_i64(&cpu, OUTPUT) == 1700000000);
    assert(*guest_span(&cpu, OUTPUT - 1, 1) == 0x5a && *guest_span(&cpu, OUTPUT + 8, 1) == 0x5a);

    regs[0] = OUTPUT;
    regs[1] = SNAPSHOT;
    regs[2] = 0;
    assert(dm_a32_time_dispatch(&cpu, DM_A32_TIME_USER_DIFF, regs) == 1);
    assert(read_i64(&cpu, OUTPUT) == 1700000000);
    regs[0] = BASE + sizeof cpu.memory - 1;
    assert(dm_a32_time_dispatch(&cpu, DM_A32_TIME_SNAPSHOT, regs) == 1);
    assert(dm_a32_time_dispatch(&cpu, DM_A32_TIME_CURRENT, regs) == 1);
    assert(cpu.memory[sizeof cpu.memory - 1] == 0x5a);
    return 0;
}
