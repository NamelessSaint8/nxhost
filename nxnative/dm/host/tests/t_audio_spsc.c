// hle_audio.c lock-free queue stress test: three threads producing / playing / reclaiming 100 thousand blocks concurrently, the byte stream and reclaim order checked one by one by sequence number, no event lost.
#include "../hle_audio.c"
__thread _Atomic int dm_host_work;   // defined by the graphics host in a full build
#include <sched.h>
#include <time.h>

enum { NBUF = 100000, MAX_SIZE = 37 };

uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
static struct { const void *k; void *v; } om[8];
void *objmap_get(const void *k) { for (int i = 0; i < 8; i++) if (om[i].k == k) return om[i].v; return NULL; }
void objmap_put(const void *k, void *v) { for (int i = 0; i < 8; i++) if (!om[i].k) { om[i].k = k; om[i].v = v; return; } }
void *objmap_del(const void *k) { for (int i = 0; i < 8; i++) if (om[i].k == k) { om[i].k = 0; return om[i].v; } return NULL; }

static _Atomic int g_sig, g_after_last;
static _Atomic int g_last_pull;
void hle_signal_system_event(void *g) {
    (void)g;
    atomic_fetch_add_explicit(&g_sig, 1, memory_order_seq_cst);
    if (atomic_load_explicit(&g_last_pull, memory_order_seq_cst)) atomic_store(&g_after_last, 1);
}
void hle_bind_system_event(void *g, int autoclear) { (void)g; (void)autoclear; }
module_t *module_of(const void *p) { (void)p; return NULL; }   // call sites in the log: no guest modules in the unit test
int dm_guest_as_contains(uintptr_t a) { (void)a; return 0; }   // hle_svc.c: no guest address space in the unit test, so the big-stack take-overs (Start / Stop / CloseAudioOut, hle_bigstack.c) run on the calling host stack
void dm_guest_write_prepare(void *addr, size_t len) { (void)addr; (void)len; }   // fixture buffers are writable host memory
void dm_host_helper_qos(qos_class_t q) { (void)q; }   // hle_thread.c: the helper threads keep the default class in the unit test

typedef struct {
    void *out;
    aout *a;
    gbuf *bufs;
    uint8_t (*data)[MAX_SIZE];
    uint8_t *scratch;
    uint32_t *sizes;
    uint64_t total_bytes;
    _Atomic int failed;
    _Atomic int released;
} test_ctx;

static uint32_t next_random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static uint64_t available_bytes(aout *a) {
    uint32_t qh = atomic_load_explicit(&a->q_head, memory_order_relaxed);
    uint32_t qt = atomic_load_explicit(&a->q_tail, memory_order_acquire);
    if (qh == qt) return 0;
    uint64_t bytes = a->q[qh & (QMAX - 1)].size - a->pos;
    for (uint32_t i = qh + 1; i != qt; i++) bytes += a->q[i & (QMAX - 1)].size;
    return bytes;
}

static void *producer(void *p) {
    test_ctx *t = p;
    for (uint32_t i = 0; i < NBUF; i++) {
        t->bufs[i].ptr = t->data[i]; t->bufs[i].cap = MAX_SIZE; t->bufs[i].size = t->sizes[i];
        // Real buffer pool: buffers in flight (appended, not yet reclaimed) do not exceed QMAX, and more can be appended only after reclaiming
        while (i - (uint32_t)atomic_load_explicit(&t->released, memory_order_acquire) >= QMAX) sched_yield();
        while (!h_au_Append(t->out, &t->bufs[i])) sched_yield();
    }
    return NULL;
}

static void *consumer(void *p) {
    test_ctx *t = p;
    uint32_t state = 7;
    uint64_t want = 0, done = 0;
    while (done < t->total_bytes) {
        uint64_t avail = available_bytes(t->a);
        if (!avail) {
            if (atomic_load_explicit(&t->released, memory_order_acquire) == NBUF) break;
            sched_yield();
            continue;
        }
        uint64_t n = 1 + next_random(&state) % 512;
        if (n > avail) n = avail;
        if (done + n == t->total_bytes) atomic_store(&g_last_pull, 1);
        pull(t->a, t->scratch, n);
        for (uint64_t i = 0; i < n; i++) {
            if (t->scratch[i] != (uint8_t)(want++)) atomic_store(&t->failed, 1);
        }
        done += n;
        if (atomic_load(&t->released) == NBUF && !available_bytes(t->a)) break;
    }
    return NULL;
}

static void *release_reader(void *p) {
    test_ctx *t = p;
    for (int i = 0; i < NBUF; ) {
        gbuf *b = h_au_Released(t->out);
        if (!b) { sched_yield(); continue; }
        if (b != &t->bufs[i]) atomic_store(&t->failed, 1);
        i++;
        atomic_store_explicit(&t->released, i, memory_order_release);
    }
    return NULL;
}

static int stop_pending(void) {
    char out[64], ev[64]; uint8_t prm[16], bytes[5][8] = {{0}}, played[13]; gbuf buffers[5] = {0};
    h_au_InitParam(prm); if (h_au_Open(out, ev, NULL, prm)) return 1;
    aout *a = ao(out); atomic_store(&a->state, STATE_STARTED);   // deterministic callback, no backend thread
    atomic_store(&a->q_head, UINT32_MAX-2); atomic_store(&a->q_tail, UINT32_MAX-2);
    atomic_store(&a->rel_head, UINT32_MAX-1); atomic_store(&a->rel_tail, UINT32_MAX-1);
    for (int i=0; i<5; i++) { buffers[i].ptr=bytes[i]; buffers[i].size=buffers[i].cap=8; if (!h_au_Append(out,&buffers[i])) return 1; }
    pull(a,played,sizeof played);   // one released buffer followed by a partly played one
    a->rel_sem=dispatch_semaphore_create(0);
    h_au_Stop(out);
    int failed = h_au_BufCount(out)!=0 || a->pos!=0 || dispatch_semaphore_wait(a->rel_sem,dispatch_time(DISPATCH_TIME_NOW,100000000))!=0;
    for (int i=0; i<5; i++) failed |= h_au_Released(out)!=&buffers[i];
    h_au_Stop(out); failed |= h_au_Released(out)!=NULL;
    // Buffers queued while stopped belong to the next Start; a repeated Stop keeps them.
    h_au_Append(out,&buffers[0]); h_au_Stop(out); failed |= h_au_BufCount(out)!=1;
    atomic_store(&a->state,STATE_STARTED); h_au_Stop(out); failed |= h_au_Released(out)!=&buffers[0] || h_au_Released(out)!=NULL;
    h_au_Close(out);
    printf("Stop releases partial/pending buffers in order, signals and preserves pre-start buffers: %s\n",failed?"FAIL":"PASS");
    atomic_store(&g_sig,0); return failed;
}
static int renderer_buffer_clock(void) {
    // Use synthetic callbacks so the release cadence is checked independently of the audio device.
    setenv("DM_AUDIO", "0", 1);
    setenv("DM_AUDIO_RING_MS", "80", 1);
    void *out = dm_pcmout_open(2);
    aout *a = ao(out);
    atomic_store(&a->state, STATE_STARTED);
    int16_t pcm[4][240 * 2] = {{0}};
    gbuf buffers[4];
    for (size_t i = 0; i < 4; i++) {
        pcm[i][0] = (int16_t)(i + 1);
        buffers[i] = (gbuf){pcm[i], sizeof pcm[i], sizeof pcm[i]};
        if (!dm_pcmout_append(out, &buffers[i])) return 1;
    }
    for (size_t i = 0; i < 4; i++) {
        int16_t device[240 * 2];
        pull(a, (uint8_t *)device, sizeof device);
        if (device[0] != pcm[i][0] || dm_pcmout_released(out) != &buffers[i] || dm_pcmout_released(out)) {
            fprintf(stderr, "AudioRenderer did not play and release exactly one buffer per device block\n");
            return 1;
        }
    }
    dm_pcmout_close(out);
    return 0;
}

static int smoothing_ring_lead(int device) {
    // A game that always has blocks queued: the smoothing ring keeps DM_AUDIO_RING_MS of lead, not all it has room for, gives one block back per block played and
    // plays every block once and in order, also past 4 GiB of sound (2 hours of six channels). device: through the device callback's downmix, else the silent sink's pull
    setenv("DM_AUDIO", "0", 1);
    setenv("DM_AUDIO_RING_MS", "80", 1);
    enum { CH = 6, FRAMES = 240, LEAD = 16, N = 200 };   // 5 ms blocks, 80 ms of them
    static int16_t pcm[N][FRAMES * CH]; static gbuf buffers[N];
    char out[64], ev[64]; uint32_t prm[4] = {RATE, CH};
    if (h_au_Open(out, ev, NULL, (void *)prm)) return 1;
    aout *a = ao(out);
    if (a->ch != CH) { fprintf(stderr, "opened %d channels\n", a->ch); return 1; }
    atomic_store(&a->state, STATE_STARTED);
    a->ring_head = a->ring_tail = ((1ull << 32) / sizeof pcm[0] - 40) * sizeof pcm[0];   // whole blocks from zero, as in play: 4 GiB falls inside one
    int queued = 0, released = 0, played = 0, max_ahead = 0, uneven = 0, wrong = 0;
    for (int t = 0; t < 150; t++) {
        for (; queued < N && h_au_BufCount(out) < 8; queued++) {   // the game refills whatever came back
            for (int i = 0; i < FRAMES; i++) pcm[queued][i * CH] = (int16_t)(queued + 1);   // front left only: the downmix passes it through
            buffers[queued] = (gbuf){.ptr = pcm[queued], .size = sizeof pcm[queued], .cap = sizeof pcm[queued]};
            if (!h_au_Append(out, &buffers[queued])) return 1;
        }
        int16_t got[FRAMES * CH]; int back = 0, step = device ? 2 : CH;
        if (device) pull_device(a, (uint8_t *)got, FRAMES * 2 * sizeof *got); else pull(a, (uint8_t *)got, sizeof got);
        while (h_au_Released(out)) back++;
        released += back;
        if (!a->ring_pre) played++;
        for (int i = 0; i < FRAMES; i++) wrong += got[i * step] != played;   // silence while the lead fills
        if (played && released - played > max_ahead) max_ahead = released - played;
        if (played > 2 && back != 1) uneven++;   // the callback after the first tops the lead up
    }
    int failed = max_ahead != LEAD || uneven || wrong || played < 100 || atomic_load(&a->under_n);
    printf("Smoothing ring, %s: %d blocks played, %d ahead (%d wanted), %d uneven callbacks, %d wrong samples, %llu underruns: %s\n", device ? "device" : "silent sink",
           played, max_ahead, LEAD, uneven, wrong, (unsigned long long)atomic_load(&a->under_n), failed ? "FAIL" : "PASS");
    h_au_Close(out);
    atomic_store(&g_sig, 0); return failed;
}

int main(void) {
    if (renderer_buffer_clock()) return 1;
    if (smoothing_ring_lead(1) + smoothing_ring_lead(0)) return 1;
    setenv("DM_AUDIO_RING_MS", "0", 1);   // The queue tests consume PCM immediately.
    if (stop_pending()) return 1;
    char out[64], ev[64]; uint8_t prm[16];
    test_ctx t = {0};
    t.bufs = calloc(NBUF, sizeof *t.bufs); t.data = calloc(NBUF, sizeof *t.data); t.sizes = calloc(NBUF, sizeof *t.sizes); t.scratch = malloc(512);
    if (!t.bufs || !t.data || !t.sizes || !t.scratch) return 2;
    h_au_InitParam(prm);
    uint32_t state = 1; uint64_t cursor = 0;
    for (uint32_t i = 0; i < NBUF; i++) {
        t.sizes[i] = 1 + next_random(&state) % MAX_SIZE;
        for (uint32_t j = 0; j < t.sizes[i]; j++) t.data[i][j] = (uint8_t)(cursor++);
        t.total_bytes += t.sizes[i];
    }
    if (h_au_Open(out, ev, NULL, prm)) return 3;
    t.out = out; t.a = ao(out);
    atomic_store(&t.a->state, STATE_STARTED);
    pthread_t p, c, r;
    pthread_create(&p, NULL, producer, &t);
    pthread_create(&c, NULL, consumer, &t);
    pthread_create(&r, NULL, release_reader, &t);
    pthread_join(p, NULL); pthread_join(c, NULL); pthread_join(r, NULL);
    atomic_store(&t.a->state, STATE_STOPPED);
    h_au_Close(out);
    int sig = atomic_load(&g_sig), after = atomic_load(&g_after_last), released = atomic_load(&t.released), failed = atomic_load(&t.failed);
    printf("SPSC: appended/released %d/%d, events %d, signaled after last release=%d, failed=%d\n", NBUF, released, sig, after, failed);
    free(t.scratch); free(t.sizes); free(t.data); free(t.bufs);
    return released != NBUF || failed || sig < 1 || !after;
}
