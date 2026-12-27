#include "../aarch32/aarch32_boot_svc.h"
#include "../aarch32/aarch32_cpu.h"
#include "../aarch32/aarch32_threads.h"

#include <assert.h>
#include <string.h>

enum { MEMORY_BASE = 0x2000, MEMORY_SIZE = 256, TLS_BASE = 0x5000,
       ARM_ENTRY = 0x8000, THUMB_ENTRY = 0x9001, STACK_TOP = 0xa000,
       CLOSE_HANDLE = 0x16 };

struct fixture {
    uint8_t memory[MEMORY_SIZE];
    uint64_t now;
    unsigned allocs, frees;
    int read_only;
};

static int read_memory(void *opaque, uint32_t address, void *out, size_t size)
{
    struct fixture *f = opaque;
    if (address < MEMORY_BASE || address > MEMORY_BASE + MEMORY_SIZE ||
        size > MEMORY_BASE + MEMORY_SIZE - address) return -1;
    memcpy(out, f->memory + (address - MEMORY_BASE), size);
    return 0;
}

static int write_memory(void *opaque, uint32_t address, const void *in, size_t size)
{
    struct fixture *f = opaque;
    if (f->read_only || address < MEMORY_BASE || address > MEMORY_BASE + MEMORY_SIZE ||
        size > MEMORY_BASE + MEMORY_SIZE - address) return -1;
    memcpy(f->memory + (address - MEMORY_BASE), in, size);
    return 0;
}

static int check_entry_stack(void *opaque, uint32_t entry, uint32_t stack)
{
    (void)opaque;
    return (entry == ARM_ENTRY || entry == THUMB_ENTRY) && stack == STACK_TOP ? 0 : -1;
}

static int allocate_tls(void *opaque, uint32_t *address)
{
    struct fixture *f = opaque;
    *address = TLS_BASE + ++f->allocs * 0x200;
    return 0;
}

static void free_tls(void *opaque, uint32_t address)
{
    struct fixture *f = opaque;
    assert(address > TLS_BASE && address <= TLS_BASE + f->allocs * 0x200);
    ++f->frees;
}

static uint64_t now_ns(void *opaque)
{
    const struct fixture *f = opaque;
    return f->now;
}

static struct dm_a32_threads *new_threads(struct fixture *f)
{
    const struct dm_a32_thread_ops ops = {
        .context = f, .read_memory = read_memory, .write_memory = write_memory,
        .check_entry_stack = check_entry_stack, .allocate_tls = allocate_tls,
        .free_tls = free_tls, .now_ns = now_ns,
    };
    struct dm_a32_threads *threads = dm_a32_threads_create(&ops, ARM_ENTRY, STACK_TOP, TLS_BASE, 44);
    assert(threads);
    return threads;
}

static void set_word(struct fixture *f, unsigned offset, uint32_t value)
{
    assert(offset <= MEMORY_SIZE - 4);
    for (unsigned i = 0; i < 4; i++) f->memory[offset + i] = (uint8_t)(value >> (8 * i));
}

static uint32_t get_word(const struct fixture *f, unsigned offset)
{
    assert(offset <= MEMORY_SIZE - 4);
    return f->memory[offset] | (uint32_t)f->memory[offset + 1] << 8 |
        (uint32_t)f->memory[offset + 2] << 16 | (uint32_t)f->memory[offset + 3] << 24;
}

static int svc(struct dm_a32_threads *threads, uint32_t immediate,
               uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3, uint32_t r4)
{
    uint32_t *regs = dm_a32_threads_current(threads)->regs;
    regs[0] = r0;
    regs[1] = r1;
    regs[2] = r2;
    regs[3] = r3;
    regs[4] = r4;
    return dm_a32_threads_svc(threads, immediate, regs);
}

static uint32_t create_worker(struct dm_a32_threads *threads, uint32_t entry, uint32_t priority)
{
    assert(svc(threads, DM_A32_SVC_CREATE_THREAD, priority, entry, 0x12345678, STACK_TOP, 1) == DM_A32_SVC_RESUME);
    const uint32_t *regs = dm_a32_threads_current(threads)->regs;
    assert(regs[0] == 0 && regs[2] == 0x12345678 && regs[3] == STACK_TOP && regs[4] == 1);
    return regs[1];
}

static void start_worker(struct dm_a32_threads *threads, uint32_t handle)
{
    assert(svc(threads, DM_A32_SVC_START_THREAD, handle, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
}

static void select_thread(struct dm_a32_threads *threads, int rotate, uint32_t handle)
{
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, rotate, &sleep_ns) == 1);
    assert(dm_a32_threads_handle(threads) == handle);
}

static void test_start_lower_priority_on_same_core(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 45);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, 0, 1, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_START_THREAD, worker, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    select_thread(threads, 0, DM_A32_MAIN_THREAD_HANDLE);
    select_thread(threads, 1, worker);
    dm_a32_threads_destroy(threads);
}

static void test_thread_lifecycle(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    struct dm_a32_cpu_context *main = dm_a32_threads_current(threads);
    assert(main->regs[0] == 0 && main->regs[1] == DM_A32_MAIN_THREAD_HANDLE && main->tls_readonly == TLS_BASE);
    main->fpscr = 0x01000000;
    assert(svc(threads, DM_A32_SVC_CREATE_THREAD, 64, ARM_ENTRY, 0, STACK_TOP, 1) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0xe001 && f.allocs == 0);
    assert(svc(threads, DM_A32_SVC_CREATE_THREAD, 44, ARM_ENTRY, 0, STACK_TOP, 4) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0xe201 && f.allocs == 0);
    assert(svc(threads, DM_A32_SVC_CREATE_THREAD, 44, ARM_ENTRY + 2, 0, STACK_TOP, 1) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0xcc01 && f.allocs == 0);
    const uint32_t worker = create_worker(threads, THUMB_ENTRY, 41);
    assert(worker == DM_A32_MAIN_THREAD_HANDLE + 1 && f.allocs == 1);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE); // Created is not runnable.
    assert(svc(threads, DM_A32_SVC_GET_THREAD_ID, 0, worker, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0 && main->regs[1] == 2 && main->regs[2] == 0);
    start_worker(threads, worker);
    assert(svc(threads, DM_A32_SVC_START_THREAD, worker, 1, 2, 3, 4) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0xfa01 && main->regs[1] == 1);
    select_thread(threads, 0, DM_A32_MAIN_THREAD_HANDLE);

    set_word(&f, 0, worker);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, UINT32_MAX, MEMORY_BASE, 1, UINT32_MAX, 99) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, worker);
    struct dm_a32_cpu_context *child = dm_a32_threads_current(threads);
    assert(child->regs[0] == 0x12345678 && child->regs[1] == 0 && child->regs[13] == STACK_TOP);
    assert(child->regs[14] == 0 && child->regs[15] == THUMB_ENTRY - 1 && child->cpsr == 0x30);
    assert(child->fpscr == main->fpscr && child->tls_readonly == TLS_BASE + 0x200 && child->tls_readwrite == 0);
    assert(svc(threads, DM_A32_SVC_GET_THREAD_PRIORITY, 0, 0xffff8000, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0 && child->regs[1] == 41);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_PRIORITY, 0xffff8000, 39, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_GET_THREAD_PRIORITY, 0, 0xffff8000, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0 && child->regs[1] == 39);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_PRIORITY, 0xffff8000, 64, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0xe001);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_PRIORITY, 0xffff7fff, 39, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0xe401);
    assert(svc(threads, DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER, 0, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 1);
    assert(svc(threads, CLOSE_HANDLE, worker, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(child->regs[0] == 0 && f.frees == 0);
    assert(svc(threads, DM_A32_SVC_EXIT_THREAD, 0, 0, 0, 0, 0) == DM_A32_SVC_THREAD_EXIT);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(main->regs[0] == 0 && main->regs[1] == 0 && main->regs[4] == 99 && f.frees == 1);
    assert(dm_a32_threads_owns_handle(threads, worker));
    assert(!dm_a32_threads_owns_handle(threads, 0xd1000));
    const uint32_t second = create_worker(threads, ARM_ENTRY, 41);
    assert(second > worker);
    assert(svc(threads, CLOSE_HANDLE, worker, 1, 2, 3, 4) == DM_A32_SVC_RESUME);
    assert(main->regs[0] == 0xe401 && main->regs[1] == 1);
    assert(svc(threads, CLOSE_HANDLE, second, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(f.frees == 2); // Closing an unstarted thread relinquishes its allocation.
    assert(svc(threads, DM_A32_SVC_EXIT_THREAD, 0, 0, 0, 0, 0) == DM_A32_SVC_THREAD_EXIT);
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == -1);
    dm_a32_threads_destroy(threads);
    assert(f.allocs == f.frees);
}

static void test_waits_and_timers(void)
{
    struct fixture f = {.now = 10};
    struct dm_a32_threads *threads = new_threads(&f);
    uint32_t *main_regs = dm_a32_threads_current(threads)->regs;
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 44);
    set_word(&f, 0, worker);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 1, 0, 9) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xea01 && main_regs[1] == MEMORY_BASE && main_regs[4] == 9);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 5, 0, 1, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xe601);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 5, MEMORY_BASE, 65, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xee01);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 5, MEMORY_BASE, 1, 1, 99) == DM_A32_SVC_THREAD_BLOCK);
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0);
    assert(sleep_ns == UINT64_C(0x100000005)); // Timeout high word is r3.
    f.now += sleep_ns;
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(main_regs[0] == 0xea01 && main_regs[1] == MEMORY_BASE);

    start_worker(threads, worker);
    select_thread(threads, 1, worker);
    set_word(&f, 0, DM_A32_MAIN_THREAD_HANDLE);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, UINT32_MAX - 1, MEMORY_BASE, 1, UINT32_MAX, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(svc(threads, DM_A32_SVC_CANCEL_SYNCHRONIZATION, worker, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0);
    select_thread(threads, 1, worker);
    uint32_t *child_regs = dm_a32_threads_current(threads)->regs;
    assert(child_regs[0] == 0xec01 && child_regs[1] == MEMORY_BASE);
    assert(svc(threads, DM_A32_SVC_CANCEL_SYNCHRONIZATION, 0xffff8000, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 10, MEMORY_BASE, 1, 0, 0) == DM_A32_SVC_RESUME);
    assert(child_regs[0] == 0xec01 && child_regs[1] == MEMORY_BASE);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, 2, 1, 0, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, 10, 0, 0, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns == 10);
    f.now += UINT64_C(0x100000002);
    select_thread(threads, 1, worker);
    assert(child_regs[0] == 2 && child_regs[1] == 1);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, UINT32_MAX - 1, UINT32_MAX, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, UINT32_MAX - 2, UINT32_MAX, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(svc(threads, DM_A32_SVC_EXIT_THREAD, 0, 0, 0, 0, 0) == DM_A32_SVC_THREAD_EXIT);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    set_word(&f, 0, DM_A32_MAIN_THREAD_HANDLE);
    set_word(&f, 4, worker);
    set_word(&f, 8, worker);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 3, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0 && main_regs[1] == 1);
    dm_a32_threads_destroy(threads);
    assert(f.allocs == f.frees);
}

static void expect_core_mask(struct dm_a32_threads *threads, uint32_t handle,
                             int32_t ideal_core, uint32_t mask)
{
    assert(svc(threads, DM_A32_SVC_GET_THREAD_CORE_MASK, 0xaabbccdd, 0x11223344,
               handle, 0x55667788, 0x1234) == DM_A32_SVC_RESUME);
    const uint32_t *regs = dm_a32_threads_current(threads)->regs;
    assert(regs[0] == 0 && regs[1] == (uint32_t)ideal_core && regs[2] == mask && regs[3] == 0);
    assert(regs[4] == 0x1234);
}

static void test_thread_core_masks(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t self = 0xffff8000;
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 44);
    expect_core_mask(threads, self, 0, 1);
    expect_core_mask(threads, worker, 1, 2);

    uint32_t *regs = dm_a32_threads_current(threads)->regs;
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, 2, 4, 0, 0x4321) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && regs[1] == 2 && regs[2] == 4 && regs[3] == 0 && regs[4] == 0x4321);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, (uint32_t)-3, 6, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    expect_core_mask(threads, worker, 2, 6);

    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, (uint32_t)-3, 2, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe801);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe801);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, 3, 4, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe801);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, 4, 4, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe201);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, worker, (uint32_t)-1, 4, 1, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe201);
    expect_core_mask(threads, worker, 2, 6);

    start_worker(threads, worker);
    select_thread(threads, 1, worker);
    regs = dm_a32_threads_current(threads)->regs;
    assert(svc(threads, DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER, 0, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 2);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, self, (uint32_t)-1, 2, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    expect_core_mask(threads, worker, -1, 2);
    assert(svc(threads, DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER, 0, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 1);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, self, (uint32_t)-2, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    expect_core_mask(threads, self, 0, 1);

    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, self, 3, 8, 0, 0) == DM_A32_SVC_RESUME);
    regs = dm_a32_threads_current(threads)->regs;
    assert(regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_CREATE_THREAD, 44, ARM_ENTRY, 0, STACK_TOP,
               (uint32_t)-2) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    const uint32_t default_worker = regs[1];
    expect_core_mask(threads, default_worker, 0, 1);
    assert(svc(threads, CLOSE_HANDLE, default_worker, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(svc(threads, DM_A32_SVC_GET_THREAD_CORE_MASK, 0, 0, default_worker, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe401);
    assert(svc(threads, DM_A32_SVC_SET_THREAD_CORE_MASK, default_worker, 0, 1, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xe401);
    dm_a32_threads_destroy(threads);
}

static void test_mutex_priority_handoffs(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t main = DM_A32_MAIN_THREAD_HANDLE, wait_bit = 0x40000000;
    const uint32_t first = create_worker(threads, ARM_ENTRY, 44);
    const uint32_t second = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t third = create_worker(threads, ARM_ENTRY, 33);
    start_worker(threads, first);
    start_worker(threads, second);
    start_worker(threads, third);
    select_thread(threads, 1, first);
    set_word(&f, 0, main);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_LOCK, main, MEMORY_BASE, first, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0); // The wait bit was cleared before entry.
    set_word(&f, 0, main | wait_bit);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_LOCK, main, MEMORY_BASE, first, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, second);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_LOCK, main, MEMORY_BASE, second, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, third);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_LOCK, main, MEMORY_BASE, third, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, main);
    f.read_only = 1;
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0xd401 && get_word(&f, 0) == (main | wait_bit));
    select_thread(threads, 1, main);
    f.read_only = 0;
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == (second | wait_bit));
    select_thread(threads, 1, second);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == (third | wait_bit));
    select_thread(threads, 1, third);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == first);
    select_thread(threads, 1, main);
    select_thread(threads, 1, first);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 0) == 0);
    dm_a32_threads_destroy(threads);
    assert(f.allocs == f.frees);
}

static void test_condition_mutex_handoff(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t main = DM_A32_MAIN_THREAD_HANDLE, wait_bit = 0x40000000;
    const uint32_t key = MEMORY_BASE + 4;
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 33);
    start_worker(threads, worker);
    select_thread(threads, 1, worker);
    set_word(&f, 0, main | wait_bit);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_LOCK, main, MEMORY_BASE, worker, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, main);
    uint32_t *main_regs = dm_a32_threads_current(threads)->regs;

    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key + 1, main,
               UINT32_MAX, UINT32_MAX) == DM_A32_SVC_THREAD_BLOCK);
    assert(get_word(&f, 0) == worker && get_word(&f, 4) == 1);
    select_thread(threads, 1, worker);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY, key + 2, 1, 0, 5, 6) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 0) == (worker | wait_bit) && get_word(&f, 4) == 0);
    assert(dm_a32_threads_current(threads)->regs[0] == key + 2);
    select_thread(threads, 1, worker);
    assert(main_regs[0] == MEMORY_BASE);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == main);
    select_thread(threads, 1, main);
    assert(main_regs[0] == 0 && main_regs[1] == key + 1);
    dm_a32_threads_destroy(threads);
}

static void test_condition_signal_count(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t main = DM_A32_MAIN_THREAD_HANDLE, wait_bit = 0x40000000;
    const uint32_t key = MEMORY_BASE + 4;
    const uint32_t first = create_worker(threads, ARM_ENTRY, 44);
    const uint32_t second = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t third = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t workers[] = {first, second, third};
    for (unsigned i = 0; i < sizeof workers / sizeof *workers; ++i) start_worker(threads, workers[i]);
    for (unsigned i = 0; i < sizeof workers / sizeof *workers; ++i) {
        select_thread(threads, 1, workers[i]);
        set_word(&f, 0, workers[i]);
        assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key, workers[i],
                   UINT32_MAX, UINT32_MAX) == DM_A32_SVC_THREAD_BLOCK);
        assert(get_word(&f, 0) == 0 && get_word(&f, 4) == 1);
    }
    select_thread(threads, 1, main);
    assert(svc(threads, DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY, key, 1, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == second && get_word(&f, 4) == 1);
    select_thread(threads, 1, second);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY, key, UINT32_MAX, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 0) == (second | wait_bit) && get_word(&f, 4) == 0);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == (third | wait_bit));
    select_thread(threads, 1, third);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == first);
    select_thread(threads, 1, main);
    select_thread(threads, 1, first);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    dm_a32_threads_destroy(threads);
}

static void test_condition_timeouts(void)
{
    struct fixture f = {.now = 10};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t main = DM_A32_MAIN_THREAD_HANDLE, wait_bit = 0x40000000;
    const uint32_t key = MEMORY_BASE + 4;
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 33);
    uint32_t *main_regs = dm_a32_threads_current(threads)->regs;
    set_word(&f, 0, main);
    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE + 2, key, main,
               0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xcc01 && get_word(&f, 0) == main && get_word(&f, 4) == 0);
    f.read_only = 1;
    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key, main,
               5, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xd401 && get_word(&f, 0) == main);
    f.read_only = 0;
    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key, main,
               0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xea01 && get_word(&f, 0) == 0 && get_word(&f, 4) == 1);
    assert(svc(threads, DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY, key, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 4) == 0);

    set_word(&f, 0, main);
    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key, main,
               5, 1) == DM_A32_SVC_THREAD_BLOCK);
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns == UINT64_C(0x100000005));
    f.now += sleep_ns;
    select_thread(threads, 1, main);
    assert(main_regs[0] == 0xea01 && main_regs[1] == key && main_regs[4] == 1);
    assert(get_word(&f, 0) == 0 && get_word(&f, 4) == 1);

    start_worker(threads, worker);
    select_thread(threads, 1, worker);
    set_word(&f, 0, worker);
    assert(svc(threads, DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC, MEMORY_BASE, key, worker,
               5, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, main);
    set_word(&f, 0, main);
    assert(svc(threads, DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY, key, 1, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 0) == (main | wait_bit) && get_word(&f, 4) == 0);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, 50, 0, 0, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns == 5);
    f.now += 5;
    select_thread(threads, 1, worker);
    assert(dm_a32_threads_current(threads)->regs[0] == 0xea01 && get_word(&f, 0) == (main | wait_bit));
    f.now += 45;
    select_thread(threads, 1, main);
    assert(svc(threads, DM_A32_SVC_ARBITRATE_UNLOCK, MEMORY_BASE, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(get_word(&f, 0) == 0);
    dm_a32_threads_destroy(threads);
}

struct event_source {
    int pending;
};

static int poll_event_signal(void *opaque)
{
    struct event_source *source = opaque;
    const int pending = source->pending;
    source->pending = 0;
    return pending;
}

static void test_address_arbiter(void)
{
    enum { WAIT_IF_LESS, DECREMENT_WAIT_IF_LESS, WAIT_IF_EQUAL };
    enum { SIGNAL, INCREMENT_IF_EQUAL, MODIFY_BY_WAITERS_IF_EQUAL };
    const uint32_t wait = DM_A32_SVC_WAIT_FOR_ADDRESS, signal = DM_A32_SVC_SIGNAL_TO_ADDRESS;
    const uint32_t main = DM_A32_MAIN_THREAD_HANDLE, forever = UINT32_MAX;
    struct fixture f = {.now = 10};
    struct dm_a32_threads *threads = new_threads(&f);
    const uint32_t *main_regs = dm_a32_threads_current(threads)->regs;
    set_word(&f, 0, 5);
    assert(svc(threads, wait, MEMORY_BASE + 1, WAIT_IF_EQUAL, 5, forever, forever) == DM_A32_SVC_RESUME && main_regs[0] == 0xcc01);
    assert(svc(threads, wait, MEMORY_BASE, 3, 5, forever, forever) == DM_A32_SVC_RESUME && main_regs[0] == 0xf001);
    assert(svc(threads, wait, MEMORY_BASE, WAIT_IF_EQUAL, 4, forever, forever) == DM_A32_SVC_RESUME && main_regs[0] == 0xfa01);
    assert(svc(threads, wait, MEMORY_BASE, WAIT_IF_LESS, 5, forever, forever) == DM_A32_SVC_RESUME && main_regs[0] == 0xfa01);
    assert(svc(threads, wait, MEMORY_BASE, DECREMENT_WAIT_IF_LESS, 6, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xea01 && get_word(&f, 0) == 4);

    const uint32_t workers[] = {create_worker(threads, ARM_ENTRY, 44), create_worker(threads, ARM_ENTRY, 33)};
    for (unsigned i = 0; i < 2; ++i) start_worker(threads, workers[i]);
    for (unsigned i = 0; i < 2; ++i) {
        select_thread(threads, 1, workers[i]);
        assert(svc(threads, wait, MEMORY_BASE, WAIT_IF_EQUAL, 4, forever, forever) == DM_A32_SVC_THREAD_BLOCK);
    }
    select_thread(threads, 1, main);
    assert(svc(threads, signal, MEMORY_BASE + 4, SIGNAL, 0, forever, 0) == DM_A32_SVC_RESUME && main_regs[0] == 0);
    assert(svc(threads, signal, MEMORY_BASE, INCREMENT_IF_EQUAL, 9, 1, 0) == DM_A32_SVC_RESUME && main_regs[0] == 0xfa01);
    assert(svc(threads, signal, MEMORY_BASE, MODIFY_BY_WAITERS_IF_EQUAL, 4, 1, 0) == DM_A32_SVC_THREAD_YIELD);
    assert(get_word(&f, 0) == 4);   // one waiter is left, so the value stays
    select_thread(threads, 1, workers[1]);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, wait, MEMORY_BASE, WAIT_IF_EQUAL, 4, 5, 0) == DM_A32_SVC_THREAD_BLOCK);
    f.now += 5;
    select_thread(threads, 1, main);
    select_thread(threads, 1, workers[1]);
    assert(dm_a32_threads_current(threads)->regs[0] == 0xea01);
    assert(svc(threads, DM_A32_SVC_EXIT_THREAD, 0, 0, 0, 0, 0) == DM_A32_SVC_THREAD_EXIT);
    select_thread(threads, 1, main);
    assert(svc(threads, signal, MEMORY_BASE, INCREMENT_IF_EQUAL, 4, 0, 0) == DM_A32_SVC_THREAD_YIELD && get_word(&f, 0) == 5);
    dm_a32_threads_destroy(threads);
}

static void test_readable_event_reset(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    struct event_source source = {0};
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t event = dm_a32_threads_create_event(threads, 1, poll_event_signal, &source);
    assert(event && event != worker && dm_a32_threads_has_event(threads, event));
    assert(dm_a32_threads_owns_handle(threads, event));
    uint32_t *regs = dm_a32_threads_current(threads)->regs;
    set_word(&f, 0, worker);
    set_word(&f, 4, event);
    set_word(&f, 8, event);
    for (unsigned i = 0; i < 2; ++i) {
        assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 3, 0, 0) == DM_A32_SVC_RESUME);
        assert(regs[0] == 0 && regs[1] == 1);
    }
    assert(svc(threads, DM_A32_SVC_RESET_SIGNAL, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_RESET_SIGNAL, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xfa01);
    assert(svc(threads, DM_A32_SVC_CLEAR_EVENT, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0);
    source.pending = 1;
    assert(svc(threads, DM_A32_SVC_CLEAR_EVENT, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && !source.pending);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 3, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0xea01 && regs[1] == MEMORY_BASE);
    source.pending = 1;
    assert(svc(threads, DM_A32_SVC_RESET_SIGNAL, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(regs[0] == 0 && !source.pending);
    dm_a32_threads_close_event(threads, event);
    assert(!dm_a32_threads_has_event(threads, event) && dm_a32_threads_owns_handle(threads, event));
    dm_a32_threads_destroy(threads);
}

static void test_readable_event_close_while_waiting(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    struct event_source source = {0};
    const uint32_t worker = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t event = dm_a32_threads_create_event(threads, 0, poll_event_signal, &source);
    start_worker(threads, worker);
    set_word(&f, 0, worker);
    set_word(&f, 4, event);
    select_thread(threads, 1, worker);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, UINT32_MAX, MEMORY_BASE, 2,
               UINT32_MAX, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    uint32_t *main_regs = dm_a32_threads_current(threads)->regs;
    assert(svc(threads, CLOSE_HANDLE, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0 && dm_a32_threads_has_event(threads, event));
    assert(svc(threads, CLOSE_HANDLE, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xe401);
    const uint32_t replacement = dm_a32_threads_create_event(threads, 1, NULL, NULL);
    assert(replacement && replacement != event);
    set_word(&f, 0, replacement);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 2, 0, 0) == DM_A32_SVC_RESUME);
    assert(main_regs[0] == 0xe401 && main_regs[1] == MEMORY_BASE);
    assert(svc(threads, DM_A32_SVC_SLEEP_THREAD, 20000000, 0, 0, 0, 0) == DM_A32_SVC_THREAD_BLOCK);
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns == 5000000);
    source.pending = 1;
    select_thread(threads, 1, worker);
    uint32_t *worker_regs = dm_a32_threads_current(threads)->regs;
    assert(worker_regs[0] == 0 && worker_regs[1] == 1);
    assert(!dm_a32_threads_has_event(threads, event));
    assert(svc(threads, DM_A32_SVC_RESET_SIGNAL, replacement, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(worker_regs[0] == 0);
    dm_a32_threads_destroy(threads);
}

static void test_readable_event_shared_wait(void)
{
    struct fixture f = {0};
    struct dm_a32_threads *threads = new_threads(&f);
    struct event_source source = {0};
    const uint32_t event = dm_a32_threads_create_event(threads, 0, poll_event_signal, &source);
    const uint32_t first = create_worker(threads, ARM_ENTRY, 33);
    const uint32_t second = create_worker(threads, ARM_ENTRY, 33);
    start_worker(threads, first);
    start_worker(threads, second);
    set_word(&f, 0, event);
    select_thread(threads, 1, first);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, UINT32_MAX, MEMORY_BASE, 1,
               UINT32_MAX, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, second);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, UINT32_MAX, MEMORY_BASE, 1,
               UINT32_MAX, 0) == DM_A32_SVC_THREAD_BLOCK);
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    source.pending = 1;
    // Both parked waits have seen the transition when the main thread resets it.
    assert(svc(threads, DM_A32_SVC_RESET_SIGNAL, event, 0, 0, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0);
    assert(svc(threads, DM_A32_SVC_WAIT_SYNCHRONIZATION, 0, MEMORY_BASE, 1, 0, 0) == DM_A32_SVC_RESUME);
    assert(dm_a32_threads_current(threads)->regs[0] == 0xea01);
    select_thread(threads, 1, first);
    assert(dm_a32_threads_current(threads)->regs[0] == 0 && dm_a32_threads_current(threads)->regs[1] == 0);
    select_thread(threads, 1, second);
    assert(dm_a32_threads_current(threads)->regs[0] == 0 && dm_a32_threads_current(threads)->regs[1] == 0);
    dm_a32_threads_destroy(threads);
}

struct notifications {
    unsigned calls;
    uint32_t message;
    int ready;
};

static int pop_notification(void *opaque, uint32_t *message)
{
    struct notifications *n = opaque;
    ++n->calls;
    if (n->ready < 0) return -1;
    if (!n->ready) return 0;
    n->ready = 0;
    *message = n->message;
    return 1;
}

static void test_notification_delivery(void)
{
    struct fixture f = {.now = 30};
    struct notifications n = {.message = 15};
    struct dm_a32_threads *threads = new_threads(&f);
    uint32_t *regs = dm_a32_threads_current(threads)->regs;
    regs[0] = 0x1234;
    assert(dm_a32_threads_wait_notification(threads, pop_notification, &n) == DM_A32_SVC_THREAD_BLOCK);
    assert(n.calls == 1 && regs[0] == 0x1234);
    uint64_t sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns > 0 && n.calls == 1);
    f.now += sleep_ns;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0 && sleep_ns > 0 && n.calls == 2);
    n.ready = 1;
    f.now += sleep_ns;
    select_thread(threads, 1, DM_A32_MAIN_THREAD_HANDLE);
    assert(n.calls == 3 && regs[0] == 15 && !n.ready);

    n.ready = 1;
    n.message = 30;
    assert(dm_a32_threads_wait_notification(threads, pop_notification, &n) == DM_A32_SVC_RESUME);
    assert(n.calls == 4 && regs[0] == 30 && !n.ready);
    assert(dm_a32_threads_wait_notification(threads, pop_notification, &n) == DM_A32_SVC_THREAD_BLOCK);
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == 0);
    f.now += sleep_ns;
    n.ready = -1;
    assert(dm_a32_threads_select(threads, 1, &sleep_ns) == -2);
    assert(regs[0] == 30);
    dm_a32_threads_destroy(threads);
}

int main(void)
{
    test_start_lower_priority_on_same_core();
    test_thread_lifecycle();
    test_waits_and_timers();
    test_thread_core_masks();
    test_mutex_priority_handoffs();
    test_condition_mutex_handoff();
    test_condition_signal_count();
    test_condition_timeouts();
    test_address_arbiter();
    test_readable_event_reset();
    test_readable_event_close_while_waiting();
    test_readable_event_shared_wait();
    test_notification_delivery();
}
