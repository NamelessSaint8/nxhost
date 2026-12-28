#include "../aarch32/aarch32_boot_svc.h"
#include "../aarch32/aarch32_cpu.h"

#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__aarch64__)
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#endif

namespace {
struct WritePreparation {
    unsigned count;
    void *destination;
    uint32_t previous;
};

WritePreparation preparation{};

void record_write_prepare(void *destination, size_t size) {
    assert(size == sizeof preparation.previous);
    ++preparation.count;
    preparation.destination = destination;
    std::memcpy(&preparation.previous, destination, size);
}

// What host/crash.c and nvn_dirty.c do for a page under watch: note the write, open the page, retry it.
uint8_t *watched_page;
unsigned watch_faults;
void open_watched_page(int, siginfo_t *info, void *) {
    if (static_cast<uint8_t *>(info->si_addr) - watched_page >= 0x1000 || mprotect(watched_page, 0x1000, PROT_READ | PROT_WRITE)) _exit(3);
    ++watch_faults;
}

void test_write_prepare(dm_a32_cpu *cpu, uint8_t *code) {
    constexpr uint32_t low = 0x600000, page = 0x1000, high = low + 2 * page;
    auto *backing = static_cast<uint8_t *>(dm_a32_cpu_map(cpu, low, 3 * page, 3, 5));
    assert(backing);
    dm_a32_cpu_set_write_prepare(cpu, record_write_prepare);
    assert(dm_a32_cpu_pin_writable_span(cpu, high, page) == backing + 2 * page);
    assert(dm_a32_cpu_pin_writable_span(cpu, low, page) == backing);

    const uint32_t word = 42;
    assert(dm_a32_cpu_write(cpu, low + page, &word, sizeof word) == 0);
    assert(dm_a32_cpu_write(cpu, high - sizeof word, &word, sizeof word) == 0);
    assert(preparation.count == 0);
    assert(dm_a32_cpu_write(cpu, low + sizeof word, &word, sizeof word) == 0);
    assert(preparation.count == 1 && preparation.destination == backing + sizeof word);
    assert(preparation.previous == 0);

    const uint32_t stores[] = {
        0xe5810000,  // str r0, [r1]
        0xe5810004,  // str r0, [r1, #4]
        0xef00000b,  // svc #11
        0xe1912f9f,  // ldrex r2, [r1]
        0xe1813f90,  // strex r3, r0, [r1]
        0xef00000b,  // svc #11
    };
    std::memcpy(code + 0x500, stores, sizeof stores);
    auto *regs = dm_a32_cpu_regs(cpu);
    dm_a32_cpu_start(cpu, 0x200500, 0x302000, 0, 0x301000);
    regs[0] = word;
    regs[1] = high;
    // Translated stores reach a watched page directly: one fault opens it for both of them.
    watched_page = backing + 2 * page;
    struct sigaction watch{}, before{};
    watch.sa_sigaction = open_watched_page;
    watch.sa_flags = SA_SIGINFO;
    assert(!sigaction(SIGSEGV, &watch, &before) && !mprotect(watched_page, page, PROT_READ));
    auto event = dm_a32_cpu_run(cpu, 64);
    assert(!sigaction(SIGSEGV, &before, nullptr));
    assert(event.reason == DM_A32_SVC && event.detail == 11);
    assert(watch_faults == 1 && preparation.count == 1);
    uint32_t value = 0;
    assert(dm_a32_cpu_read(cpu, high + sizeof word, &value, sizeof value) == 0 && value == word);

    dm_a32_cpu_start(cpu, 0x20050c, 0x302000, 0, 0x301000);
    regs[0] = word + 1;
    regs[1] = high;
    event = dm_a32_cpu_run(cpu, 64);
    assert(event.reason == DM_A32_SVC && event.detail == 11 && regs[2] == word && regs[3] == 0);
    assert(preparation.count == 2 && preparation.destination == backing + 2 * page);
    assert(preparation.previous == word);
    uint32_t result = 0;
    assert(dm_a32_cpu_read(cpu, high, &result, sizeof result) == 0 && result == word + 1);

    dm_a32_cpu_unpin_span(cpu, low, page);
    assert(dm_a32_cpu_write(cpu, low, &word, sizeof word) == 0);
    assert(preparation.count == 2);
    assert(dm_a32_cpu_write(cpu, high, &word, sizeof word) == 0);
    assert(preparation.count == 3 && preparation.destination == backing + 2 * page);
    assert(preparation.previous == word + 1);
    dm_a32_cpu_unpin_span(cpu, high, page);
    assert(dm_a32_cpu_write(cpu, high, &word, sizeof word) == 0);
    assert(preparation.count == 3);
    dm_a32_cpu_set_write_prepare(cpu, nullptr);
}

void test_scalar_pages() {
    const std::unique_ptr<dm_a32_cpu, decltype(&dm_a32_cpu_destroy)> owner(dm_a32_cpu_create(), dm_a32_cpu_destroy);
    auto *cpu = owner.get();
    assert(cpu);
    auto *code = static_cast<uint8_t *>(dm_a32_cpu_map(cpu, 0x200000, 0x1000, 5, 3));
    assert(code);
    constexpr uint32_t load_pc = 0x200600, store_pc = load_pc + 8;
    const uint32_t memory[] = {0xe5910000, 0xef00000c, 0xe5810000, 0xef00000c};
    std::memcpy(code + 0x600, memory, sizeof memory);
    auto *regs = dm_a32_cpu_regs(cpu);
    const auto access = [&](uint32_t pc, uint32_t address) {
        dm_a32_cpu_start(cpu, pc, 0x302000, address, 0x301000);
        regs[0] = 0x78563412;
        return dm_a32_cpu_run(cpu, 64);
    };

    constexpr uint32_t first_page = 0x700000, size = 0x1000;
    auto *first = static_cast<uint8_t *>(dm_a32_cpu_map(cpu, first_page, size, 3, 5));
    auto *second = static_cast<uint8_t *>(dm_a32_cpu_map(cpu, first_page + size, size, 3, 5));
    auto *readonly = static_cast<uint8_t *>(dm_a32_cpu_map(cpu, first_page + 2 * size, size, 1, 3));
    assert(first && second && readonly);

    const uint32_t split = first_page + size - 2;
    assert(access(store_pc, split).reason == DM_A32_SVC);
    assert(first[size - 2] == 0x12 && first[size - 1] == 0x34);
    assert(second[0] == 0x56 && second[1] == 0x78);
    assert(access(load_pc, split).reason == DM_A32_SVC && regs[0] == 0x78563412);

    // A split store into a read-only page leaves both sides untouched.
    const uint32_t protected_split = first_page + 2 * size - 2;
    readonly[0] = 0xab;
    assert(access(store_pc, protected_split).reason == DM_A32_MEMORY_FAULT);
    assert(second[size - 2] == 0 && second[size - 1] == 0 && readonly[0] == 0xab);
    assert(access(load_pc, protected_split).reason == DM_A32_SVC && regs[0] == 0x00ab0000);
    assert(access(store_pc, first_page + 2 * size).reason == DM_A32_MEMORY_FAULT);

    // The guest sees the borrowed permissions and the alias's actual backing.
    constexpr uint32_t alias = 0x710000;
    assert(dm_a32_cpu_move_memory(cpu, alias, first_page, size, 0) == 0);
    assert(access(load_pc, first_page).reason == DM_A32_MEMORY_FAULT);
    assert(access(store_pc, alias).reason == DM_A32_SVC);
    assert(dm_a32_cpu_move_memory(cpu, alias, first_page, size, 1) == 0);
    assert(access(load_pc, alias).reason == DM_A32_MEMORY_FAULT);
    assert(access(load_pc, first_page).reason == DM_A32_SVC && regs[0] == 0x78563412);

    assert(dm_a32_cpu_map(cpu, UINT32_MAX - size + 1, size, 3, 5));
    assert(access(store_pc, UINT32_MAX - 1).reason == DM_A32_MEMORY_FAULT);
    assert(access(load_pc, UINT32_MAX - 3).reason == DM_A32_SVC && regs[0] == 0);
}

void test_vector_loads(dm_a32_cpu *cpu, uint8_t *code) {
    constexpr uint32_t pc = 0x200700, first = 0x800000, second = first + 0x1000;
    const uint32_t instructions[] = {
        0xf4210a8d,  // vld1.32 {d0, d1}, [r1]!
        0xf4222a83,  // vld1.32 {d2, d3}, [r2], r3
        0xf424488f,  // vld2.32 {d4, d5}, [r4]
        0xef00001f,  // svc #31
    };
    std::memcpy(code + 0x700, instructions, sizeof instructions);
    assert(dm_a32_cpu_map(cpu, first, 0x1000, 3, 5));
    assert(dm_a32_cpu_map(cpu, second, 0x1000, 3, 5));

    constexpr std::array<uint32_t, 4> contiguous{1, 2, 3, 4};
    constexpr std::array<uint32_t, 4> indexed{5, 6, 7, 8};
    constexpr std::array<uint32_t, 4> interleaved{9, 10, 11, 12};
    assert(!dm_a32_cpu_write(cpu, second - 4, contiguous.data(), sizeof contiguous));
    assert(!dm_a32_cpu_write(cpu, second + 32, indexed.data(), sizeof indexed));
    assert(!dm_a32_cpu_write(cpu, second + 64, interleaved.data(), sizeof interleaved));

    for (const bool big_endian : {false, true}) {
        dm_a32_cpu_start(cpu, pc, 0x302000, 0, 0x301000);
        dm_a32_cpu_context context{};
        dm_a32_cpu_save(cpu, &context);
        if (big_endian) context.cpsr |= 0x200;
        context.regs[1] = second - 4;
        context.regs[2] = second + 32;
        context.regs[3] = 48;
        context.regs[4] = second + 64;
        dm_a32_cpu_restore(cpu, &context, 0);

        const auto event = dm_a32_cpu_run(cpu, 64);
        assert(event.reason == DM_A32_SVC && event.detail == 31);
        dm_a32_cpu_save(cpu, &context);
        assert(context.regs[1] == second + 12 && context.regs[2] == second + 80);
        assert(context.regs[4] == second + 64);
        constexpr std::array<uint32_t, 12> expected{1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 10, 12};
        for (size_t i = 0; i < expected.size(); ++i)
            assert(context.fp_regs[i] == (big_endian ? __builtin_bswap32(expected[i]) : expected[i]));
    }

    dm_a32_cpu_start(cpu, pc, 0x302000, 0, 0x301000);
    dm_a32_cpu_regs(cpu)[1] = second + 0xffc;
    assert(dm_a32_cpu_run(cpu, 64).reason == DM_A32_MEMORY_FAULT);
}

#if defined(__aarch64__)
struct CacheWrapGuest : Dynarmic::A32::UserCallbacks {
    std::vector<uint32_t> code;
    Dynarmic::A32::Jit *jit = nullptr;
    uint64_t ticks = 0;
    uint32_t svc = 0;

    std::optional<uint32_t> MemoryReadCode(uint32_t address) override {
        const auto word = address / sizeof(uint32_t);
        if (word >= code.size()) return std::nullopt;
        return code[word];
    }
    uint8_t MemoryRead8(uint32_t) override { std::abort(); }
    uint16_t MemoryRead16(uint32_t) override { std::abort(); }
    uint32_t MemoryRead32(uint32_t) override { std::abort(); }
    uint64_t MemoryRead64(uint32_t) override { std::abort(); }
    void MemoryWrite8(uint32_t, uint8_t) override { std::abort(); }
    void MemoryWrite16(uint32_t, uint16_t) override { std::abort(); }
    void MemoryWrite32(uint32_t, uint32_t) override { std::abort(); }
    void MemoryWrite64(uint32_t, uint64_t) override { std::abort(); }
    void InterpreterFallback(uint32_t, size_t) override { std::abort(); }
    void ExceptionRaised(uint32_t, Dynarmic::A32::Exception) override { std::abort(); }
    void CallSVC(uint32_t immediate) override {
        svc = immediate;
        jit->HaltExecution();
    }
    void AddTicks(uint64_t spent) override { ticks = spent < ticks ? ticks - spent : 0; }
    uint64_t GetTicksRemaining() override { return ticks; }
};

void test_return_after_cache_wrap() {
    constexpr uint32_t blocks = 5000;
    CacheWrapGuest guest;
    guest.code = {
        0xeb000006,  // bl worker
        0xe3a0705a,  // mov r7, #0x5a
        0xef00001f,  // svc #31
        0, 0, 0, 0, 0,
        0xe3500000,  // worker: cmp r0, #0
        0x012fff1e,  // bxeq lr
    };
    for (uint32_t i = 0; i < blocks; ++i) {
        guest.code.push_back(0xe2866001);  // add r6, r6, #1
        guest.code.push_back(0xeaffffff);  // end this block with a branch to the next instruction
    }
    guest.code.push_back(0xe12fff1e);  // bx lr

    Dynarmic::A32::UserConfig config{};
    config.callbacks = &guest;
    config.code_cache_size = 1088 * 1024;
    Dynarmic::A32::Jit jit(config);
    guest.jit = &jit;

    // Compile the return destination, then fill the cache while a call to
    // that same destination is outstanding.
    guest.ticks = 128;
    jit.Run();
    assert(guest.svc == 31 && jit.Regs()[7] == 0x5a);
    guest.svc = 0;
    guest.ticks = 32768;
    jit.Regs().fill(0);
    jit.Regs()[0] = 1;
    jit.Run();
    assert(guest.svc == 31 && jit.Regs()[6] == blocks && jit.Regs()[7] == 0x5a);
}
#endif

// The float flags live in the host register from block to block, and indirect branches go through a table of entries.
void test_float_flags_and_branches(dm_a32_cpu *cpu, uint8_t *code) {
    const uint32_t program[] = {
        0xee000a10, 0xee001a90, 0xee801a20,  // vmov s0, r0; vmov s1, r1; vdiv.f32 s2, s0, s1
        0xeaffffff,                          // b to the next instruction: a new block
        0xeef14a10,                          // vmrs r4, fpscr
        0xe3a05000, 0xeee15a10, 0xeef15a10,  // mov r5, #0; vmsr fpscr, r5; vmrs r5, fpscr
        0xe3a02000,                          // mov r2, #0
        0xe28f3004, 0xe12fff13, 0xe320f000,  // loop: add r3, pc, #4; bx r3; nop
        0xe2822001, 0xe3520064, 0x1afffff9,  // add r2, r2, #1; cmp r2, #100; bne loop
        0xef00000b,                          // svc #11
    };
    std::memcpy(code + 0xc00, program, sizeof program);
    auto *regs = dm_a32_cpu_regs(cpu);
    const auto divide_by_zero = [&](uint64_t ticks) {
        dm_a32_cpu_start(cpu, 0x200c00, 0x302000, 0, 0x301000);
        regs[0] = 0x3f800000;
        regs[1] = 0;
        return dm_a32_cpu_run(cpu, ticks);
    };
    auto event = divide_by_zero(4096);
    assert(event.reason == DM_A32_SVC && event.detail == 11);
    assert((regs[4] & 0x9f) == 2 && !(regs[5] & 0x9f) && regs[2] == 100);
    dm_a32_cpu_context context{};
    dm_a32_cpu_save(cpu, &context);
    assert(!(context.fpscr & 0x9f));

    // A slice that ends between the division and the read keeps the flag with its thread.
    event = divide_by_zero(4);
    assert(event.reason == DM_A32_BUDGET && regs[15] < 0x200c14);
    dm_a32_cpu_save(cpu, &context);
    assert((context.fpscr & 0x9f) == 2);

    // A hook on a branch target already in the table takes effect.
    assert(dm_a32_cpu_add_hook(cpu, 0x200c30, program[12], 65, 1) == 0);
    event = divide_by_zero(4096);
    assert(event.reason == DM_A32_HOSTCALL && event.detail == 65 && regs[2] == 0);
    dm_a32_cpu_remove_hook(cpu, 0x200c30);
}
}  // namespace

int main() {
#if defined(__aarch64__)
    test_return_after_cache_wrap();
#endif
    const std::unique_ptr<dm_a32_cpu, decltype(&dm_a32_cpu_destroy)> cpu(dm_a32_cpu_create(), dm_a32_cpu_destroy);
    assert(cpu);
    auto *code = static_cast<uint8_t *>(dm_a32_cpu_map(cpu.get(), 0x200000, 0x1000, 5, 3));
    assert(code && dm_a32_cpu_map(cpu.get(), 0x300000, 0x2000, 3, 11));
    assert(!dm_a32_cpu_map(cpu.get(), 0x301000, 0x2000, 3, 11));
    const uint32_t arm[] = {
        0xe3a0002a,  // mov r0, #42
        0xee1d2f70,  // mrc p15, 0, r2, c13, c0, 3
        0xef000006,  // svc #6
        0xe5810000,  // str r0, [r1]
        0xeafffffe,  // b .
    };
    const uint16_t thumb[] = {0x207b, 0xdf07};  // movs r0, #123; svc #7
    const uint32_t cp15_dmb[] = {0xee07cfba, 0xef000008};  // mcr p15, 0, r12, c7, c10, 5; svc #8
    const uint16_t indirect_call[] = {0x4798, 0xdf09};  // blx r3; svc #9
    const uint32_t float_call[] = {0xee000a10, 0xee001a90, 0xe12fff33, 0xef00000a};
    // vmov s0, r0; vmov s1, r1; blx r3; svc #10
    std::memcpy(code, arm, sizeof arm);
    std::memcpy(code + 0x100, thumb, sizeof thumb);
    std::memcpy(code + 0x200, cp15_dmb, sizeof cp15_dmb);
    std::memcpy(code + 0x300, indirect_call, sizeof indirect_call);
    std::memcpy(code + 0x400, float_call, sizeof float_call);

    dm_a32_cpu_start(cpu.get(), 0x200000, 0x302000, 0x300000, 0x301000);
    auto event = dm_a32_cpu_run(cpu.get(), 64);
    auto *regs = dm_a32_cpu_regs(cpu.get());
    assert(event.reason == DM_A32_SVC && event.detail == 6 && event.pc == 0x20000c);
    assert(regs[0] == 42 && regs[2] == 0x301000);
    assert(dm_a32_cpu_run(cpu.get(), 64).reason == DM_A32_BUDGET);
    uint32_t value = 0;
    assert(dm_a32_cpu_read(cpu.get(), 0x300000, &value, sizeof value) == 0 && value == 42);
    assert(dm_a32_cpu_writable_span(cpu.get(), 0x300000, 0x2000));
    assert(!dm_a32_cpu_writable_span(cpu.get(), 0x300000, 0x2001));
    assert(!dm_a32_cpu_writable_span(cpu.get(), 0x200000, 4));

    // The store fails at the guest protection check even though the code was
    // initialized through a writable host pointer.
    dm_a32_cpu_start(cpu.get(), 0x20000c, 0x302000, 0x200000, 0x301000);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_MEMORY_FAULT && event.detail == 0x200000);
    dm_a32_cpu_start(cpu.get(), 0x300000, 0x302000, 0, 0x301000);
    assert(dm_a32_cpu_run(cpu.get(), 64).reason == DM_A32_EXCEPTION);

    dm_a32_cpu_start(cpu.get(), 0x200101, 0x302000, 0, 0x301000);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 7 && regs[0] == 123);

    assert(dm_a32_cpu_add_hook(cpu.get(), 0x200000, 0, 9, 1) != 0);
    assert(dm_a32_cpu_add_hook(cpu.get(), 0x200000, arm[0], 9, 1) == 0);
    dm_a32_cpu_start(cpu.get(), 0x200000, 0x302000, 0, 0x301000);
    regs[14] = 0x200101;  // Return to a Thumb caller.
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_HOSTCALL && event.detail == 9 && event.pc == 0x200100);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 7 && regs[0] == 123);
    // An inline host call returns to the caller in the same slice; a nonzero result ends the slice instead.
    int inline_result = 0;
    dm_a32_cpu_set_inline_hostcall(cpu.get(), 9, [](void *context, uint32_t id, uint32_t *r, const uint32_t *) {
        r[1] = id;
        return *static_cast<int *>(context);
    }, &inline_result);
    for (const uint32_t reason : {uint32_t{DM_A32_SVC}, uint32_t{DM_A32_HOSTCALL}}) {
        dm_a32_cpu_start(cpu.get(), 0x200000, 0x302000, 0, 0x301000);
        regs[14] = 0x200101;
        event = dm_a32_cpu_run(cpu.get(), 64);
        assert(event.reason == reason && event.detail == (reason == DM_A32_SVC ? 7 : 9) && regs[1] == 9);
        inline_result = 1;
    }
    dm_a32_cpu_set_inline_hostcall(cpu.get(), 0, nullptr, nullptr);
    dm_a32_cpu_remove_hook(cpu.get(), 0x200000);
    assert(dm_a32_cpu_add_hook(cpu.get(), 0x200000, arm[0], 10, 0) == 0);
    dm_a32_cpu_start(cpu.get(), 0x200000, 0x302000, 0, 0x301000);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_HOSTCALL && event.detail == 10 && event.pc == 0x200000);
    dm_a32_cpu_remove_hook(cpu.get(), 0x200000);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 6 && regs[0] == 42);

    dm_a32_cpu_start(cpu.get(), 0x200200, 0x302000, 0, 0x301000);
    regs[12] = 42;
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 8 && regs[12] == 42);

    constexpr uint32_t heap = 0x80000000;
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x400000) == 0);
    assert(dm_a32_cpu_write(cpu.get(), heap + 0x200000, &value, sizeof value) == 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x200000) == 0);
    assert(dm_a32_cpu_read(cpu.get(), heap + 0x200000, &value, sizeof value) != 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x400000) == 0);
    assert(dm_a32_cpu_read(cpu.get(), heap + 0x200000, &value, sizeof value) == 0 && value == 0);
    assert(!dm_a32_cpu_pin_writable_span(cpu.get(), 0x200000, 0x1000));
    assert(dm_a32_cpu_pin_writable_span(cpu.get(), heap + 0x200000, 0x1000));
    assert(!dm_a32_cpu_pin_writable_span(cpu.get(), heap + 0x200000, 0x4000));
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x200000) != 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, heap + 0x200000, 0x1000, 0) != 0);
    dm_a32_cpu_unpin_span(cpu.get(), heap + 0x200000, 0x1000);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0) == 0);

    dm_a32_memory_info info{};
    assert(dm_a32_cpu_query(cpu.get(), UINT32_MAX, &info) == 0);
    assert(info.base == 0x302000 && info.base + info.size == UINT64_C(0x100000000));

    assert(dm_a32_cpu_map(cpu.get(), 0x400000, 0x4000, 3, 4));
    uint32_t stack_word = 456;
    assert(dm_a32_cpu_write(cpu.get(), 0x401000, &stack_word, sizeof stack_word) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, 0x401000, 0x1000, 0) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x501000, 0x402000, 0x1000, 0) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x501000, 0x400000, 0x1000, 0) != 0);
    assert(dm_a32_cpu_query(cpu.get(), 0x401003, &info) == 0);
    assert(info.base == 0x401000 && info.size == 0x1000 && info.attributes == 1 && info.permission == 0);
    assert(dm_a32_cpu_read(cpu.get(), 0x401000, &value, sizeof value) != 0);
    assert(dm_a32_cpu_read(cpu.get(), 0x500000, &value, sizeof value) == 0 && value == 456);
    stack_word = 789;
    assert(dm_a32_cpu_write(cpu.get(), 0x500000, &stack_word, sizeof stack_word) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, 0x401000, 0x2000, 1) != 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x501000, 0x402000, 0x1000, 1) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, 0x401000, 0x1000, 1) == 0);
    assert(dm_a32_cpu_read(cpu.get(), 0x500000, &value, sizeof value) != 0);
    assert(dm_a32_cpu_read(cpu.get(), 0x401000, &value, sizeof value) == 0 && value == 789);
    assert(dm_a32_cpu_query(cpu.get(), 0x401003, &info) == 0);
    assert(info.base == 0x400000 && info.size == 0x4000 && info.permission == 3);

    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x400000) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, heap + 0x200000, 0x1000, 0) == 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x200000) != 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x600000) == 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0x400000) == 0);
    assert(dm_a32_cpu_move_memory(cpu.get(), 0x500000, heap + 0x200000, 0x1000, 1) == 0);
    assert(dm_a32_cpu_resize_heap(cpu.get(), heap, 0x80000000, 0) == 0);

    dm_a32_cpu_context first{}, second{};
    dm_a32_cpu_start(cpu.get(), 0x200000, 0x302000, 0x300000, 0x301000);
    dm_a32_cpu_save(cpu.get(), &first);
    dm_a32_cpu_start(cpu.get(), 0x200101, 0x303000, 0x1234, 0x301200);
    dm_a32_cpu_save(cpu.get(), &second);
    first.fp_regs[7] = 0x3f800000;
    second.fp_regs[7] = 0x40000000;
    first.tls_readwrite = 0x300400;
    second.tls_readwrite = 0x300800;

    dm_a32_cpu_restore(cpu.get(), &first, 1);
    event = dm_a32_cpu_run(cpu.get(), 64);
    dm_a32_cpu_save(cpu.get(), &first);
    assert(event.reason == DM_A32_SVC && event.detail == 6 && first.regs[2] == 0x301000);
    assert(first.regs[13] == 0x302000 && first.tls_readwrite == 0x300400);
    dm_a32_cpu_restore(cpu.get(), &second, 1);
    event = dm_a32_cpu_run(cpu.get(), 64);
    dm_a32_cpu_save(cpu.get(), &second);
    assert(event.reason == DM_A32_SVC && event.detail == 7 && second.regs[0] == 123);
    assert(second.regs[13] == 0x303000 && second.tls_readwrite == 0x300800);
    assert(second.fp_regs[7] == 0x40000000 && (second.cpsr & 0x20));

    dm_a32_cpu_restore(cpu.get(), &first, 1);
    assert(dm_a32_cpu_run(cpu.get(), 64).reason == DM_A32_BUDGET);
    dm_a32_cpu_save(cpu.get(), &first);
    assert(first.fp_regs[7] == 0x3f800000 && !(first.cpsr & 0x20));
    assert(dm_a32_cpu_read(cpu.get(), 0x300000, &value, sizeof value) == 0 && value == 42);

    constexpr uint32_t veneer_address = 0x40000000;
    constexpr uint32_t udf = 0xe7f000f0;
    void *veneer = dm_a32_cpu_map(cpu.get(), veneer_address, 0x1000, 5, 3);
    assert(veneer);
    std::memcpy(veneer, &udf, sizeof udf);
    assert(dm_a32_cpu_add_hook(cpu.get(), veneer_address, udf, 64, 1) == 0);
    dm_a32_cpu_start(cpu.get(), 0x200301, 0x302000, 0, 0x301000);
    regs[3] = veneer_address;
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_HOSTCALL && event.detail == 64 && event.pc == 0x200302);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 9);

    dm_a32_cpu_start(cpu.get(), 0x200400, 0x302000, 0, 0x301000);
    regs[0] = 0x3fc00000;
    regs[1] = 0xc0200000;
    regs[3] = veneer_address;
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_HOSTCALL && event.detail == 64);
    dm_a32_cpu_save(cpu.get(), &first);
    assert(first.fp_regs[0] == 0x3fc00000 && first.fp_regs[1] == 0xc0200000);
    event = dm_a32_cpu_run(cpu.get(), 64);
    assert(event.reason == DM_A32_SVC && event.detail == 10);

    test_write_prepare(cpu.get(), code);
    test_scalar_pages();
    test_vector_loads(cpu.get(), code);
    test_float_flags_and_branches(cpu.get(), code);
}
