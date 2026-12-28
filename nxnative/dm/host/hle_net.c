// Networking stays offline; local EventFd counters remain available for thread wakeups.
// nifm reports no network; socket initialization succeeds without a session.
// EventFd counters and their waits are local; network socket/ssl operations fail.
#include "hle.h"
#include "aarch32/sdk_init_hooks.h"
#include <stdatomic.h>
#include <time.h>

HLE_FORCE("_ZN2nn6socket10InitializeERKNS0_6ConfigE", "connects to the bsd socket service; offline, creates no session (cut)", Result, h_socket_Initialize, const void *cfg) { (void)cfg; return RES_OK; }
// SDK 21 (Star Fox) inlines nn::socket::Initialize(const Config &) into the game, and the service connection is this call
HLE_FORCE("_ZN2nn6socket8internal10InitializeEi", "connects to the bsd socket service; offline, creates no session (cut)", Result, h_socket_InitializeInternal, int n) { (void)n; return RES_OK; }
HLE_FORCE("_ZN2nn4nifm10InitializeEv", "connects to the nifm network management service; offline (cut)", Result, h_nifm_Initialize, void) { return RES_OK; }
#ifdef DM_AARCH32_BOOT
uint32_t dm_a32_socket_initialize(const void *host_config) { return h_socket_Initialize(host_config); }
uint32_t dm_a32_nifm_initialize(void) { return h_nifm_Initialize(); }
#endif
// The request is asynchronous on Horizon: SubmitNetworkRequest only hands it to the nifm service, and IsNetworkRequestOnHold stays true until the service has evaluated it, so a query
// right after the submission finds it on hold. Pikmin 4 (Unreal Engine 4.26, main+0x203f3b0) relies on that: it starts its BCAT thread, whose Run (main+0x203f510) sets its status
// to 2, submits, waits while on hold and sets 6 (done, offline), and only then stores status 1 itself; answered at once, a thread that ran first finished before that store, the 1 stayed,
// and the boot state machine (main+0x1f2f764, state 7) waited for the status forever at the black loading screen (about 1 boot in 6, 3 in 4 with four at once). Pikmin 4 sleeps 10 ms
// between its queries, so a request that is on hold at the first query is all it needs.
// Each query is an IPC to the nifm service on Horizon, which evaluates the request as it serves them (offline, a rejection), so the request is on hold for the first query after
// the submission and settled at the next. The hold used to be 50 ms of host time: Hades' NetworkPollThread (main+0x27aaa0) polls with SleepThread(0) and cancels after 2,000
// queries, 2,000 IPCs on the Switch but 0.1 ms here, so it cancelled and submitted again forever (1.17 billion queries a minute, a host core). Its stamp, now_ns() | 1, also read
// as settled at once whenever the next query came within the same 42 ns clock tick (30% of Hades' submissions)
static _Atomic int g_nifm_hold;   // queries the pending request still answers "on hold" (0 = none, or settled)
HLE_FORCE("_ZN2nn4nifm20SubmitNetworkRequestEv", "offline: the request is on hold for the first query, then settles as unavailable", void, h_nifm_Submit, void) { atomic_store(&g_nifm_hold, 1); }
HLE_FORCE("_ZN2nn4nifm20CancelNetworkRequestEv", "offline: drops the pending request", void, h_nifm_Cancel, void) { atomic_store(&g_nifm_hold, 0); }
HLE_FORCE("_ZN2nn4nifm22IsNetworkRequestOnHoldEv", "offline: on hold for the first query after the submission", int, h_nifm_OnHold, void) {
    int h = atomic_load(&g_nifm_hold);
    while (h > 0 && !atomic_compare_exchange_weak(&g_nifm_hold, &h, h - 1)) {}
    return h > 0;
}
HLE_FORCE("_ZN2nn4nifm18IsNetworkAvailableEv", "offline: the network is always unavailable", int, h_nifm_Available, void) { return 0; }
// Returns bool (`and w0, w0, #1`, Metroid Dread's sdk+0x336210): whether the system's network screen resolved the error
HLE_FORCE("_ZN2nn4nifm31HandleNetworkRequestErrorResultEv", "offline: not resolved, shows no system network screen", unsigned, h_nifm_HandleErr, void) { return 0; }
HLE_FORCE("_ZN2nn4nifm26GetCurrentPrimaryIpAddressEPNS_6socket6InAddrE", "offline: no IP", Result, h_nifm_GetIp, uint32_t *a) { if (a) *a = 0; return RES_FAIL; }
HLE_FORCE("_ZN2nn4nifm22GetCurrentProxySettingEPNS0_12ProxySettingE", "offline: no proxy setting", Result, h_nifm_GetProxy, void *p) { (void)p; return RES_FAIL; }
HLE_FORCE("nnsslInitialize", "connects to the ssl service; the network library's global init needs it to succeed, offline creates no session (cut)", Result, h_ssl_Initialize, void) { return RES_OK; }
HLE_FORCE("nnsslFinalize", "pairs with nnsslInitialize (cut)", Result, h_ssl_Finalize, void) { return RES_OK; }

// ---------- socket: offline, all calls that contact the service return -1 in BSD convention, error code ENETDOWN ----------
// Not cut: Inet* / nnsocketInet* byte order and address text conversion (pure computation).
#define SK_ENETDOWN 50                  // Horizon sockets use FreeBSD error codes
static __thread int t_skerr = SK_ENETDOWN;
// nn::socket's last error is the C library's errno on hardware (SDK 21's GetLastError, sdk+0x189570, reads __errno_location), and the SDK's own socket calls
// set it when they fail. libuv's loopback socketpair stand-in in Star Fox (main+0xbe32700) returns -errno after socket() fails: with errno left at 0 it
// reported success, its async pipe kept two uninitialised stack words, and the SDK's poll() refused them with EFAULT, which libuv aborts on
static int sk_error(int error) {
    static int *(*_Atomic loc)(void);
    int *(*f)(void) = atomic_load(&loc);
    if (!f) atomic_store(&loc, f = (int *(*)(void))guest_sym("__errno_location"));   // none (no C library in the loaded modules): the host's copy only
    if (f) *f() = error;
    t_skerr = error; return -1;
}
static int sk_fail(void) { return sk_error(SK_ENETDOWN); }
#define SKF(m, cname, ...) HLE_FORCE(m, "bsd socket service (cut): returns -1/ENETDOWN", int, cname, __VA_ARGS__)
// Poll / Select with nothing to wait on: the host creates no socket, so a game's descriptors are all -1, or it passes none. POSIX and Horizon's bsd service ignore negative
// descriptors and wait out the timeout, returning 0. Failing at once made Dark Souls Remastered's network thread ("NexusRevolution Socket", main+0x92c7c4) spin a core at 100%
// on Poll(fds, 0, 33 ms), 11,000 calls a second. An endless wait on nothing never returns on hardware; here it returns 0 after 100 ms: a thread in a host hook pauses for a garbage
// collector (IL2CPP's, hle_thread.c) only once the hook returns, and the caller can still see a shutdown
void dm_guest_sleep_ns(int64_t ns);
static int sk_idle(int64_t ms) { dm_guest_sleep_ns((ms < 0 ? 100 : ms) * 1000000); return 0; }
typedef struct { int32_t fd; int16_t events, revents; } sk_pollfd;
// EventFd is local synchronization, even though its API belongs to socket. gRPC's
// poll factory probes it before choosing an engine; ENETDOWN made that factory
// return null and Ocarina of Time abort at main+0x21f0c7c. These are guest BSD
// descriptors, starting at zero, never host file descriptors.
enum { SK_EFD_MAX = 64, SK_EBADF = 9, SK_EAGAIN = 35, SK_EINVAL = 22,
       SK_EFD_SEMAPHORE = 1, SK_EFD_NONBLOCK = 2, SK_EFD_CLOEXEC = 4,
       SK_POLLIN = 1, SK_POLLOUT = 4, SK_POLLHUP = 0x10, SK_POLLNVAL = 0x20, SK_POLLRDNORM = 0x40 };
// Loopback TCP works offline, as the bsd service gives it to a game without a network: libuv builds its wakeup pipes from a pair over 127.0.0.1
// (socket twice, bind to port 0, listen, getsockname, connect, accept; Star Fox main+0xbe32700). Those descriptors share this table: count is the
// bytes waiting in rx, peer the other end (-2 never connected, -1 closed: end of file), listener the socket a connection waits on until accepted.
// Whatever would leave the device still fails with ENETDOWN, at socket (not TCP) or at connect.
enum { SK_EVENT, SK_STREAM, SK_LISTEN, SK_RX = 512, SK_EPIPE = 32, SK_EISCONN = 56, SK_ENOTCONN = 57, SK_ECONNREFUSED = 61, SK_EADDRINUSE = 48, SK_NONBLOCK_TYPE = 0x20000000 };
static struct { uint64_t count, generation; int used, flags, kind, peer, listener; uint16_t port; uint8_t rx[SK_RX]; } g_efd[SK_EFD_MAX];
static pthread_mutex_t g_efd_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_efd_cv = PTHREAD_COND_INITIALIZER;
static int efd_valid(int fd) { return fd >= 0 && fd < SK_EFD_MAX && g_efd[fd].used; } // mutex held
static void efd_wait(int64_t ns) { // mutex held; recheck the guest clock after every wake
    if (dm_detclock_enabled() && ns > 1000000) ns = 1000000;
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (time_t)(ns / 1000000000);
    until.tv_nsec += (long)(ns % 1000000000);
    if (until.tv_nsec >= 1000000000) { until.tv_sec++; until.tv_nsec -= 1000000000; }
    dm_thread_native_wait(1);
    pthread_cond_timedwait(&g_efd_cv, &g_efd_mu, &until);
    dm_thread_native_wait(0);
}
static int sk_slot(int kind, int flags) { // mutex held; -1 when the table is full
    for (int fd = 0; fd < SK_EFD_MAX; fd++) if (!g_efd[fd].used) {
        g_efd[fd].used = 1; g_efd[fd].count = 0; g_efd[fd].flags = flags; g_efd[fd].kind = kind; g_efd[fd].peer = -2; g_efd[fd].listener = -1; g_efd[fd].port = 0;
        if (!++g_efd[fd].generation) ++g_efd[fd].generation;
        return fd;
    }
    return -1;
}
static int sk_bound(uint16_t port) { for (int i = 0; port && i < SK_EFD_MAX; i++) if (g_efd[i].used && g_efd[i].port == port) return i; return -1; } // mutex held
static int sk_pending(int l) { for (int i = 0; i < SK_EFD_MAX; i++) if (g_efd[i].used && g_efd[i].listener == l) return i; return -1; } // mutex held
static void sk_drop(int fd) { // mutex held: the other end reads end of file; a listener's connections not yet accepted close with it
    g_efd[fd].used = 0;
    if (g_efd[fd].kind == SK_STREAM && g_efd[fd].peer >= 0) g_efd[g_efd[fd].peer].peer = -1;
    for (int c; g_efd[fd].kind == SK_LISTEN && (c = sk_pending(fd)) >= 0;) sk_drop(c);
}
static int efd_create(uint64_t value, int flags) {
    if ((flags & ~7) || value == UINT64_MAX) return sk_error(SK_EINVAL);
    dm_host_mutex_lock(&g_efd_mu);
    int fd = sk_slot(SK_EVENT, flags);
    if (fd >= 0) g_efd[fd].count = value;
    pthread_mutex_unlock(&g_efd_mu);
    return fd >= 0 ? fd : sk_error(24); // EMFILE
}
static int efd_close(int fd) {
    dm_host_mutex_lock(&g_efd_mu);
    int valid = efd_valid(fd);
    if (valid) { sk_drop(fd); pthread_cond_broadcast(&g_efd_cv); }
    pthread_mutex_unlock(&g_efd_mu);
    return valid ? 0 : sk_fail(); // retain the offline answer for other socket descriptors
}
static int efd_transfer(int fd, uint64_t *value, int writing) {
    if (!value) return sk_error(14); // EFAULT
    if (writing && *value == UINT64_MAX) return sk_error(SK_EINVAL);
    dm_host_mutex_lock(&g_efd_mu);
    uint64_t generation = efd_valid(fd) ? g_efd[fd].generation : 0;
    int result = -1;
    for (;;) {
        if (!generation || !efd_valid(fd) || g_efd[fd].generation != generation || g_efd[fd].kind != SK_EVENT) { sk_error(SK_EBADF); break; }
        uint64_t count = g_efd[fd].count;
        if (writing ? *value <= UINT64_MAX - 1 - count : count != 0) {
            if (writing) g_efd[fd].count += *value;
            else { *value = g_efd[fd].flags & SK_EFD_SEMAPHORE ? 1 : count; g_efd[fd].count -= *value; }
            pthread_cond_broadcast(&g_efd_cv); // readers, pollers, or a writer blocked on a full counter
            result = 0; break;
        }
        if (g_efd[fd].flags & SK_EFD_NONBLOCK) { sk_error(SK_EAGAIN); break; }
        efd_wait(100000000);
    }
    pthread_mutex_unlock(&g_efd_mu);
    return result;
}
int dm_sk_poll(void *fds, uint64_t n, int ms) {   // also hle_offline.c's plain pollfd form
    sk_pollfd *p = fds;
    if (n && !p) return sk_error(14);
    uint64_t generations[SK_EFD_MAX] = {0};
    int any = 0;
    dm_host_mutex_lock(&g_efd_mu);
    for (uint64_t i = 0; i < n; i++) {
        p[i].revents = 0;
        if (p[i].fd < 0) continue;
        if (!efd_valid(p[i].fd)) { pthread_mutex_unlock(&g_efd_mu); return sk_fail(); }
        generations[p[i].fd] = g_efd[p[i].fd].generation; any = 1;
    }
    if (!any) { pthread_mutex_unlock(&g_efd_mu); return sk_idle(ms); }
    uint64_t start = guest_ns(), limit = (uint64_t)(ms < 0 ? 100 : ms) * 1000000;
    int ready;
    for (;;) {
        ready = 0;
        for (uint64_t i = 0; i < n; i++) {
            int fd = p[i].fd; p[i].revents = 0;
            if (fd < 0) continue;
            if (!efd_valid(fd) || g_efd[fd].generation != generations[fd]) p[i].revents = SK_POLLNVAL;
            else if (g_efd[fd].kind == SK_EVENT) {
                if (g_efd[fd].count) p[i].revents |= p[i].events & (SK_POLLIN | SK_POLLRDNORM);
                if (g_efd[fd].count < UINT64_MAX - 1) p[i].revents |= p[i].events & SK_POLLOUT;
            } else {
                int peer = g_efd[fd].peer;
                if (g_efd[fd].kind == SK_LISTEN ? sk_pending(fd) >= 0 : g_efd[fd].count || peer == -1) p[i].revents |= p[i].events & (SK_POLLIN | SK_POLLRDNORM);
                if (peer >= 0 && g_efd[peer].count < SK_RX) p[i].revents |= p[i].events & SK_POLLOUT;
                if (peer == -1) p[i].revents |= SK_POLLHUP;
            }
            if (p[i].revents) ready++;
        }
        uint64_t elapsed = guest_ns() - start;
        if (ready || elapsed >= limit) break;
        efd_wait((int64_t)(limit - elapsed));
    }
    pthread_mutex_unlock(&g_efd_mu);
    return ready;
}
int dm_sk_select(int nfds, uint64_t *r, uint64_t *w, uint64_t *e, const int64_t *tv) {
    // Horizon fd_set has 1024 bits, independently of the host's fd_set ABI.
    if (nfds < 0 || nfds > 1024 || (tv && (tv[0] < 0 || tv[1] < 0 || tv[1] >= 1000000))) return sk_error(SK_EINVAL);
    uint64_t *sets[3] = {r, w, e}; sk_pollfd p[SK_EFD_MAX]; unsigned np = 0;
    for (int fd = 0; fd < nfds; fd++) {
        int requested = 0, events = 0;
        for (int k = 0; k < 3; k++) if (sets[k] && (sets[k][fd >> 6] >> (fd & 63) & 1)) {
            requested = 1; if (k < 2) events |= k ? SK_POLLOUT : SK_POLLIN;
        }
        if (!requested) continue;
        if (fd >= SK_EFD_MAX) return sk_fail();
        p[np++] = (sk_pollfd){fd, (int16_t)events, 0};
    }
    int ms = !tv ? -1 : tv[0] >= 2147483 ? 2147483647 : (int)(tv[0] * 1000 + tv[1] / 1000);
    int result = dm_sk_poll(p, np, ms);
    if (result < 0) return result;
    for (unsigned i = 0; i < np; i++) if (p[i].revents & SK_POLLNVAL) return sk_error(SK_EBADF);
    for (int k = 0; k < 3; k++) if (sets[k]) for (int fd = 0; fd < nfds; fd++) sets[k][fd >> 6] &= ~(1ull << (fd & 63));
    result = 0;
    for (unsigned i = 0; i < np; i++) {
        uint64_t bit = 1ull << (p[i].fd & 63);
        if (r && (p[i].revents & SK_POLLIN)) { r[p[i].fd >> 6] |= bit; result++; }
        if (w && (p[i].revents & SK_POLLOUT)) { w[p[i].fd >> 6] |= bit; result++; }
    }
    return result;
}
// Horizon's sockaddr_in: length, family 2, then port and address in network byte order. 127.0.0.1 and 0.0.0.0 are this device
static int sk_local(const uint8_t *a, unsigned n) { return a && n >= 8 && a[1] == 2 && ((a[4] == 127 && !a[5] && !a[6] && a[7] == 1) || !(a[4] | a[5] | a[6] | a[7])); }
static void sk_addr(void *a, unsigned *n, uint16_t port) {
    if (!a || !n || *n < 16) return;
    uint8_t *b = a; memset(b, 0, 16); b[0] = 16; b[1] = 2; b[2] = (uint8_t)(port >> 8); b[3] = (uint8_t)port; b[4] = 127; b[7] = 1; *n = 16;
}
HLE_FORCE("_ZN2nn6socket6SocketENS0_6FamilyENS0_4TypeENS0_8ProtocolE", "TCP for loopback; other sockets return -1/ENETDOWN", int, h_sk_Socket, int a, int b, int c) {
    (void)c;
    if (a != 2 || (b & 0xffff) != 1) return sk_fail();   // AF_INET, SOCK_STREAM; the type's upper bits are the NonBlock / CloExec flags
    dm_host_mutex_lock(&g_efd_mu); int fd = sk_slot(SK_STREAM, b & SK_NONBLOCK_TYPE ? SK_EFD_NONBLOCK : 0); pthread_mutex_unlock(&g_efd_mu);
    return fd >= 0 ? fd : sk_error(24);
}
HLE_FORCE("_ZN2nn6socket4BindEiPKNS0_8SockAddrEj", "binds TCP to loopback (port 0: a free one); other addresses return -1/ENETDOWN", int, h_sk_Bind, int s, const void *a, unsigned n) {
    if (!sk_local(a, n)) return sk_fail();
    uint16_t port = (uint16_t)(((const uint8_t *)a)[2] << 8 | ((const uint8_t *)a)[3]);
    dm_host_mutex_lock(&g_efd_mu);
    int e = !efd_valid(s) ? SK_ENETDOWN : g_efd[s].kind != SK_STREAM || g_efd[s].peer != -2 || g_efd[s].port ? SK_EINVAL : sk_bound(port) >= 0 ? SK_EADDRINUSE : 0;
    if (!e && !port) for (port = 49152; sk_bound(port) >= 0; port++) {}
    if (!e) g_efd[s].port = port;
    pthread_mutex_unlock(&g_efd_mu);
    return e ? sk_error(e) : 0;
}
HLE_FORCE("_ZN2nn6socket6ListenEii", "listens on a bound loopback TCP socket", int, h_sk_Listen, int s, int n) {
    (void)n;   // shortcut: no backlog limit, and an unbound socket is refused rather than given a port
    dm_host_mutex_lock(&g_efd_mu);
    int e = !efd_valid(s) ? SK_ENETDOWN : g_efd[s].kind == SK_EVENT || g_efd[s].peer != -2 || !g_efd[s].port ? SK_EINVAL : 0;
    if (!e) g_efd[s].kind = SK_LISTEN;
    pthread_mutex_unlock(&g_efd_mu);
    return e ? sk_error(e) : 0;
}
HLE_FORCE("_ZN2nn6socket7ConnectEiPKNS0_8SockAddrEj", "connects TCP to a loopback listener at once; other addresses return -1/ENETDOWN", int, h_sk_Connect, int s, const void *a, unsigned n) {
    if (!sk_local(a, n)) return sk_fail();
    dm_host_mutex_lock(&g_efd_mu);
    int e = !efd_valid(s) ? SK_ENETDOWN : g_efd[s].kind != SK_STREAM ? SK_EINVAL : g_efd[s].peer != -2 ? SK_EISCONN : 0, c = -1;
    int l = e ? -1 : sk_bound((uint16_t)(((const uint8_t *)a)[2] << 8 | ((const uint8_t *)a)[3]));
    if (!e && (l < 0 || g_efd[l].kind != SK_LISTEN || (c = sk_slot(SK_STREAM, 0)) < 0)) e = SK_ECONNREFUSED;
    if (!e) { g_efd[c].peer = s; g_efd[c].listener = l; g_efd[s].peer = c; pthread_cond_broadcast(&g_efd_cv); }
    pthread_mutex_unlock(&g_efd_mu);
    return e ? sk_error(e) : 0;
}
HLE_FORCE("_ZN2nn6socket6AcceptEiPNS0_8SockAddrEPj", "takes a loopback connection off a listener", int, h_sk_Accept, int s, void *a, unsigned *n) {
    dm_host_mutex_lock(&g_efd_mu);
    uint64_t gen = efd_valid(s) ? g_efd[s].generation : 0; int c = -1, e = gen ? 0 : SK_ENETDOWN;
    while (!e) {
        if (!efd_valid(s) || g_efd[s].generation != gen) e = SK_EBADF;
        else if (g_efd[s].kind != SK_LISTEN) e = SK_EINVAL;
        else if ((c = sk_pending(s)) >= 0) { g_efd[c].listener = -1; break; }
        else if (g_efd[s].flags & SK_EFD_NONBLOCK) e = SK_EAGAIN;
        else efd_wait(100000000);
    }
    pthread_mutex_unlock(&g_efd_mu);
    if (e) return sk_error(e);
    sk_addr(a, n, 0);
    return c;
}
// Read / Write on a loopback TCP descriptor: as many bytes as are waiting or fit, end of file once the other end closed
static long sk_stream_io(int s, void *b, unsigned long n, int writing) {
    dm_host_mutex_lock(&g_efd_mu);
    uint64_t gen = efd_valid(s) && g_efd[s].kind == SK_STREAM ? g_efd[s].generation : 0; long r = -1; int e = gen ? 0 : SK_ENETDOWN;
    while (!e) {
        if (!efd_valid(s) || g_efd[s].generation != gen) { e = SK_EBADF; break; }
        int p = g_efd[s].peer, k;
        if (writing && p < 0) { e = p == -1 ? SK_EPIPE : SK_ENOTCONN; break; }
        if (!writing && p == -2) { e = SK_ENOTCONN; break; }
        if (writing && (g_efd[p].count < SK_RX || !n)) {
            k = (int)(n < SK_RX - g_efd[p].count ? n : SK_RX - g_efd[p].count);
            memcpy(g_efd[p].rx + g_efd[p].count, b, (size_t)k); g_efd[p].count += (uint64_t)k; r = k; break;
        }
        if (!writing && (g_efd[s].count || !n || p == -1)) {
            k = (int)(n < g_efd[s].count ? n : g_efd[s].count);
            memcpy(b, g_efd[s].rx, (size_t)k); memmove(g_efd[s].rx, g_efd[s].rx + k, g_efd[s].count - (uint64_t)k); g_efd[s].count -= (uint64_t)k; r = k; break;
        }
        if (g_efd[s].flags & SK_EFD_NONBLOCK) e = SK_EAGAIN;
        else efd_wait(100000000);
    }
    if (r >= 0) pthread_cond_broadcast(&g_efd_cv);
    pthread_mutex_unlock(&g_efd_mu);
    return e ? sk_error(e) : r;
}
HLE_FORCE("_ZN2nn6socket5CloseEi", "closes local event descriptors; other sockets remain offline", int, h_sk_Close, int s) { return efd_close(s); }
SKF("_ZN2nn6socket11GetPeerNameEiPNS0_8SockAddrEPj", h_sk_GetPeerName, int s, void *a, unsigned *n) { (void)s; (void)a; (void)n; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket11GetSockNameEiPNS0_8SockAddrEPj", "a loopback TCP socket's address; others return -1/ENETDOWN", int, h_sk_GetSockName, int s, void *a, unsigned *n) {
    dm_host_mutex_lock(&g_efd_mu);
    int ok = efd_valid(s) && g_efd[s].kind != SK_EVENT; uint16_t port = ok ? g_efd[s].port : 0;
    pthread_mutex_unlock(&g_efd_mu);
    if (!ok) return sk_fail();
    if (!a || !n || *n < 16) return sk_error(SK_EINVAL);
    sk_addr(a, n, port);
    return 0;
}
SKF("_ZN2nn6socket10GetSockOptEiNS0_5LevelENS0_6OptionEPvPj", h_sk_GetSockOpt, int s, int l, int o, void *v, unsigned *n) { (void)s; (void)l; (void)o; (void)v; (void)n; return sk_fail(); }
SKF("_ZN2nn6socket10SetSockOptEiNS0_5LevelENS0_6OptionEPKvj", h_sk_SetSockOpt, int s, int l, int o, const void *v, unsigned n) { (void)s; (void)l; (void)o; (void)v; (void)n; return sk_fail(); }
SKF("_ZN2nn6socket5FcntlEiNS0_12FcntlCommandEz", h_sk_Fcntl, int s, int c) { (void)s; (void)c; return sk_fail(); }
// SDK 21 overloads Star Fox imports: plain sockaddr, the ShutdownMethod enum, Read / Write and a name lookup without options; SetAllocator keeps nothing, as no session is created
SKF("_ZN2nn6socket11GetPeerNameEiP8sockaddrPj", h_sk_GetPeerName21, int s, void *a, unsigned *n) { (void)s; (void)a; (void)n; return sk_fail(); }
SKF("_ZN2nn6socket8ShutdownEiNS0_14ShutdownMethodE", h_sk_Shutdown21, int s, int how) { (void)s; (void)how; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket4ReadEiPvm", "reads loopback TCP; other descriptors return -1/ENETDOWN", long, h_sk_Read, int s, void *b, unsigned long n) { return sk_stream_io(s, b, n, 0); }
HLE_FORCE("_ZN2nn6socket5WriteEiPKvm", "writes loopback TCP; other descriptors return -1/ENETDOWN", long, h_sk_Write, int s, const void *b, unsigned long n) { return sk_stream_io(s, (void *)b, n, 1); }
HLE_FORCE("_ZN2nn6socket16GetHostEntByNameEPKc", "name resolution (cut): NULL", void *, h_sk_GetHostEnt21, const char *n) { (void)n; t_skerr = SK_ENETDOWN; return NULL; }
HLE_FORCE("_ZN2nn6socket12SetAllocatorEPNS_14MemoryResourceE", "socket library allocator; no session is created, ignored", void, h_sk_SetAlloc, void *r) { (void)r; }
HLE_FORCE("_ZN2nn6socket4PollEPNS0_6PollFdEmi", "waits for local event descriptors or an empty timeout", int, h_sk_Poll, void *f, unsigned long n, int t) { return dm_sk_poll(f, n, t); }
HLE_FORCE("_ZN2nn6socket6SelectEiPNS0_5FdSetES2_S2_PNS0_7TimeValE", "waits for local event descriptors and returns ready sets", int, h_sk_Select, int n, void *r, void *w, void *e, void *t) { return dm_sk_select(n, r, w, e, t); }
HLE_FORCE("_ZN2nn6socket7EventFdEmNS0_12EventFdFlagsE", "local wakeup counter, available offline", int, h_sk_EventFd, unsigned long v, int f) { return efd_create(v, f); }
HLE_FORCE("_ZN2nn6socket11EventFdReadEiPm", "consumes a local wakeup counter", int, h_sk_EventFdRead, int s, uint64_t *v) { return efd_transfer(s, v, 0); }
HLE_FORCE("_ZN2nn6socket12EventFdWriteEim", "adds to a local wakeup counter and wakes waiters", int, h_sk_EventFdWrite, int s, uint64_t v) { return efd_transfer(s, &v, 1); }
SKF("_ZN2nn6socket17ResolverGetOptionEPNS0_14ResolverOptionENS0_17ResolverOptionKeyE", h_sk_ResGet, void *o, int k) { (void)o; (void)k; return sk_fail(); }
SKF("_ZN2nn6socket17ResolverSetOptionERKNS0_14ResolverOptionE", h_sk_ResSet, const void *o) { (void)o; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket4RecvEiPvmNS0_7MsgFlagE", "bsd socket service (cut)", long, h_sk_Recv, int s, void *b, unsigned long n, int f) { (void)s; (void)b; (void)n; (void)f; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket8RecvFromEiPvmNS0_7MsgFlagEPNS0_8SockAddrEPj", "bsd socket service (cut)", long, h_sk_RecvFrom, int s, void *b, unsigned long n, int f, void *a, unsigned *al) { (void)s; (void)b; (void)n; (void)f; (void)a; (void)al; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket4SendEiPKvmNS0_7MsgFlagE", "bsd socket service (cut)", long, h_sk_Send, int s, const void *b, unsigned long n, int f) { (void)s; (void)b; (void)n; (void)f; return sk_fail(); }
HLE_FORCE("_ZN2nn6socket11GetAddrInfoEPKcS2_PKNS0_8AddrInfoEPPS3_", "name resolution (cut): EAI_FAIL", int, h_sk_GetAddrInfo, const char *h, const char *s, const void *hint, void **res) {
    (void)h; (void)s; (void)hint; if (res) *res = NULL; return 4;   // EAI_FAIL
}
HLE_FORCE("_ZN2nn6socket12FreeAddrInfoEPNS0_8AddrInfoE", "pairs with GetAddrInfo (cut)", void, h_sk_FreeAddrInfo, void *ai) { (void)ai; }
HLE_FORCE("_ZN2nn6socket16GetHostEntByNameEPKcPKNS0_14ResolverOptionEm", "name resolution (cut): NULL", void *, h_sk_GetHostEnt, const char *n, const void *o, unsigned long c) { (void)n; (void)o; (void)c; t_skerr = SK_ENETDOWN; return NULL; }
HLE_FORCE("_ZN2nn6socket12GetLastErrorEv", "socket error code kept by the host", int, h_sk_GetLastError, void) { return t_skerr; }
// C interface
SKF("nnsocketSocket", h_nsk_Socket, int a, int b, int c) { (void)a; (void)b; (void)c; return sk_fail(); }
SKF("nnsocketBind", h_nsk_Bind, int s, const void *a, unsigned n) { (void)s; (void)a; (void)n; return sk_fail(); }
SKF("nnsocketConnect", h_nsk_Connect, int s, const void *a, unsigned n) { (void)s; (void)a; (void)n; return sk_fail(); }
HLE_FORCE("nnsocketClose", "closes local event descriptors; other sockets remain offline", int, h_nsk_Close, int s) { return efd_close(s); }
SKF("nnsocketGetPeerName", h_nsk_GetPeerName, int s, void *a, unsigned *n) { (void)s; (void)a; (void)n; return sk_fail(); }
SKF("nnsocketGetSockName", h_nsk_GetSockName, int s, void *a, unsigned *n) { (void)s; (void)a; (void)n; return sk_fail(); }
SKF("nnsocketGetSockOpt", h_nsk_GetSockOpt, int s, int l, int o, void *v, unsigned *n) { (void)s; (void)l; (void)o; (void)v; (void)n; return sk_fail(); }
SKF("nnsocketSetSockOpt", h_nsk_SetSockOpt, int s, int l, int o, const void *v, unsigned n) { (void)s; (void)l; (void)o; (void)v; (void)n; return sk_fail(); }
SKF("nnsocketFcntl", h_nsk_Fcntl, int s, int c) { (void)s; (void)c; return sk_fail(); }
HLE_FORCE("nnsocketPoll", "waits for local event descriptors or an empty timeout", int, h_nsk_Poll, void *f, unsigned long n, int t) { return dm_sk_poll(f, n, t); }
SKF("nnsocketResolverGetOption", h_nsk_ResGet, void *o, int k) { (void)o; (void)k; return sk_fail(); }
SKF("nnsocketResolverSetOption", h_nsk_ResSet, const void *o) { (void)o; return sk_fail(); }
HLE_FORCE("nnsocketRecv", "bsd socket service (cut)", long, h_nsk_Recv, int s, void *b, unsigned long n, int f) { (void)s; (void)b; (void)n; (void)f; return sk_fail(); }
HLE_FORCE("nnsocketSend", "bsd socket service (cut)", long, h_nsk_Send, int s, const void *b, unsigned long n, int f) { (void)s; (void)b; (void)n; (void)f; return sk_fail(); }
HLE_FORCE("nnsocketGetHostByNameWithOptions", "name resolution (cut): NULL", void *, h_nsk_GetHost, const char *n, const void *o, unsigned long c) { (void)n; (void)o; (void)c; t_skerr = SK_ENETDOWN; return NULL; }
HLE_FORCE("nnsocketGetLastErrno", "socket error code kept by the host", int, h_nsk_GetErrno, void) { return t_skerr; }
HLE_FORCE("nnsocketSetLastErrno", "socket error code kept by the host", void, h_nsk_SetErrno, int e) { t_skerr = e; }

// ---------- ssl: offline, Initialize succeeds (the network library's global initialization depends on it), everything else that contacts the service fails ----------
// Not cut: Context / Connection construction and destruction, Context::GetContextId (only read and write game objects).
#define SSF(m, cname, ...) HLE_FORCE(m, "ssl service (cut): fails", Result, cname, __VA_ARGS__)
HLE_FORCE("_ZN2nn3ssl10InitializeEv", "same as nnsslInitialize: succeeds, creates no session (cut)", Result, h_ssl_InitCpp, void) { return RES_OK; }
#ifdef DM_AARCH32_BOOT
uint32_t dm_a32_ssl_initialize(void) { return h_ssl_InitCpp(); }
#endif
HLE_FORCE("_ZN2nn3ssl8FinalizeEv", "pairs with Initialize (cut)", Result, h_ssl_FinCpp, void) { return RES_OK; }
SSF("_ZN2nn3ssl7Context6CreateENS1_10SslVersionE", h_ssl_CtxCreate, void *self, int v) { (void)self; (void)v; return RES_FAIL; }
SSF("_ZN2nn3ssl7Context7DestroyEv", h_ssl_CtxDestroy, void *self) { (void)self; return RES_FAIL; }
SSF("_ZN2nn3ssl7Context19RegisterInternalPkiEPmNS1_11InternalPkiE", h_ssl_CtxRegPki, void *self, uint64_t *id, int p) { (void)self; (void)id; (void)p; return RES_FAIL; }
SSF("_ZN2nn3ssl7Context9RemovePkiEm", h_ssl_CtxRemovePki, void *self, uint64_t id) { (void)self; (void)id; return RES_FAIL; }
SSF("_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj", h_ssl_BiBufSize, uint32_t *o, void *ids, unsigned n) { (void)ids; (void)n; if (o) *o = 0; return RES_FAIL; }
SSF("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS1_22BuiltInCertificateInfoEPhjPNS0_15CaCertificateIdEj", h_ssl_BiCerts, void **o, uint8_t *b, unsigned bs, void *ids, unsigned n) { (void)o; (void)b; (void)bs; (void)ids; (void)n; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection6CreateEPNS0_7ContextE", h_ssl_CnCreate, void *self, void *ctx) { (void)self; (void)ctx; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection7DestroyEv", h_ssl_CnDestroy, void *self) { (void)self; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection11DoHandshakeEv", h_ssl_CnHandshake, void *self) { (void)self; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection11SetHostNameEPKcj", h_ssl_CnHost, void *self, const char *h, unsigned n) { (void)self; (void)h; (void)n; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection9SetIoModeENS1_6IoModeE", h_ssl_CnIoMode, void *self, int m) { (void)self; (void)m; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection19SetSessionCacheModeENS1_16SessionCacheModeE", h_ssl_CnCache, void *self, int m) { (void)self; (void)m; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection19SetSocketDescriptorEi", h_ssl_CnSock, void *self, int s) { (void)self; (void)s; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection12GetLastErrorEPNS_6ResultE", h_ssl_CnLastErr, void *self, uint32_t *r) { (void)self; if (r) *r = RES_FAIL; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection18GetVerifyCertErrorEPNS_6ResultE", h_ssl_CnVerifyErr, void *self, uint32_t *r) { (void)self; if (r) *r = RES_FAIL; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection4PeekEPcPij", h_ssl_CnPeek, void *self, char *b, int *o, unsigned n) { (void)self; (void)b; (void)n; if (o) *o = 0; return RES_FAIL; }
SSF("_ZN2nn3ssl10Connection4PollEPNS1_9PollEventES3_j", h_ssl_CnPoll, void *self, void *o, void *i, unsigned t) { (void)self; (void)o; (void)i; (void)t; return RES_FAIL; }
HLE_FORCE("_ZN2nn3ssl10Connection4ReadEPcj", "ssl service (cut): read returns -1", int, h_ssl_CnRead, void *self, char *b, unsigned n) { (void)self; (void)b; (void)n; return -1; }
HLE_FORCE("_ZN2nn3ssl10Connection5WriteEPKcj", "ssl service (cut): write returns -1", int, h_ssl_CnWrite, void *self, const char *b, unsigned n) { (void)self; (void)b; (void)n; return -1; }
// C interface: all return nnResult
#define SSC(m, cname) HLE_FORCE(m, "ssl service (cut): fails", Result, cname, void) { return RES_FAIL; }
SSC("nnsslConnectionCreate", h_nssl_Create) SSC("nnsslConnectionDestroy", h_nssl_Destroy)
SSC("nnsslConnectionDoHandshakeWithCertBuffer", h_nssl_Handshake) SSC("nnsslConnectionGetConnectionId", h_nssl_GetId)
SSC("nnsslConnectionGetNextAlpnProto", h_nssl_GetAlpn) SSC("nnsslConnectionGetVerifyCertError", h_nssl_VerifyErr)
SSC("nnsslConnectionPeek", h_nssl_Peek) SSC("nnsslConnectionPending", h_nssl_Pending) SSC("nnsslConnectionRead", h_nssl_Read)
SSC("nnsslConnectionSetHostName", h_nssl_SetHost) SSC("nnsslConnectionSetIoMode", h_nssl_SetIo)
SSC("nnsslConnectionSetNextAlpnProto", h_nssl_SetAlpn) SSC("nnsslConnectionSetOption", h_nssl_SetOpt)
SSC("nnsslConnectionSetSessionCacheMode", h_nssl_SetCache) SSC("nnsslConnectionSetSocketDescriptor", h_nssl_SetSock)
SSC("nnsslConnectionSetVerifyOption", h_nssl_SetVerify) SSC("nnsslConnectionWrite", h_nssl_Write)
SSC("nnsslContextDestroy", h_nssl_CtxDestroy) SSC("nnsslContextGetContextId", h_nssl_CtxGetId)
