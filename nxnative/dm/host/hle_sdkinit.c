// Service layer initialization called by nninitInitializeSdkModule: on the real device each connects to a Horizon system service (IPC), the host has no such service processes.
// Native takeover: create no session, return directly; each service's later interfaces are taken over one by one as host implementations when they come into use (see hle_*.c in the same directory).
// nn::os::InitializeVirtualAddressMemory belongs to the SDK's os layer and is not taken over; fs::SetLocalApplicationAccessLog /
// SetResultHandledByApplication only write SDK-internal switches and are not taken over.
#include "hle.h"

// Logged at the first call only: Unity 6's player (Graveyard Keeper 2) calls oe::Initialize again every frame, a log line per frame.
#define once(what) do { static int seen_; if (!seen_++) LOG("init takeover: %s (no-op)", what); } while (0)

HLE_FORCE("nndiagStartup", "connect to the lm log service; the host prints diagnostic logs itself", void, h_nndiagStartup, void) { once("nndiagStartup"); }
HLE_FORCE("_ZN2nn2oe10InitializeEv", "connect to the am/oe environment services; environment queries are wired one by one to host defaults", void, h_oe_Initialize, void) { once("oe::Initialize"); }
HLE_FORCE("_ZN2nn3aoc10InitializeEv", "add-on content (DLC) service: no session opened (no service process); the owned list comes from the aoc interface in hle_misc.c (Reign of the Warlock, non-empty)", void, h_aoc_Initialize, void) { once("aoc::Initialize"); }
HLE_FORCE("_ZN2nn3err26InitializeContextWriterApiEv", "connect to the err error context service; the host does not report", void, h_err_InitCtx, void) { once("err::InitializeContextWriterApi"); }
HLE_FORCE("_ZN2nn2fs24InitializeForApplicationEv", "connect to the fsp-srv file service; the file interface goes to the host file system + RomFS", void, h_fs_InitApp, void) { once("fs::InitializeForApplication"); }
HLE_FORCE("_ZN2nn4pctl10InitializeEv", "connect to the pctl parental controls service; single-player has no parental controls", void, h_pctl_Initialize, void) { once("pctl::Initialize"); }
HLE_FORCE("_ZN2nn4diag34InitializeApplicationAbortObserverEv", "register with the system's abort observer; host crashes are printed by the signal handler", void, h_diag_AbortObs, void) { once("diag::InitializeApplicationAbortObserver"); }

#ifdef DM_AARCH32_BOOT
#include "aarch32/sdk_init_hooks.h"

/* These initializers take no guest data and need no calling-convention adapter.
   Each pointer targets the same implementation as the native loader's takeover. */
static const struct {
    const char *symbol;
    dm_a32_sdk_init_fn init;
} a32_sdk_initializers[] = {
    {"nndiagStartup", h_nndiagStartup},
    {"_ZN2nn2oe10InitializeEv", h_oe_Initialize},
    {"_ZN2nn3aoc10InitializeEv", h_aoc_Initialize},
    {"_ZN2nn3err26InitializeContextWriterApiEv", h_err_InitCtx},
    {"_ZN2nn2fs24InitializeForApplicationEv", h_fs_InitApp},
    {"_ZN2nn4pctl10InitializeEv", h_pctl_Initialize},
    {"_ZN2nn4diag34InitializeApplicationAbortObserverEv", h_diag_AbortObs},
};

dm_a32_sdk_init_fn dm_a32_sdk_init_lookup(const char *symbol) {
    if (!symbol) return NULL;
    for (size_t i = 0; i < sizeof a32_sdk_initializers / sizeof a32_sdk_initializers[0]; ++i)
        if (!strcmp(symbol, a32_sdk_initializers[i].symbol)) return a32_sdk_initializers[i].init;
    return NULL;
}

#endif
