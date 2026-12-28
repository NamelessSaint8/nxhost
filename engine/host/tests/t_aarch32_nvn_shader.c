#include "../aarch32/aarch32_cpu.h"
#include "../aarch32/aarch32_nvn_shader.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    GUEST_BASE = 0x1000,
    STAGES = GUEST_BASE,
    FIRST_CONTROL = 0x1080,
    SECOND_CONTROL = 0x2000,
    FIRST_CODE = 0x5000,
    SECOND_CODE = 0x6000,
};

struct dm_a32_cpu {
    uint8_t memory[0x2000];
    size_t readable;
};

struct shader_pools {
    uint8_t code[2][0x100];
    int owner[2];
    unsigned calls;
    int omit_owner;
};

int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size)
{
    struct dm_a32_cpu *guest = cpu;
    if (address < GUEST_BASE || address - GUEST_BASE > guest->readable ||
        size > guest->readable - (address - GUEST_BASE)) return -1;
    memcpy(out, guest->memory + (address - GUEST_BASE), size);
    return 0;
}

static void *resolve_code(void *opaque, uint32_t address, uint32_t size, void **owner)
{
    struct shader_pools *pools = opaque;
    ++pools->calls;
    if (address != FIRST_CODE && address != SECOND_CODE) return NULL;
    if (size > sizeof pools->code[0]) return NULL;
    unsigned index = address == FIRST_CODE ? 0 : 1;
    if (!pools->omit_owner) *owner = &pools->owner[index];
    return pools->code[index];
}

static void write_u32le(uint8_t *bytes, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) bytes[i] = (uint8_t)(value >> (i * 8));
}

static void create_stage(struct dm_a32_cpu *guest, struct shader_pools *pools, unsigned index,
                         uint32_t control_address, uint32_t control_size, uint32_t code_address,
                         uint32_t code_size, unsigned stage)
{
    uint8_t *entry = guest->memory + index * 16;
    write_u32le(entry, code_address);
    write_u32le(entry + 8, control_address);
    write_u32le(entry + 12, 0x12345678); // ABI padding is not a pointer.

    uint8_t *control = guest->memory + (control_address - GUEST_BASE);
    memset(control, 0xa5, control_size);
    write_u32le(control, 0x98761234);
    write_u32le(control + 4, 1);
    write_u32le(control + 0x20, control_size);
    write_u32le(control + 0x704, code_size);

    write_u32le(pools->code[index], 0x12345678);
    write_u32le(pools->code[index] + 0x30, stage << 10);
}

static void assert_empty(const struct dm_a32_nvn_shader_data *data)
{
    const uint8_t *bytes = (const uint8_t *)data;
    for (size_t i = 0; i < sizeof *data; ++i) assert(!bytes[i]);
}

int main(void)
{
    struct dm_a32_cpu guest = {.readable = sizeof guest.memory};
    struct shader_pools pools = {0};
    struct dm_a32_nvn_shader_data *data = malloc(sizeof *data);
    assert(data);
    create_stage(&guest, &pools, 0, FIRST_CONTROL, 0x800, FIRST_CODE, 0x80, 1);
    create_stage(&guest, &pools, 1, SECOND_CONTROL, 0x980, SECOND_CODE, 0x100, 5);
    uint8_t *first_control = guest.memory + (FIRST_CONTROL - GUEST_BASE);
    uint8_t *second_control = guest.memory + (SECOND_CONTROL - GUEST_BASE);

    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == 0);
    assert(pools.calls == 2);
    for (unsigned i = 0; i < 2; ++i) {
        assert(data->stages[i].data == (uintptr_t)pools.code[i]);
        assert(data->stages[i].control == data->controls[i]);
        assert(data->owners[i] == &pools.owner[i]);
    }
    assert(!memcmp(data->controls[0], first_control, 0x800));
    assert(!data->controls[0][0x800] && !data->controls[0][0x87f]);
    assert(!memcmp(data->controls[1], second_control, 0x880));
    first_control[0x100] = 0;
    assert(data->controls[0][0x100] == 0xa5);

    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 7, resolve_code, &pools, data) == -1);
    assert_empty(data);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES + 4, 2, resolve_code, &pools, data) == -1);
    assert(dm_a32_nvn_read_shader_data(&guest, 0xfffffff8u, 2, resolve_code, &pools, data) == -1);

    write_u32le(guest.memory + 16 + 4, 1);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    assert_empty(data); // A bad second stage publishes none of the first stage.
    write_u32le(guest.memory + 16 + 4, 0);

    write_u32le(second_control + 4, 0xc9);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    write_u32le(second_control + 4, 1);
    guest.readable = SECOND_CONTROL - GUEST_BASE + 0x87f;
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    guest.readable += 1;
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == 0);

    unsigned calls = pools.calls;
    write_u32le(guest.memory, 0xfffffff0u);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    assert(pools.calls == calls);
    write_u32le(guest.memory, FIRST_CODE);

    write_u32le(guest.memory, FIRST_CODE + 0x100);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    assert_empty(data);
    write_u32le(guest.memory, FIRST_CODE);

    write_u32le(first_control + 0x704, 0x80 - 1);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    write_u32le(first_control + 0x704, 0x80);

    write_u32le(pools.code[0] + 0x30, 15 << 10);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    write_u32le(pools.code[0] + 0x30, 1 << 10);
    write_u32le(pools.code[0], 0x12345679);
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == 0);
    pools.omit_owner = 1;
    assert(dm_a32_nvn_read_shader_data(&guest, STAGES, 2, resolve_code, &pools, data) == -1);
    assert_empty(data);

    assert(dm_a32_nvn_read_shader_data(NULL, 0, 0, NULL, NULL, data) == 0);
    assert_empty(data);
    free(data);
}
