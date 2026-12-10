#include "../aarch32/aarch32_boot_svc.h"

#include <assert.h>
#include <string.h>

enum {
    DATA_ADDRESS = 0x2000, HEAP_ADDRESS = 0x40000000, INVALID_SIZE = 0xca01,
    INVALID_ADDRESS = 0xcc01, OUT_OF_MEMORY = 0xd001, INVALID_CURRENT_MEMORY = 0xd401,
    INVALID_MEMORY_REGION = 0xdc01, INVALID_HANDLE = 0xe401, INVALID_POINTER = 0xe601,
    WORKER_HANDLE = 0x1002, EVENT_HANDLE = 0x20000,
};

struct fixture {
    uint8_t memory[1024];
    size_t debug_bytes;
    uint32_t heap_size;
    unsigned map_calls;
    int last_map_was_unmap;
    unsigned transfer_map_calls;
    uint32_t last_thread_svc;
};

static int query(void *context, uint32_t address, struct dm_a32_memory_info *out)
{
    (void)context;
    if (address == 0) {
        *out = (struct dm_a32_memory_info){.size = UINT64_C(1) << 32};
        return 0;
    }
    if (address != 0x1234)
        return -1;
    *out = (struct dm_a32_memory_info){
        .base = 0x1000, .size = 0x1800, .state = 3, .attributes = 2,
        .permission = 5, .ipc_refcount = 1, .device_refcount = 2,
    };
    return 0;
}

static int read_memory(void *context, uint32_t address, void *data, size_t length)
{
    struct fixture *f = context;
    uint32_t offset = address - DATA_ADDRESS;
    if (offset > sizeof f->memory || length > sizeof f->memory - offset)
        return -1;
    memcpy(data, f->memory + offset, length);
    return 0;
}

static int write_memory(void *context, uint32_t address, const void *data, size_t length)
{
    struct fixture *f = context;
    uint32_t offset = address - DATA_ADDRESS;
    if (offset > sizeof f->memory || length > sizeof f->memory - offset)
        return -1;
    memcpy(f->memory + offset, data, length);
    return 0;
}

static int info(void *context, uint32_t id, uint32_t handle, uint64_t subtype, uint64_t *out)
{
    (void)context;
    if (id != 18)
        return -1;
    assert(handle == 0xffff8001);
    assert(subtype == UINT64_C(0x1122334455667788));
    *out = UINT64_C(0x010048701995e000);
    return 0;
}

static void debug_output(void *context, const char *data, size_t length)
{
    struct fixture *f = context;
    assert(length <= sizeof f->memory - f->debug_bytes);
    assert(memcmp(data, f->memory + f->debug_bytes, length) == 0);
    f->debug_bytes += length;
}

static int set_heap_size(void *context, uint32_t size, uint32_t *heap_base)
{
    struct fixture *f = context;
    if (size == 0xa00000)
        return -1;
    if (size > 0x800000)
        return OUT_OF_MEMORY;
    f->heap_size = size;
    *heap_base = HEAP_ADDRESS;
    return 0;
}

static int map_memory(void *context, uint32_t dst, uint32_t src, uint64_t size, int unmap)
{
    struct fixture *f = context;
    f->map_calls++;
    f->last_map_was_unmap = unmap;
    assert(src == 0x3000 && size == 0x4000);
    if (dst == 0x9000)
        return INVALID_MEMORY_REGION;
    if (dst == 0xa000)
        return -1;
    assert(dst == 0xb000);
    return 0;
}

static int thread_svc(void *context, uint32_t immediate, uint32_t regs[16])
{
    struct fixture *f = context;
    f->last_thread_svc = immediate;
    switch (immediate) {
    case DM_A32_SVC_CREATE_THREAD:
        /* Horizon moves the prio to r0 and the processor ID to r4. */
        assert(regs[0] == 44 && regs[1] == 0x4101 && regs[2] == 0x3100);
        assert(regs[3] == 0x9000 && regs[4] == 1);
        regs[0] = 0;
        regs[1] = WORKER_HANDLE;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_START_THREAD:
        regs[0] = regs[0] == WORKER_HANDLE ? 0 : INVALID_HANDLE;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_EXIT_THREAD:
        return DM_A32_SVC_THREAD_EXIT;
    case DM_A32_SVC_SLEEP_THREAD:
        return DM_A32_SVC_THREAD_YIELD;
    case DM_A32_SVC_GET_THREAD_CORE_MASK:
        assert(regs[2] == WORKER_HANDLE);
        regs[0] = 0;
        regs[1] = 2;
        regs[2] = 4;
        regs[3] = 0;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_SET_THREAD_CORE_MASK:
        assert(regs[0] == WORKER_HANDLE && regs[1] == 2 && regs[2] == 4 && regs[3] == 0);
        regs[0] = 0;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER:
        regs[0] = 1;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_CLEAR_EVENT:
    case DM_A32_SVC_RESET_SIGNAL:
        assert(regs[0] == EVENT_HANDLE);
        regs[0] = immediate == DM_A32_SVC_CLEAR_EVENT ? 0 : 0xfa01;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_WAIT_SYNCHRONIZATION:
        assert(regs[0] == 0x55667788 && regs[1] == 0x3100 && regs[2] == 2);
        assert(regs[3] == 0x11223344 && regs[4] == 0xdecafbad);
        return DM_A32_SVC_THREAD_BLOCK;
    case DM_A32_SVC_CANCEL_SYNCHRONIZATION:
        assert(regs[0] == WORKER_HANDLE);
        regs[0] = 0;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_ARBITRATE_LOCK:
        assert(regs[0] == 0x1001 && regs[1] == DATA_ADDRESS && regs[2] == WORKER_HANDLE);
        return DM_A32_SVC_THREAD_BLOCK;
    case DM_A32_SVC_ARBITRATE_UNLOCK:
        assert(regs[0] == DATA_ADDRESS);
        regs[0] = 0;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_GET_THREAD_PRIORITY:
        assert(regs[1] == WORKER_HANDLE);
        regs[0] = 0;
        regs[1] = 37;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_SET_THREAD_PRIORITY:
        assert(regs[0] == WORKER_HANDLE && regs[1] == 42);
        regs[0] = 0;
        return DM_A32_SVC_RESUME;
    case DM_A32_SVC_GET_THREAD_ID:
        return DM_A32_SVC_ERROR;
    default:
        assert(0);
        return DM_A32_SVC_ERROR;
    }
}

static int map_transfer_memory(void *context, uint32_t dst, uint32_t src,
                               uint64_t size, int unmap)
{
    struct fixture *f = context;
    assert(dst == 0x90001000 && src == 0x80001000 && size == 0x26000);
    f->transfer_map_calls++;
    return 0;
}

int main(void)
{
    struct fixture f = {0};
    struct dm_a32_boot_svc svc = {
        .context = &f, .query_memory = query, .read_memory = read_memory,
        .write_memory = write_memory, .get_info = info, .debug_output = debug_output,
        .set_heap_size = set_heap_size, .map_memory = map_memory,
        .map_transfer_memory = map_transfer_memory,
        .main_thread_handle = 0x1001, .main_thread_priority = 44,
        .main_thread_id = UINT64_C(0xabcde0123456789),
    };
    uint32_t regs[16] = {DATA_ADDRESS, 0x99, 0x1234, 0x77};
    const uint8_t expected[40] = {
        0, 0x10, 0, 0, 0, 0, 0, 0,
        0, 0x18, 0, 0, 0, 0, 0, 0,
        3, 0, 0, 0, 2, 0, 0, 0, 5, 0, 0, 0,
        1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0,
    };
    memset(f.memory, 0x7f, sizeof f.memory);
    assert(dm_a32_boot_handle_svc(&svc, 0x06, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == 0 && regs[2] == 0x1234 && regs[3] == 0x77);
    assert(memcmp(f.memory, expected, sizeof expected) == 0);
    assert(f.memory[40] == 0x7f);

    regs[0] = DATA_ADDRESS;
    regs[2] = 0;
    assert(dm_a32_boot_handle_svc(&svc, 0x06, regs) == DM_A32_SVC_RESUME);
    assert(f.memory[8] == 0 && f.memory[12] == 1);

    regs[0] = UINT32_MAX - 10;
    assert(dm_a32_boot_handle_svc(&svc, 0x06, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == INVALID_POINTER);
    regs[0] = DATA_ADDRESS;
    regs[2] = 999;
    assert(dm_a32_boot_handle_svc(&svc, 0x06, regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_BAD_MAPPING);

    regs[0] = 0x55667788;
    regs[1] = 18;
    regs[2] = 0xffff8001;
    regs[3] = 0x11223344;
    assert(dm_a32_boot_handle_svc(&svc, 0x29, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == 0x1995e000 && regs[2] == 0x01004870);
    assert(dm_a32_boot_handle_svc(&svc, 0x29, regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_UNKNOWN_INFO);

    regs[0] = DATA_ADDRESS;
    regs[1] = 600;
    assert(dm_a32_boot_handle_svc(&svc, 0x27, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && f.debug_bytes == 600);
    regs[0] = UINT32_MAX;
    regs[1] = 2;
    assert(dm_a32_boot_handle_svc(&svc, 0x27, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == INVALID_POINTER && f.debug_bytes == 600);

    regs[1] = 0x400000;
    assert(dm_a32_boot_handle_svc(&svc, 0x01, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == HEAP_ADDRESS && f.heap_size == 0x400000);
    regs[1] = 0x200001;
    assert(dm_a32_boot_handle_svc(&svc, 0x01, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == INVALID_SIZE && f.heap_size == 0x400000);
    regs[1] = 0xc00000;
    assert(dm_a32_boot_handle_svc(&svc, 0x01, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == OUT_OF_MEMORY && f.heap_size == 0x400000);
    regs[1] = 0xa00000;
    assert(dm_a32_boot_handle_svc(&svc, 0x01, regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_HEAP_ERROR && f.heap_size == 0x400000);
    regs[1] = 0;
    assert(dm_a32_boot_handle_svc(&svc, 0x01, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == HEAP_ADDRESS && f.heap_size == 0);

    uint32_t map_regs[16] = {0xb000, 0x3000, 0x4000, 0x0badcafe};
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == 0 && map_regs[1] == 0x3000 && map_regs[2] == 0x4000);
    assert(map_regs[3] == 0x0badcafe && f.map_calls == 1 && !f.last_map_was_unmap);
    map_regs[0] = 0xb000;
    assert(dm_a32_boot_handle_svc(&svc, 0x05, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == 0 && f.map_calls == 2 && f.last_map_was_unmap);
    map_regs[0] = 0xb001;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_ADDRESS && f.map_calls == 2);
    map_regs[0] = 0xb000;
    map_regs[2] = 0x4001;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_SIZE && f.map_calls == 2);
    map_regs[0] = 0xb000;
    map_regs[2] = 0;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_SIZE && f.map_calls == 2);
    map_regs[0] = 0xb000;
    map_regs[1] = 0xfffff000;
    map_regs[2] = 0x4000;
    assert(dm_a32_boot_handle_svc(&svc, 0x05, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_CURRENT_MEMORY && f.map_calls == 2);
    map_regs[0] = 0xfffff000;
    map_regs[1] = 0x3000;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_MEMORY_REGION && f.map_calls == 2);
    map_regs[0] = 0x9000;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_RESUME);
    assert(map_regs[0] == INVALID_MEMORY_REGION && f.map_calls == 3);
    map_regs[0] = 0xa000;
    assert(dm_a32_boot_handle_svc(&svc, 0x04, map_regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_MAP_ERROR && f.map_calls == 4);

    regs[1] = 0x1001;
    assert(dm_a32_boot_handle_svc(&svc, 0x0c, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == 44);
    regs[1] = 0xffff8000;
    assert(dm_a32_boot_handle_svc(&svc, 0x25, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == 0x23456789 && regs[2] == 0x0abcde01);
    regs[1] = 0xffff8001;
    assert(dm_a32_boot_handle_svc(&svc, 0x0c, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == INVALID_HANDLE);
    regs[1] = 0;
    assert(dm_a32_boot_handle_svc(&svc, 0x25, regs) == DM_A32_SVC_RESUME);
    assert(regs[0] == INVALID_HANDLE);

    uint32_t transfer_regs[16] = {0x55667788, 0x80001000, 0x26000, 0};
    assert(dm_a32_boot_handle_svc(&svc, 0x15, transfer_regs) == DM_A32_SVC_RESUME);
    uint32_t transfer = transfer_regs[1];
    assert(transfer_regs[0] == 0 && dm_a32_boot_svc_owns_transfer_memory(&svc, transfer));
    uint32_t map_transfer[16] = {transfer, 0x90001000, 0x26000, 3};
    assert(dm_a32_boot_handle_svc(&svc, 0x51, map_transfer) == DM_A32_SVC_RESUME);
    assert(map_transfer[0] == 0 && f.transfer_map_calls == 1);
    uint32_t unmap_transfer[16] = {transfer};
    assert(dm_a32_boot_handle_svc(&svc, 0x52, unmap_transfer) == DM_A32_SVC_RESUME);
    assert(unmap_transfer[0] == 0 && f.transfer_map_calls == 2);
    assert(dm_a32_boot_handle_svc(&svc, 0x16, (uint32_t[]){transfer}) == DM_A32_SVC_RESUME);
    assert(!dm_a32_boot_svc_owns_transfer_memory(&svc, transfer));

    uint32_t thread_regs[16] = {44, 0x4101, 0x3100, 0x9000, 1};
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_CREATE_THREAD, thread_regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_MISSING_CALLBACK && f.last_thread_svc == 0);
    svc.thread_svc = thread_svc;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_CREATE_THREAD, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == 0 && thread_regs[1] == WORKER_HANDLE && thread_regs[2] == 0x3100);
    assert(thread_regs[3] == 0x9000 && thread_regs[4] == 1);
    assert(f.last_thread_svc == DM_A32_SVC_CREATE_THREAD);
    thread_regs[0] = WORKER_HANDLE;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_START_THREAD, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_START_THREAD);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_START_THREAD, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == INVALID_HANDLE);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_GET_THREAD_PRIORITY, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == 0 && thread_regs[1] == 37);
    thread_regs[0] = WORKER_HANDLE; thread_regs[1] = 42;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_SET_THREAD_PRIORITY, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_SET_THREAD_PRIORITY);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_GET_THREAD_ID, thread_regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_THREAD_ERROR && f.last_thread_svc == DM_A32_SVC_GET_THREAD_ID);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_EXIT_THREAD, thread_regs) == DM_A32_SVC_THREAD_EXIT);
    assert(svc.last_error == DM_A32_SVC_NO_ERROR && f.last_thread_svc == DM_A32_SVC_EXIT_THREAD);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_SLEEP_THREAD, thread_regs) == DM_A32_SVC_THREAD_YIELD);
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER, thread_regs) == DM_A32_SVC_RESUME);
    assert(thread_regs[0] == 1);

    uint32_t affinity_regs[16] = {WORKER_HANDLE, 2, 4, 0};
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_SET_THREAD_CORE_MASK, affinity_regs) == DM_A32_SVC_RESUME);
    assert(affinity_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_SET_THREAD_CORE_MASK);
    affinity_regs[2] = WORKER_HANDLE;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_GET_THREAD_CORE_MASK, affinity_regs) == DM_A32_SVC_RESUME);
    assert(affinity_regs[0] == 0 && affinity_regs[1] == 2 && affinity_regs[2] == 4 && affinity_regs[3] == 0);
    assert(f.last_thread_svc == DM_A32_SVC_GET_THREAD_CORE_MASK);

    uint32_t event_regs[16] = {EVENT_HANDLE};
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_CLEAR_EVENT, event_regs) == DM_A32_SVC_RESUME);
    assert(event_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_CLEAR_EVENT);
    event_regs[0] = EVENT_HANDLE;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_RESET_SIGNAL, event_regs) == DM_A32_SVC_RESUME);
    assert(event_regs[0] == 0xfa01 && f.last_thread_svc == DM_A32_SVC_RESET_SIGNAL);

    uint32_t wait_regs[16] = {0x55667788, 0x3100, 2, 0x11223344, 0xdecafbad};
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_WAIT_SYNCHRONIZATION, wait_regs) == DM_A32_SVC_THREAD_BLOCK);
    assert(f.last_thread_svc == DM_A32_SVC_WAIT_SYNCHRONIZATION && svc.last_error == DM_A32_SVC_NO_ERROR);
    wait_regs[0] = WORKER_HANDLE;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_CANCEL_SYNCHRONIZATION, wait_regs) == DM_A32_SVC_RESUME);
    assert(wait_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_CANCEL_SYNCHRONIZATION);
    uint32_t mutex_regs[16] = {0x1001, DATA_ADDRESS, WORKER_HANDLE};
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_ARBITRATE_LOCK, mutex_regs) == DM_A32_SVC_THREAD_BLOCK);
    mutex_regs[0] = DATA_ADDRESS;
    assert(dm_a32_boot_handle_svc(&svc, DM_A32_SVC_ARBITRATE_UNLOCK, mutex_regs) == DM_A32_SVC_RESUME);
    assert(mutex_regs[0] == 0 && f.last_thread_svc == DM_A32_SVC_ARBITRATE_UNLOCK);

    regs[0] = 0x80000000;
    assert(dm_a32_boot_handle_svc(&svc, 0x26, regs) == DM_A32_SVC_RESUME);
    regs[0] = 1;
    assert(dm_a32_boot_handle_svc(&svc, 0x26, regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_GUEST_BREAK);
    assert(dm_a32_boot_handle_svc(&svc, 0x21, regs) == DM_A32_SVC_ERROR);
    assert(svc.last_error == DM_A32_SVC_UNSUPPORTED);
    assert(dm_a32_boot_handle_svc(&svc, 0x07, regs) == DM_A32_SVC_EXIT);
    assert(svc.last_error == DM_A32_SVC_NO_ERROR);
    return 0;
}
