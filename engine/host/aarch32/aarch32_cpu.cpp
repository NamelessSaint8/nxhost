#include "aarch32_cpu.h"
#include "aarch32_boot_svc.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <signal.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <dynarmic/frontend/A32/a32_ir_emitter.h>
#include <dynarmic/frontend/A32/a32_types.h>
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <dynarmic/interface/A32/coprocessor.h>
#include <dynarmic/interface/exclusive_monitor.h>

namespace {
constexpr uint64_t address_space_end = uint64_t{1} << 32;
constexpr unsigned page_bits = 12;
constexpr uint32_t page_size = 1u << page_bits;
constexpr uint32_t page_mask = page_size - 1;
constexpr uint32_t read_permission = 1;
constexpr uint32_t write_permission = 2;
constexpr uint32_t execute_permission = 4;
constexpr uintptr_t pinned_page = 8;
constexpr uint32_t writeable = read_permission | write_permission;
constexpr uint32_t memory_code_data = 4;
constexpr uint32_t memory_normal = 5;
constexpr uint32_t memory_stack = 11;
constexpr uint32_t counter_frequency = 19'200'000;
std::atomic<uint64_t> skipped_ns;   // dm_a32_cpu_skip_ns: the time the game was held
// Above the maximum ARM SVC immediate. Only the translation hook emits it.
constexpr uint32_t hostcall_flag = 0x01000000;

struct Region {
    uint32_t start;
    uint32_t size;
    uint32_t permission;
    uint32_t state;
    uint8_t *backing;
    std::shared_ptr<uint8_t> allocation;

    uint64_t end() const { return static_cast<uint64_t>(start) + size; }
};

struct BorrowedStack {
    uint32_t dst;
    uint32_t src;
    uint32_t size;
};

struct PinnedSpan {
    uint32_t address;
    uint32_t size;

    uint64_t end() const { return static_cast<uint64_t>(address) + size; }
};

// The guest's whole address space at one host address: translated code reaches a guest address with one instruction
// (base + address), and a page the guest may not touch faults and goes to the callbacks below. Looking the page up
// first took about eight, for a third of a game's instructions. Needs host pages of the guest's size; without them
// base is null and memory lies wherever mmap puts it.
struct Window {
    static constexpr size_t size = address_space_end + 0x10000;  // An access at the last address ends in the guard.
    uint8_t *base = nullptr;

    Window() {
        if (sysconf(_SC_PAGESIZE) != page_size) return;
        auto *p = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p != MAP_FAILED) base = static_cast<uint8_t *>(p);
    }
    ~Window() { if (base) munmap(base, size); }
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    static bool hide(uint8_t *at, size_t bytes) {
        return mmap(at, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED;
    }

    // Zeroed pages for [address, address + bytes). The result is the host's own, always writable pointer to them.
    std::shared_ptr<uint8_t> allocate(uint32_t address, uint32_t bytes, bool guest_writes) const {
        constexpr int rw = PROT_READ | PROT_WRITE;
        if (!base || guest_writes) {
            auto *p = mmap(base ? base + address : nullptr, bytes, rw, MAP_PRIVATE | MAP_ANONYMOUS | (base ? MAP_FIXED : 0), -1, 0);
            if (p == MAP_FAILED) return {};
            return {static_cast<uint8_t *>(p), [bytes, placed = base != nullptr](uint8_t *at) {
                if (placed) hide(at, bytes); else munmap(at, bytes);
            }};
        }
        // Code and constants: the guest's view is read-only and the loader fills them through a second one.
        const int file = static_cast<int>(syscall(SYS_memfd_create, "a32 read-only", 1u /* MFD_CLOEXEC */));
        if (file < 0) return {};
        auto *view = base + address;
        auto *p = ftruncate(file, bytes) ? MAP_FAILED : mmap(nullptr, bytes, rw, MAP_SHARED, file, 0);
        const bool mapped = p != MAP_FAILED && mmap(view, bytes, PROT_READ, MAP_SHARED | MAP_FIXED, file, 0) != MAP_FAILED;
        close(file);
        if (!mapped) {
            if (p != MAP_FAILED) munmap(p, bytes);
            return {};
        }
        return {static_cast<uint8_t *>(p), [bytes, view](uint8_t *at) { munmap(at, bytes); hide(view, bytes); }};
    }
};

struct Hook {
    uint32_t address;
    uint32_t id;
    bool return_to_caller;
};

class SystemControl final : public Dynarmic::A32::Coprocessor {
    using Reg = Dynarmic::A32::CoprocReg;

public:
    uint32_t tpidrurw = 0;
    uint32_t tpidruro = 0;

    CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned op, Reg n,
                                             Reg m, unsigned sub) override {
        if (!two && op == 0 && n == Reg::C13 && m == Reg::C0) {
            if (sub == 2) return &tpidrurw;
            if (sub == 3) return &tpidruro;
        }
        if (!two && op == 0 && n == Reg::C14 && m == Reg::C0 && sub == 0) {
            return Callback{[](void *, uint32_t, uint32_t) -> uint64_t {
                return counter_frequency;
            }, nullptr};
        }
        return {};
    }

    CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned op, Reg n,
                                              Reg m, unsigned sub) override {
        if (!two && op == 0 && n == Reg::C13 && m == Reg::C0 && sub == 2) return &tpidrurw;
        // Legacy CP15 DMB encoding used by the SDK's atomic operations.
        if (!two && op == 0 && n == Reg::C7 && m == Reg::C10 && sub == 5) {
            return Callback{[](void *, uint32_t, uint32_t) -> uint64_t {
                std::atomic_thread_fence(std::memory_order_seq_cst);
                return 0;
            }, nullptr};
        }
        return {};
    }

    CallbackOrAccessTwoWords CompileGetTwoWords(bool two, unsigned op, Reg m) override {
        if (two || op != 0 || m != Reg::C14) return {};
        return Callback{[](void *, uint32_t, uint32_t) -> uint64_t {
            const uint64_t now = dm_a32_cpu_now_ns();
            return now / 1'000'000'000 * counter_frequency +
                   now % 1'000'000'000 * counter_frequency / 1'000'000'000;
        }, nullptr};
    }

    CallbackOrAccessTwoWords CompileSendTwoWords(bool, unsigned, Reg) override { return {}; }
    std::optional<Callback> CompileInternalOperation(bool, unsigned, Reg, Reg, Reg, unsigned) override { return {}; }
    std::optional<Callback> CompileLoadWords(bool, bool, Reg, std::optional<uint8_t>) override { return {}; }
    std::optional<Callback> CompileStoreWords(bool, bool, Reg, std::optional<uint8_t>) override { return {}; }
};
}

struct dm_a32_cpu final : Dynarmic::A32::UserCallbacks {
    const Window window;  // First, so that it outlives every mapping in it.
    struct sigaction translator_fault{};
    std::vector<Region> regions;
    // All mappings start on 4 KiB boundaries, leaving the low pointer bits
    // available for permissions and the graphics write-preparation flag.
    std::array<uintptr_t, address_space_end / page_size> pages{};
    // Plain read-write pages, which translated code accesses without a callback (a callback for
    // every load and store was a fifth of a Valkyria Chronicles battle). Empty for the rest.
    // A pinned page is one of them: a store the graphics layer has to see faults on its page protection,
    // and the host's fault handler lets it through, as for a 64-bit game.
    std::array<uint8_t *, address_space_end / page_size> direct{};
    std::vector<BorrowedStack> borrowed_stacks;
    std::vector<PinnedSpan> pinned_spans;
    void (*write_prepare)(void *, size_t) = nullptr;
    dm_a32_hostcall inline_call = nullptr;
    void *inline_context = nullptr;
    uint32_t inline_first = 0;
    std::vector<Hook> hooks;
    std::shared_ptr<uint8_t> heap_backing;
    uint32_t heap_address = 0;
    uint32_t heap_capacity = 0;
    uint32_t heap_size = 0;
    std::shared_ptr<SystemControl> cp15 = std::make_shared<SystemControl>();
    Dynarmic::ExclusiveMonitor monitor{1};
    Dynarmic::A32::Jit jit{config()};
    dm_a32_event event{};
    uint64_t remaining = 0;

    Dynarmic::A32::UserConfig config() {
        Dynarmic::A32::UserConfig config{};
        config.callbacks = this;
        config.global_monitor = &monitor;
        config.coprocessors[15] = cp15;
        config.check_halt_on_memory_access = true;
        // Vector code runs in the game's own float mode, not the architecture's fixed one (denormals to zero, default NaN),
        // which would take two mode switches per operation. Other emulators run 32-bit games this way by default.
        config.unsafe_optimizations = true;
        config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_IgnoreStandardFPCRValue;
        config.page_table = &direct;
        if (window.base) config.fastmem_pointer = reinterpret_cast<uintptr_t>(window.base);
        config.detect_misaligned_access_via_page_table = 16 | 32 | 64 | 128;
        config.only_detect_misalignment_via_page_table_on_page_boundary = true;
        // The translator's own maximum. A full cache is thrown away whole and translated again, a long pause in play:
        // Valkyria Chronicles filled 13 of 16 MB in its first five minutes. Only the used part takes memory.
        config.code_cache_size = 128 * 1024 * 1024;
        return config;
    }

    auto after(uint32_t address) const {
        return std::upper_bound(regions.begin(), regions.end(), address,
                                [](uint32_t addr, const Region &r) { return addr < r.start; });
    }

    auto at_or_after(uint64_t address) {
        return std::lower_bound(regions.begin(), regions.end(), address,
                                [](const Region &r, uint64_t addr) { return r.start < addr; });
    }

    const Region *find(uint32_t address) const {
        const auto next = after(address);
        if (next == regions.begin() || address >= (next - 1)->end()) return nullptr;
        return &*(next - 1);
    }

    void set_pages(uint32_t address, uint32_t size, uint8_t *backing, uint32_t permission) {
        auto first = pages.begin() + (address >> page_bits);
        const auto last = first + (size >> page_bits);
        if (!backing || !permission) {
            std::fill(first, last, uintptr_t{0});
        } else {
            auto entry = reinterpret_cast<uintptr_t>(backing) | permission;
            for (; first != last; ++first, entry += page_size) *first = entry;
        }
        set_direct(address, size);
    }

    void set_direct(uint32_t address, uint32_t size) {
        for (uint32_t page = address >> page_bits, end = page + (size >> page_bits); page != end; ++page)
            direct[page] = (pages[page] & write_permission) ? page_pointer(pages[page], 0) : nullptr;
    }

    void set_pinned_pages(uint32_t address, uint32_t size, bool pinned) {
        auto first = pages.begin() + (address >> page_bits);
        const auto last = first + (size >> page_bits);
        for (; first != last; ++first)
            *first = pinned ? *first | pinned_page : *first & ~pinned_page;
    }

    static uint8_t *page_pointer(uintptr_t entry, uint32_t address) {
        return reinterpret_cast<uint8_t *>((entry & ~uintptr_t{page_mask}) | (address & page_mask));
    }

    bool can_access(uint32_t address, size_t size, uint32_t permission) const {
        if (size > address_space_end - address) return false;
        const uint64_t end = static_cast<uint64_t>(address) + size;
        for (uint64_t at = address; at < end;) {
            const auto *region = find(static_cast<uint32_t>(at));
            if (!region || (region->permission & permission) != permission) return false;
            at = region->end();
        }
        return true;
    }

    bool overlaps_pin(uint64_t start, uint64_t end) const {
        const auto next = std::upper_bound(pinned_spans.begin(), pinned_spans.end(), start,
                                           [](uint64_t addr, const PinnedSpan &pin) { return addr < pin.end(); });
        return start < end && next != pinned_spans.end() && next->address < end;
    }

    void prepare_store(void *dst, uint64_t at, size_t count) {
        if (write_prepare && overlaps_pin(at, at + count)) write_prepare(dst, count);
    }

    bool read(uint32_t address, void *out, size_t size, uint32_t permission) const {
        if (!size) return true;
        const auto *first = find(address);
        if (!first || (first->permission & permission) != permission) return false;
        if (size <= first->end() - address) {
            std::memcpy(out, first->backing + (address - first->start), size);
            return true;
        }
        if (!can_access(address, size, permission)) return false;
        auto *dst = static_cast<uint8_t *>(out);
        for (uint64_t at = address, end = at + size; at < end;) {
            const auto *r = find(static_cast<uint32_t>(at));
            const auto count = std::min(end, r->end()) - at;
            std::memcpy(dst, r->backing + (at - r->start), count);
            at += count;
            dst += count;
        }
        return true;
    }

    bool write(uint32_t address, const void *in, size_t size) {
        if (!size) return true;
        const auto *first = find(address);
        if (!first || !(first->permission & write_permission)) return false;
        if (size <= first->end() - address) {
            auto *dst = first->backing + (address - first->start);
            prepare_store(dst, address, size);
            std::memcpy(dst, in, size);
            return true;
        }
        if (!can_access(address, size, write_permission)) return false;
        const auto *src = static_cast<const uint8_t *>(in);
        for (uint64_t at = address, end = at + size; at < end;) {
            const auto *r = find(static_cast<uint32_t>(at));
            const auto count = std::min(end, r->end()) - at;
            auto *dst = r->backing + (at - r->start);
            prepare_store(dst, at, static_cast<size_t>(count));
            std::memcpy(dst, src, count);
            at += count;
            src += count;
        }
        return true;
    }

    void stop(dm_a32_stop reason, uint32_t pc, uint32_t detail) {
        if (event.reason == DM_A32_BUDGET) event = {reason, pc, detail, 0};
        jit.HaltExecution(reason == DM_A32_MEMORY_FAULT ? Dynarmic::HaltReason::MemoryAbort
                                                        : Dynarmic::HaltReason::UserDefined1);
    }

    template <typename T> T load(uint32_t address) {
        T value{};
        const auto entry = pages[address >> page_bits];
        if (entry & read_permission) {
            if ((address & page_mask) <= page_size - sizeof(T)) {
                std::memcpy(&value, page_pointer(entry, address), sizeof value);
                return value;
            }
            if (read(address, &value, sizeof value, read_permission)) return value;
        }
        stop(DM_A32_MEMORY_FAULT, jit.Regs()[15], address);
        return value;
    }

    template <typename T> void store(uint32_t address, T value) {
        const auto entry = pages[address >> page_bits];
        if (entry & write_permission) {
            if ((address & page_mask) <= page_size - sizeof(T)) {
                auto *dst = page_pointer(entry, address);
                if ((entry & pinned_page) && write_prepare) write_prepare(dst, sizeof value);
                std::memcpy(dst, &value, sizeof value);
                return;
            }
            if (write(address, &value, sizeof value)) return;
        }
        stop(DM_A32_MEMORY_FAULT, jit.Regs()[15], address);
    }

    template <typename T> bool exclusive(uint32_t address, T value, T expected) {
        const auto entry = pages[address >> page_bits];
        if (address % sizeof(T) || !(entry & write_permission)) {
            stop(DM_A32_MEMORY_FAULT, jit.Regs()[15], address);
            return false;
        }
        auto *p = reinterpret_cast<T *>(page_pointer(entry, address));
        if ((entry & pinned_page) && write_prepare) write_prepare(p, sizeof(T));
        return __atomic_compare_exchange_n(p, &expected, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }

    std::optional<uint32_t> MemoryReadCode(uint32_t address) override {
        uint32_t value;
        const auto entry = pages[address >> page_bits];
        if (!(entry & execute_permission)) return std::nullopt;
        if ((address & page_mask) <= page_size - sizeof value) {
            std::memcpy(&value, page_pointer(entry, address), sizeof value);
            return value;
        }
        if (!read(address, &value, sizeof(value), execute_permission)) return std::nullopt;
        return value;
    }

    auto hook_at(uint32_t address) {
        return std::lower_bound(hooks.begin(), hooks.end(), address,
                                [](const Hook &hook, uint32_t addr) { return hook.address < addr; });
    }

    bool PreCodeReadHook(bool thumb, uint32_t address, Dynarmic::A32::IREmitter &ir) override {
        if (thumb || hooks.empty()) return true;
        const auto match = hook_at(address);
        if (match == hooks.end() || match->address != address) return true;
        // A void takeover returns like the original function, including an
        // interworking return to a Thumb caller. An observation stays at entry.
        if (match->return_to_caller) ir.BXWritePC(ir.GetRegister(Dynarmic::A32::Reg::LR));
        else ir.BranchWritePC(ir.Imm32(address));
        ir.CallSupervisor(ir.Imm32(hostcall_flag | match->id));
        ir.SetTerm(Dynarmic::IR::Term::CheckHalt{Dynarmic::IR::Term::ReturnToDispatch{}});
        return false;
    }

    // Constants beside the code (literal pools) become immediates.
    bool IsReadOnlyMemory(uint32_t a) override { return (pages[a >> page_bits] & writeable) == read_permission; }
    uint8_t MemoryRead8(uint32_t a) override { return load<uint8_t>(a); }
    uint16_t MemoryRead16(uint32_t a) override { return load<uint16_t>(a); }
    uint32_t MemoryRead32(uint32_t a) override { return load<uint32_t>(a); }
    uint64_t MemoryRead64(uint32_t a) override { return load<uint64_t>(a); }
    void MemoryWrite8(uint32_t a, uint8_t v) override { store(a, v); }
    void MemoryWrite16(uint32_t a, uint16_t v) override { store(a, v); }
    void MemoryWrite32(uint32_t a, uint32_t v) override { store(a, v); }
    void MemoryWrite64(uint32_t a, uint64_t v) override { store(a, v); }
    bool MemoryWriteExclusive8(uint32_t a, uint8_t v, uint8_t e) override { return exclusive(a, v, e); }
    bool MemoryWriteExclusive16(uint32_t a, uint16_t v, uint16_t e) override { return exclusive(a, v, e); }
    bool MemoryWriteExclusive32(uint32_t a, uint32_t v, uint32_t e) override { return exclusive(a, v, e); }
    bool MemoryWriteExclusive64(uint32_t a, uint64_t v, uint64_t e) override { return exclusive(a, v, e); }
    void InterpreterFallback(uint32_t pc, size_t) override { stop(DM_A32_UNTRANSLATED, pc, 0); }
    void CallSVC(uint32_t imm) override {
        if (imm & hostcall_flag) {
            const uint32_t id = imm & ~hostcall_flag;
            if (inline_call && id >= inline_first && !inline_call(inline_context, id, jit.Regs().data(), jit.ExtRegs().data())) return;
            stop(DM_A32_HOSTCALL, jit.Regs()[15], id);
        }
        else stop(DM_A32_SVC, jit.Regs()[15], imm);
    }
    void ExceptionRaised(uint32_t pc, Dynarmic::A32::Exception type) override {
        stop(DM_A32_EXCEPTION, pc, static_cast<uint32_t>(type));
    }
    void AddTicks(uint64_t ticks) override { remaining -= std::min(ticks, remaining); }
    uint64_t GetTicksRemaining() override { return remaining; }
};

struct dm_a32_cpu *dm_a32_cpu_create(void) {
    try {
        auto *cpu = new dm_a32_cpu;
        sigaction(SIGSEGV, nullptr, &cpu->translator_fault);  // Installed by the translator just now.
        return cpu;
    } catch (...) {
        return nullptr;
    }
}

void dm_a32_cpu_destroy(struct dm_a32_cpu *cpu) { delete cpu; }

int dm_a32_cpu_fault(struct dm_a32_cpu *cpu, void *host, int is_write, void *context) {
    static thread_local bool busy;  // The translator passes on what is not its own, which can end up here again.
    const auto offset = reinterpret_cast<uintptr_t>(host) - reinterpret_cast<uintptr_t>(cpu->window.base);
    if (!cpu->window.base || offset >= Window::size || busy || !(cpu->translator_fault.sa_flags & SA_SIGINFO)) return 0;
    // A page the guest does own is one the graphics layer watches.
    if (offset < address_space_end && (cpu->pages[offset >> page_bits] & (is_write ? write_permission : read_permission))) return 0;
    siginfo_t info{};
    info.si_signo = SIGSEGV;
    info.si_addr = host;
    busy = true;
    cpu->translator_fault.sa_sigaction(SIGSEGV, &info, context);
    busy = false;
    return 1;
}

void *dm_a32_cpu_map(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size,
                     uint32_t permission, uint32_t state) {
    const uint64_t end = static_cast<uint64_t>(address) + size;
    if (!size || (address | size) % page_size || end > address_space_end ||
        (permission != 1 && permission != 3 && permission != 5)) return nullptr;
    if (cpu->heap_backing && address < static_cast<uint64_t>(cpu->heap_address) + cpu->heap_capacity &&
        end > cpu->heap_address) return nullptr;
    const auto next = cpu->after(address);
    if ((next != cpu->regions.end() && end > next->start) ||
        (next != cpu->regions.begin() && address < (next - 1)->end())) return nullptr;
    try {
        auto backing = cpu->window.allocate(address, size, permission & write_permission);
        if (!backing) return nullptr;
        cpu->regions.insert(next, {address, size, permission, state, backing.get(), backing});
        cpu->set_pages(address, size, backing.get(), permission);
        return backing.get();
    } catch (...) {
        return nullptr;
    }
}

int dm_a32_cpu_resize_heap(struct dm_a32_cpu *cpu, uint32_t address, uint32_t capacity, uint32_t size) {
    // Horizon grows the heap in multiples of 2 MiB, also aligned for 16 KiB Android pages.
    const uint32_t heap_alignment = 0x200000;
    const uint64_t end = static_cast<uint64_t>(address) + capacity;
    if (!capacity || size > capacity || (address | capacity | size) % heap_alignment ||
        end > address_space_end) return -1;

    auto &regions = cpu->regions;
    auto it = cpu->at_or_after(address);
    if (cpu->heap_backing) {
        if (address != cpu->heap_address || capacity != cpu->heap_capacity) return -1;
    } else {
        if (!size) return 0;
        if ((it != regions.end() && end > it->start) ||
            (it != regions.begin() && address < (it - 1)->end())) return -1;
        try {
            cpu->heap_backing = cpu->window.allocate(address, capacity, true);
        } catch (...) {
            return -1;
        }
        if (!cpu->heap_backing || (cpu->window.base && !Window::hide(cpu->heap_backing.get(), capacity))) return -1;
        cpu->heap_address = address;
        cpu->heap_capacity = capacity;
    }

    const uint32_t previous = cpu->heap_size;
    const uint64_t old_end = static_cast<uint64_t>(address) + previous;
    if (size < previous) {
        const uint64_t new_end = static_cast<uint64_t>(address) + size;
        if (cpu->overlaps_pin(new_end, old_end)) return -1;
        for (const auto &stack : cpu->borrowed_stacks) {
            if (stack.src < old_end && static_cast<uint64_t>(stack.src) + stack.size > new_end) return -1;
        }
        // Only discarded pages are replaced. A later heap growth sees zeros.
        if (mmap(cpu->heap_backing.get() + size, previous - size, cpu->window.base ? PROT_NONE : PROT_READ | PROT_WRITE,
                 MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED) return -1;
        it = cpu->at_or_after(new_end);
        if (it != regions.begin() && (it - 1)->end() > new_end)
            (it - 1)->size = static_cast<uint32_t>(new_end - (it - 1)->start);
        regions.erase(it, cpu->at_or_after(old_end));
        cpu->set_pages(static_cast<uint32_t>(new_end), previous - size, nullptr, 0);
    } else if (size > previous) {
        if (cpu->window.base && mprotect(cpu->heap_backing.get() + previous, size - previous, PROT_READ | PROT_WRITE)) return -1;
        it = cpu->at_or_after(old_end);
        if (previous && it != regions.begin() && (it - 1)->permission == writeable) {
            (it - 1)->size += size - previous;
        } else {
            try {
                regions.insert(it, {static_cast<uint32_t>(old_end), size - previous, writeable,
                                    memory_normal, cpu->heap_backing.get() + previous, cpu->heap_backing});
            } catch (...) {
                return -1;
            }
        }
        cpu->set_pages(static_cast<uint32_t>(old_end), size - previous,
                       cpu->heap_backing.get() + previous, writeable);
    }
    cpu->heap_size = size;
    return 0;
}

int dm_a32_cpu_move_memory(struct dm_a32_cpu *cpu, uint32_t dst, uint32_t src, uint32_t size, int unmap) {
    const uint64_t src_end = static_cast<uint64_t>(src) + size;
    const uint64_t dst_end = static_cast<uint64_t>(dst) + size;
    if (!size || (dst | src | size) % page_size || src_end > address_space_end ||
        dst_end > address_space_end || (dst < src_end && src < dst_end) ||
        cpu->overlaps_pin(src, src_end) || cpu->overlaps_pin(dst, dst_end)) return -1;
    if (unmap) {
        const auto loan = std::find_if(cpu->borrowed_stacks.begin(), cpu->borrowed_stacks.end(),
                                      [=](const BorrowedStack &x) { return x.dst == dst && x.src == src && x.size == size; });
        if (loan == cpu->borrowed_stacks.end()) return -1;
        auto &regions = cpu->regions;
        const auto lent = cpu->at_or_after(dst);
        auto *home = cpu->at_or_after(src)->backing;
        if (cpu->window.base && mprotect(home, size, PROT_READ | PROT_WRITE)) return -1;
        std::memcpy(home, lent->backing, size);
        regions.erase(lent);
        auto restored = cpu->at_or_after(src);
        restored->permission = writeable;
        cpu->set_pages(dst, size, nullptr, 0);
        cpu->set_pages(src, size, restored->backing, writeable);
        const auto mergeable = [](const Region &a, const Region &b) {
            return a.end() == b.start && a.permission == writeable && b.permission == writeable &&
                   a.state == b.state && a.allocation == b.allocation && a.backing + a.size == b.backing;
        };
        if (restored != regions.begin() && mergeable(*(restored - 1), *restored)) {
            (restored - 1)->size += restored->size;
            restored = regions.erase(restored) - 1;
        }
        if (restored + 1 != regions.end() && mergeable(*restored, *(restored + 1))) {
            restored->size += (restored + 1)->size;
            regions.erase(restored + 1);
        }
        cpu->borrowed_stacks.erase(loan);
    } else {
        const auto *original = cpu->find(src);
        const auto next = cpu->after(dst);
        if (!original || src_end > original->end() || original->permission != writeable ||
            (original->state != memory_code_data && original->state != memory_normal) ||
            (next != cpu->regions.end() && dst_end > next->start) || cpu->find(dst) ||
            (cpu->heap_backing && dst_end > cpu->heap_address &&
             dst < static_cast<uint64_t>(cpu->heap_address) + cpu->heap_capacity)) return -1;
        try {
            // Nothing can reach the source during the loan, so its bytes move to the alias's own pages
            // and back. The source stays in the ledger with its permissions cleared.
            std::vector<Region> remapped;
            remapped.reserve(cpu->regions.size() + 3);
            auto *home = original->backing + (src - original->start);
            const auto lent = cpu->window.allocate(dst, size, true);
            if (!lent) return -1;
            std::memcpy(lent.get(), home, size);
            if (cpu->window.base && mprotect(home, size, PROT_NONE)) return -1;
            for (const auto &region : cpu->regions) {
                if (&region != original) {
                    remapped.push_back(region);
                    continue;
                }
                if (src > region.start)
                    remapped.push_back({region.start, src - region.start, writeable, region.state,
                                        region.backing, region.allocation});
                remapped.push_back({src, size, 0, region.state, home, region.allocation});
                remapped.push_back({dst, size, writeable, memory_stack, lent.get(), lent});
                if (src_end < region.end())
                    remapped.push_back({static_cast<uint32_t>(src_end), static_cast<uint32_t>(region.end() - src_end),
                                        writeable, region.state, home + size, region.allocation});
            }
            std::sort(remapped.begin(), remapped.end(), [](const Region &a, const Region &b) { return a.start < b.start; });
            cpu->borrowed_stacks.push_back({dst, src, size});
            cpu->regions.swap(remapped);
            cpu->set_pages(src, size, nullptr, 0);
            cpu->set_pages(dst, size, lent.get(), writeable);
        } catch (...) {
            return -1;
        }
    }
    cpu->jit.ClearExclusiveState();
    return 0;
}

int dm_a32_cpu_query(void *opaque, uint32_t address, struct dm_a32_memory_info *out) {
    const auto *cpu = static_cast<dm_a32_cpu *>(opaque);
    const auto next = cpu->after(address);
    *out = {};
    if (next != cpu->regions.begin() && address < (next - 1)->end()) {
        const auto &r = *(next - 1);
        out->base = r.start;
        out->size = r.size;
        out->state = r.state;
        out->permission = r.permission;
        if (!r.permission) out->attributes = 1;  // The source is locked while lent to a stack.
    } else {
        const auto end = next == cpu->regions.end() ? address_space_end : next->start;
        out->base = next == cpu->regions.begin() ? 0 : (next - 1)->end();
        out->size = end - out->base;
    }
    return 0;
}

int dm_a32_cpu_read(void *cpu, uint32_t address, void *out, size_t size) {
    return static_cast<dm_a32_cpu *>(cpu)->read(address, out, size, read_permission) ? 0 : -1;
}

int dm_a32_cpu_write(void *cpu, uint32_t address, const void *in, size_t size) {
    return static_cast<dm_a32_cpu *>(cpu)->write(address, in, size) ? 0 : -1;
}

void dm_a32_cpu_set_write_prepare(struct dm_a32_cpu *cpu, void (*prepare)(void *, size_t)) {
    cpu->write_prepare = prepare;
}

void dm_a32_cpu_set_inline_hostcall(struct dm_a32_cpu *cpu, uint32_t first, dm_a32_hostcall call, void *context) {
    cpu->inline_call = call;
    cpu->inline_context = context;
    cpu->inline_first = first;
}

void *dm_a32_cpu_writable_span(struct dm_a32_cpu *cpu, uint32_t address, size_t size) {
    const auto *region = cpu->find(address);
    if (!region || !(region->permission & write_permission) || size > region->end() - address)
        return nullptr;
    return region->backing + (address - region->start);
}

void *dm_a32_cpu_pin_writable_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size) {
    const auto *region = cpu->find(address);
    const uint64_t end = static_cast<uint64_t>(address) + size;
    if (!region || !size || (address | size) % page_size ||
        region->permission != writeable || end > region->end() ||
        (region->state != memory_code_data && region->state != memory_normal) ||
        cpu->overlaps_pin(address, end)) return nullptr;
    try {
        auto &spans = cpu->pinned_spans;
        const auto next = std::lower_bound(spans.begin(), spans.end(), address,
                                           [](const PinnedSpan &span, uint32_t addr) { return span.address < addr; });
        spans.insert(next, {address, size});
        cpu->set_pinned_pages(address, size, true);
    } catch (...) {
        return nullptr;
    }
    return region->backing + (address - region->start);
}

void dm_a32_cpu_unpin_span(struct dm_a32_cpu *cpu, uint32_t address, uint32_t size) {
    auto &spans = cpu->pinned_spans;
    const auto pin = std::find_if(spans.begin(), spans.end(), [=](const PinnedSpan &span) {
        return span.address == address && span.size == size;
    });
    if (pin != spans.end()) {
        spans.erase(pin);
        cpu->set_pinned_pages(address, size, false);
    }
}

int dm_a32_cpu_can_execute(struct dm_a32_cpu *cpu, uint32_t entry) {
    const uint32_t pc = entry & ~uint32_t{1};
    const uint32_t width = entry & 1 ? 2 : 4;
    return pc % width == 0 && cpu->can_access(pc, width, execute_permission);
}

int dm_a32_cpu_add_hook(struct dm_a32_cpu *cpu, uint32_t address, uint32_t expected,
                       uint32_t id, int return_to_caller) {
    if (address % 4 || id >= hostcall_flag || cpu->MemoryReadCode(address) != expected) return -1;
    const auto next = cpu->hook_at(address);
    if (next != cpu->hooks.end() && next->address == address) return -1;
    try {
        cpu->hooks.insert(next, {address, id, return_to_caller != 0});
    } catch (...) {
        return -1;
    }
    cpu->jit.InvalidateCacheRange(address, 4);
    return 0;
}

void dm_a32_cpu_remove_hook(struct dm_a32_cpu *cpu, uint32_t address) {
    const auto next = cpu->hook_at(address);
    if (next == cpu->hooks.end() || next->address != address) return;
    cpu->hooks.erase(next);
    cpu->jit.ClearCache();
}

void dm_a32_cpu_start(struct dm_a32_cpu *cpu, uint32_t entry, uint32_t stack,
                      uint32_t thread_handle, uint32_t tls) {
    cpu->jit.Reset();
    cpu->cp15->tpidruro = tls;
    cpu->cp15->tpidrurw = 0;
    cpu->jit.SetCpsr(0x10 | ((entry & 1) << 5));  // ARM user mode; bit zero selects Thumb entry
    auto &regs = cpu->jit.Regs();
    regs[1] = thread_handle;
    regs[13] = stack;
    regs[15] = entry & ~uint32_t{1};
}

uint32_t *dm_a32_cpu_regs(struct dm_a32_cpu *cpu) { return cpu->jit.Regs().data(); }

void dm_a32_cpu_save(struct dm_a32_cpu *cpu, struct dm_a32_cpu_context *context) {
    std::copy(cpu->jit.Regs().begin(), cpu->jit.Regs().end(), context->regs);
    std::copy(cpu->jit.ExtRegs().begin(), cpu->jit.ExtRegs().end(), context->fp_regs);
    context->cpsr = cpu->jit.Cpsr();
    context->fpscr = cpu->jit.Fpscr();
    context->tls_readonly = cpu->cp15->tpidruro;
    context->tls_readwrite = cpu->cp15->tpidrurw;
}

void dm_a32_cpu_restore(struct dm_a32_cpu *cpu, const struct dm_a32_cpu_context *context, int thread_switched) {
    if (thread_switched) {
        cpu->jit.ClearExclusiveState();
        cpu->monitor.ClearProcessor(0);
    }
    std::copy_n(context->regs, cpu->jit.Regs().size(), cpu->jit.Regs().begin());
    std::copy_n(context->fp_regs, cpu->jit.ExtRegs().size(), cpu->jit.ExtRegs().begin());
    cpu->jit.SetCpsr(context->cpsr);
    cpu->jit.SetFpscr(context->fpscr);
    cpu->cp15->tpidruro = context->tls_readonly;
    cpu->cp15->tpidrurw = context->tls_readwrite;
}

uint64_t dm_a32_cpu_now_ns(void) {
    using namespace std::chrono;
    return (uint64_t)duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count() - skipped_ns.load(std::memory_order_relaxed);
}
void dm_a32_cpu_skip_ns(uint64_t ns) { skipped_ns.fetch_add(ns, std::memory_order_relaxed); }

struct dm_a32_event dm_a32_cpu_run(struct dm_a32_cpu *cpu, uint64_t ticks) {
    cpu->remaining = ticks;
    cpu->event = {};
    if (ticks) {
        cpu->jit.Run();
    }
    if (cpu->event.reason == DM_A32_BUDGET || cpu->event.reason == DM_A32_MEMORY_FAULT)
        cpu->event.pc = cpu->jit.Regs()[15];
    cpu->event.ticks = ticks - cpu->remaining;
    return cpu->event;
}
