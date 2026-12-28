// Services whose client a game links into its own main (nn::sf::hipc): Animal Crossing: New Horizons 3.0.3 carries the clients of olsc:u (cloud save data backup settings,
// main+0x404bc6c) and npns (push notifications). The SDK's client code connects through sm (an abort in sm::Initialize under InitializeHipcServiceResolution, from main+0x5b8198) and talks
// HIPC through svcSendSyncRequest; the host has neither. It hands out sessions of its own instead and answers each request in the message buffer, for the services listed in sf_served:
// success, the output data zeroed, no objects or handles. For olsc that reads as "backup off for every user", so the game leaves the settings alone (main+0x2809c8c asks per user and
// switches backup off where it is on). Any other service name is refused with a red line, as sm refuses a service that is not registered.
// auddmg:u is Ocarina of Time (Switch 2, SDK 22): its audio device manager is a service the SDK does not proxy, and the title aborts (Result 0xa99) when the
// connect comes back ResultNotRegistered. Zeroed answers read as "no audio device", which is what this host's silent sink already reports elsewhere.
// The SDK's own client functions are taken over where they reach the kernel (their calls inside sdk go through its PLT): the session manager's CreateNewSession runs natively on
// DuplicateSession, and ConvertToDomainImpl on QueryPointerBufferSize and ConvertSessionToDomain. DM_SF_TRACE=1 dumps every request.
// Message layout (Atmosphère / libnx): HIPC header {u16 type, counts of X / A / B / W descriptors; u32 data words, receive list, special header flag}, the special header and descriptors,
// then the data words, whose CMIF part starts 16-byte aligned to the buffer: in a domain session the domain header {u8 type, u8 objects, u16 size, u32 object, u32, u32 token} first,
// then {"SFCI", version, command, token} and the arguments. The response is the same with {u32 objects, 3 × u32} and {"SFCO", version, result, token}
#include "hle.h"
#include <pthread.h>
#include "sf_buffers.h"
int dm_guest_as_contains(uintptr_t a);   // hle_svc.c: the address lies in the reserved guest address block

#define SF_H0 0xd0000u   // session handles: outside the kernel handle table (0x1000 + slot, 4096 slots, hle_thread.c)
#define SF_MAX 64
static struct {
    char name[16];
    int used, domain, anon, closing;
    uint32_t handle;
    unsigned seen, next_obj, active;
    sf_answer answer;
    void *ctx;
    void (*close)(void *);
} g_sf[SF_MAX];
static pthread_mutex_t g_sf_mu = PTHREAD_MUTEX_INITIALIZER;
static const char *const sf_served[] = {"olsc:u", "chat:u", "auddmg:u", "audsmx:u", "irs", "friend:u"};
// Services whose command 0 opens an object (a manager or a user session the guest then sends on): the reply must carry a handle, not zeros.
static int sf_opens_object(const char *n) {
    return !strncmp(n, "auddmg:u", 8) || !strncmp(n, "audsmx:u", 8) || !strcmp(n, "friend:u");
}
#define SF_OBJ_H0 0x20000u    // object handles: outside the kernel table (0x1000+slot) and the host's session handles (0xd0000+slot)
#define SF_OBJ_MAX 0x1000u
static char g_obj_name[SF_OBJ_MAX][10];   // handle - SF_OBJ_H0 → the service whose command 0 returned it
static unsigned g_obj_hint;             // first slot that may be free
static uint32_t sf_obj_new(const char *name) {
    pthread_mutex_lock(&g_sf_mu);
    while (g_obj_hint < SF_OBJ_MAX && g_obj_name[g_obj_hint][0]) g_obj_hint++;
    uint32_t handle = 0;
    if (g_obj_hint < SF_OBJ_MAX) {
        snprintf(g_obj_name[g_obj_hint], sizeof g_obj_name[0], "%.8s", name);
        handle = SF_OBJ_H0 + g_obj_hint++;
    }
    pthread_mutex_unlock(&g_sf_mu);
    return handle;
}

static const char irs_memory_name[] = "irs:mem";
int dm_sf_is_irs_memory(uint32_t h) {
    unsigned slot = h - SF_OBJ_H0;
    if (slot >= SF_OBJ_MAX) return 0;
    pthread_mutex_lock(&g_sf_mu);
    int match = !strcmp(g_obj_name[slot], irs_memory_name);
    pthread_mutex_unlock(&g_sf_mu);
    return match;
}

static int sf_slot_locked(uint32_t h) {
    unsigned i = h - SF_H0;
    if (i < SF_MAX && g_sf[i].used && !g_sf[i].closing && !g_sf[i].anon && g_sf[i].handle == h) return (int)i;
    for (unsigned k = 0; k < SF_MAX; k++) if (g_sf[k].used && g_sf[k].anon && g_sf[k].handle == h) return (int)k;   // adopted ones, by the handle they came in on
    return -1;
}
static int sf_slot(uint32_t h) {
    pthread_mutex_lock(&g_sf_mu);
    int slot = sf_slot_locked(h);
    pthread_mutex_unlock(&g_sf_mu);
    return slot;
}
static int sf_close_locked(uint32_t h) {
    unsigned object = h - SF_OBJ_H0;
    int slot = sf_slot_locked(h);
    if (slot >= 0) g_sf[slot].used = 0;
    if (object >= SF_OBJ_MAX || !g_obj_name[object][0]) return slot >= 0;
    g_obj_name[object][0] = 0;
    if (object < g_obj_hint) g_obj_hint = object;
    return 1;
}
static int sf_close(uint32_t h, int object_only) {
    void (*close)(void *) = NULL;
    void *ctx = NULL;
    pthread_mutex_lock(&g_sf_mu);
    int slot = sf_slot_locked(h);
    int closed = 0;
    if (slot >= 0 && g_sf[slot].answer) {
        g_sf[slot].closing = 1;
        if (!g_sf[slot].active) {
            close = g_sf[slot].close;
            ctx = g_sf[slot].ctx;
            g_sf[slot].used = 0;
        }
        closed = 1;
    } else if (!object_only || h - SF_OBJ_H0 < SF_OBJ_MAX) closed = sf_close_locked(h);
    pthread_mutex_unlock(&g_sf_mu);
    if (close) close(ctx);
    return closed;
}
int dm_sf_close_object(uint32_t h) {
    if (h - SF_OBJ_H0 >= SF_OBJ_MAX && h - SF_H0 >= SF_MAX) return 0;
    return sf_close(h, 1);
}
// A handle the host never issued: the guest's own (the SDK builds requests against client objects whose +4 is a kernel handle, and on Horizon that is a
// small number). The host serves every service generically, so it answers this one under a name of its own rather than refusing it.
static int sf_adopt(uint32_t h, int object_only) {
    pthread_mutex_lock(&g_sf_mu);
    int existing = sf_slot_locked(h);
    if (existing >= 0) { pthread_mutex_unlock(&g_sf_mu); return existing; }
    unsigned object = h - SF_OBJ_H0;
    if (h - SF_H0 < SF_MAX || (object < SF_OBJ_MAX && (!g_obj_name[object][0] || !strcmp(g_obj_name[object], irs_memory_name))) ||
        (object_only && object >= SF_OBJ_MAX)) {
        pthread_mutex_unlock(&g_sf_mu);
        return -1;
    }
    unsigned i = 0; while (i < SF_MAX && g_sf[i].used) i++;
    if (i == SF_MAX) { pthread_mutex_unlock(&g_sf_mu); return -1; }
    memset(&g_sf[i], 0, sizeof g_sf[i]);
    if (object < SF_OBJ_MAX)
        snprintf(g_sf[i].name, sizeof g_sf[i].name, "%.8s-mgr", g_obj_name[object]);
    else snprintf(g_sf[i].name, sizeof g_sf[i].name, "svc:%#x", h);
    g_sf[i].used = 1; g_sf[i].domain = 0; g_sf[i].anon = 1; g_sf[i].handle = h;
    g_sf[i].seen = 0; g_sf[i].next_obj = 2;
    pthread_mutex_unlock(&g_sf_mu);
    return (int)i;
}
uint32_t sf_session(const char *name, sf_answer answer, void *ctx, void (*close)(void *)) {
    pthread_mutex_lock(&g_sf_mu);
    unsigned i = 0; while (i < SF_MAX && g_sf[i].used) i++;
    if (i == SF_MAX) { pthread_mutex_unlock(&g_sf_mu); return 0; }
    g_sf[i] = (typeof(g_sf[0])){.used = 1, .handle = SF_H0 + i, .next_obj = 2,
                                .answer = answer, .ctx = ctx, .close = close};
    strlcpy(g_sf[i].name, name, sizeof g_sf[i].name);
    pthread_mutex_unlock(&g_sf_mu);
    return SF_H0 + i;
}

static Result sf_camera(sf_req *req) {
    switch (req->cmd) {
    case 3:   // Open the default camera context. Connection status is queried separately.
    case 4:   // Finalize the context, including when no device was connected.
        return RES_OK;
    case 21:
        req->out_copy = hle_new_event(NULL);
        return RES_OK;
    default:
        return 0x7c4u;   // No camera device detected.
    }
}

HLE_FORCE("_ZN2nn6camera3sdk19CreateCameraContextEPNS_5gsdrv18UniqueNativeHandleE",
          "open a camera service session with no attached device", Result, h_cam_Context, uint32_t *out) {
    *out = sf_session("camera", sf_camera, NULL, NULL);
    if (!*out) return RES_FAIL;
    LOG("sf: camera context → host session %#x (no camera)", *out);
    return RES_OK;
}
HLE_FORCE("_ZN2nn6camera3sdk20DestroyCameraContextEv", "camera context released by CloseHandle", Result, h_cam_ContextEnd, void) { return RES_OK; }
HLE_FORCE("_ZN2nn6applet24BeginUsingCameraResourceEv", "reserve the applet camera resource", Result, h_applet_CamBegin, void) { return RES_OK; }
HLE_FORCE("_ZN2nn6applet22EndUsingCameraResourceEv", "release the applet camera resource", Result, h_applet_CamEnd, void) { return RES_OK; }
static uint32_t sf_new(const char *name, int domain) {
    uint32_t h = sf_session(name, NULL, NULL, NULL);
    if (!h) die("sf: more than %d host service sessions", SF_MAX);
    g_sf[h-SF_H0].domain = domain;
    return h;
}

HLE_FORCE("_ZN2nn2sf4hipc31InitializeHipcServiceResolutionEv", "service name resolution (connects to sm); the host resolves the names it serves itself", Result, h_sf_InitRes, void) { return RES_OK; }
HLE_FORCE("_ZN2nn2sf4hipc29FinalizeHipcServiceResolutionEv", "service name resolution (sm)", void, h_sf_FinRes, void) {}
HLE_FORCE("_ZN2nn2sf4hipc20ConnectToHipcServiceEPNS_3svc6HandleEPKc", "connect to a service through sm → a host session for the services the host serves", Result, h_sf_Connect,
          uint32_t *out, const char *name) {
    if (!strcmp(name, "audren:u")) {
        *out = sf_session(name, sf_audren, NULL, NULL);
        return *out ? RES_OK : RES_FAIL;
    }
    for (size_t k = 0; k < sizeof sf_served / sizeof *sf_served; k++)
        if (!strncmp(name, sf_served[k], 8)) { *out = sf_new(sf_served[k], 0); LOG("sf: %s → host session %#x", sf_served[k], *out); return RES_OK; }
    LOG("[RED] sf: the game connects to service %.8s itself, which the host does not serve", name);
    return 0xe15u;   // sm ResultNotRegistered
}
HLE_FORCE("_ZN2nn2sf4hipc24CloseClientSessionHandleENS_3svc6HandleE", "close a session (kernel handle) → the host session", void, h_sf_Close, uint32_t h) {
    if (!sf_close(h, 0)) LOG("[RED] sf: CloseClientSessionHandle on %#x, not a host session", h);
}
// The in-process server writes client output lists directly, with a 4 KiB
// pointer-transfer budget. Reporting zero rejects mandatory HipcPointer outputs
// in the SDK before any request is sent (result 0x11a0b).
// Control requests: the domain conversion makes the session's object 1, a duplicate
// is a new session to the same object
HLE_FORCE("_ZN2nn2sf4hipc6client22QueryPointerBufferSizeEPtNS_3svc6HandleE", "control request: in-process server pointer-transfer budget", Result, h_sf_PtrBuf, uint16_t *out, uint32_t h) {
    int i=sf_slot(h);
    if (i < 0) i = sf_adopt(h, 1);
    if (i < 0) { LOG("[RED] sf: QueryPointerBufferSize on %#x, not a host session", h); return RES_FAIL; }
    *out = 4096; return RES_OK;
}
HLE_FORCE("_ZN2nn2sf4hipc6client22ConvertSessionToDomainEPNS0_4cmif18CmifDomainObjectIdENS_3svc6HandleE", "control request: convert a session to a domain → the host session's object 1", Result, h_sf_ToDomain,
          uint32_t *out, uint32_t h) {
    int i = sf_slot(h);
    if (i < 0) { LOG("[RED] sf: ConvertSessionToDomain on %#x, not a host session", h); return RES_FAIL; }
    g_sf[i].domain = 1; *out = 1; return RES_OK;
}
HLE_FORCE("_ZN2nn2sf4hipc6client16DuplicateSessionEPNS_3svc6HandleES4_", "control request: clone a session → a new host session to the same service", Result, h_sf_Dup, uint32_t *out, uint32_t h) {
    int i = sf_slot(h);
    if (i < 0) { LOG("[RED] sf: DuplicateSession on %#x, not a host session", h); return RES_FAIL; }
    if (g_sf[i].ctx) return RES_FAIL;
    if (g_sf[i].answer) { *out = sf_session(g_sf[i].name, g_sf[i].answer, NULL, NULL); return *out ? RES_OK : RES_FAIL; }
    *out = sf_new(g_sf[i].name, g_sf[i].domain); return RES_OK;
}
HLE_FORCE("_ZN2nn2sf4hipc6client18DuplicateSessionExEPNS_3svc6HandleES4_j", "control request: clone a session (with a tag) → a new host session to the same service", Result, h_sf_DupEx,
          uint32_t *out, uint32_t h, unsigned tag) { (void)tag; return h_sf_Dup(out, h); }

// Shared with svc 0x21: a title that sends through the syscall instead of the API names the same sessions, and dm_sf_new mints one for a service
// the host answers without a name of its own.
static int sf_output_valid(uint64_t address,uint64_t bytes,void *context) {
    (void)context;
    int ok=bytes && bytes-1<=UINT64_MAX-address && dm_guest_as_contains((uintptr_t)address) && dm_guest_as_contains((uintptr_t)(address+bytes-1));
    // The initial guest main also runs on the calling native thread's stack.
    // Admit active caller stack storage, never arbitrary writable host memory.
    uintptr_t active=(uintptr_t)&ok,top=(uintptr_t)pthread_get_stackaddr_np(pthread_self());
    if(!ok && bytes && address>=active && address<top && bytes<=top-address)ok=1;
    if(!ok)LOG("[sf] rejected output address=%#llx bytes=%#llx",(unsigned long long)address,(unsigned long long)bytes);
    return ok;
}

// The host exposes the IR service with every camera disconnected. Older clients acquire
// a camera handle before initializing the sensor and check connection status in shared memory.
static void sf_irs_reply(uint32_t *m, size_t cmif, unsigned cmd, const uint8_t *args, size_t len) {
    uint32_t *out = m + cmif / 4;
    m[1] = (uint32_t)((cmif + 16 - 8) / 4);
    switch (cmd) {
    case 302: case 303: case 305: case 318: case 319:
        break;
    case 304: {   // one copy handle; the CMIF header remains aligned at +0x10
        uint32_t handle = sf_obj_new(irs_memory_name);
        if (!handle) { out[2] = RES_FAIL; break; }
        m[1] = 0x80000000u | (uint32_t)(cmif / 4);
        m[2] = 1u << 1;
        m[3] = handle;
        break;
    }
    case 307:   // A valid clustering request completes before the worker tries to start the camera.
        if (len < 0x38) out[2] = 0x1ce0au;
        else if (args[0] >= DM_IRS_CAMERA_COUNT || args[1]) out[2] = 0x198cdu;
        else if (args[0x19] < 1 || args[0x19] > 16) out[2] = 0x19ccdu;
        break;
    case 311: {   // Npad player 1–8 or handheld → camera index
        uint32_t player;
        if (len < sizeof player) { out[2] = 0xe401u; break; }
        memcpy(&player, args, sizeof player);
        if (player < 8 || player == 0x20) {
            m[1]++;
            out[4] = player == 0x20 ? 8 : player;
        }
        else out[2] = (111u << 9) | 205u;
        break;
    }
    default:
        out[2] = (110u << 9) | 205u;   // IR camera unconnected
        break;
    }
}

static Result sf_answer_session(uint32_t handle, sf_req *req) {
    pthread_mutex_lock(&g_sf_mu);
    int slot = sf_slot_locked(handle);
    if (slot < 0 || !g_sf[slot].answer) { pthread_mutex_unlock(&g_sf_mu); return 0xe401u; }
    sf_answer answer = g_sf[slot].answer;
    req->ctx = g_sf[slot].ctx;
    ++g_sf[slot].active;
    pthread_mutex_unlock(&g_sf_mu);

    Result result = answer(req);

    pthread_mutex_lock(&g_sf_mu);
    void (*close)(void *) = NULL;
    if (!--g_sf[slot].active && g_sf[slot].closing) {
        close = g_sf[slot].close;
        g_sf[slot].used = 0;
    }
    pthread_mutex_unlock(&g_sf_mu);
    if (close) close(req->ctx);
    return result;
}

static Result sf_dispatch_session(uint32_t handle, uint32_t *m, size_t size, sf_req *req, uint32_t version) {
    if (size < 0x28) return 0xe401u;
    Result result = sf_answer_session(handle, req);
    unsigned copy = result == RES_OK && req->out_copy != 0;
    unsigned move = result == RES_OK && req->out_move != 0;
    size_t len = result == RES_OK ? req->out_len : 0;
    size_t start = copy || move ? 12 + 4 * (copy + move) : 8;
    size_t cmif = (start + 15) & ~(size_t)15;
    size_t end = cmif + 16 + ((len + 3) & ~(size_t)3);
    if (len > sizeof req->out || end > size) return 0xe401u;
    memset(m, 0, end);
    m[1] = (uint32_t)((end - start) / 4);
    if (copy || move) {
        m[1] |= 0x80000000u;
        m[2] = (copy << 1) | (move << 5);
        if (copy) m[3] = req->out_copy;
        if (move) m[3 + copy] = req->out_move;
    }
    uint32_t *out = m + cmif / 4;
    out[0] = 0x4f434653;
    out[1] = version;
    out[2] = result;
    if (len) memcpy(out + 4, req->out, len);
    return RES_OK;
}

static Result sf_send(uint32_t h, uint32_t *m, uint64_t size) {
    if(!m || size<8)return 0xe401u;
    unsigned type = m[0] & 0xffff;
    // HIPC Close has no CMIF body. CloseHandle releases the handle.
    if (type == 2) return RES_OK;
    int i = sf_slot(h);
    if (i < 0) {
        if (size < 0x40 || (i = sf_adopt(h, 0)) < 0) { LOG("[RED] sf: SendSyncRequest on %#x (%llu bytes) with no room to serve it", h, (unsigned long long)size); return 0xe401u; }
        module_t *mod = module_of(__builtin_return_address(0));
        LOG("sf: SendSyncRequest on %#x, a handle the host never issued -- served as %s (from %s+%#llx, header %08x %08x)", h, g_sf[i].name,
            mod ? mod->name : "?", mod ? (unsigned long long)((uintptr_t)__builtin_return_address(0) - (uintptr_t)mod->base) : 0, m[0], m[1]);
    }
    uint8_t *base = (uint8_t *)m;
    sf_out_buffer output[28];int noutput=sf_output_buffers(m,(size_t)size,output);
    if(noutput<0){LOG("[RED] sf: invalid output descriptor layout");return 0xe401u;}
    unsigned nx = m[0] >> 16 & 15, na = m[0] >> 20 & 15, nb = m[0] >> 24 & 15;
    unsigned nabw = na + nb + (m[0] >> 28 & 15), ndw = m[1] & 0x3ff;
    uint32_t *p = m + 2;
    if (m[1] >> 31) { uint32_t sh = *p++; p += (sh & 1 ? 2 : 0) + (sh >> 1 & 15) + (sh >> 5 & 15); }   // special header: process ID, copy and move handles
    const uint32_t *send = p + nx * 2;
    p += nx * 2 + nabw * 3;
    size_t data = (size_t)((uint8_t *)p - base), cm = (data + 15) & ~(size_t)15;
    if(cm+16>size)return 0xe401u;
    // An adopted session's domain state is not known: the message says it (a domain request puts its header before the CMIF part)
    int dom = g_sf[i].anon ? (cm+32<=size && *(uint32_t *)(base + cm) != 0x49434653 && *(uint32_t *)(base + cm + 16) == 0x49434653)
                          : (g_sf[i].domain && (type == 4 || type == 6));
    unsigned dtype = dom ? base[cm] : 1, obj = dom ? *(uint32_t *)(base + cm + 4) : 0;
    size_t hin = cm + (dom ? 16 : 0);
    if (hin + 16 > size || data + ndw * 4 > size) { LOG("[RED] sf: %s: request of %u data words does not fit %llu bytes", g_sf[i].name, ndw, (unsigned long long)size); return 0xe401u; }
    uint32_t magic = *(uint32_t *)(base + hin), ver = *(uint32_t *)(base + hin + 4), cmd = *(uint32_t *)(base + hin + 8);
    static int trace = -1; if (trace < 0) trace = getenv("DM_SF_TRACE") && atoi(getenv("DM_SF_TRACE"));
    if (trace) { char hx[3 * 0x80 + 1] = ""; for (unsigned k = 0; k < 0x80 && k < size; k++) snprintf(hx + 3 * k, 4, "%02x ", base[k]); LOG("sf: %s request: %s", g_sf[i].name, hx); }
    if (type != 4 && type != 6) { LOG("[RED] sf: %s: HIPC message type %u not served", g_sf[i].name, type); return 0xe401u; }
    if (dtype == 2) { memset(base, 0, 16); return RES_OK; }   // a domain object closed: nothing to answer
    if (magic != 0x49434653) { LOG("[RED] sf: %s: request without SFCI (%#x)", g_sf[i].name, magic); return 0xe401u; }
    if (g_sf[i].answer) {
        size_t payload = hin + 16, end = data + ndw * 4;
        if (dom || payload > end || na > 4 || noutput > 4) return 0xe401u;
        sf_req req = {.cmd = cmd, .in = base + payload, .in_len = end - payload, .na = na, .nb = (unsigned)noutput};
        for (unsigned a = 0; a < na; a++) {
            const uint32_t *d = send + a * 3;
            uint64_t addr = d[1] | ((uint64_t)(d[2] >> 28) << 32) | ((uint64_t)((d[2] >> 2) & 0x3fffff) << 36);
            uint64_t bytes = d[0] | ((uint64_t)((d[2] >> 24) & 15) << 32);
            if ((addr || bytes) && !sf_output_valid(addr, bytes, NULL)) return 0xe401u;
            req.a[a].p = (void *)(uintptr_t)addr;
            req.a[a].size = (size_t)bytes;
        }
        for (int b = 0; b < noutput; b++) {
            if (!sf_output_valid(output[b].address, output[b].size, NULL)) return 0xe401u;
            req.b[b].p = (void *)(uintptr_t)output[b].address;
            req.b[b].size = (size_t)output[b].size;
        }
        return sf_dispatch_session(h, m, size, &req, ver);
    }
    if(!sf_zero_outputs(output,noutput,sf_output_valid,NULL)){LOG("[RED] sf: %s: output buffer is outside the guest address space",g_sf[i].name);return 0xe401u;}
    // Keep the decoded client output before the reply replaces its descriptors.
    uint64_t baddr=noutput?output[0].address:0,bsize=noutput?output[0].size:0;
    unsigned key = (obj & 0xff) << 16 | (cmd & 0xffff);   // log each object / command once
    pthread_mutex_lock(&g_sf_mu); int first = g_sf[i].seen != key; g_sf[i].seen = key; pthread_mutex_unlock(&g_sf_mu);
    if (first || trace) LOG("sf: %s object %u command %u (%u data words in)", g_sf[i].name, obj, cmd, ndw);
    int irs = !strcmp(g_sf[i].name, "irs");
    int friends = !strncmp(g_sf[i].name, "friend:u", 8);
    uint8_t irs_args[0x38];
    size_t irs_len = 0;
    if (irs) {
        size_t payload = hin + 16, end_of_data = data + ndw * 4;
        if (size < (dom ? 0x34 : 0x24) || payload > end_of_data) return 0xe401u;
        irs_len = end_of_data - payload;
        if (irs_len > sizeof irs_args) irs_len = sizeof irs_args;
        memcpy(irs_args, base + payload, irs_len);
    }
    // The response: no special header and no descriptors, so the data words start at +8 and the CMIF part at +0x10; everything after the headers up to the buffer's end reads as zero
    size_t end = size < 0x1000 ? size : 0x1000;
    memset(base, 0, end);
    // auddmg:u command 0 is OpenVirtualDeviceManager and hands the client an object: a move handle the guest then sends its manager requests on. A reply with
    // no handle leaves the client's object null and it dereferences it (SIGSEGV at sdk+0x2abf00, inside its abort path). The handle is outside the kernel
    // handle table and the host's session handles, and sf_adopt serves it generically once the client sends on it.
    if (!g_sf[i].anon && (!dom || obj == 1) && sf_opens_object(g_sf[i].name) && cmd == 0) {
        // A domain session (audsmx:u's user session is one) returns a domain object: the out-object count in the domain header, then its id in
        // the first CMIF output word. A move handle here is a different reply shape and leaves the client's object null.
        if (dom) {
            if (end < 0x34) return 0xe401u;
            uint32_t id = g_sf[i].next_obj++;
            m[1] = (uint32_t)((end - 8) / 4 < 0x3ff ? (end - 8) / 4 : 0x3ff);
            *(uint32_t *)(base + 0x10) = 1;
            uint32_t *oh = (uint32_t *)(base + 0x20); oh[0] = 0x4f434653; oh[1] = ver; oh[2] = RES_OK; oh[3] = 0; oh[4] = id;
            LOG("sf: %.8s command 0: domain object %u", g_sf[i].name, id);
            return RES_OK;
        }
        uint32_t handle = sf_obj_new(g_sf[i].name);
        if (!handle) {
            m[1] = 6;
            m[4] = 0x4f434653; m[5] = ver; m[6] = RES_FAIL;
            return RES_OK;
        }
        m[1] = 0x80000000u | (uint32_t)((end - 8) / 4 < 0x3ff ? (end - 8) / 4 : 0x3ff);   // a special header follows
        uint32_t *sp = (uint32_t *)(base + 8);
        sp[0] = 1u << 5;   // one move handle, no process id
        sp[1] = handle;
        uint32_t *oh = (uint32_t *)(base + 0x10); oh[0] = 0x4f434653; oh[1] = ver; oh[2] = RES_OK; oh[3] = 0;
        LOG("sf: %.8s command 0: object as handle %#x", g_sf[i].name, handle);
        return RES_OK;
    }
    m[1] = (uint32_t)((end - 8) / 4 < 0x3ff ? (end - 8) / 4 : 0x3ff);
    size_t out = 0x10 + (dom ? 16 : 0);
    if (out + 16 > end) return 0xe401u;
    uint32_t *o = (uint32_t *)(base + out); o[0] = 0x4f434653; o[1] = ver; o[2] = RES_OK; o[3] = 0;   // "SFCO"; a domain's out-object count before it stays 0
    if (irs) { sf_irs_reply(m, out, cmd, irs_args, irs_len); return RES_OK; }
    if (friends) {
        // An offline user has no Nintendo friends. The descriptor buffer was cleared above.
        if ((g_sf[i].anon || (dom && obj > 1)) && (cmd == 10100 || cmd == 10101)) {
            if (out + 20 > end) return 0xe401u;
            m[1] = (uint32_t)((out + 20 - 8) / 4);
        } else {
            m[1] = (uint32_t)((out + 16 - 8) / 4);
            o[2] = 0xe401u;
        }
        return RES_OK;
    }
    // auddmg:u's manager: answer into the caller's buffer. Command 0 lists virtual output devices (a count, then 0x100 bytes of name each); the rest are
    // not implemented yet and leave the zeroed reply, which is what the title is expected to trip over next.
    if (bsize && baddr && !strncmp(g_sf[i].name, "auddmg:u", 8)) {
        int in_as=sf_output_valid(baddr,bsize,NULL);
        LOG("sf: auddmg:u manager command %u: output %#llx+%#llx%s",cmd,(unsigned long long)baddr,(unsigned long long)bsize,in_as?"":" (not written)");
        if (in_as && cmd == 0 && bsize >= 0x100) {
            static const char name[] = "AudioVirtualOutput0";
            size_t n = bsize < 0x200 ? (size_t)bsize : 0x200;
            uint8_t *dst = (uint8_t *)(uintptr_t)baddr;
            memset(dst, 0, n); memcpy(dst, name, sizeof name - 1);
            o[4] = 1;   // one virtual output device
        }
    }
    // Probe: nn::chat::detail::InitializeUserService dereferences the object this call returns, so a zeroed reply leaves it null
    // (SIGSEGV at sdk+0x6bc400, addr 0). Answer with an object id instead, and count it in the domain header when the session is one.
    if (!strncmp(g_sf[i].name, "chat:u", 8) && cmd == 0) {
        if (dom) *(uint32_t *)(base + 0x10) = 1;
        o[4] = 1;
        LOG("sf: chat:u command 0: out object 1 (probe, was a zeroed reply)");
    }
    return RES_OK;
}

HLE_FORCE("_ZN2nn2sf4hipc15SendSyncRequestENS_3svc6HandleEPvm", "send a request on a session (svcSendSyncRequest) → answered by the host for its sessions",
          Result, h_sf_Send, uint32_t h, uint32_t *m, uint64_t size) {
    return sf_send(h, m, size);
}
Result dm_sf_send(uint32_t h, void *m, uint64_t size) { return sf_send(h, (uint32_t *)m, size); }
uint32_t dm_sf_new(const char *name) { return sf_new(name, 0); }
