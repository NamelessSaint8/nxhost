#include "aarch32_boot_svc.h"

#include <stdlib.h>

enum {
    SVC_SET_HEAP_SIZE = 0x01,
    SVC_MAP_MEMORY = 0x04,
    SVC_UNMAP_MEMORY = 0x05,
    SVC_QUERY_MEMORY = 0x06,
    SVC_EXIT_PROCESS = 0x07,
    SVC_CREATE_TRANSFER_MEMORY = 0x15,
    SVC_CLOSE_HANDLE = 0x16,
    SVC_MAP_TRANSFER_MEMORY = 0x51,
    SVC_UNMAP_TRANSFER_MEMORY = 0x52,
    SVC_BREAK = 0x26,
    SVC_OUTPUT_DEBUG_STRING = 0x27,
    SVC_GET_INFO = 0x29,
    GUEST_PAGE_SIZE = 0x1000,
    HEAP_SIZE_ALIGNMENT = 0x200000,
    RESULT_INVALID_SIZE = (101 << 9) | 1,
    RESULT_INVALID_ADDRESS = (102 << 9) | 1,
    RESULT_INVALID_CURRENT_MEMORY = (106 << 9) | 1,
    RESULT_INVALID_MEMORY_REGION = (110 << 9) | 1,
    RESULT_INVALID_HANDLE = (114 << 9) | 1,
    RESULT_INVALID_STATE = (125 << 9) | 1,
    RESULT_INVALID_POINTER = (115 << 9) | 1,
};

static const uint32_t current_thread = UINT32_C(0xffff8000);

static int fail(struct dm_a32_boot_svc *svc, uint32_t error)
{
    svc->last_error = error;
    return DM_A32_SVC_ERROR;
}

static int resume(uint32_t regs[16], uint32_t result)
{
    regs[0] = result;
    return DM_A32_SVC_RESUME;
}

static int return_u64(uint32_t regs[16], uint64_t value)
{
    regs[1] = (uint32_t)value;
    regs[2] = (uint32_t)(value >> 32);
    return resume(regs, 0);
}

static int is_main_thread(const struct dm_a32_boot_svc *svc, uint32_t handle)
{
    return svc->main_thread_handle && (handle == svc->main_thread_handle || handle == current_thread);
}

static int dispatch_thread_svc(struct dm_a32_boot_svc *svc, uint32_t immediate, uint32_t regs[16])
{
    if (!svc->thread_svc)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);

    int status = svc->thread_svc(svc->context, immediate, regs);
    if (status < DM_A32_SVC_RESUME || status > DM_A32_SVC_THREAD_YIELD)
        return fail(svc, DM_A32_SVC_THREAD_ERROR);
    return status;
}

static int guest_span(uint32_t address, uint64_t size)
{
    return address != 0 && size <= (UINT64_C(1) << 32) - address;
}

static int set_heap_size(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    uint32_t size = regs[1];
    if (size % HEAP_SIZE_ALIGNMENT)
        return resume(regs, RESULT_INVALID_SIZE);
    if (!svc->set_heap_size)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);

    uint32_t heap_base = 0;
    int result = svc->set_heap_size(svc->context, size, &heap_base);
    if (result < 0)
        return fail(svc, DM_A32_SVC_HEAP_ERROR);
    if (!result)
        regs[1] = heap_base;
    return resume(regs, (uint32_t)result);
}

static int map_memory(struct dm_a32_boot_svc *svc, uint32_t regs[16], int unmap)
{
    uint32_t dst = regs[0], src = regs[1];
    /* Horizon Size is pointer-width, so r3 is unrelated to the A32 size. */
    uint64_t size = regs[2];
    const uint64_t address_space_end = UINT64_C(1) << 32;
    if ((dst | src) % GUEST_PAGE_SIZE)
        return resume(regs, RESULT_INVALID_ADDRESS);
    if (size == 0 || size % GUEST_PAGE_SIZE)
        return resume(regs, RESULT_INVALID_SIZE);
    if (size > address_space_end - src)
        return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
    if (size > address_space_end - dst)
        return resume(regs, RESULT_INVALID_MEMORY_REGION);
    if (!svc->map_memory)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);

    int result = svc->map_memory(svc->context, dst, src, size, unmap);
    if (result < 0)
        return fail(svc, DM_A32_SVC_MAP_ERROR);
    return resume(regs, (uint32_t)result);
}

static int query_memory(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    if (!svc->query_memory || !svc->write_memory)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);
    if (!guest_span(regs[0], 40))
        return resume(regs, RESULT_INVALID_POINTER);

    uint32_t address = regs[2];
    struct dm_a32_memory_info info = {0};
    if (svc->query_memory(svc->context, address, &info) ||
        info.base > address || address - info.base >= info.size)
        return fail(svc, DM_A32_SVC_BAD_MAPPING);

    /* The 32-bit ABI still uses two 64-bit fields here. Serialize the
       40-byte guest layout independently of host alignment and byte order. */
    uint32_t words[] = {
        (uint32_t)info.base, (uint32_t)(info.base >> 32),
        (uint32_t)info.size, (uint32_t)(info.size >> 32),
        info.state, info.attributes, info.permission, info.ipc_refcount,
        info.device_refcount, 0,
    };
    uint8_t data[40];
    for (size_t word = 0; word < sizeof words / sizeof words[0]; ++word) {
        for (unsigned byte = 0; byte < 4; ++byte)
            data[word * 4 + byte] = (uint8_t)(words[word] >> (byte * 8));
    }
    if (svc->write_memory(svc->context, regs[0], data, sizeof data))
        return resume(regs, RESULT_INVALID_POINTER);

    /* The SDK wrapper stores r1 into its PageInfo output pointer. */
    regs[1] = 0;
    return resume(regs, 0);
}

static uint32_t transfer_memory_handle(unsigned slot)
{
    return UINT32_C(0xd1000000) + slot;
}

int dm_a32_boot_svc_owns_transfer_memory(const struct dm_a32_boot_svc *svc, uint32_t handle)
{
    uint32_t slot = handle - UINT32_C(0xd1000000);
    return slot < 64 && svc->transfer_memory_handles & (UINT64_C(1) << slot);
}

static int create_transfer_memory(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    uint64_t size = regs[2];
    if (!regs[1] || (regs[1] & 0xfff) || !size || (size & 0xfff) ||
        size > UINT64_C(1) << 32)
        return resume(regs, RESULT_INVALID_ADDRESS);
    unsigned slot = 64;
    uint64_t live = svc->transfer_memory_handles;
    for (unsigned i = 0; i < 64; ++i) {
        unsigned current = (svc->next_transfer_memory + i) & 63;
        if (!(live & (UINT64_C(1) << current))) {
            slot = current;
            break;
        }
    }
    if (slot == 64) return resume(regs, (103 << 9) | 1);
    svc->transfer_memory_handles |= UINT64_C(1) << slot;
    svc->next_transfer_memory = (slot + 1) & 63;
    svc->transfer_memory[slot] = (struct dm_a32_transfer_memory){
        .source = regs[1], .size = (uint32_t)size, .permission = regs[3],
    };
    regs[0] = 0;
    regs[1] = transfer_memory_handle(slot);
    return DM_A32_SVC_RESUME;
}

static int close_transfer_memory(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    uint32_t slot = regs[0] - UINT32_C(0xd1000000);
    if (slot >= 64 || !(svc->transfer_memory_handles & (UINT64_C(1) << slot)))
        return resume(regs, RESULT_INVALID_HANDLE);
    struct dm_a32_transfer_memory *transfer = &svc->transfer_memory[slot];
    if (transfer->mapped && svc->map_transfer_memory &&
        svc->map_transfer_memory(svc->context, transfer->destination, transfer->source,
                                 transfer->size, 1) < 0)
        return fail(svc, DM_A32_SVC_MAP_ERROR);
    svc->transfer_memory_handles &= ~(UINT64_C(1) << slot);
    *transfer = (struct dm_a32_transfer_memory){0};
    return resume(regs, 0);
}

static int map_transfer_memory(struct dm_a32_boot_svc *svc, uint32_t regs[16], int unmap)
{
    uint32_t slot = regs[0] - UINT32_C(0xd1000000);
    if (slot >= 64 || !(svc->transfer_memory_handles & (UINT64_C(1) << slot)))
        return resume(regs, RESULT_INVALID_HANDLE);
    struct dm_a32_transfer_memory *transfer = &svc->transfer_memory[slot];
    if (!svc->map_transfer_memory)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);
    if (unmap) {
        if (!transfer->mapped) return resume(regs, RESULT_INVALID_STATE);
        int result = svc->map_transfer_memory(svc->context, transfer->destination,
                                              transfer->source, transfer->size, 1);
        if (result < 0) return fail(svc, DM_A32_SVC_MAP_ERROR);
        transfer->mapped = 0;
        return resume(regs, (uint32_t)result);
    }
    if (transfer->mapped || (regs[1] & 0xfff) || regs[2] != transfer->size ||
        (regs[3] >= 4))
        return resume(regs, RESULT_INVALID_STATE);
    int result = svc->map_transfer_memory(svc->context, regs[1], transfer->source,
                                          transfer->size, 0);
    if (result < 0) return fail(svc, DM_A32_SVC_MAP_ERROR);
    if (!result) {
        transfer->destination = regs[1];
        transfer->permission = regs[3];
        transfer->mapped = 1;
    }
    return resume(regs, (uint32_t)result);
}

static int debug_string(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    uint32_t address = regs[0];
    uint32_t length = regs[1];
    if (length == 0)
        return resume(regs, 0);
    if (!guest_span(address, length))
        return resume(regs, RESULT_INVALID_POINTER);
    if (!svc->read_memory)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);

    char chunk[512];
    while (length > 0) {
        size_t count = length < sizeof chunk ? length : sizeof chunk;
        if (svc->read_memory(svc->context, address, chunk, count))
            return resume(regs, RESULT_INVALID_POINTER);
        if (svc->debug_output)
            svc->debug_output(svc->context, chunk, count);
        address += (uint32_t)count;
        length -= (uint32_t)count;
    }
    return resume(regs, 0);
}

static int get_info(struct dm_a32_boot_svc *svc, uint32_t regs[16])
{
    if (!svc->get_info)
        return fail(svc, DM_A32_SVC_MISSING_CALLBACK);

    /* The AAPCS wrapper saves the r0 output pointer, passes the subtype in
       r0 and r3, and writes the returned r1:r2 pair to the saved pointer. */
    uint64_t subtype = ((uint64_t)regs[3] << 32) | regs[0];
    uint64_t value = 0;
    if (svc->get_info(svc->context, regs[1], regs[2], subtype, &value))
        return fail(svc, DM_A32_SVC_UNKNOWN_INFO);

    return return_u64(regs, value);
}

int dm_a32_boot_handle_svc(struct dm_a32_boot_svc *svc, uint32_t immediate, uint32_t regs[16])
{
    svc->last_error = DM_A32_SVC_NO_ERROR;
    switch (immediate) {
    case SVC_SET_HEAP_SIZE:
        return set_heap_size(svc, regs);
    case SVC_MAP_MEMORY:
    case SVC_UNMAP_MEMORY:
        return map_memory(svc, regs, immediate == SVC_UNMAP_MEMORY);
    case SVC_QUERY_MEMORY:
        return query_memory(svc, regs);
    case SVC_EXIT_PROCESS:
        return DM_A32_SVC_EXIT;
    case SVC_CREATE_TRANSFER_MEMORY:
        return create_transfer_memory(svc, regs);
    case SVC_CLOSE_HANDLE:
        return close_transfer_memory(svc, regs);
    case SVC_MAP_TRANSFER_MEMORY:
        return map_transfer_memory(svc, regs, 0);
    case SVC_UNMAP_TRANSFER_MEMORY:
        return map_transfer_memory(svc, regs, 1);
    case DM_A32_SVC_CREATE_THREAD:
    case DM_A32_SVC_START_THREAD:
    case DM_A32_SVC_EXIT_THREAD:
    case DM_A32_SVC_SLEEP_THREAD:
    case DM_A32_SVC_SET_THREAD_PRIORITY:
    case DM_A32_SVC_GET_THREAD_CORE_MASK:
    case DM_A32_SVC_SET_THREAD_CORE_MASK:
    case DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER:
    case DM_A32_SVC_CLEAR_EVENT:
    case DM_A32_SVC_RESET_SIGNAL:
    case DM_A32_SVC_WAIT_SYNCHRONIZATION:
    case DM_A32_SVC_CANCEL_SYNCHRONIZATION:
    case DM_A32_SVC_ARBITRATE_LOCK:
    case DM_A32_SVC_ARBITRATE_UNLOCK:
    case DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC:
    case DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY:
    case DM_A32_SVC_WAIT_FOR_ADDRESS:
    case DM_A32_SVC_SIGNAL_TO_ADDRESS:
        return dispatch_thread_svc(svc, immediate, regs);
    case DM_A32_SVC_GET_THREAD_PRIORITY:
        if (svc->thread_svc)
            return dispatch_thread_svc(svc, immediate, regs);
        if (!is_main_thread(svc, regs[1]))
            return resume(regs, RESULT_INVALID_HANDLE);
        regs[1] = svc->main_thread_priority;
        return resume(regs, 0);
    case DM_A32_SVC_GET_THREAD_ID:
        if (svc->thread_svc)
            return dispatch_thread_svc(svc, immediate, regs);
        if (!is_main_thread(svc, regs[1]))
            return resume(regs, RESULT_INVALID_HANDLE);
        return return_u64(regs, svc->main_thread_id);
    case SVC_BREAK:
        if (regs[0] & UINT32_C(0x80000000))
            return DM_A32_SVC_RESUME;
        if (getenv("DM_A32_BREAK_NOOP"))
            return DM_A32_SVC_RESUME;
        return fail(svc, DM_A32_SVC_GUEST_BREAK);
    case SVC_OUTPUT_DEBUG_STRING:
        return debug_string(svc, regs);
    case SVC_GET_INFO:
        return get_info(svc, regs);
    case DM_A32_SVC_FLUSH_PROCESS_DATA_CACHE:
        // Guest pages are one coherent host mapping. The operation's visible
        // contract is satisfied without a hardware cache maintenance pass.
        return resume(regs, 0);
    default:
        return fail(svc, DM_A32_SVC_UNSUPPORTED);
    }
}

const char *dm_a32_boot_svc_error_name(uint32_t error)
{
    switch (error) {
    case DM_A32_SVC_NO_ERROR: return "no error";
    case DM_A32_SVC_UNSUPPORTED: return "unimplemented AArch32 Horizon SVC";
    case DM_A32_SVC_MISSING_CALLBACK: return "missing AArch32 Horizon service callback";
    case DM_A32_SVC_BAD_MAPPING: return "invalid AArch32 guest memory map";
    case DM_A32_SVC_UNKNOWN_INFO: return "unimplemented AArch32 GetInfo query";
    case DM_A32_SVC_GUEST_BREAK: return "guest called Break";
    case DM_A32_SVC_HEAP_ERROR: return "AArch32 heap resize failed";
    case DM_A32_SVC_MAP_ERROR: return "AArch32 memory mapping failed";
    case DM_A32_SVC_THREAD_ERROR: return "AArch32 thread service failed";
    default: return "unknown AArch32 Horizon service error";
    }
}
