#include "aarch32_nvn_shader.h"

#include "aarch32_cpu.h"

#include <string.h>

enum {
    SHADER_STAGE_STRIDE = 16,
    SHADER_STAGE_EXT_STRIDE = 24,
    CONTROL_HEADER_SIZE = 0x24,
    CONTROL_LENGTH_OFFSET = 0x20,
    CONTROL_CODE_LENGTH_OFFSET = 0x704,
    CONTROL_MIN_LENGTH = 0x760,
    CODE_MAX_LENGTH = 1 << 24,
    GRAPHICS_HEADER_SIZE = 0x80,
    GRAPHICS_STAGE_OFFSET = 0x30,
};

static uint32_t read_u32le(const uint8_t *bytes)
{
    return bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int guest_range(uint32_t address, size_t size)
{
    return address && size <= (UINT64_C(1) << 32) - address;
}

static int read_shader_stage(struct dm_a32_cpu *cpu, const uint8_t *entry, uint8_t *control,
                             size_t control_capacity, dm_a32_nvn_shader_code_fn resolve_code,
                             void *opaque, NVNshaderData *stage, void **owner)
{
    uint32_t code_address = read_u32le(entry);
    uint32_t control_address = read_u32le(entry + 8);
    if (read_u32le(entry + 4) || !code_address ||
        !guest_range(control_address, CONTROL_HEADER_SIZE) ||
        dm_a32_cpu_read(cpu, control_address, control, CONTROL_HEADER_SIZE)) return -1;

    // Switch NVN1 shader controls carry format version 1. Only their native
    // hash input is retained, up to 0x880 bytes even for larger records.
    uint32_t control_size = read_u32le(control + CONTROL_LENGTH_OFFSET);
    if (read_u32le(control) != UINT32_C(0x98761234) || read_u32le(control + 4) != 1 ||
        control_size < CONTROL_MIN_LENGTH || !guest_range(control_address, control_size)) return -1;

    size_t copied = control_size < control_capacity ? control_size : control_capacity;
    if (dm_a32_cpu_read(cpu, control_address + CONTROL_HEADER_SIZE, control + CONTROL_HEADER_SIZE,
                        copied - CONTROL_HEADER_SIZE)) return -1;

    uint32_t code_size = read_u32le(control + CONTROL_CODE_LENGTH_OFFSET);
    if (code_size < sizeof(uint32_t) || code_size >= CODE_MAX_LENGTH ||
        !guest_range(code_address, code_size)) return -1;

    const uint8_t *code = resolve_code(opaque, code_address, code_size, owner);
    if (!code || !*owner) return -1;

    uint32_t code_magic = read_u32le(code);
    if (code_magic == UINT32_C(0x12345678)) {
        if (code_size < GRAPHICS_HEADER_SIZE ||
            ((read_u32le(code + GRAPHICS_STAGE_OFFSET) >> 10) & 15) > 5) return -1;
    } else if (code_magic != UINT32_C(0x12345679)) {
        return -1;
    }

    stage->data = (uintptr_t)code;
    stage->control = control;
    return 0;
}

static int read_shader_data(struct dm_a32_cpu *cpu, uint32_t array, unsigned count,
                            size_t stride, dm_a32_nvn_shader_code_fn resolve_code,
                            void *opaque, struct dm_a32_nvn_shader_data *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (count > sizeof out->stages / sizeof out->stages[0]) return -1;
    if (!count) return 0;

    uint8_t entries[sizeof out->stages / sizeof out->stages[0] * SHADER_STAGE_EXT_STRIDE];
    size_t span = count * stride;
    if (!cpu || !resolve_code || (array & 7) || !guest_range(array, span) ||
        dm_a32_cpu_read(cpu, array, entries, span)) return -1;

    for (unsigned i = 0; i < count; ++i) {
        if (read_shader_stage(cpu, entries + i * stride, out->controls[i],
                              sizeof out->controls[i], resolve_code, opaque, &out->stages[i],
                              &out->owners[i])) {
            memset(out, 0, sizeof *out);
            return -1;
        }
    }
    return 0;
}

int dm_a32_nvn_read_shader_data(struct dm_a32_cpu *cpu, uint32_t array, unsigned count,
                               dm_a32_nvn_shader_code_fn resolve_code, void *opaque,
                               struct dm_a32_nvn_shader_data *out)
{
    return read_shader_data(cpu, array, count, SHADER_STAGE_STRIDE, resolve_code, opaque, out);
}

int dm_a32_nvn_read_shader_data_ext(struct dm_a32_cpu *cpu, uint32_t array, unsigned count,
                                  dm_a32_nvn_shader_code_fn resolve_code, void *opaque,
                                  struct dm_a32_nvn_shader_data *out)
{
    return read_shader_data(cpu, array, count, SHADER_STAGE_EXT_STRIDE, resolve_code, opaque, out);
}
