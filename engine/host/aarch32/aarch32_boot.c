// Execute the original 32-bit rtld from a pack_aarch32.py startup image.
#include "aarch32_boot_svc.h"
#include "aarch32_boot_ipc.h"
#include "aarch32_audio.h"
#include "aarch32_cpu.h"
#include "aarch32_fs.h"
#include "aarch32_movie.h"
#include "aarch32_nvn.h"
#include "aarch32_threads.h"
#include "aarch32_time.h"
#include "sdk_init_hooks.h"
#include "../dm.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    IMAGE_HEADER_SIZE = 48,
    IMAGE_SEGMENT_SIZE = 20,
    IMAGE_MAX_SEGMENTS = 39,  // rtld, main, sdk and ten subsdk modules
    CODE_START = 0x00200000,
    CODE_END = 0x40000000,
    NVN_VENEER_BASE = CODE_END,
    NVN_VENEER_SIZE = 0x1000,
    AM_METHOD = NVN_VENEER_BASE + 0xc00,
    AM_VTABLE = NVN_VENEER_BASE + 0xc10,
    AM_OBJECT = NVN_VENEER_BASE + 0xd20,
    MOVIE_RETURN = NVN_VENEER_BASE + 0x1000,
    MOVIE_SCRATCH = NVN_VENEER_BASE + 0x2000,
    MOVIE_RETURN_HOOK = 0x10000,
    STACK_START = 0x6f000000,
    STACK_REGION_SIZE = 0x04000000,
    TLS_START = STACK_START + STACK_REGION_SIZE + 0x1000,
    TLS_SLOT = 0x200,
    TLS_SIZE = (TLS_SLOT * DM_A32_THREAD_CAPACITY + 0xfff) & -0x1000,
    MEMORY_CODE = 3,
    MEMORY_CODE_DATA = 4,
    MEMORY_STACK = 11,
    MEMORY_THREAD_LOCAL = 12,
    INFO_CORE_MASK = 0,
    INFO_ALIAS_ADDRESS = 2,
    INFO_ALIAS_SIZE = 3,
    INFO_HEAP_ADDRESS = 4,
    INFO_HEAP_SIZE = 5,
    INFO_TOTAL_MEMORY = 6,
    INFO_USED_MEMORY = 7,
    INFO_RANDOM_ENTROPY = 11,
    INFO_ASLR_ADDRESS = 12,
    INFO_ASLR_SIZE = 13,
    INFO_STACK_ADDRESS = 14,
    INFO_STACK_SIZE = 15,
    INFO_TOTAL_NON_SYSTEM_MEMORY = 21,
    INFO_USED_NON_SYSTEM_MEMORY = 22,
    RESULT_OUT_OF_MEMORY = 0xd001,
    RESULT_INVALID_CURRENT_MEMORY = 0xd401,
    RESULT_INVALID_MEMORY_REGION = 0xdc01,
    RESULT_INVALID_HANDLE = 0xe401,
    RESULT_INVALID_POINTER = 0xe601,
    MAX_STARTUP_HOOKS = 192,
    MAX_HID_STYLE_EVENTS = 16,
    MAX_ATTACHED_SYSTEM_EVENTS = 8,
};

enum startup_hook_kind {
    HOOK_INVALID, HOOK_MOVIE, HOOK_ENTRY, HOOK_VOID, HOOK_NOTHING, HOOK_RESULT_OK, HOOK_FS_CACHE, HOOK_FOCUS_MODE, HOOK_INACTIVITY_EXTENDED,
    HOOK_OP_MODE_NOTIFICATIONS, HOOK_PERF_MODE_NOTIFICATIONS, HOOK_GET_OPERATION_MODE,
    HOOK_GET_PERFORMANCE_MODE, HOOK_GET_DEFAULT_RESOLUTION, HOOK_TIME_INITIALIZE,
    HOOK_TIME_SNAPSHOT, HOOK_TIME_CURRENT, HOOK_TIME_USER_DIFF,
    HOOK_GET_DESIRED_LANGUAGE, HOOK_ASSERTION_FAILURE, HOOK_VABORT, HOOK_ABORT,
    HOOK_SOCKET_INITIALIZE, HOOK_NIFM_INITIALIZE, HOOK_SSL_INITIALIZE, HOOK_PREPO_SAVE_USER,
    HOOK_OFFLINE_WEB,
    HOOK_ACCOUNT_INITIALIZE, HOOK_ACCOUNT_TRY_PRESELECTED, HOOK_ACCOUNT_PRESELECTED, HOOK_ACCOUNT_LAST_OPENED,
    HOOK_ACCOUNT_OPEN, HOOK_ACCOUNT_GET_USER_ID, HOOK_ACCOUNT_LIST_OPEN,
    HOOK_ACCOUNT_GET_NICKNAME, HOOK_ACCOUNT_CLOSE,
    HOOK_AUDIO_DEVICE_CHANNEL_COUNT, HOOK_AUDIO_DEVICE_NAME, HOOK_AUDIO_OUT, HOOK_AUDIO_OPEN_EVENT,
    HOOK_ATTACH_SYSTEM_EVENT,
    HOOK_AUDREN_HIPC, HOOK_AUDREN_DFC_ADDRESS,
    HOOK_OPUS_HARDWARE_WORK_SIZE, HOOK_OPUS_SOFTWARE_WORK_SIZE,
    HOOK_POP_NOTIFICATION, HOOK_TRY_POP_NOTIFICATION,
    HOOK_QUERY_ROM_CACHE, HOOK_MOUNT_ROM_CACHE, HOOK_MOUNT_ROM,
    HOOK_FS_OPEN, HOOK_FS_GET_SIZE, HOOK_FS_READ, HOOK_FS_READ_EXACT, HOOK_FS_CLOSE, HOOK_FS_ENTRY_TYPE,
    HOOK_FS_OPEN_DIRECTORY, HOOK_FS_READ_DIRECTORY, HOOK_FS_COUNT_DIRECTORY, HOOK_FS_CLOSE_DIRECTORY,
    HOOK_FS_ENSURE_SAVE, HOOK_FS_MOUNT_SAVE, HOOK_FS_UNMOUNT, HOOK_FS_CREATE_FILE, HOOK_FS_WRITE, HOOK_FS_COMMIT,
    HOOK_FS_DELETE_FILE, HOOK_FS_RENAME_FILE,
    HOOK_FS_FLUSH, HOOK_FS_SET_SIZE, HOOK_FS_ACCESS_LOG,
    HOOK_SET_PERFORMANCE_CONFIGURATION, HOOK_NV_INITIALIZE_GRAPHICS, HOOK_NV_INIT_CHECK,
    HOOK_NVDRV_OPEN, HOOK_NVDRV_CLOSE, HOOK_NVDRV_ERROR, HOOK_AM_SELF, HOOK_VI_INITIALIZE,
    HOOK_VI_OPEN_DISPLAY, HOOK_VI_CREATE_LAYER, HOOK_VI_GET_WINDOW, HOOK_NVN_BOOTSTRAP,
    HOOK_HID_INITIALIZE_NPAD, HOOK_HID_SET_STYLES, HOOK_HID_SET_IDS, HOOK_HID_SET_HOLD,
    HOOK_HID_BIND_STYLE_EVENT,
    HOOK_HID_GET_STYLE, HOOK_HID_GET_STYLES, HOOK_HID_STATE_FULLKEY, HOOK_HID_STATE_HANDHELD,
    HOOK_HID_STATE_JOYDUAL,     HOOK_HID_SIX_AXIS_STATE, HOOK_HID_SIX_AXIS_STATES, HOOK_HID_INITIALIZE_TOUCH, HOOK_HID_TOUCH_STATES,
    HOOK_HID_SIX_AXIS_HANDLES, HOOK_HID_GYRO_DRIFT_MODE, HOOK_HID_SIX_AXIS_FUSION,
    HOOK_HID_SIX_AXIS_START, HOOK_HID_SIX_AXIS_STOP,
    HOOK_HID_VIBRATION_HANDLES, HOOK_HID_INITIALIZE_VIBRATION_DEVICE,
    HOOK_HID_PERMIT_VIBRATION, HOOK_HID_VIBRATION_INFO, HOOK_HID_SEND_VIBRATION,
    HOOK_HID_SEND_VIBRATION_VALUE, HOOK_HID_SHOW_CONTROLLER,
};

enum vi_handle { VI_DISPLAY = 1, VI_LAYER, VI_WINDOW };

struct startup_hook {
    uint32_t address;
    enum startup_hook_kind kind;
    dm_a32_sdk_init_fn call;
    int movie_symbol;
    char name[128];
};

struct hid_style_event {
    uint32_t handle, address, id, revision;
};

struct attached_system_event {
    uint32_t handle, address;
    uint64_t next_signal;
};

struct boot_context {
    struct dm_a32_cpu *cpu;
    int trace;
    struct dm_a32_threads *threads;
    struct dm_a32_fs files;
    struct dm_a32_audio *audio;
    struct dm_a32_movie *movie;
    struct dm_a32_nvn *nvn;
    void *vi_objects[VI_WINDOW + 1];
    int graphics_initialized;
    uint64_t entropy[4];
    uint64_t mapped_bytes;
    uint32_t address_type, main_priority, stack_size;
    uint32_t heap_base, heap_capacity, heap_size;
    unsigned hook_count;
    struct startup_hook hooks[MAX_STARTUP_HOOKS];
    uint32_t software_opus_work_size;
    uint32_t audio_renderer_dfc;
    struct hid_style_event style_events[MAX_HID_STYLE_EVENTS];
    struct attached_system_event attached_events[MAX_ATTACHED_SYSTEM_EVENTS];
    uint8_t tls_slots[DM_A32_THREAD_CAPACITY];
};

static uint32_t u32le(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int load_image(struct boot_context *ctx, FILE *f, uint32_t *entry)
{
    if (fseek(f, 0, SEEK_END)) return -1;
    const long size = ftell(f);
    const long max_size = CODE_END - CODE_START + IMAGE_HEADER_SIZE + IMAGE_MAX_SEGMENTS * IMAGE_SEGMENT_SIZE;
    if (size < IMAGE_HEADER_SIZE || size > max_size || fseek(f, 0, SEEK_SET)) return -1;

    uint8_t header[IMAGE_HEADER_SIZE];
    if (fread(header, 1, sizeof header, f) != sizeof header ||
        memcmp(header, "DMA32\0\0\0", 8) || u32le(header + 8) != 3) return -1;

    const uint32_t count = u32le(header + 12);
    *entry = u32le(header + 16);
    const uint32_t pc = *entry & ~UINT32_C(1);
    const uint32_t instruction_size = (*entry & 1) ? 2 : 4;
    ctx->address_type = u32le(header + 20);
    ctx->main_priority = u32le(header + 24);
    ctx->stack_size = u32le(header + 28);
    if (pc % instruction_size ||
        (ctx->address_type != 0 && ctx->address_type != 2) || ctx->main_priority > 63 ||
        !ctx->stack_size || ctx->stack_size > STACK_REGION_SIZE || (ctx->stack_size & 0xfff)) return -1;
    uint8_t table[IMAGE_MAX_SEGMENTS][IMAGE_SEGMENT_SIZE];
    if (!count || count > IMAGE_MAX_SEGMENTS ||
        fread(table, IMAGE_SEGMENT_SIZE, count, f) != count) return -1;

    uint32_t next_va = CODE_START;
    uint32_t next_file = IMAGE_HEADER_SIZE + count * IMAGE_SEGMENT_SIZE;
    int entry_mapped = 0;
    unsigned text_count = 0;
    static module_t module;   // the cheats' main+offset: a guest address, which the host must not follow
    module_t *const main_module = &module;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *row = table[i];
        const uint32_t address = u32le(row);
        const uint32_t span = u32le(row + 4);
        const uint32_t permission = u32le(row + 8);
        const uint32_t offset = u32le(row + 12);
        const uint32_t stored = u32le(row + 16);
        if (address < next_va || address >= CODE_END || span > CODE_END - address ||
            offset != next_file || stored > span || (uint64_t)offset + stored > (uint64_t)size)
            return -1;

        void *backing = dm_a32_cpu_map(ctx->cpu, address, span, permission,
                                      permission == 3 ? MEMORY_CODE_DATA : MEMORY_CODE);
        if (!backing || fread(backing, 1, stored, f) != stored) return -1;
        if (permission == 5 && pc >= address && pc < address + stored &&
            address + stored - pc >= instruction_size)
            entry_mapped = 1;
        // Each module starts with its text; pack_aarch32.py puts rtld first and main second.
        if (permission == 5 && ++text_count == 2) {
            main_module->base = (uint8_t *)(uintptr_t)address;
            main_module->text_end = span;
        }
        if (text_count == 2) main_module->size = main_module->key_page_off = address + span - (uintptr_t)main_module->base;
        ctx->mapped_bytes += span;
        next_va = address + span;
        next_file = offset + stored;
        fprintf(stderr, "[aarch32] map %08" PRIx32 "..%08" PRIx32 " perm=%" PRIu32 "\n",
                address, next_va, permission);
    }
    if (!entry_mapped || next_file != (uint32_t)size) return -1;
    snprintf(main_module->name, sizeof main_module->name, "main");
    for (unsigned i = 0; i < 16; ++i) snprintf(main_module->build_id + 2 * i, 3, "%02X", header[32 + i]);
    g_mod = main_module;
    g_nmod = text_count > 1;
    return 0;
}

static int query_memory(void *opaque, uint32_t address, struct dm_a32_memory_info *out)
{
    struct boot_context *ctx = opaque;
    return dm_a32_cpu_query(ctx->cpu, address, out);
}

static int audio_event_ready(void *opaque)
{
    (void)opaque;
    return 1;
}

static uint32_t create_audio_event(void *opaque)
{
    struct boot_context *ctx = opaque;
    return dm_a32_threads_create_event(ctx->threads, 1, audio_event_ready, NULL);
}

static int read_memory(void *opaque, uint32_t address, void *out, size_t size)
{
    struct boot_context *ctx = opaque;
    return dm_a32_cpu_read(ctx->cpu, address, out, size);
}

static int write_memory(void *opaque, uint32_t address, const void *in, size_t size)
{
    struct boot_context *ctx = opaque;
    return dm_a32_cpu_write(ctx->cpu, address, in, size);
}

static int check_entry_stack(void *opaque, uint32_t entry, uint32_t stack)
{
    struct boot_context *ctx = opaque;
    return dm_a32_cpu_can_execute(ctx->cpu, entry) && stack >= 8 && !(stack & 7) &&
           dm_a32_cpu_writable_span(ctx->cpu, stack - 8, 8) != NULL ? 0 : -1;
}

static int allocate_tls(void *opaque, uint32_t *address)
{
    struct boot_context *ctx = opaque;
    for (unsigned i = 1; i < DM_A32_THREAD_CAPACITY; ++i) {
        if (ctx->tls_slots[i]) continue;
        const uint32_t slot = TLS_START + i * TLS_SLOT;
        uint8_t zero[TLS_SLOT] = {0};
        if (dm_a32_cpu_write(ctx->cpu, slot, zero, sizeof zero)) return -1;
        ctx->tls_slots[i] = 1;
        *address = slot;
        return 0;
    }
    return -1;
}

static void free_tls(void *opaque, uint32_t address)
{
    struct boot_context *ctx = opaque;
    if (address > TLS_START && address < TLS_START + TLS_SIZE && (address - TLS_START) % TLS_SLOT == 0)
        ctx->tls_slots[(address - TLS_START) / TLS_SLOT] = 0;
}

static uint64_t monotonic_ns(void *opaque)
{
    (void)opaque;
    return dm_a32_cpu_now_ns();
}

// The front end's pause menu freezes the 64-bit host's guest clock (guest_clock_freeze_for), which this runtime does not
// read: a 32-bit game played on behind the panel. All guest threads run on this one host thread, so it stays here, right
// after a present (the picture under the panel cannot be torn down meanwhile), until the menu closes.
__attribute__((weak)) int dm_game_held(void) { return 0; }
__attribute__((weak)) void vk_present_hold(int (*held)(void)) { (void)held; }
void dm_a32_presented(void)
{
    if (!dm_game_held()) return;
    const uint64_t start = dm_a32_cpu_now_ns();
    vk_present_hold(dm_game_held);
    dm_a32_cpu_skip_ns(dm_a32_cpu_now_ns() - start);
}

static int thread_svc(void *opaque, uint32_t immediate, uint32_t regs[16])
{
    struct boot_context *ctx = opaque;
    return dm_a32_threads_svc(ctx->threads, immediate, regs);
}

static int get_info(void *opaque, uint32_t id, uint32_t handle, uint64_t subtype, uint64_t *out)
{
    struct boot_context *ctx = opaque;
    if (id == INFO_RANDOM_ENTROPY) {
        if (handle || subtype >= sizeof ctx->entropy / sizeof *ctx->entropy) return -1;
        *out = ctx->entropy[subtype];
        return 0;
    }
    if (handle != UINT32_C(0xffff8001) || subtype) return -1;
    // The no-reserved 32-bit address model adds the alias region to the heap.
    const int has_alias = ctx->address_type == 0;
    const uint32_t alias_size = has_alias ? 0x40000000 : 0;
    switch (id) {
    case INFO_CORE_MASK: *out = DM_A32_PROCESS_CORE_MASK; break;
    case INFO_ALIAS_ADDRESS: *out = has_alias ? UINT64_C(0x80000000) : 0; break;
    case INFO_ALIAS_SIZE: *out = alias_size; break;
    case INFO_HEAP_ADDRESS: *out = ctx->heap_base; break;
    case INFO_HEAP_SIZE:
    case INFO_TOTAL_MEMORY:  // SDK 5.3 (Valkyria Chronicles) asks for 6 and 7 where later SDKs ask for 21 and 22.
    case INFO_TOTAL_NON_SYSTEM_MEMORY: *out = ctx->heap_capacity; break;
    case INFO_ASLR_ADDRESS: *out = CODE_START; break;
    case INFO_ASLR_SIZE: *out = (UINT64_C(1) << 32) - CODE_START; break;
    case INFO_STACK_ADDRESS: *out = STACK_START; break;
    case INFO_STACK_SIZE: *out = STACK_REGION_SIZE; break;
    case INFO_USED_MEMORY:
    case INFO_USED_NON_SYSTEM_MEMORY: *out = ctx->mapped_bytes + ctx->heap_size; break;
    default: return -1;
    }
    return 0;
}

static int set_heap_size(void *opaque, uint32_t size, uint32_t *base)
{
    struct boot_context *ctx = opaque;
    if (size > ctx->heap_capacity ||
        dm_a32_cpu_resize_heap(ctx->cpu, ctx->heap_base, ctx->heap_capacity, size))
        return RESULT_OUT_OF_MEMORY;
    ctx->heap_size = size;
    *base = ctx->heap_base;
    return 0;
}

static int map_memory(void *opaque, uint32_t dst, uint32_t src, uint64_t size, int unmap)
{
    struct boot_context *ctx = opaque;
    if (dst < STACK_START || (uint64_t)dst + size > STACK_START + STACK_REGION_SIZE)
        return RESULT_INVALID_MEMORY_REGION;
    if (dm_a32_cpu_move_memory(ctx->cpu, dst, src, (uint32_t)size, unmap))
        return RESULT_INVALID_CURRENT_MEMORY;
    return 0;
}

static int map_transfer_memory(void *opaque, uint32_t dst, uint32_t src,
                               uint64_t size, int unmap)
{
    struct boot_context *ctx = opaque;
    if (size > UINT32_MAX || dm_a32_cpu_move_memory(ctx->cpu, dst, src, (uint32_t)size, unmap))
        return RESULT_INVALID_CURRENT_MEMORY;
    return 0;
}

static void debug_output(void *opaque, const char *data, size_t size)
{
    (void)opaque;
    fwrite(data, 1, size, stderr);
}

static void trace_callers(struct boot_context *ctx, const uint32_t regs[16])
{
    // The ARM SDK keeps the previous frame pointer and return address at r11.
    struct dm_a32_memory_info stack;
    if (query_memory(ctx, regs[13], &stack) || stack.state != MEMORY_STACK) return;
    uint32_t frame = regs[11];
    for (unsigned depth = 0; depth < 8 && frame >= regs[13] && !(frame & 3); ++depth) {
        uint32_t saved[2];
        if ((uint64_t)frame + sizeof saved > stack.base + stack.size ||
            read_memory(ctx, frame, saved, sizeof saved) ||
            !dm_a32_cpu_can_execute(ctx->cpu, saved[1]))
            break;
        fprintf(stderr, "[aarch32] caller %#" PRIx32 " frame=%#" PRIx32 "\n", saved[1], frame);
        if (saved[0] <= frame) break;
        frame = saved[0];
    }
}

static enum startup_hook_kind hook_kind(const char *symbol, dm_a32_sdk_init_fn call)
{
    if (call) return HOOK_VOID;
    if (dm_a32_audio_supports(symbol)) return HOOK_AUDIO_OUT;
    static const struct {
        const char *name;
        enum startup_hook_kind kind;
    } hooks[] = {
        {"nnMain", HOOK_ENTRY},
        {"_ZN2nn2fs25EnableGlobalFileDataCacheEPvj", HOOK_FS_CACHE},
        {"_ZN2nn2oe20SetFocusHandlingModeENS0_17FocusHandlingModeE", HOOK_FOCUS_MODE},
        {"_ZN2nn2oe38SetUserInactivityDetectionTimeExtendedEb", HOOK_INACTIVITY_EXTENDED},
        {"_ZN2nn2oe42SetOperationModeChangedNotificationEnabledEb", HOOK_OP_MODE_NOTIFICATIONS},
        {"_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb", HOOK_PERF_MODE_NOTIFICATIONS},
        // The host records no video and exits without the game's consent, so these change nothing here, as on the
        // 64-bit host (hle_oe.c, hle_sdk16.c). Valkyria Chronicles (SDK 5.3) calls them all.
        {"_ZN2nn2oe15EnableRecordingEv", HOOK_NOTHING},
        {"_ZN2nn2oe16DisableRecordingEv", HOOK_NOTHING},
        {"_ZN2nn2oe30InitializeCopyrightFrameBufferEPvj", HOOK_NOTHING},
        {"_ZN2nn2oe17SetCopyrightImageEPKvjiiiiNS0_16WindowOriginModeE", HOOK_NOTHING},
        {"_ZN2nn2oe31EnterExitRequestHandlingSectionEv", HOOK_NOTHING},
        {"_ZN2nn2oe31LeaveExitRequestHandlingSectionEv", HOOK_NOTHING},
        {"_ZN2nn2oe16GetOperationModeEv", HOOK_GET_OPERATION_MODE},
        {"_ZN2nn2oe18GetPerformanceModeEv", HOOK_GET_PERFORMANCE_MODE},
        {"_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_", HOOK_GET_DEFAULT_RESOLUTION},
        {"_ZN2nn2oe18GetDesiredLanguageEv", HOOK_GET_DESIRED_LANGUAGE},
        {"_ZN2nn4diag6detail18OnAssertionFailureENS0_13AssertionTypeEPKcS4_S4_iS4_z",
         HOOK_ASSERTION_FAILURE},
        {"_ZN2nn4diag6detail10VAbortImplEPKcS3_S3_iPKNS_6ResultEPKNS_2os17UserExceptionInfoES3_St9__va_list",
         HOOK_VABORT},
        {"_ZN2nn4diag6detail5AbortEPKNS_6ResultE", HOOK_ABORT},
        {"_ZN2nn4time10InitializeEv", HOOK_TIME_INITIALIZE},
        {"_ZN2nn4time13ClockSnapshot29CreateWithStandardSystemClockEPS1_", HOOK_TIME_SNAPSHOT},
        {"_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE", HOOK_TIME_CURRENT},
        {"_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_",
         HOOK_TIME_USER_DIFF},
        {"_ZN2nn6socket10InitializeERKNS0_6ConfigE", HOOK_SOCKET_INITIALIZE},
        {"_ZN2nn4nifm10InitializeEv", HOOK_NIFM_INITIALIZE},
        {"_ZN2nn3ssl10InitializeEv", HOOK_SSL_INITIALIZE},
        {"_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE", HOOK_PREPO_SAVE_USER},
        {"_ZN2nn3web19ShowOfflineHtmlPageEPNS0_26OfflineHtmlPageReturnValueERKNS0_22ShowOfflineHtmlPageArgE",
         HOOK_OFFLINE_WEB},
        {"_ZN2nn7account10InitializeEv", HOOK_ACCOUNT_INITIALIZE},
        {"_ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE", HOOK_ACCOUNT_PRESELECTED},
        {"_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE", HOOK_ACCOUNT_TRY_PRESELECTED},
        {"_ZN2nn7account17GetLastOpenedUserEPNS0_3UidE", HOOK_ACCOUNT_LAST_OPENED},
        {"_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE", HOOK_ACCOUNT_OPEN},
        {"_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE", HOOK_ACCOUNT_GET_USER_ID},
        {"_ZN2nn7account13ListOpenUsersEPiPNS0_3UidEi", HOOK_ACCOUNT_LIST_OPEN},
        {"_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE", HOOK_ACCOUNT_GET_NICKNAME},
        {"_ZN2nn7account9CloseUserERKNS0_10UserHandleE", HOOK_ACCOUNT_CLOSE},
        {"_ZN2nn5audio41GetActiveAudioDeviceChannelCountForOutputEv", HOOK_AUDIO_DEVICE_CHANNEL_COUNT},
        {"_ZN2nn5audio24GetActiveAudioDeviceNameEPNS0_15AudioDeviceNameE", HOOK_AUDIO_DEVICE_NAME},
        {"_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutEPNS_2os11SystemEventERKNS0_17AudioOutParameterE",
         HOOK_AUDIO_OPEN_EVENT},
        {"_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE",
         HOOK_ATTACH_SYSTEM_EVENT},
        {"_ZN2nn5audio32CreateAudioRendererManagerByHipcEv", HOOK_AUDREN_HIPC},
        {"_ZN2nn5audio31CreateAudioRendererManagerByDfcEv", HOOK_AUDREN_DFC_ADDRESS},
        {"_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii", HOOK_OPUS_HARDWARE_WORK_SIZE},
        {"_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii", HOOK_OPUS_SOFTWARE_WORK_SIZE},
        {"_ZN2nn2oe22PopNotificationMessageEv", HOOK_POP_NOTIFICATION},
        {"_ZN2nn2oe25TryPopNotificationMessageEPj", HOOK_TRY_POP_NOTIFICATION},
        {"_ZN2nn2fs22QueryMountRomCacheSizeEPj", HOOK_QUERY_ROM_CACHE},
        {"_ZN2nn2fs8MountRomEPKcPvj", HOOK_MOUNT_ROM_CACHE},
        {"_ZN2nn2fs8MountRomEPKc", HOOK_MOUNT_ROM},
        {"_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci", HOOK_FS_OPEN},
        {"_ZN2nn2fs11GetFileSizeEPxNS0_10FileHandleE", HOOK_FS_GET_SIZE},
        {"_ZN2nn2fs8ReadFileEPjNS0_10FileHandleExPvj", HOOK_FS_READ},
        {"_ZN2nn2fs8ReadFileENS0_10FileHandleExPvj", HOOK_FS_READ_EXACT},
        {"_ZN2nn2fs9CloseFileENS0_10FileHandleE", HOOK_FS_CLOSE},
        {"_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci", HOOK_FS_OPEN_DIRECTORY},
        {"_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl",
         HOOK_FS_READ_DIRECTORY},
        {"_ZN2nn2fs13ReadDirectoryEPxPNS0_14DirectoryEntryENS0_15DirectoryHandleEx",
         HOOK_FS_READ_DIRECTORY},
        {"_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE", HOOK_FS_COUNT_DIRECTORY},
        {"_ZN2nn2fs22GetDirectoryEntryCountEPxNS0_15DirectoryHandleE", HOOK_FS_COUNT_DIRECTORY},
        {"_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE", HOOK_FS_CLOSE_DIRECTORY},
        {"_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc", HOOK_FS_ENTRY_TYPE},
        {"_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE", HOOK_FS_ENSURE_SAVE},
        {"_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE", HOOK_FS_MOUNT_SAVE},
        {"_ZN2nn2fs7UnmountEPKc", HOOK_FS_UNMOUNT},
        {"_ZN2nn2fs10CreateFileEPKcx", HOOK_FS_CREATE_FILE},
        {"_ZN2nn2fs9WriteFileENS0_10FileHandleExPKvjRKNS0_11WriteOptionE", HOOK_FS_WRITE},
        {"_ZN2nn2fs6CommitEPKc", HOOK_FS_COMMIT},
        {"_ZN2nn2fs10DeleteFileEPKc", HOOK_FS_DELETE_FILE},
        {"_ZN2nn2fs10RenameFileEPKcS2_", HOOK_FS_RENAME_FILE},
        {"_ZN2nn2fs9FlushFileENS0_10FileHandleE", HOOK_FS_FLUSH},
        {"_ZN2nn2fs11SetFileSizeENS0_10FileHandleEx", HOOK_FS_SET_SIZE},
        {"_ZN2nn2fs6detail18IsEnabledAccessLogEj", HOOK_FS_ACCESS_LOG},
        {"_ZN2nn2fs6detail18IsEnabledAccessLogEv", HOOK_FS_ACCESS_LOG},
        {"_ZN2nn3apm27SetPerformanceConfigurationENS0_15PerformanceModeENS0_24PerformanceConfigurationE",
         HOOK_SET_PERFORMANCE_CONFIGURATION},
        {"_ZN2nn2oe27SetPerformanceConfigurationENS0_15PerformanceModeEi", HOOK_SET_PERFORMANCE_CONFIGURATION},
        {"_ZN2nv18InitializeGraphicsEPvj", HOOK_NV_INITIALIZE_GRAPHICS},
        { "__nx_aarch32_nv_init_check", HOOK_NV_INIT_CHECK},
        {"NvOsDrvOpen", HOOK_NVDRV_OPEN},
        {"NvOsDrvClose", HOOK_NVDRV_CLOSE},
        {"NvOsDrvIoctl", HOOK_NVDRV_ERROR},
        {"NvOsDrvIoctl2", HOOK_NVDRV_ERROR},
        {"NvOsDrvIoctl3", HOOK_NVDRV_ERROR},
        {"NvOsDrvMapSharedMem", HOOK_NVDRV_ERROR},
        {"_Z17NvOsDrvQueryEventijPN2nn2os15SystemEventTypeE", HOOK_NVDRV_ERROR},
        {"_ZN2nn2am17GetSelfControllerEv", HOOK_AM_SELF},
        {"_ZN2nn2vi10InitializeEv", HOOK_VI_INITIALIZE},
        {"_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", HOOK_VI_OPEN_DISPLAY},
        {"_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", HOOK_VI_CREATE_LAYER},
        {"_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", HOOK_VI_GET_WINDOW},
        // Display, layer and window are fixed tokens (open_vi_object): the picture always fills the screen, and there
        // is nothing to free. The SDK's own SetLayerScalingMode calls through the token: a jump to 0 (sdk+0x286168).
        {"_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE", HOOK_RESULT_OK},
        {"_ZN2nn2vi12DestroyLayerEPNS0_5LayerE", HOOK_NOTHING},
        {"_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE", HOOK_NOTHING},
        {"_ZN2nn2vi8FinalizeEv", HOOK_NOTHING},
        {"nvnBootstrapLoader", HOOK_NVN_BOOTSTRAP},
        {"_ZN2nn3hid14InitializeNpadEv", HOOK_HID_INITIALIZE_NPAD},
        {"_ZN2nn3hid24SetSupportedNpadStyleSetENS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE",
         HOOK_HID_SET_STYLES},
        {"_ZN2nn3hid22SetSupportedNpadIdTypeEPKjj", HOOK_HID_SET_IDS},
        {"_ZN2nn3hid18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE", HOOK_HID_SET_HOLD},
        {"_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE",
         HOOK_HID_BIND_STYLE_EVENT},
        {"_ZN2nn3hid15GetNpadStyleSetERKj", HOOK_HID_GET_STYLE},
        {"_ZN2nn3hid24GetSupportedNpadStyleSetEv", HOOK_HID_GET_STYLES},
        {"_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", HOOK_HID_STATE_FULLKEY},
        {"_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", HOOK_HID_STATE_HANDHELD},
        {"_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", HOOK_HID_STATE_JOYDUAL},
        {"_ZN2nn3hid21InitializeTouchScreenEv", HOOK_HID_INITIALIZE_TOUCH},
        {"_ZN2nn3hid20GetTouchScreenStatesILj16EEEiPNS0_16TouchScreenStateIXT_EEEi",
         HOOK_HID_TOUCH_STATES},
        {"_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE",
         HOOK_HID_SIX_AXIS_STATES},
        {"_ZN2nn3hid6detail21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateERKNS0_19SixAxisSensorHandleE",
         HOOK_HID_SIX_AXIS_STATE},
        {"_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKj"
         "NS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", HOOK_HID_SIX_AXIS_HANDLES},
        {"_ZN2nn3hid25SetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleERKNS0_22GyroscopeZeroDriftModeE",
         HOOK_HID_GYRO_DRIFT_MODE},
        {"_ZN2nn3hid25EnableSixAxisSensorFusionERKNS0_19SixAxisSensorHandleEb", HOOK_HID_SIX_AXIS_FUSION},
        {"_ZN2nn3hid18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE", HOOK_HID_SIX_AXIS_START},
        {"_ZN2nn3hid17StopSixAxisSensorERKNS0_19SixAxisSensorHandleE", HOOK_HID_SIX_AXIS_STOP},
        {"_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKj"
         "NS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", HOOK_HID_VIBRATION_HANDLES},
        {"_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE",
         HOOK_HID_INITIALIZE_VIBRATION_DEVICE},
        {"_ZN2nn3hid6detail15PermitVibrationEb", HOOK_HID_PERMIT_VIBRATION},
        {"_ZN2nn3hid6detail22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE",
         HOOK_HID_VIBRATION_INFO},
        {"_ZN2nn3hid22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE",
         HOOK_HID_VIBRATION_INFO},
        {"_ZN2nn3hid6detail19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi",
         HOOK_HID_SEND_VIBRATION},
        {"_ZN2nn3hid18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE",
         HOOK_HID_SEND_VIBRATION_VALUE},
        {"_ZN2nn3hid21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE",
         HOOK_HID_SHOW_CONTROLLER},
    };
    for (size_t i = 0; i < sizeof hooks / sizeof *hooks; ++i)
        if (!strcmp(symbol, hooks[i].name)) return hooks[i].kind;
    return HOOK_INVALID;
}

static int load_hooks(struct boot_context *ctx, const char *directory)
{
    char path[1024];
    const int length = snprintf(path, sizeof path, "%s/aarch32-hooks.tsv", directory);
    if (length < 0 || (size_t)length >= sizeof path) return -1;
    FILE *file = fopen(path, "r");
    if (!file) return errno == ENOENT ? 0 : -1;

    int valid = 1;
    int has_opus_work_size_redirect = 0;
    int has_audio_renderer_hipc = 0;
    char line[160];
    while (fgets(line, sizeof line, file)) {
        uint32_t address, expected;
        char name[128];
        int consumed = 0;
        const size_t size = strcspn(line, "\r\n");
        if (line[size] == '\0' || size < 19 ||
            line[8] != '\t' || line[17] != '\t' ||
            sscanf(line, "%8" SCNx32 "\t%8" SCNx32 "\t%127[^\r\n]%n",
                   &address, &expected, name, &consumed) != 3 || (size_t)consumed != size) {
            valid = 0;
            break;
        }
        const int movie_symbol = dm_a32_movie_symbol(name);
        if (movie_symbol >= 0) {
            if (!ctx->movie) ctx->movie = dm_a32_movie_create(ctx->cpu, MOVIE_RETURN, MOVIE_SCRATCH, MOVIE_RETURN_HOOK);
            if (!ctx->movie || dm_a32_movie_set_symbol(ctx->movie, movie_symbol, address, expected)) {
                valid = 0;
                break;
            }
            if (!dm_a32_movie_is_hook(movie_symbol)) continue;
        }
        const dm_a32_sdk_init_fn call = dm_a32_sdk_init_lookup(name);
        const enum startup_hook_kind kind = movie_symbol >= 0 ? HOOK_MOVIE : hook_kind(name, call);
        if (kind == HOOK_AUDREN_DFC_ADDRESS) {
            uint8_t code[4];
            if (ctx->audio_renderer_dfc || (address & 3) ||
                !dm_a32_cpu_can_execute(ctx->cpu, address) ||
                read_memory(ctx, address, code, sizeof code) || u32le(code) != expected) {
                valid = 0;
                break;
            }
            ctx->audio_renderer_dfc = address;
            continue;
        }
        if (kind == HOOK_AUDREN_HIPC) has_audio_renderer_hipc = 1;
        if (kind == HOOK_OPUS_SOFTWARE_WORK_SIZE) {
            uint8_t code[4];
            if (ctx->software_opus_work_size || (address & 3) ||
                !dm_a32_cpu_can_execute(ctx->cpu, address) ||
                read_memory(ctx, address, code, sizeof code) || u32le(code) != expected) {
                valid = 0;
                break;
            }
            ctx->software_opus_work_size = address;
            continue;
        }
        if (kind == HOOK_OPUS_HARDWARE_WORK_SIZE) {
            if (has_opus_work_size_redirect) {
                valid = 0;
                break;
            }
            has_opus_work_size_redirect = 1;
        }
        const int return_to_caller = kind != HOOK_ENTRY && kind != HOOK_OPUS_HARDWARE_WORK_SIZE &&
                                     kind != HOOK_AUDREN_HIPC;
        if (kind == HOOK_INVALID || ctx->hook_count == MAX_STARTUP_HOOKS ||
            dm_a32_cpu_add_hook(ctx->cpu, address, expected, ctx->hook_count, return_to_caller)) {
            valid = 0;
            break;
        }
        struct startup_hook *hook = &ctx->hooks[ctx->hook_count++];
        hook->address = address;
        hook->kind = kind;
        hook->call = call;
        hook->movie_symbol = movie_symbol;
        snprintf(hook->name, sizeof hook->name, "%s", name);
    }
    if (has_opus_work_size_redirect != (ctx->software_opus_work_size != 0)) valid = 0;
    if (ctx->movie && !dm_a32_movie_ready(ctx->movie)) valid = 0;
    if (has_audio_renderer_hipc != (ctx->audio_renderer_dfc != 0)) valid = 0;
    if (ctx->software_opus_work_size) {
        for (unsigned i = 0; i < ctx->hook_count; ++i)
            if (ctx->hooks[i].address == ctx->software_opus_work_size) valid = 0;
    }
    if (ferror(file)) valid = 0;
    fclose(file);
    if (!valid) fprintf(stderr, "[RED] AArch32 hook table is invalid or does not match %s\n", path);
    return valid ? 0 : -1;
}

static int poll_notification(void *opaque, uint32_t *message)
{
    (void)opaque;
    return dm_a32_oe_try_pop_notification(message);
}

static int read_guest_string(struct boot_context *ctx, uint32_t address, char *out, size_t limit)
{
    if (!address) return -1;
    for (size_t i = 0; i < limit && i <= UINT32_MAX - address; ++i) {
        if (read_memory(ctx, address + (uint32_t)i, out + i, 1)) return -1;
        if (out[i] == '\0') return i ? 0 : -1;
    }
    return -1;
}

static int account_call(struct boot_context *ctx, enum startup_hook_kind kind, uint32_t *regs)
{
    const uint32_t output = regs[0];
    const uint32_t input = regs[1];
    dm_a32_account_uid uid;
    dm_a32_account_user user;
    _Static_assert(sizeof uid == 0x10 && sizeof user == 0x18, "A32 account objects");

    switch (kind) {
    case HOOK_ACCOUNT_INITIALIZE:
        dm_a32_account_initialize();
        return 0;
    case HOOK_ACCOUNT_TRY_PRESELECTED:
    case HOOK_ACCOUNT_PRESELECTED: {
        // Try... answers a bool, the plain one a Result. Valkyria Chronicles (SDK 5.3) took a 1 here for a failure and never saved.
        const int opened = dm_a32_account_try_open_preselected(&user);
        regs[0] = kind == HOOK_ACCOUNT_TRY_PRESELECTED ? opened : !opened;
        return opened && (!output || write_memory(ctx, output, &user, sizeof user)) ? -1 : 0;
    }
    case HOOK_ACCOUNT_LAST_OPENED:
        regs[0] = dm_a32_account_get_last_opened(&uid);
        return !regs[0] && (!output || write_memory(ctx, output, &uid, sizeof uid)) ? -1 : 0;
    case HOOK_ACCOUNT_OPEN:
        if (!input || read_memory(ctx, input, &uid, sizeof uid)) return -1;
        regs[0] = dm_a32_account_open_user(&user, &uid);
        return !regs[0] && (!output || write_memory(ctx, output, &user, sizeof user)) ? -1 : 0;
    case HOOK_ACCOUNT_GET_USER_ID:
        if (!input || read_memory(ctx, input, &user, sizeof user)) return -1;
        regs[0] = dm_a32_account_get_user_id(&uid, &user);
        return !regs[0] && (!output || write_memory(ctx, output, &uid, sizeof uid)) ? -1 : 0;
    case HOOK_ACCOUNT_LIST_OPEN: {
        const int32_t capacity = (int32_t)regs[2];
        dm_a32_account_uid users[DM_A32_ACCOUNT_MAX_USERS] = {0};
        int32_t count;
        if (capacity > DM_A32_ACCOUNT_MAX_USERS || !output ||
            !dm_a32_cpu_writable_span(ctx->cpu, output, sizeof count)) return -1;
        const size_t bytes = capacity > 0 ? (size_t)capacity * sizeof *users : 0;
        if (bytes && (!input || !dm_a32_cpu_writable_span(ctx->cpu, input, bytes))) return -1;
        regs[0] = dm_a32_account_list_open(&count, users);
        if (regs[0]) return 0;
        // The original A32 SDK zero-fills unused slots and reports the total separately.
        if (bytes && write_memory(ctx, input, users, bytes)) return -1;
        return write_memory(ctx, output, &count, sizeof count);
    }
    case HOOK_ACCOUNT_GET_NICKNAME: {
        char nickname[DM_A32_ACCOUNT_NICKNAME_SIZE];
        if (!input || read_memory(ctx, input, &uid, sizeof uid)) return -1;
        regs[0] = dm_a32_account_get_nickname(nickname, &uid);
        return !regs[0] && (!output || write_memory(ctx, output, nickname, sizeof nickname)) ? -1 : 0;
    }
    case HOOK_ACCOUNT_CLOSE:
        if (!output || read_memory(ctx, output, &user, sizeof user)) return -1;
        dm_a32_account_close_user(&user);
        return 0;
    default:
        return -1;
    }
}

static int open_vi_object(struct boot_context *ctx, enum vi_handle handle, uint32_t *regs)
{
    const uint32_t output = regs[0];
    const uint32_t token = (uint32_t)handle;
    if (!output || (output & 3) || !dm_a32_cpu_writable_span(ctx->cpu, output, sizeof token)) {
        regs[0] = RESULT_INVALID_POINTER;
        return 0;
    }

    void *object = NULL;
    switch (handle) {
    case VI_DISPLAY:
        regs[0] = dm_a32_vi_open_default_display(&object);
        break;
    case VI_LAYER:
        regs[0] = regs[1] == VI_DISPLAY && ctx->vi_objects[VI_DISPLAY] ?
                  dm_a32_vi_create_layer(&object, ctx->vi_objects[VI_DISPLAY]) : RESULT_INVALID_HANDLE;
        break;
    case VI_WINDOW:
        regs[0] = regs[1] == VI_LAYER && ctx->vi_objects[VI_LAYER] ?
                  dm_a32_vi_get_native_window(&object, ctx->vi_objects[VI_LAYER]) : RESULT_INVALID_HANDLE;
        break;
    }
    if (!regs[0]) {
        if (!object || write_memory(ctx, output, &token, sizeof token)) return -1;
        ctx->vi_objects[handle] = object;
        if (handle == VI_WINDOW && ctx->nvn) dm_a32_nvn_set_window(ctx->nvn, token, object);
    }
    return 0;
}

static int nvn_call(void *opaque, uint32_t id, uint32_t regs[16], const uint32_t fp_regs[64])
{
    struct boot_context *ctx = opaque;
    if (id == MOVIE_RETURN_HOOK) return 1;   // resumes another context: run_guest's
    return dm_a32_nvn_dispatch(ctx->nvn, ctx->cpu, id - MAX_STARTUP_HOOKS, regs, fp_regs);
}

static int start_nvn(struct boot_context *ctx)
{
    const unsigned count = dm_a32_nvn_entry_count();
    if (!count || count > NVN_VENEER_SIZE / sizeof(uint32_t)) return -1;
    uint32_t *code = dm_a32_cpu_map(ctx->cpu, NVN_VENEER_BASE, NVN_VENEER_SIZE, 5, MEMORY_CODE);
    if (!code) return -1;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t address = NVN_VENEER_BASE + i * (uint32_t)sizeof *code;
        code[i] = UINT32_C(0xe7f000f0);   // UDF if reached without the translation hook
        if (dm_a32_cpu_add_hook(ctx->cpu, address, code[i], MAX_STARTUP_HOOKS + i, 1)) return -1;
    }
    ctx->mapped_bytes += NVN_VENEER_SIZE;
    ctx->nvn = dm_a32_nvn_create(NVN_VENEER_BASE, ctx->cpu, code);
    if (!ctx->nvn) return -1;
    dm_a32_cpu_set_inline_hostcall(ctx->cpu, MAX_STARTUP_HOOKS, nvn_call, ctx);
    if (ctx->vi_objects[VI_WINDOW]) dm_a32_nvn_set_window(ctx->nvn, VI_WINDOW, ctx->vi_objects[VI_WINDOW]);
    code[(AM_METHOD - NVN_VENEER_BASE) / 4] = UINT32_C(0xe3a00000);  // mov r0, #0
    code[(AM_METHOD - NVN_VENEER_BASE) / 4 + 1] = UINT32_C(0xe12fff1e);  // bx lr
    for (unsigned i = 0; i < 64; ++i)
        code[(AM_VTABLE - NVN_VENEER_BASE) / 4 + i] = AM_METHOD;
    code[(AM_OBJECT - NVN_VENEER_BASE) / 4] = AM_VTABLE;
    return 0;
}

static int poll_hid_style_event(void *opaque)
{
    struct hid_style_event *binding = opaque;
    const uint32_t revision = dm_a32_hid_get_npad_style_revision(binding->id);
    if (revision == binding->revision) return 0;
    binding->revision = revision;
    return 1;
}

static int poll_attached_system_event(void *opaque)
{
    struct attached_system_event *binding = opaque;
    const uint64_t now = monotonic_ns(NULL);
    if (now < binding->next_signal) return 0;
    binding->next_signal = now + UINT64_C(16666667);
    return 1;
}

static int attach_system_event(struct boot_context *ctx, const uint32_t regs[16])
{
    // Old SDK DFC renderers can return a zero native handle. Attach the guest
    // object to the A32 scheduler's readable event instead of retrying handle 0.
    struct {
        uint32_t next, prev;
        uint8_t auto_clear, active, own_read, own_write;
        uint32_t read_handle, write_handle;
        uint8_t padding[8], type, tail[3];
    } guest = {
        .next = regs[0],
        .prev = regs[0],
        .auto_clear = regs[3] == 1,
        .active = 1,
        .own_read = regs[2] != 0,
        .read_handle = regs[1],
        .type = 2,
    };
    _Static_assert(sizeof guest == 0x20, "A32 attached SystemEventType");
    const uint32_t address = regs[0];
    if (regs[3] > 1 || !address || (address & 3) ||
        !dm_a32_cpu_writable_span(ctx->cpu, address, sizeof guest)) return -1;

    struct attached_system_event *binding = NULL;
    for (size_t i = 0; i < MAX_ATTACHED_SYSTEM_EVENTS; ++i)
        if (ctx->attached_events[i].address == address &&
            dm_a32_threads_has_event(ctx->threads, ctx->attached_events[i].handle)) {
            binding = &ctx->attached_events[i];
            break;
        }
    if (binding) guest.read_handle = binding->handle;
    else if (!dm_a32_threads_has_event(ctx->threads, guest.read_handle)) {
        struct attached_system_event *free = NULL;
        for (size_t i = 0; i < MAX_ATTACHED_SYSTEM_EVENTS; ++i)
            if (!dm_a32_threads_has_event(ctx->threads, ctx->attached_events[i].handle)) {
                free = &ctx->attached_events[i];
                break;
            }
        if (!free) return -1;
        *free = (struct attached_system_event){
            .address = address,
            .next_signal = monotonic_ns(NULL) + UINT64_C(16666667),
        };
        free->handle = dm_a32_threads_create_event(ctx->threads, 0,
                                                   poll_attached_system_event, free);
        if (!free->handle) return -1;
        guest.read_handle = free->handle;
    }
    if (write_memory(ctx, address, &guest, sizeof guest)) return -1;
    fprintf(stderr, "[aarch32] attached SystemEvent %#" PRIx32 " handle=%#" PRIx32
            " clear=%u\n", address, guest.read_handle, guest.auto_clear);
    return 0;
}

static int bind_hid_style_event(struct boot_context *ctx, const uint32_t *regs)
{
    // The SDK's A32 InterProcessSystemEvent fields, consumed by its own
    // Clear, TryWait, Wait and Destroy paths.
    struct {
        uint32_t next, prev;
        uint8_t auto_clear, active, own_read, own_write;
        uint32_t read_handle, write_handle;
        uint8_t padding[8], type, tail[3];
    } guest = {
        .next = regs[1],
        .prev = regs[1],
        .auto_clear = regs[2] == 1,
        .active = 1,
        .own_read = 1,
        .type = 2,
    };
    _Static_assert(sizeof guest == 0x20, "A32 SystemEventType");
    const uint32_t address = regs[1];
    uint32_t id;
    if (regs[2] > 1 || !regs[0] || (regs[0] & 3) ||
        read_memory(ctx, regs[0], &id, sizeof id) ||
        !address || (address & 3) || !dm_a32_cpu_writable_span(ctx->cpu, address, sizeof guest))
        return -1;

    struct hid_style_event *slot = NULL;
    for (size_t i = 0; i < MAX_HID_STYLE_EVENTS; ++i) {
        struct hid_style_event *binding = &ctx->style_events[i];
        if (!dm_a32_threads_has_event(ctx->threads, binding->handle)) {
            if (!slot) slot = binding;
        } else if ((uint64_t)address < (uint64_t)binding->address + sizeof guest &&
                   (uint64_t)binding->address < (uint64_t)address + sizeof guest) {
            return -1;
        }
    }
    if (!slot) return -1;

    *slot = (struct hid_style_event){
        .id = id,
        .address = address,
        .revision = dm_a32_hid_get_npad_style_revision(id),
    };
    slot->handle = dm_a32_threads_create_event(ctx->threads, dm_a32_hid_get_npad_style(id) != 0,
                                              poll_hid_style_event, slot);
    if (!slot->handle) return -1;
    guest.read_handle = slot->handle;
    if (write_memory(ctx, address, &guest, sizeof guest)) {
        dm_a32_threads_close_event(ctx->threads, slot->handle);
        return -1;
    }
    return 0;
}

// OpenDefaultAudioOut(output, event, parameters): the event signals each time a played buffer waits for the game
// (Valkyria Chronicles' CRI audio, SDK 5.3). It clears itself, as the 64-bit host binds it.
static int open_audio_with_event(struct boot_context *ctx, uint32_t *regs)
{
    const uint32_t output = regs[0], event = regs[1];
    regs[1] = regs[2];
    if (dm_a32_audio_dispatch(ctx->audio, ctx->cpu, "_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE", regs) != 1) return -1;
    if (regs[0]) return 0;
    const uint32_t handle = dm_a32_threads_create_event(ctx->threads, 0, dm_a32_audio_poll_released,
                                                        dm_a32_audio_output(ctx->audio, output));
    if (!handle) return -1;
    const uint32_t attach[16] = {event, handle, 1, 1};
    if (!attach_system_event(ctx, attach)) return 0;
    dm_a32_threads_close_event(ctx->threads, handle);
    return -1;
}

static int dispatch_hook(struct boot_context *ctx, const struct startup_hook *hook, uint32_t *regs)
{
    struct dm_a32_cpu *cpu = ctx->cpu;
    if (hook->kind == HOOK_AUDIO_OUT || hook->kind == HOOK_AUDIO_OPEN_EVENT) {
        if (!ctx->audio) ctx->audio = dm_a32_audio_create();
        if (!ctx->audio) return -1;
        if (hook->kind == HOOK_AUDIO_OPEN_EVENT) return open_audio_with_event(ctx, regs);
        return dm_a32_audio_dispatch(ctx->audio, cpu, hook->name, regs) == 1 ? 0 : -1;
    }
    if (hook->kind == HOOK_ENTRY) {
        fprintf(stderr, "[aarch32] reached nnMain at %#" PRIx32 "\n", hook->address);
        dm_a32_cpu_remove_hook(cpu, hook->address);
        return 0;
    }
    if (ctx->trace && (hook->kind < HOOK_HID_GET_STYLE || hook->kind > HOOK_HID_TOUCH_STATES ||
         hook->kind == HOOK_HID_INITIALIZE_TOUCH) && hook->kind != HOOK_HID_SEND_VIBRATION)
        fprintf(stderr, "[aarch32] SDK hook %s\n", hook->name);
    switch (hook->kind) {
    case HOOK_VOID: hook->call(); return 0;
    case HOOK_NOTHING: return 0;
    case HOOK_RESULT_OK: regs[0] = 0; return 0;
    case HOOK_FS_CACHE: {
        void *buffer = regs[1] ? dm_a32_cpu_writable_span(cpu, regs[0], regs[1]) : NULL;
        if (regs[1] && !buffer) {
            fprintf(stderr, "[RED] AArch32 filesystem cache is outside writable guest memory\n");
            return -1;
        }
        dm_a32_fs_enable_cache(buffer, regs[1]);
        return 0;
    }
    case HOOK_FOCUS_MODE: dm_a32_oe_set_focus_mode((int32_t)regs[0]); return 0;
    case HOOK_INACTIVITY_EXTENDED: dm_a32_oe_set_inactivity_extended(regs[0] & 1); return 0;
    case HOOK_OP_MODE_NOTIFICATIONS: dm_a32_oe_set_mode_notifications(regs[0] & 1); return 0;
    case HOOK_PERF_MODE_NOTIFICATIONS: dm_a32_oe_set_performance_mode_notifications(regs[0] & 1); return 0;
    case HOOK_GET_OPERATION_MODE: regs[0] = dm_a32_oe_get_operation_mode(); return 0;
    case HOOK_GET_PERFORMANCE_MODE: regs[0] = dm_a32_oe_get_performance_mode(); return 0;
    case HOOK_GET_DEFAULT_RESOLUTION: {
        int width, height;
        dm_a32_oe_get_default_display_resolution(&width, &height);
        if (!regs[0] || !regs[1] || ((regs[0] | regs[1]) & 3) ||
            write_memory(ctx, regs[0], &width, sizeof width) ||
            write_memory(ctx, regs[1], &height, sizeof height)) return -1;
        return 0;
    }
    case HOOK_GET_DESIRED_LANGUAGE: {
        // LanguageCode is an eight-byte aggregate returned through r0's hidden
        // result pointer under AAPCS32.
        const uint32_t output = regs[0];
        const uint64_t language = dm_a32_oe_get_desired_language();
        if (!output || !dm_a32_cpu_writable_span(cpu, output, sizeof language) ||
            write_memory(ctx, output, &language, sizeof language))
            return -1;
        regs[0] = 0;
        return 0;
    }
    case HOOK_TIME_INITIALIZE: regs[0] = dm_a32_time_initialize(); return 0;
    case HOOK_TIME_SNAPSHOT: return dm_a32_time_dispatch(cpu, DM_A32_TIME_SNAPSHOT, regs);
    case HOOK_TIME_CURRENT: return dm_a32_time_dispatch(cpu, DM_A32_TIME_CURRENT, regs);
    case HOOK_TIME_USER_DIFF: return dm_a32_time_dispatch(cpu, DM_A32_TIME_USER_DIFF, regs);
    case HOOK_SOCKET_INITIALIZE: {
        // The A32 SDK reads Config through its final word at +0x30.
        uint32_t config[0x34 / sizeof(uint32_t)];
        if (!regs[0] || (regs[0] & 3) || read_memory(ctx, regs[0], config, sizeof config))
            return -1;
        regs[0] = dm_a32_socket_initialize(config);
        return 0;
    }
    case HOOK_NIFM_INITIALIZE: regs[0] = dm_a32_nifm_initialize(); return 0;
    case HOOK_SSL_INITIALIZE: regs[0] = dm_a32_ssl_initialize(); return 0;
    case HOOK_PREPO_SAVE_USER: regs[0] = dm_a32_prepo_save_user(); return 0;
    case HOOK_ACCOUNT_INITIALIZE:
    case HOOK_ACCOUNT_TRY_PRESELECTED:
    case HOOK_ACCOUNT_PRESELECTED:
    case HOOK_ACCOUNT_LAST_OPENED:
    case HOOK_ACCOUNT_OPEN:
    case HOOK_ACCOUNT_GET_USER_ID:
    case HOOK_ACCOUNT_LIST_OPEN:
    case HOOK_ACCOUNT_GET_NICKNAME:
    case HOOK_ACCOUNT_CLOSE:
        return account_call(ctx, hook->kind, regs);
    case HOOK_AUDIO_DEVICE_CHANNEL_COUNT: regs[0] = dm_a32_audio_get_device_channel_count(); return 0;
    case HOOK_AUDIO_DEVICE_NAME: {
        char name[DM_A32_AUDIO_DEVICE_NAME_SIZE];
        if (!regs[0] || !dm_a32_cpu_writable_span(cpu, regs[0], sizeof name)) return -1;
        dm_a32_audio_get_device_name(name);
        return write_memory(ctx, regs[0], name, sizeof name);
    }
    case HOOK_ATTACH_SYSTEM_EVENT: return attach_system_event(ctx, regs);
    case HOOK_OFFLINE_WEB:
    {
        const uint32_t reason = 3;
        char url[23];
        // Offline pages are unavailable here. The SDK's accepted-close result
        // uses reason 3; A32-era callers parse a numeric tail in the last URL.
        memset(url, 'x', 21);
        url[21] = '0';
        url[22] = 0;
        if (!regs[0] || (regs[0] & 3) ||
            write_memory(ctx, regs[0], &reason, sizeof reason) ||
            write_memory(ctx, regs[0] + 8, url, sizeof url))
            return -1;
        fprintf(stderr, "[aarch32] web::ShowOfflineHtmlPage is unavailable on Android\n");
        regs[0] = 0;
        return 0;
    }
    case HOOK_OPUS_HARDWARE_WORK_SIZE:
        // The A32 software size function uses the same rate/channel registers
        // and ignores the hardware option in r2. Preserve the guest's LR.
        regs[15] = ctx->software_opus_work_size;
        return 0;
    case HOOK_AUDREN_HIPC:
        if (!ctx->audio_renderer_dfc) return -1;
        regs[15] = ctx->audio_renderer_dfc;
        return 0;
    case HOOK_POP_NOTIFICATION:
        return dm_a32_threads_wait_notification(ctx->threads, poll_notification, NULL);
    case HOOK_ASSERTION_FAILURE: {
        char condition[256] = {0}, file[256] = {0}, function[256] = {0}, format[256] = {0};
        uint32_t stack[2] = {0};
        read_guest_string(ctx, regs[1], condition, sizeof condition);
        read_guest_string(ctx, regs[2], file, sizeof file);
        read_guest_string(ctx, regs[3], function, sizeof function);
        if (!read_memory(ctx, regs[13], stack, sizeof stack))
            read_guest_string(ctx, stack[1], format, sizeof format);
        fprintf(stderr, "[RED] AArch32 assertion type=%u condition=%s file=%s function=%s line=%u format=%s\n",
                regs[0], condition, file, function, stack[0], format);
        return -1;
    }
    case HOOK_VABORT: {
        char file[256] = {0}, function[256] = {0}, condition[256] = {0}, format[256] = {0};
        uint32_t stack[3] = {0};
        read_guest_string(ctx, regs[0], file, sizeof file);
        read_guest_string(ctx, regs[1], function, sizeof function);
        read_guest_string(ctx, regs[2], condition, sizeof condition);
        uint32_t result = 0;
        if (!read_memory(ctx, regs[13], stack, sizeof stack)) {
            read_guest_string(ctx, stack[2], format, sizeof format);
            if (stack[0]) read_memory(ctx, stack[0], &result, sizeof result);
        }
        fprintf(stderr, "[RED] AArch32 abort file=%s function=%s condition=%s line=%u format=%s Result=%#" PRIx32 "\n",
                file, function, condition, regs[3], format, result);
        fprintf(stderr, "[aarch32] abort regs r0-r12=%08" PRIx32 " %08" PRIx32
                " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
                regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6],
                regs[7], regs[8], regs[9], regs[10], regs[11], regs[12]);
        trace_callers(ctx, regs);
        return -1;
    }
    case HOOK_ABORT: {
        uint32_t result = 0;
        if (regs[0]) read_memory(ctx, regs[0], &result, sizeof result);
        fprintf(stderr, "[RED] AArch32 diag Abort Result=%#" PRIx32 " (diagnostic no-op)\n", result);
        return 0;
    }
    case HOOK_TRY_POP_NOTIFICATION: {
        uint32_t message = 0;
        const uint32_t output = regs[0];
        regs[0] = dm_a32_oe_try_pop_notification(&message);
        if (ctx->trace)
            fprintf(stderr, "[aarch32] TryPopNotificationMessage output=%#" PRIx32 " result=%#" PRIx32 "\n",
                    output, regs[0]);
        if (regs[0] && (!output || (output & 3) ||
                        write_memory(ctx, output, &message, sizeof message))) return -1;
        return 0;
    }
    case HOOK_QUERY_ROM_CACHE: {
        const uint32_t output = regs[0];
        uint32_t size;
        if (!output || (output & 3) || !dm_a32_cpu_writable_span(cpu, output, sizeof size)) {
            regs[0] = RESULT_INVALID_POINTER;
            return 0;
        }
        regs[0] = dm_a32_fs_query_rom_cache(&size);
        if (!regs[0] && write_memory(ctx, output, &size, sizeof size)) return -1;
        return 0;
    }
    case HOOK_MOUNT_ROM_CACHE:
    case HOOK_MOUNT_ROM: {
        char name[16];
        if (read_guest_string(ctx, regs[0], name, sizeof name) ||
            (hook->kind == HOOK_MOUNT_ROM_CACHE && regs[2] &&
             !dm_a32_cpu_writable_span(cpu, regs[1], regs[2]))) {
            regs[0] = RESULT_INVALID_POINTER;
            return 0;
        }
        regs[0] = dm_a32_fs_mount_rom(name);
        return 0;
    }
    case HOOK_FS_OPEN: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_OPEN, regs);
    case HOOK_FS_GET_SIZE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_GET_SIZE, regs);
    case HOOK_FS_READ: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_READ, regs);
    case HOOK_FS_READ_EXACT: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_READ_EXACT, regs);
    case HOOK_FS_CLOSE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_CLOSE, regs);
    case HOOK_FS_OPEN_DIRECTORY: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_OPEN_DIRECTORY, regs);
    case HOOK_FS_READ_DIRECTORY: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_READ_DIRECTORY, regs);
    case HOOK_FS_COUNT_DIRECTORY: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_COUNT_DIRECTORY, regs);
    case HOOK_FS_CLOSE_DIRECTORY: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_CLOSE_DIRECTORY, regs);
    case HOOK_FS_ENTRY_TYPE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_ENTRY_TYPE, regs);
    case HOOK_FS_ENSURE_SAVE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_ENSURE_SAVE, regs);
    case HOOK_FS_MOUNT_SAVE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_MOUNT_SAVE, regs);
    case HOOK_FS_UNMOUNT: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_UNMOUNT, regs);
    case HOOK_FS_CREATE_FILE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_CREATE_FILE, regs);
    case HOOK_FS_WRITE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_WRITE, regs);
    case HOOK_FS_COMMIT: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_COMMIT, regs);
    case HOOK_FS_DELETE_FILE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_DELETE_FILE, regs);
    case HOOK_FS_RENAME_FILE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_RENAME_FILE, regs);
    case HOOK_FS_FLUSH: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_FLUSH, regs);
    case HOOK_FS_SET_SIZE: return dm_a32_fs_dispatch(&ctx->files, cpu, DM_A32_FS_SET_SIZE, regs);
    case HOOK_FS_ACCESS_LOG: regs[0] = 0; return 0;
    case HOOK_SET_PERFORMANCE_CONFIGURATION:
        dm_a32_oe_set_performance_configuration((int32_t)regs[0], (int32_t)regs[1]);
        return 0;
    case HOOK_NV_INITIALIZE_GRAPHICS: {
        const uint32_t address = regs[0], size = regs[1];
        void *pool = address && size >= 0x8000 && !((address | size) & 0xfff) ?
                     dm_a32_cpu_writable_span(cpu, address, size) : NULL;
        if (!pool) {
            fprintf(stderr, "[RED] AArch32 graphics pool is not an aligned writable guest span\n");
            return -1;
        }
        dm_a32_nv_initialize_graphics(pool, size);
        ctx->graphics_initialized = 1;
        return 0;
    }
    case HOOK_NV_INIT_CHECK: dm_a32_nv_init_check(); return 0;
    case HOOK_NVDRV_OPEN: {
        char path[256];
        if (read_guest_string(ctx, regs[0], path, sizeof path)) path[0] = 0;
        regs[0] = (uint32_t)dm_a32_nvdrv_open(path);
        return 0;
    }
    case HOOK_NVDRV_CLOSE:
        dm_a32_nvdrv_close((int32_t)regs[0]);
        return 0;
    case HOOK_NVDRV_ERROR: regs[0] = (uint32_t)dm_a32_nvdrv_error(); return 0;
    case HOOK_AM_SELF: regs[0] = ctx->nvn ? AM_OBJECT : 0; return 0;
    case HOOK_VI_INITIALIZE: dm_a32_vi_initialize(); return 0;
    case HOOK_VI_OPEN_DISPLAY: return open_vi_object(ctx, VI_DISPLAY, regs);
    case HOOK_VI_CREATE_LAYER: return open_vi_object(ctx, VI_LAYER, regs);
    case HOOK_VI_GET_WINDOW: return open_vi_object(ctx, VI_WINDOW, regs);
    case HOOK_HID_INITIALIZE_NPAD: dm_a32_hid_initialize_npad(); return 0;
    case HOOK_HID_SET_STYLES: dm_a32_hid_set_npad_styles(regs[0]); return 0;
    case HOOK_HID_SET_IDS: {
        uint32_t ids[10];   // Players 1–8, Handheld and Other
        const uint32_t count = regs[1];
        if (count > sizeof ids / sizeof *ids ||
            (count && (!regs[0] || (regs[0] & 3) || read_memory(ctx, regs[0], ids, count * sizeof *ids))))
            return -1;
        dm_a32_hid_set_npad_ids(ids, count);
        return 0;
    }
    case HOOK_HID_SET_HOLD: dm_a32_hid_set_joy_hold((int32_t)regs[0]); return 0;
    case HOOK_HID_BIND_STYLE_EVENT: return bind_hid_style_event(ctx, regs);
    case HOOK_HID_GET_STYLE: {
        uint32_t id;
        if (!regs[0] || (regs[0] & 3) || read_memory(ctx, regs[0], &id, sizeof id)) return -1;
        regs[0] = dm_a32_hid_get_npad_style(id);
        return 0;
    }
    case HOOK_HID_GET_STYLES: regs[0] = dm_a32_hid_get_npad_styles(); return 0;
    case HOOK_HID_STATE_FULLKEY:
    case HOOK_HID_STATE_HANDHELD:
    case HOOK_HID_STATE_JOYDUAL: {
        const enum dm_a32_hid_npad_style style = hook->kind == HOOK_HID_STATE_FULLKEY ? DM_A32_HID_FULLKEY :
            hook->kind == HOOK_HID_STATE_HANDHELD ? DM_A32_HID_HANDHELD : DM_A32_HID_JOYDUAL;
        uint8_t state[DM_A32_HID_NPAD_STATE_SIZE];
        uint32_t id;
        if (!regs[0] || (regs[0] & 7) || !dm_a32_cpu_writable_span(cpu, regs[0], sizeof state) ||
            !regs[1] || (regs[1] & 3) || read_memory(ctx, regs[1], &id, sizeof id))
            return -1;
        dm_a32_hid_get_npad_state(state, id, style);
        return write_memory(ctx, regs[0], state, sizeof state);
    }
    case HOOK_HID_INITIALIZE_TOUCH: dm_a32_hid_initialize_touch(); return 0;
    case HOOK_HID_SIX_AXIS_STATE: {
        uint8_t state[DM_A32_HID_SIX_AXIS_STATE_SIZE];
        uint32_t handle;
        if (!regs[0] || (regs[0] & 7) || !dm_a32_cpu_writable_span(cpu, regs[0], sizeof state) ||
            !regs[1] || (regs[1] & 3) || read_memory(ctx, regs[1], &handle, sizeof handle))
            return -1;
        const int sampled = dm_a32_hid_get_six_axis_states(state, 1, handle);
        if (ctx->trace)
            fprintf(stderr, "[aarch32] SixAxisSensorState handle=%#" PRIx32 " sampled=%d\n", handle, sampled);
        if (write_memory(ctx, regs[0], state, sizeof state)) return -1;
        regs[0] = 0;
        return 0;
    }
    case HOOK_HID_SIX_AXIS_STATES: {
        int count = (int32_t)regs[1];
        if (count <= 0) {
            regs[0] = 0;
            return 0;
        }
        if (count > DM_A32_HID_SIX_AXIS_HISTORY_CAPACITY) count = DM_A32_HID_SIX_AXIS_HISTORY_CAPACITY;
        uint8_t states[DM_A32_HID_SIX_AXIS_HISTORY_CAPACITY * DM_A32_HID_SIX_AXIS_STATE_SIZE];
        const size_t size = (size_t)count * DM_A32_HID_SIX_AXIS_STATE_SIZE;
        uint32_t handle;
        if (!regs[0] || (regs[0] & 7) || !dm_a32_cpu_writable_span(cpu, regs[0], size) ||
            !regs[2] || (regs[2] & 3) || read_memory(ctx, regs[2], &handle, sizeof handle))
            return -1;
        const int sampled = dm_a32_hid_get_six_axis_states(states, count, handle);
        if (write_memory(ctx, regs[0], states, size)) return -1;
        regs[0] = (uint32_t)sampled;
        return 0;
    }
    case HOOK_HID_TOUCH_STATES: {
        if ((int32_t)regs[1] <= 0) {
            regs[0] = 0;
            return 0;
        }
        _Alignas(8) uint8_t state[DM_A32_HID_TOUCH_STATE_SIZE] = {0};
        if (!regs[0] || (regs[0] & 7) || !dm_a32_cpu_writable_span(cpu, regs[0], sizeof state))
            return -1;
        dm_a32_hid_get_touch_state(state);
        if (write_memory(ctx, regs[0], state, sizeof state)) return -1;
        regs[0] = 1;   // The host provides the current sample through the existing native touch HLE.
        return 0;
    }
    case HOOK_HID_SIX_AXIS_HANDLES:
    case HOOK_HID_VIBRATION_HANDLES: {
        const uint32_t output = regs[0];
        int count = (int32_t)regs[1];
        if (count <= 0) {
            regs[0] = 0;
            return 0;
        }
        uint32_t id, handles[2];
        if (count > 2) count = 2;   // The native implementations return at most a left/right pair.
        if (!regs[2] || (regs[2] & 3) || read_memory(ctx, regs[2], &id, sizeof id)) return -1;
        const int found = hook->kind == HOOK_HID_SIX_AXIS_HANDLES ?
            dm_a32_hid_get_six_axis_handles(handles, count, id, regs[3]) :
            dm_a32_hid_get_vibration_handles(handles, count, id, regs[3]);
        if (found && (!output || (output & 3) ||
                      !dm_a32_cpu_writable_span(cpu, output, (size_t)found * sizeof *handles) ||
                      write_memory(ctx, output, handles, (size_t)found * sizeof *handles)))
            return -1;
        regs[0] = (uint32_t)found;
        return 0;
    }
    case HOOK_HID_GYRO_DRIFT_MODE:
    case HOOK_HID_SIX_AXIS_FUSION:
    case HOOK_HID_SIX_AXIS_START:
    case HOOK_HID_SIX_AXIS_STOP:
    case HOOK_HID_INITIALIZE_VIBRATION_DEVICE: {
        uint32_t handle;
        if (!regs[0] || (regs[0] & 3) || read_memory(ctx, regs[0], &handle, sizeof handle)) return -1;
        if (hook->kind == HOOK_HID_GYRO_DRIFT_MODE) {
            int32_t mode;
            if (!regs[1] || (regs[1] & 3) || read_memory(ctx, regs[1], &mode, sizeof mode)) return -1;
            dm_a32_hid_set_gyro_drift_mode(handle, mode);
        } else if (hook->kind == HOOK_HID_SIX_AXIS_FUSION) {
            dm_a32_hid_enable_six_axis_fusion(handle, regs[1] & 1);
        } else if (hook->kind == HOOK_HID_SIX_AXIS_START || hook->kind == HOOK_HID_SIX_AXIS_STOP) {
            dm_a32_hid_set_six_axis_sampling(handle, hook->kind == HOOK_HID_SIX_AXIS_START);
        } else {
            dm_a32_hid_initialize_vibration_device(handle);
        }
        return 0;
    }
    case HOOK_HID_PERMIT_VIBRATION: dm_a32_hid_permit_vibration(regs[0] & 1); return 0;
    case HOOK_HID_VIBRATION_INFO: {
        uint32_t handle;
        uint8_t info[8];
        if (!regs[0] || (regs[0] & 3) || !regs[1] || (regs[1] & 3) ||
            !dm_a32_cpu_writable_span(cpu, regs[0], sizeof info) ||
            read_memory(ctx, regs[1], &handle, sizeof handle)) return -1;
        dm_a32_hid_get_vibration_device_info(info, handle);
        return write_memory(ctx, regs[0], info, sizeof info);
    }
    case HOOK_HID_SEND_VIBRATION: {
        const int count = (int32_t)regs[2];
        if (count < 0 || count > DM_A32_HID_VIBRATION_BATCH_CAPACITY) return -1;
        uint32_t handles[DM_A32_HID_VIBRATION_BATCH_CAPACITY];
        dm_vibration values[DM_A32_HID_VIBRATION_BATCH_CAPACITY];
        _Static_assert(sizeof *values == 0x10, "A32 VibrationValue");
        if (count && (!regs[0] || !regs[1] || ((regs[0] | regs[1]) & 3) ||
                      read_memory(ctx, regs[0], handles, (size_t)count * sizeof *handles) ||
                      read_memory(ctx, regs[1], values, (size_t)count * sizeof *values)))
            return -1;
        regs[0] = dm_a32_hid_send_vibration_values(handles, values, count);
        return 0;
    }
    case HOOK_HID_SEND_VIBRATION_VALUE: {
        uint32_t handle;
        dm_vibration value;
        if (!regs[0] || !regs[1] || ((regs[0] | regs[1]) & 3) ||
            read_memory(ctx, regs[0], &handle, sizeof handle) ||
            read_memory(ctx, regs[1], &value, sizeof value)) return -1;
        dm_a32_hid_send_vibration_values(&handle, &value, 1);
        return 0;
    }
    case HOOK_HID_SHOW_CONTROLLER: {
        int8_t players[2];   // ControllerSupportArg starts with the fewest and the most players
        int32_t info[2];     // ControllerSupportResultInfo: player count, selected id
        if (!regs[1] || read_memory(ctx, regs[1], players, sizeof players)) return -1;
        const uint32_t rc = dm_a32_hid_show_controller_support(info, players);
        if (regs[0] && ((regs[0] & 3) || write_memory(ctx, regs[0], info, sizeof info))) return -1;
        regs[0] = rc;
        return 0;
    }
    case HOOK_NVN_BOOTSTRAP: {
        char name[128];
        if (read_guest_string(ctx, regs[0], name, sizeof name)) {
            fprintf(stderr, "[RED] AArch32 NVN bootstrap has an invalid entry point name\n");
            return -1;
        }
        if (!ctx->nvn && start_nvn(ctx)) {
            fprintf(stderr, "[RED] AArch32 NVN could not map guest entry points\n");
            return -1;
        }
        regs[0] = dm_a32_nvn_lookup(ctx->nvn, name);
        if (!regs[0]) fprintf(stderr, "[aarch32] NVN bootstrap has no entry for %s\n", name);
        else if (ctx->trace) fprintf(stderr, "[aarch32] NVN bootstrap %s -> %#" PRIx32 "\n", name, regs[0]);
        return 0;
    }
    default: return -1;
    }
}

static int run_guest(struct boot_context *ctx)
{
    struct dm_a32_cpu *cpu = ctx->cpu;
    arc4random_buf(ctx->entropy, sizeof ctx->entropy);
    struct dm_a32_boot_svc svc = {
        .context = ctx,
        .query_memory = query_memory,
        .read_memory = read_memory,
        .write_memory = write_memory,
        .get_info = get_info,
        .set_heap_size = set_heap_size,
        .map_memory = map_memory,
        .map_transfer_memory = map_transfer_memory,
        .debug_output = debug_output,
        .thread_svc = thread_svc,
        .main_thread_handle = DM_A32_MAIN_THREAD_HANDLE,
        .main_thread_priority = ctx->main_priority,
        .main_thread_id = 1,
    };
    struct dm_a32_boot_ipc ipc = {
        .context = ctx,
        .query_memory = query_memory,
        .create_audio_event = create_audio_event,
        .read_memory = read_memory,
        .write_memory = write_memory,
    };
    const int trace = ctx->trace;
    const uint64_t quantum = 100000;
    uint64_t ticks_left = quantum;
    uint64_t heartbeat = 0;
    const uint64_t now = monotonic_ns(NULL);
    const char *limit = getenv("DM_A32_BOOT_SECONDS");
    uint64_t seconds = 30;
    if (limit && *limit >= '0' && *limit <= '9') {
        errno = 0;
        char *end;
        const unsigned long long parsed = strtoull(limit, &end, 10);
        if (!errno && !*end) seconds = parsed;
    }
    const uint64_t deadline = !seconds || seconds > (UINT64_MAX - now) / UINT64_C(1000000000) ?
        UINT64_MAX : now + seconds * UINT64_C(1000000000);
    uint32_t loaded = 0;
    int rotate = 0;
    while (monotonic_ns(NULL) < deadline) {
        uint64_t sleep_ns = 0;
        const int ready = dm_a32_threads_select(ctx->threads, rotate, &sleep_ns);
        if (ready == -1) {
            fprintf(stderr, "[aarch32] all guest threads exited\n");
            return 0;
        }
        if (ready < 0) {
            fprintf(stderr, "[RED] AArch32 guest scheduler could not resume a waiting thread\n");
            return 1;
        }
        if (!ready) {
            if (sleep_ns == UINT64_MAX) {
                fprintf(stderr, "[RED] AArch32 guest has no runnable thread or pending timeout\n");
                return 1;
            }
            // Recheck deadlines at least once per 10 ms while all threads wait.
            const struct timespec delay = {0, (long)(sleep_ns > 10000000 ? 10000000 : sleep_ns)};
            nanosleep(&delay, NULL);
            continue;
        }

        struct dm_a32_cpu_context *active = dm_a32_threads_current(ctx->threads);
        const uint32_t handle = dm_a32_threads_handle(ctx->threads);
        const int switched = loaded != handle;
        if (switched && trace)
            fprintf(stderr, "[aarch32] dispatch thread %#" PRIx32 " pc=%#" PRIx32 " tls=%#" PRIx32 "\n",
                    handle, active->regs[15], active->tls_readonly);
        if (switched || !ticks_left) ticks_left = quantum;
        loaded = handle;
        if (dm_a32_movie_deliver(ctx->movie, active, monotonic_ns(NULL))) return 1;
        dm_a32_cpu_restore(cpu, active, switched);
        const struct dm_a32_event event = dm_a32_cpu_run(cpu, ticks_left);
        dm_a32_cpu_save(cpu, active);
        uint32_t *regs = active->regs;
        const uint64_t heartbeat_now = monotonic_ns(NULL);
        if (heartbeat_now - heartbeat >= UINT64_C(5000000000)) {
            heartbeat = heartbeat_now;
            fprintf(stderr, "[aarch32] heartbeat thread=%#" PRIx32 " event=%d detail=%#" PRIx32
                    " pc=%#" PRIx32 " lr=%#" PRIx32 " sp=%#" PRIx32
                    " r0-r3=%08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
                    handle, event.reason, event.detail, event.pc, regs[14], regs[13],
                    regs[0], regs[1], regs[2], regs[3]);
            if (event.reason == DM_A32_SVC && event.detail == 0x18 && regs[2] &&
                regs[2] <= 2) {
                uint32_t handles[2];
                if (!read_memory(ctx, regs[1], handles, (size_t)regs[2] * sizeof handles[0])) {
                    fprintf(stderr, "[aarch32] heartbeat wait handles=%#" PRIx32 "%s%#" PRIx32 "\n",
                            handles[0], regs[2] > 1 ? " " : "",
                            regs[2] > 1 ? handles[1] : 0);
                }
            }
            trace_callers(ctx, regs);
        }
        ticks_left -= event.ticks ? event.ticks : 1;
        rotate = !ticks_left || event.reason == DM_A32_BUDGET;
        if (event.reason == DM_A32_BUDGET) continue;
        if (event.reason == DM_A32_HOSTCALL && event.detail == MOVIE_RETURN_HOOK) {
            if (dm_a32_movie_return(ctx->movie, active)) return 1;
            continue;
        }
        if (event.reason == DM_A32_HOSTCALL && event.detail >= MAX_STARTUP_HOOKS) return 1;   // a graphics call failed and said why
        if (event.reason == DM_A32_HOSTCALL && event.detail < ctx->hook_count) {
            const struct startup_hook *hook = &ctx->hooks[event.detail];
            const int status = hook->kind == HOOK_MOVIE ?
                dm_a32_movie_dispatch(ctx->movie, ctx->nvn, active, hook->movie_symbol) :
                dispatch_hook(ctx, hook, regs);
            if (status == DM_A32_SVC_THREAD_BLOCK) {
                if (trace) fprintf(stderr, "[aarch32] thread %#" PRIx32 " waited in %s\n", handle, hook->name);
                rotate = 1;
            } else if (status != DM_A32_SVC_RESUME) {
                fprintf(stderr, "[RED] AArch32 SDK hook %s failed on thread %#" PRIx32 "\n", hook->name, handle);
                return 1;
            }
            continue;
        }
        if (event.reason == DM_A32_SVC) {
            if (trace)
                fprintf(stderr, "[aarch32] svc %02" PRIx32 " thread=%04" PRIx32 " pc=%08" PRIx32
                        " r0=%08" PRIx32 " r1=%08" PRIx32 " r2=%08" PRIx32 " r3=%08" PRIx32 " r4=%08" PRIx32 "\n",
                        event.detail, handle, event.pc, regs[0], regs[1], regs[2], regs[3], regs[4]);
            const int close_thread = event.detail == 0x16 && dm_a32_threads_owns_handle(ctx->threads, regs[0]);
            const int close_transfer = event.detail == 0x16 &&
                dm_a32_boot_svc_owns_transfer_memory(&svc, regs[0]);
            const int is_ipc = (event.detail == 0x16 && !close_thread && !close_transfer) ||
                               event.detail == 0x1f || event.detail == 0x21;
            ipc.tls_address = active->tls_readonly;
            const int status = close_thread ? thread_svc(ctx, event.detail, regs) :
                               is_ipc ? dm_a32_boot_ipc_handle(&ipc, event.detail, regs)
                                      : dm_a32_boot_handle_svc(&svc, event.detail, regs);
            if (status == DM_A32_SVC_RESUME) continue;
            if (status == DM_A32_SVC_THREAD_EXIT || status == DM_A32_SVC_THREAD_BLOCK ||
                status == DM_A32_SVC_THREAD_YIELD) {
                if (trace && status == DM_A32_SVC_THREAD_BLOCK)
                    fprintf(stderr, "[aarch32] thread %#" PRIx32 " waited in SVC %#" PRIx32 "\n", handle, event.detail);
                rotate = 1;
                continue;
            }
            if (status == DM_A32_SVC_EXIT) {
                fprintf(stderr, "[aarch32] guest exited via ExitProcess\n");
                return 0;
            }
            fprintf(stderr, "[RED] AArch32 SVC %#" PRIx32 " pc=%#" PRIx32
                    " lr=%#" PRIx32 " r0=%#" PRIx32 " r1=%#" PRIx32
                    " r2=%#" PRIx32 " r3=%#" PRIx32 ": %s\n",
                    event.detail, event.pc, regs[14], regs[0], regs[1], regs[2], regs[3],
                    is_ipc ? dm_a32_boot_ipc_error(&ipc) : dm_a32_boot_svc_error_name(svc.last_error));
            if (!is_ipc && svc.last_error == DM_A32_SVC_GUEST_BREAK &&
                regs[1] && regs[2] >= sizeof(uint32_t)) {
                uint32_t result;
                if (!read_memory(ctx, regs[1], &result, sizeof result))
                    fprintf(stderr, "[aarch32] Break Result=%#" PRIx32 "\n", result);
            }
            if (!is_ipc && svc.last_error == DM_A32_SVC_GUEST_BREAK) {
                uint8_t bytes[2048];
                if (regs[13] >= sizeof bytes && !read_memory(ctx, regs[13] - sizeof bytes, bytes, sizeof bytes)) {
                    for (size_t start = 0; start < sizeof bytes;) {
                        size_t end = start;
                        while (end < sizeof bytes && bytes[end] >= 0x20 && bytes[end] < 0x7f) ++end;
                        if (end - start >= 5)
                            fprintf(stderr, "[aarch32] Break stack text: %.*s\n",
                                    (int)(end - start), (const char *)bytes + start);
                        start = end + 1;
                    }
                    for (size_t at = 0; at + sizeof(uint32_t) <= sizeof bytes; at += sizeof(uint32_t)) {
                        const uint32_t pointer = u32le(bytes + at);
                        char text[256];
                        if (pointer > 0x1000 && pointer < 0xfffffff0 &&
                            !read_guest_string(ctx, pointer, text, sizeof text) && strlen(text) >= 5)
                            fprintf(stderr, "[aarch32] Break stack pointer: %s\n", text);
                    }
                }
            }
            trace_callers(ctx, regs);
            return 1;
        }
        fprintf(stderr, "[RED] AArch32 %s at pc=%#" PRIx32 " lr=%#" PRIx32 " detail=%#" PRIx32
                " thread=%#" PRIx32 " sp=%#" PRIx32 " fp=%#" PRIx32 " cpsr=%#" PRIx32 "\n",
                event.reason == DM_A32_MEMORY_FAULT ? "memory fault" :
                event.reason == DM_A32_UNTRANSLATED ? "untranslated instruction" : "CPU exception",
                event.pc, regs[14], event.detail, handle, regs[13], regs[11], active->cpsr);
        if (!event.pc && regs[14] == 0xdd6b00) {
            uint32_t callbacks[32];
            fprintf(stderr, "[aarch32] registers r0-r12=%08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
                    regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6],
                    regs[7], regs[8], regs[9], regs[10], regs[11], regs[12]);
            if (!read_memory(ctx, 0x190fc00, callbacks, sizeof callbacks)) {
                for (unsigned i = 0; i < 32; i++)
                    fprintf(stderr, "[aarch32] callback[%02u] %#010" PRIx32 "\n", i, callbacks[i]);
            }
        }
        if (!event.pc && regs[14] == 0xdcdf8c) {
            uint32_t callbacks[32];
            if (!read_memory(ctx, 0x190fe00, callbacks, sizeof callbacks))
                for (unsigned i = 0; i < 32; i++)
                    fprintf(stderr, "[aarch32] state callback[%02u] %#010" PRIx32 "\n",
                            i, callbacks[i]);
        }
        if (!event.pc && (regs[14] == 0xdd3ba8 || regs[14] == 0xdd3cb4)) {
            uint32_t callbacks[16];
            fprintf(stderr, "[aarch32] submit registers r0-r12=%08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
                    " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
                    regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6],
                    regs[7], regs[8], regs[9], regs[10], regs[11], regs[12]);
            if (!read_memory(ctx, 0x190ff40, callbacks, sizeof callbacks))
                for (unsigned i = 0; i < 16; i++)
                    fprintf(stderr, "[aarch32] submit callback[%02u] %#010" PRIx32 "\n",
                            i, callbacks[i]);
        }
        trace_callers(ctx, regs);
        return 1;
    }
    fprintf(stderr, "[RED] AArch32 boot reached its %" PRIu64 "-second execution limit\n", seconds);
    return 1;
}

static struct boot_context *g_boot;
static int translated_fault(void *address, int is_write, void *context)
{
    return dm_a32_cpu_fault(g_boot->cpu, address, is_write, context);
}

// The cheats' view of the guest (hle_cheats.c), on the thread that runs it: they apply at each present.
int dm_a32_guest_copy(uint64_t address, void *data, size_t size, int write)
{
    if (address > UINT32_MAX) return -1;
    return write ? dm_a32_cpu_write(g_boot->cpu, (uint32_t)address, data, size)
                 : dm_a32_cpu_read(g_boot->cpu, (uint32_t)address, data, size);
}
void dm_a32_heap_range(uint64_t *base, size_t *size)
{
    *base = g_boot->heap_size ? g_boot->heap_base : 0;
    *size = g_boot->heap_size;
}

int dm_a32_boot(const char *directory)
{
    char path[1024];
    const int length = snprintf(path, sizeof path, "%s/aarch32.dma", directory);
    if (length < 0 || (size_t)length >= sizeof path) return 1;
    FILE *file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "[RED] AArch32 boot could not open %s\n", path);
        return 1;
    }

    struct dm_a32_cpu *cpu = dm_a32_cpu_create();
    // The translator puts its own SIGSEGV handler in front, which prints a line for every fault it passes on, and the
    // texture write tracking faults as a matter of course (8 million lines in 45 s of Valkyria Chronicles' first movie).
    // So the host's handler goes first and hands it only what is the translator's.
    void crash_install(void), dm_fault_hook_register(int (*fn)(void *addr, int is_write, void *uc));
    crash_install();
    uint32_t entry = 0;
    struct boot_context ctx = {.cpu = cpu, .trace = getenv("DM_A32_TRACE_SVC") != NULL};
    g_boot = &ctx;
    if (cpu) dm_fault_hook_register(translated_fault);
    if (cpu) dm_a32_cpu_set_write_prepare(cpu, dm_guest_write_prepare);
    const int load_status = cpu ? load_image(&ctx, file, &entry) : -1;
    fclose(file);
    int status = 1;
    if (load_status == 0 &&
        dm_a32_cpu_map(cpu, STACK_START, ctx.stack_size, 3, MEMORY_STACK) &&
        dm_a32_cpu_map(cpu, TLS_START, TLS_SIZE, 3, MEMORY_THREAD_LOCAL) &&
        load_hooks(&ctx, directory) == 0) {
        const struct dm_a32_thread_ops ops = {
            .context = &ctx,
            .read_memory = read_memory,
            .write_memory = write_memory,
            .check_entry_stack = check_entry_stack,
            .allocate_tls = allocate_tls,
            .free_tls = free_tls,
            .now_ns = monotonic_ns,
        };
        ctx.threads = dm_a32_threads_create(&ops, entry, STACK_START + ctx.stack_size, TLS_START, ctx.main_priority);
        if (ctx.threads) {
            fprintf(stderr, "[aarch32] executing %s at %#" PRIx32 " with Dynarmic\n", path, entry);
            ctx.mapped_bytes += ctx.stack_size + TLS_SIZE;
            ctx.heap_capacity = ctx.address_type == 0 ? 0x40000000 : 0x80000000;
            ctx.heap_base = 0u - ctx.heap_capacity;
            dm_cheats_init();
            status = run_guest(&ctx);
            fprintf(stderr, "[aarch32] presented frames=%" PRIu64 "\n", dm_nvn_frame_count());
            dm_a32_audio_destroy(ctx.audio);
            dm_a32_threads_destroy(ctx.threads);
            dm_a32_fs_cleanup(&ctx.files);
            dm_a32_nvn_destroy(ctx.nvn);
            if (ctx.graphics_initialized) dm_a32_nv_finalize_graphics();
        } else {
            fprintf(stderr, "[RED] cannot initialize AArch32 thread scheduler\n");
        }
    } else {
        fprintf(stderr, "[RED] cannot initialize AArch32 guest from %s\n", path);
    }
    dm_a32_movie_destroy(ctx.movie);
    dm_a32_cpu_destroy(cpu);
    return status;
}
