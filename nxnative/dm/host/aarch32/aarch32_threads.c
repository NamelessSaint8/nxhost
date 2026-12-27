#include "aarch32_threads.h"

#include "aarch32_boot_svc.h"
#include "aarch32_cpu.h"

#include <stdlib.h>

enum {
    SVC_CLOSE_HANDLE = 0x16,
    MAX_WAIT_HANDLES = 64,
    // The A32 startup image does not carry the process's virtual core policy.
    PROCESS_IDEAL_CORE = 0,
    CORE_DONT_CARE = -1,
    CORE_USE_PROCESS = -2,
    CORE_NO_UPDATE = -3,
    EVENT_CAPACITY = 32,
    EXTERNAL_POLL_NS = 5000000,
    // Thread and event handles occupy separate ranges below bootstrap IPC.
    THREAD_HANDLE_END = 0x10000,
    EVENT_HANDLE_START = 0x20000,
    EVENT_HANDLE_END = 0x30000,
    RESULT_INVALID_ADDRESS = 0xcc01,
    RESULT_OUT_OF_RESOURCE = 0xce01,
    RESULT_OUT_OF_HANDLES = 0xd201,
    RESULT_INVALID_CURRENT_MEMORY = 0xd401,
    RESULT_INVALID_PRIORITY = 0xe001,
    RESULT_INVALID_CORE = 0xe201,
    RESULT_INVALID_HANDLE = 0xe401,
    RESULT_INVALID_POINTER = 0xe601,
    RESULT_INVALID_COMBINATION = 0xe801,
    RESULT_TIMEOUT = 0xea01,
    RESULT_CANCELLED = 0xec01,
    RESULT_OUT_OF_RANGE = 0xee01,
    RESULT_INVALID_ENUM = 0xf001,
    RESULT_INVALID_STATE = 0xfa01,
};

static const uint32_t CURRENT_THREAD_HANDLE = 0xffff8000;
static const uint32_t HANDLE_WAIT_MASK = 0x40000000;

enum thread_state { THREAD_FREE, THREAD_CREATED, THREAD_RUNNABLE,
                    THREAD_WAITING, THREAD_SLEEPING, THREAD_LOCK,
                    THREAD_CONDITION, THREAD_ADDRESS, THREAD_NOTIFICATION, THREAD_EXITED };

struct wait_target {
    uint8_t slot;
    uint8_t event;
};

struct guest_event {
    uint32_t handle;
    unsigned wait_refs;
    int handle_open, signaled;
    int (*poll_signal)(void *);
    void *poll_context;
};

struct guest_thread {
    struct dm_a32_cpu_context context;
    uint32_t handle;
    uint32_t tls_address;
    uint32_t priority;
    uint32_t core;
    int32_t ideal_core;
    uint64_t affinity_mask;
    enum thread_state state;
    int handle_open;
    int cancel_pending;
    unsigned wait_refs;
    unsigned wait_count;
    uint64_t deadline;
    struct wait_target wait_targets[MAX_WAIT_HANDLES];
    unsigned lock_owner;
    uint32_t lock_address, lock_tag;
    uint32_t condition_key;   // or the address of a WaitForAddress
    uint64_t wait_ticket;
    int (*notification_poll)(void *, uint32_t *);
    void *notification_context;
};

struct dm_a32_threads {
    struct dm_a32_thread_ops ops;
    struct guest_thread table[DM_A32_THREAD_CAPACITY];
    struct guest_event events[EVENT_CAPACITY];
    uint32_t next_handle, next_event_handle;
    unsigned current;
    uint64_t next_wait_ticket;
};

static int resume(uint32_t regs[16], uint32_t result)
{
    regs[0] = result;
    return DM_A32_SVC_RESUME;
}

static void init_thread(struct guest_thread *thread, uint32_t handle,
                        uint32_t entry, uint32_t arg, uint32_t stack,
                        uint32_t tls, uint32_t priority, uint32_t core)
{
    *thread = (struct guest_thread){
        .handle = handle,
        .tls_address = tls,
        .priority = priority,
        .core = core,
        .ideal_core = (int32_t)core,
        .affinity_mask = UINT64_C(1) << core,
        .state = THREAD_CREATED,
        .handle_open = 1,
    };
    thread->context.regs[0] = arg;
    thread->context.regs[13] = stack;
    thread->context.regs[15] = entry & ~UINT32_C(1);
    thread->context.cpsr = 0x10 | ((entry & 1) << 5);
    thread->context.tls_readonly = tls;
}

struct dm_a32_threads *dm_a32_threads_create(const struct dm_a32_thread_ops *ops,
                                             uint32_t entry, uint32_t stack,
                                             uint32_t tls, uint32_t priority)
{
    if (!ops || !ops->read_memory || !ops->write_memory || !ops->check_entry_stack ||
        !ops->allocate_tls || !ops->free_tls || !ops->now_ns ||
        !tls || priority >= 64)
        return NULL;
    struct dm_a32_threads *threads = calloc(1, sizeof *threads);
    if (!threads) return NULL;
    threads->ops = *ops;
    threads->next_handle = DM_A32_MAIN_THREAD_HANDLE + 1;
    threads->next_event_handle = EVENT_HANDLE_START;
    struct guest_thread *main_thread = &threads->table[0];
    init_thread(main_thread, DM_A32_MAIN_THREAD_HANDLE, entry, 0, stack, tls, priority, PROCESS_IDEAL_CORE);
    // The process's bootstrap entry receives the main thread handle in r1.
    // A CreateThread entry instead receives just its opaque argument in r0.
    main_thread->context.regs[1] = DM_A32_MAIN_THREAD_HANDLE;
    main_thread->state = THREAD_RUNNABLE;
    return threads;
}

static void destroy_slot(struct dm_a32_threads *threads, struct guest_thread *thread)
{
    if (thread->tls_address && thread->handle != DM_A32_MAIN_THREAD_HANDLE)
        threads->ops.free_tls(threads->ops.context, thread->tls_address);
    *thread = (struct guest_thread){0};
}

void dm_a32_threads_destroy(struct dm_a32_threads *threads)
{
    if (!threads) return;
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i)
        destroy_slot(threads, &threads->table[i]);
    free(threads);
}

struct dm_a32_cpu_context *dm_a32_threads_current(struct dm_a32_threads *threads)
{
    return &threads->table[threads->current].context;
}

uint32_t dm_a32_threads_handle(const struct dm_a32_threads *threads)
{
    return threads->table[threads->current].handle;
}

int dm_a32_threads_owns_handle(const struct dm_a32_threads *threads, uint32_t handle)
{
    // Route stale handles as well so CloseHandle reports an invalid handle.
    return (handle >= DM_A32_MAIN_THREAD_HANDLE && handle < threads->next_handle) ||
           (handle >= EVENT_HANDLE_START && handle < threads->next_event_handle);
}

static struct guest_thread *lookup(struct dm_a32_threads *threads, uint32_t handle,
                                   int allow_current)
{
    if (allow_current && handle == CURRENT_THREAD_HANDLE)
        return &threads->table[threads->current];
    if (handle < DM_A32_MAIN_THREAD_HANDLE || handle >= threads->next_handle) return NULL;
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *thread = &threads->table[i];
        if (thread->handle_open && thread->handle == handle) return thread;
    }
    return NULL;
}

static unsigned event_slot(const struct dm_a32_threads *threads, uint32_t handle)
{
    if (handle < EVENT_HANDLE_START || handle >= threads->next_event_handle) return EVENT_CAPACITY;
    for (unsigned i = 0; i < EVENT_CAPACITY; ++i) {
        const struct guest_event *event = &threads->events[i];
        if (event->handle == handle && (event->handle_open || event->wait_refs)) return i;
    }
    return EVENT_CAPACITY;
}

static struct guest_event *lookup_event(struct dm_a32_threads *threads, uint32_t handle)
{
    const unsigned slot = event_slot(threads, handle);
    return slot < EVENT_CAPACITY && threads->events[slot].handle_open ? &threads->events[slot] : NULL;
}

uint32_t dm_a32_threads_create_event(struct dm_a32_threads *threads, int initially_signaled,
                                    int (*poll_signal)(void *), void *opaque)
{
    if (threads->next_event_handle == EVENT_HANDLE_END) return 0;
    for (unsigned i = 0; i < EVENT_CAPACITY; ++i) {
        struct guest_event *event = &threads->events[i];
        if (event->handle_open || event->wait_refs) continue;
        *event = (struct guest_event){
            .handle = threads->next_event_handle++, .handle_open = 1,
            .signaled = initially_signaled != 0, .poll_signal = poll_signal, .poll_context = opaque,
        };
        return event->handle;
    }
    return 0;
}

void dm_a32_threads_close_event(struct dm_a32_threads *threads, uint32_t handle)
{
    struct guest_event *event = lookup_event(threads, handle);
    if (event) event->handle_open = 0;
}

int dm_a32_threads_has_event(const struct dm_a32_threads *threads, uint32_t handle)
{
    return event_slot(threads, handle) < EVENT_CAPACITY;
}

static int poll_events(struct dm_a32_threads *threads)
{
    int has_parked_waiter = 0;
    for (unsigned i = 0; i < EVENT_CAPACITY; ++i) {
        struct guest_event *event = &threads->events[i];
        if (!(event->handle_open || event->wait_refs) || !event->poll_signal) continue;
        if (event->poll_signal(event->poll_context)) event->signaled = 1;
        if (event->wait_refs && !event->signaled) has_parked_waiter = 1;
    }
    return has_parked_waiter;
}

static void reap_threads(struct dm_a32_threads *threads)
{
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *thread = &threads->table[i];
        if (!thread->handle_open && !thread->wait_refs &&
            (thread->state == THREAD_CREATED || thread->state == THREAD_EXITED))
            destroy_slot(threads, thread);
    }
}

static int create_thread(struct dm_a32_threads *threads, uint32_t regs[16])
{
    const uint32_t priority = regs[0], entry = regs[1], arg = regs[2], stack = regs[3];
    const uint32_t core = (int32_t)regs[4] == CORE_USE_PROCESS ? PROCESS_IDEAL_CORE : regs[4];
    if (core >= DM_A32_PROCESS_CORE_COUNT) return resume(regs, RESULT_INVALID_CORE);
    if (priority >= 64) return resume(regs, RESULT_INVALID_PRIORITY);
    if (!entry || !stack || (!(entry & 1) && (entry & 3)) ||
        threads->ops.check_entry_stack(threads->ops.context, entry, stack))
        return resume(regs, RESULT_INVALID_ADDRESS);
    if (threads->next_handle == THREAD_HANDLE_END) return resume(regs, RESULT_OUT_OF_HANDLES);

    reap_threads(threads);
    struct guest_thread *slot = NULL;
    for (unsigned i = 1; i < DM_A32_THREAD_CAPACITY; ++i) {
        if (threads->table[i].state == THREAD_FREE) {
            slot = &threads->table[i];
            break;
        }
    }
    if (!slot) return resume(regs, RESULT_OUT_OF_RESOURCE);
    uint32_t tls = 0;
    if (threads->ops.allocate_tls(threads->ops.context, &tls) || !tls)
        return resume(regs, RESULT_OUT_OF_RESOURCE);
    const uint32_t handle = threads->next_handle++;
    init_thread(slot, handle, entry, arg, stack, tls, priority, core);
    slot->context.fpscr = threads->table[threads->current].context.fpscr;
    regs[1] = handle;
    return resume(regs, 0);
}

static int get_thread_core_mask(struct dm_a32_threads *threads, uint32_t regs[16])
{
    const struct guest_thread *target = lookup(threads, regs[2], 1);
    if (!target) return resume(regs, RESULT_INVALID_HANDLE);
    regs[1] = (uint32_t)target->ideal_core;
    regs[2] = (uint32_t)target->affinity_mask;
    regs[3] = (uint32_t)(target->affinity_mask >> 32);
    return resume(regs, 0);
}

static int set_thread_core_mask(struct dm_a32_threads *threads, uint32_t regs[16])
{
    struct guest_thread *target = lookup(threads, regs[0], 1);
    if (!target) return resume(regs, RESULT_INVALID_HANDLE);
    int32_t ideal = (int32_t)regs[1];
    uint64_t mask = ((uint64_t)regs[3] << 32) | regs[2];
    if (ideal == CORE_USE_PROCESS) {
        ideal = PROCESS_IDEAL_CORE;
        mask = UINT64_C(1) << PROCESS_IDEAL_CORE;
    } else {
        if (mask & ~(uint64_t)DM_A32_PROCESS_CORE_MASK) return resume(regs, RESULT_INVALID_CORE);
        if (!mask) return resume(regs, RESULT_INVALID_COMBINATION);
        if (ideal == CORE_NO_UPDATE) {
            ideal = target->ideal_core;
            if (ideal < 0) return resume(regs, RESULT_INVALID_COMBINATION);
        }
        if (ideal < CORE_DONT_CARE || ideal >= DM_A32_PROCESS_CORE_COUNT)
            return resume(regs, RESULT_INVALID_CORE);
        if (ideal >= 0 && !(mask & (UINT64_C(1) << ideal)))
            return resume(regs, RESULT_INVALID_COMBINATION);
    }

    target->ideal_core = ideal;
    target->affinity_mask = mask;
    // The scheduler reports a guest core and keeps using a single host thread.
    if (!(mask & (UINT64_C(1) << target->core)))
        target->core = ideal >= 0 ? (uint32_t)ideal : (uint32_t)__builtin_ctzll(mask);
    return resume(regs, 0);
}

static uint64_t deadline_after(uint64_t now, uint64_t timeout)
{
    if (timeout > INT64_MAX) return UINT64_MAX;
    // UINT64_MAX denotes an untimed wait.
    return timeout >= UINT64_MAX - now ? UINT64_MAX - 1 : now + timeout;
}

static uint32_t load_handle(const uint8_t bytes[4])
{
    return bytes[0] | (uint32_t)bytes[1] << 8
        | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static int read_word(struct dm_a32_threads *threads, uint32_t address, uint32_t *value)
{
    uint8_t bytes[4];
    if (threads->ops.read_memory(threads->ops.context, address, bytes, sizeof bytes)) return -1;
    *value = load_handle(bytes);
    return 0;
}

static int write_word(struct dm_a32_threads *threads, uint32_t address, uint32_t value)
{
    const uint8_t bytes[4] = { (uint8_t)value, (uint8_t)(value >> 8),
                               (uint8_t)(value >> 16), (uint8_t)(value >> 24) };
    return threads->ops.write_memory(threads->ops.context, address, bytes, sizeof bytes);
}

static void wake_thread(struct guest_thread *thread, uint32_t result)
{
    thread->context.regs[0] = result;
    thread->state = THREAD_RUNNABLE;
}

static void queue_mutex_wait(struct dm_a32_threads *threads, struct guest_thread *thread,
                             struct guest_thread *owner)
{
    thread->lock_owner = (unsigned)(owner - threads->table);
    thread->wait_ticket = threads->next_wait_ticket++;
    thread->state = THREAD_LOCK;
    ++owner->wait_refs;
}

static int precedes_waiter(const struct guest_thread *candidate, const struct guest_thread *chosen)
{
    return !chosen || candidate->priority < chosen->priority ||
           (candidate->priority == chosen->priority && candidate->wait_ticket < chosen->wait_ticket);
}

static void expire_condition_wait(struct dm_a32_threads *threads, struct guest_thread *thread,
                                  uint64_t now)
{
    if ((thread->state != THREAD_LOCK && thread->state != THREAD_CONDITION && thread->state != THREAD_ADDRESS) ||
        thread->deadline == UINT64_MAX || thread->deadline > now) return;
    if (thread->state == THREAD_LOCK) --threads->table[thread->lock_owner].wait_refs;
    // The SDK reacquires the mutex itself after a timeout, even if a signal
    // had already moved this wait onto the mutex owner's queue.
    wake_thread(thread, RESULT_TIMEOUT);
}

static int arbitrate_lock(struct dm_a32_threads *threads, uint32_t regs[16])
{
    const uint32_t address = regs[1];
    uint32_t owner_tag;
    if (address & 3) return resume(regs, RESULT_INVALID_ADDRESS);
    if (read_word(threads, address, &owner_tag))
        return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
    // User code set the wait bit before entering the kernel. If the owner
    // already released or transferred the lock, retry acquisition in user code.
    if (owner_tag != (regs[0] | HANDLE_WAIT_MASK)) return resume(regs, 0);

    struct guest_thread *owner = lookup(threads, regs[0], 0);
    if (!owner) return resume(regs, RESULT_INVALID_HANDLE);
    struct guest_thread *self = &threads->table[threads->current];
    self->lock_address = address;
    self->lock_tag = regs[2];
    self->deadline = UINT64_MAX;
    queue_mutex_wait(threads, self, owner);
    return DM_A32_SVC_THREAD_BLOCK;
}

static uint32_t release_mutex(struct dm_a32_threads *threads, uint32_t address, int *woke)
{
    const uint64_t now = threads->ops.now_ns(threads->ops.context);
    struct guest_thread *chosen = NULL;
    unsigned waiters = 0;
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *candidate = &threads->table[i];
        if (candidate->state != THREAD_LOCK || candidate->lock_owner != threads->current ||
            candidate->lock_address != address) continue;
        expire_condition_wait(threads, candidate, now);
        if (candidate->state != THREAD_LOCK) continue;
        ++waiters;
        if (precedes_waiter(candidate, chosen)) chosen = candidate;
    }
    const uint32_t next = chosen ? chosen->lock_tag | (waiters > 1 ? HANDLE_WAIT_MASK : 0) : 0;
    if (write_word(threads, address, next)) return RESULT_INVALID_CURRENT_MEMORY;
    if (!chosen) return 0;

    const unsigned new_owner = (unsigned)(chosen - threads->table);
    struct guest_thread *self = &threads->table[threads->current];
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *other = &threads->table[i];
        if (other->state != THREAD_LOCK || other->lock_owner != threads->current ||
            other->lock_address != address) continue;
        --self->wait_refs;
        if (other == chosen) continue;
        other->lock_owner = new_owner;
        ++chosen->wait_refs;
    }
    wake_thread(chosen, 0);
    *woke = 1;
    return 0;
}

static int arbitrate_unlock(struct dm_a32_threads *threads, uint32_t regs[16])
{
    const uint32_t address = regs[0];
    if (address & 3) return resume(regs, RESULT_INVALID_ADDRESS);
    int woke = 0;
    regs[0] = release_mutex(threads, address, &woke);
    return woke ? DM_A32_SVC_THREAD_YIELD : DM_A32_SVC_RESUME;
}

static int wait_process_wide_key_atomic(struct dm_a32_threads *threads, uint32_t regs[16])
{
    const uint32_t mutex = regs[0], key = regs[1] & ~UINT32_C(3);
    const uint64_t timeout = ((uint64_t)regs[4] << 32) | regs[3];
    if (mutex & 3) return resume(regs, RESULT_INVALID_ADDRESS);

    // All A32 guest contexts run on one host thread, so the flag, release and
    // park are ordered together. Horizon treats the key flag write as best effort.
    write_word(threads, key, 1);
    int woke = 0;
    const uint32_t result = release_mutex(threads, mutex, &woke);
    if (result) return resume(regs, result);
    if (!timeout) {
        regs[0] = RESULT_TIMEOUT;
        return woke ? DM_A32_SVC_THREAD_YIELD : DM_A32_SVC_RESUME;
    }

    struct guest_thread *self = &threads->table[threads->current];
    self->lock_address = mutex;
    self->lock_tag = regs[2];
    self->condition_key = key;
    self->wait_ticket = threads->next_wait_ticket++;
    self->deadline = deadline_after(threads->ops.now_ns(threads->ops.context), timeout);
    self->state = THREAD_CONDITION;
    return DM_A32_SVC_THREAD_BLOCK;
}

static void reacquire_condition_mutex(struct dm_a32_threads *threads, struct guest_thread *thread)
{
    uint32_t tag;
    if (read_word(threads, thread->lock_address, &tag) ||
        write_word(threads, thread->lock_address, tag ? tag | HANDLE_WAIT_MASK : thread->lock_tag)) {
        wake_thread(thread, RESULT_INVALID_CURRENT_MEMORY);
    } else if (!tag) {
        wake_thread(thread, 0);
    } else {
        struct guest_thread *owner = lookup(threads, tag & ~HANDLE_WAIT_MASK, 0);
        if (owner) queue_mutex_wait(threads, thread, owner);
        else wake_thread(thread, RESULT_INVALID_STATE);
    }
}

static int signal_process_wide_key(struct dm_a32_threads *threads, const uint32_t regs[16])
{
    const uint32_t key = regs[0] & ~UINT32_C(3);
    const int32_t count = (int32_t)regs[1];
    const uint64_t now = threads->ops.now_ns(threads->ops.context);
    int woke = 0;
    for (int signaled = 0;; ++signaled) {
        struct guest_thread *chosen = NULL;
        for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
            struct guest_thread *candidate = &threads->table[i];
            if (candidate->state != THREAD_CONDITION || candidate->condition_key != key) continue;
            expire_condition_wait(threads, candidate, now);
            if (candidate->state == THREAD_CONDITION && precedes_waiter(candidate, chosen))
                chosen = candidate;
        }
        if (!chosen) {
            write_word(threads, key, 0);
            break;
        }
        if (count > 0 && signaled >= count) break;
        reacquire_condition_mutex(threads, chosen);
        if (chosen->state == THREAD_RUNNABLE) woke = 1;
    }
    return woke ? DM_A32_SVC_THREAD_YIELD : DM_A32_SVC_RESUME;
}

// The address arbiter (SDK 5.3's light events wait on it; Valkyria Chronicles). All guest threads run on one host
// thread, so reading, changing and parking are one step. (address, type, value, 64-bit timeout in r3:r4)
static int wait_for_address(struct dm_a32_threads *threads, uint32_t regs[16])
{
    enum { WAIT_IF_LESS, DECREMENT_WAIT_IF_LESS, WAIT_IF_EQUAL };
    const uint32_t address = regs[0], type = regs[1];
    const int32_t value = (int32_t)regs[2];
    const uint64_t timeout = ((uint64_t)regs[4] << 32) | regs[3];
    uint32_t word;
    if (address & 3) return resume(regs, RESULT_INVALID_ADDRESS);
    if (type > WAIT_IF_EQUAL) return resume(regs, RESULT_INVALID_ENUM);
    if (read_word(threads, address, &word)) return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
    if (type == WAIT_IF_EQUAL ? (int32_t)word != value : (int32_t)word >= value)
        return resume(regs, RESULT_INVALID_STATE);
    if (type == DECREMENT_WAIT_IF_LESS && write_word(threads, address, word - 1))
        return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
    if (!timeout) return resume(regs, RESULT_TIMEOUT);

    struct guest_thread *self = &threads->table[threads->current];
    self->condition_key = address;
    self->wait_ticket = threads->next_wait_ticket++;
    self->deadline = deadline_after(threads->ops.now_ns(threads->ops.context), timeout);
    self->state = THREAD_ADDRESS;
    return DM_A32_SVC_THREAD_BLOCK;
}

// (address, type, value, count): wake up to count waiters, all of them for count <= 0
static int signal_to_address(struct dm_a32_threads *threads, uint32_t regs[16])
{
    enum { SIGNAL, INCREMENT_IF_EQUAL, MODIFY_BY_WAITERS_IF_EQUAL };
    const uint32_t address = regs[0], type = regs[1], value = regs[2];
    const int32_t count = (int32_t)regs[3];
    if (address & 3) return resume(regs, RESULT_INVALID_ADDRESS);
    if (type > MODIFY_BY_WAITERS_IF_EQUAL) return resume(regs, RESULT_INVALID_ENUM);
    const uint64_t now = threads->ops.now_ns(threads->ops.context);
    int32_t waiters = 0;
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *thread = &threads->table[i];
        if (thread->state != THREAD_ADDRESS || thread->condition_key != address) continue;
        expire_condition_wait(threads, thread, now);
        if (thread->state == THREAD_ADDRESS) ++waiters;
    }
    if (type != SIGNAL) {
        uint32_t word, next = value + 1;
        // Horizon 7 and later: nobody left waiting after this signal lowers the value
        if (type == MODIFY_BY_WAITERS_IF_EQUAL && waiters)
            next = count <= 0 ? value - 2 : waiters <= count ? value - 1 : value;
        if (read_word(threads, address, &word)) return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
        if (word != value) return resume(regs, RESULT_INVALID_STATE);
        if (next != value && write_word(threads, address, next)) return resume(regs, RESULT_INVALID_CURRENT_MEMORY);
    }
    int woke = 0;
    for (; waiters && (count <= 0 || woke < count); --waiters, ++woke) {
        struct guest_thread *chosen = NULL;
        for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
            struct guest_thread *candidate = &threads->table[i];
            if (candidate->state == THREAD_ADDRESS && candidate->condition_key == address &&
                precedes_waiter(candidate, chosen)) chosen = candidate;
        }
        wake_thread(chosen, 0);
    }
    regs[0] = 0;
    return woke ? DM_A32_SVC_THREAD_YIELD : DM_A32_SVC_RESUME;
}

static int target_signaled(const struct dm_a32_threads *threads, struct wait_target target)
{
    return target.event ? threads->events[target.slot].signaled
                        : threads->table[target.slot].state == THREAD_EXITED;
}

static unsigned *target_refs(struct dm_a32_threads *threads, struct wait_target target)
{
    return target.event ? &threads->events[target.slot].wait_refs : &threads->table[target.slot].wait_refs;
}

static int wait_synchronization(struct dm_a32_threads *threads, uint32_t regs[16])
{
    struct guest_thread *self = &threads->table[threads->current];
    const uint64_t timeout = ((uint64_t)regs[3] << 32) | regs[0];
    const uint32_t address = regs[1], count = regs[2];
    if (count > MAX_WAIT_HANDLES) return resume(regs, RESULT_OUT_OF_RANGE);
    uint8_t handles[MAX_WAIT_HANDLES * 4];
    if (count && (address == 0 || threads->ops.read_memory(threads->ops.context, address,
                                                           handles, count * 4)))
        return resume(regs, RESULT_INVALID_POINTER);

    for (unsigned i = 0; i < count; ++i) {
        const uint32_t handle = load_handle(handles + i * 4);
        struct guest_thread *target = lookup(threads, handle, 0);
        if (target) {
            self->wait_targets[i] = (struct wait_target){.slot = (uint8_t)(target - threads->table)};
            continue;
        }
        struct guest_event *event = lookup_event(threads, handle);
        if (!event) return resume(regs, RESULT_INVALID_HANDLE);
        self->wait_targets[i] = (struct wait_target){.slot = (uint8_t)(event - threads->events), .event = 1};
    }
    poll_events(threads);
    for (unsigned i = 0; i < count; ++i) {
        if (target_signaled(threads, self->wait_targets[i])) {
            regs[1] = i;
            return resume(regs, 0);
        }
    }
    if (!timeout) return resume(regs, RESULT_TIMEOUT);
    if (self->cancel_pending) {
        self->cancel_pending = 0;
        return resume(regs, RESULT_CANCELLED);
    }

    // Pending waits retain their objects independently of the guest handles.
    self->wait_count = count;
    for (unsigned i = 0; i < count; ++i) ++*target_refs(threads, self->wait_targets[i]);
    self->deadline = deadline_after(threads->ops.now_ns(threads->ops.context), timeout);
    self->state = THREAD_WAITING;
    return DM_A32_SVC_THREAD_BLOCK;
}

static void finish_wait(struct dm_a32_threads *threads, struct guest_thread *thread,
                        uint32_t result, unsigned index)
{
    for (unsigned i = 0; i < thread->wait_count; ++i)
        --*target_refs(threads, thread->wait_targets[i]);
    thread->wait_count = 0;
    thread->context.regs[0] = result;
    if (!result) thread->context.regs[1] = index;
    thread->state = THREAD_RUNNABLE;
}

static void update_wait(struct dm_a32_threads *threads, struct guest_thread *thread,
                        uint64_t now)
{
    if (thread->state == THREAD_SLEEPING) {
        if (thread->deadline <= now) thread->state = THREAD_RUNNABLE;
        return;
    }
    if (thread->state != THREAD_WAITING) return;
    for (unsigned i = 0; i < thread->wait_count; ++i) {
        if (target_signaled(threads, thread->wait_targets[i])) {
            finish_wait(threads, thread, 0, i);
            return;
        }
    }
    if (thread->deadline != UINT64_MAX && thread->deadline <= now)
        finish_wait(threads, thread, RESULT_TIMEOUT, 0);
}

static int clear_event(struct dm_a32_threads *threads, uint32_t regs[16], int reset)
{
    struct guest_event *event = lookup_event(threads, regs[0]);
    if (!event) return resume(regs, RESULT_INVALID_HANDLE);
    poll_events(threads);
    if (reset && !event->signaled) return resume(regs, RESULT_INVALID_STATE);
    // Pending waiters observe the signal even when another guest clears it
    // immediately after the frontend's transition arrives.
    if (event->signaled && event->wait_refs) {
        const uint64_t now = threads->ops.now_ns(threads->ops.context);
        for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i)
            update_wait(threads, &threads->table[i], now);
    }
    event->signaled = 0;
    return resume(regs, 0);
}

int dm_a32_threads_wait_notification(struct dm_a32_threads *threads,
                                     int (*poll)(void *, uint32_t *), void *opaque)
{
    struct guest_thread *thread = &threads->table[threads->current];
    uint32_t message = 0;
    const int result = poll(opaque, &message);
    if (result < 0) return DM_A32_SVC_ERROR;
    if (result > 0) return resume(thread->context.regs, message);
    thread->deadline = deadline_after(threads->ops.now_ns(threads->ops.context), EXTERNAL_POLL_NS);
    thread->notification_poll = poll;
    thread->notification_context = opaque;
    thread->state = THREAD_NOTIFICATION;
    return DM_A32_SVC_THREAD_BLOCK;
}

static int update_notification(struct guest_thread *thread, uint64_t now)
{
    if (thread->state != THREAD_NOTIFICATION || now < thread->deadline) return 0;
    uint32_t message = 0;
    const int result = thread->notification_poll(thread->notification_context, &message);
    if (result < 0) return -1;
    if (result > 0) {
        thread->context.regs[0] = message;
        thread->state = THREAD_RUNNABLE;
        thread->notification_poll = NULL;
        thread->notification_context = NULL;
    } else {
        thread->deadline = deadline_after(now, EXTERNAL_POLL_NS);
    }
    return 0;
}

int dm_a32_threads_select(struct dm_a32_threads *threads, int rotate, uint64_t *sleep_ns)
{
    // Every SDK call ends a slice, so this runs far more often than threads change: looking at all
    // slots each time took a fifth of a Valkyria Chronicles battle. Waits are looked at when the
    // running thread blocks, yields or uses up its time slice.
    if (!rotate && threads->table[threads->current].state == THREAD_RUNNABLE) return 1;
    const uint64_t now = threads->ops.now_ns(threads->ops.context);
    int blocked = 0;
    *sleep_ns = poll_events(threads) ? EXTERNAL_POLL_NS : UINT64_MAX;
    for (unsigned i = 0; i < DM_A32_THREAD_CAPACITY; ++i) {
        struct guest_thread *thread = &threads->table[i];
        update_wait(threads, thread, now);
        expire_condition_wait(threads, thread, now);
        if (update_notification(thread, now)) return -2;
        if (thread->state != THREAD_WAITING && thread->state != THREAD_SLEEPING &&
            thread->state != THREAD_NOTIFICATION && thread->state != THREAD_LOCK &&
            thread->state != THREAD_CONDITION && thread->state != THREAD_ADDRESS) continue;
        blocked = 1;
        if (thread->deadline != UINT64_MAX && thread->deadline - now < *sleep_ns)
            *sleep_ns = thread->deadline - now;
    }
    reap_threads(threads);
    if (!rotate && threads->table[threads->current].state == THREAD_RUNNABLE) return 1;   // its wait just ended
    for (unsigned offset = 1; offset <= DM_A32_THREAD_CAPACITY; ++offset) {
        const unsigned index = (threads->current + offset) % DM_A32_THREAD_CAPACITY;
        if (threads->table[index].state != THREAD_RUNNABLE) continue;
        threads->current = index;
        return 1;
    }
    return blocked ? 0 : -1;
}

int dm_a32_threads_svc(struct dm_a32_threads *threads, uint32_t immediate, uint32_t regs[16])
{
    struct guest_thread *self = &threads->table[threads->current];
    switch (immediate) {
    case DM_A32_SVC_CREATE_THREAD:
        return create_thread(threads, regs);
    case DM_A32_SVC_START_THREAD: {
        struct guest_thread *target = lookup(threads, regs[0], 0);
        if (!target) return resume(regs, RESULT_INVALID_HANDLE);
        if (target->state != THREAD_CREATED) return resume(regs, RESULT_INVALID_STATE);
        target->state = THREAD_RUNNABLE;
        // A lower-priority thread pinned to the caller's core cannot preempt it.
        if (target->priority > self->priority &&
            target->affinity_mask == (UINT64_C(1) << self->core))
            return resume(regs, 0);
        regs[0] = 0;
        return DM_A32_SVC_THREAD_YIELD;
    }
    case DM_A32_SVC_EXIT_THREAD:
        self->state = THREAD_EXITED;
        return DM_A32_SVC_THREAD_EXIT;
    case DM_A32_SVC_SLEEP_THREAD: {
        const uint64_t timeout = ((uint64_t)regs[1] << 32) | regs[0];
        if (timeout == 0 || timeout >= UINT64_MAX - 1) return DM_A32_SVC_THREAD_YIELD;
        if (timeout > INT64_MAX) return DM_A32_SVC_RESUME;
        self->deadline = deadline_after(threads->ops.now_ns(threads->ops.context), timeout);
        self->state = THREAD_SLEEPING;
        return DM_A32_SVC_THREAD_BLOCK;
    }
    case DM_A32_SVC_GET_THREAD_PRIORITY:
    case DM_A32_SVC_GET_THREAD_ID: {
        const struct guest_thread *target = lookup(threads, regs[1], 1);
        if (!target) return resume(regs, RESULT_INVALID_HANDLE);
        if (immediate == DM_A32_SVC_GET_THREAD_PRIORITY) regs[1] = target->priority;
        else {
            regs[1] = target->handle - DM_A32_MAIN_THREAD_HANDLE + 1;
            regs[2] = 0;
        }
        return resume(regs, 0);
    }
    case DM_A32_SVC_SET_THREAD_PRIORITY: {
        struct guest_thread *target = lookup(threads, regs[0], 1);
        if (!target) return resume(regs, RESULT_INVALID_HANDLE);
        if (regs[1] >= 64) return resume(regs, RESULT_INVALID_PRIORITY);
        target->priority = regs[1];
        return resume(regs, 0);
    }
    case DM_A32_SVC_GET_CURRENT_PROCESSOR_NUMBER:
        return resume(regs, self->core);
    case DM_A32_SVC_GET_THREAD_CORE_MASK:
        return get_thread_core_mask(threads, regs);
    case DM_A32_SVC_SET_THREAD_CORE_MASK:
        return set_thread_core_mask(threads, regs);
    case SVC_CLOSE_HANDLE: {
        struct guest_event *event = lookup_event(threads, regs[0]);
        if (event) {
            event->handle_open = 0;
            return resume(regs, 0);
        }
        struct guest_thread *target = lookup(threads, regs[0], 0);
        if (!target) return resume(regs, RESULT_INVALID_HANDLE);
        target->handle_open = 0;
        reap_threads(threads);
        return resume(regs, 0);
    }
    case DM_A32_SVC_CLEAR_EVENT:
    case DM_A32_SVC_RESET_SIGNAL:
        return clear_event(threads, regs, immediate == DM_A32_SVC_RESET_SIGNAL);
    case DM_A32_SVC_WAIT_SYNCHRONIZATION:
        return wait_synchronization(threads, regs);
    case DM_A32_SVC_ARBITRATE_LOCK:
        return arbitrate_lock(threads, regs);
    case DM_A32_SVC_ARBITRATE_UNLOCK:
        return arbitrate_unlock(threads, regs);
    case DM_A32_SVC_WAIT_PROCESS_WIDE_KEY_ATOMIC:
        return wait_process_wide_key_atomic(threads, regs);
    case DM_A32_SVC_SIGNAL_PROCESS_WIDE_KEY:
        return signal_process_wide_key(threads, regs);
    case DM_A32_SVC_WAIT_FOR_ADDRESS:
        return wait_for_address(threads, regs);
    case DM_A32_SVC_SIGNAL_TO_ADDRESS:
        return signal_to_address(threads, regs);
    case DM_A32_SVC_CANCEL_SYNCHRONIZATION: {
        struct guest_thread *target = lookup(threads, regs[0], 1);
        if (!target) return resume(regs, RESULT_INVALID_HANDLE);
        if (target->state == THREAD_WAITING)
            finish_wait(threads, target, RESULT_CANCELLED, 0);
        else target->cancel_pending = 1;
        return resume(regs, 0);
    }
    default:
        return DM_A32_SVC_ERROR;
    }
}
