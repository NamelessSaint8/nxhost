// A thread stopped by SetThreadActivity holds a lock that the thread which stopped it then wants. IL2CPP's collector doubles its mark stack with memalign while the world is stopped, and a job worker it had
// stopped held the C heap's lock: MOUSE: P.I. For Hire stood still on a loading screen for good. The stopped thread has to run on to the end of that lock's section and no further.
#include "../hle_thread.c"
#include <assert.h>
#include <unistd.h>

static uint32_t heap, inner;             // two lock words, as the SDK's InternalCriticalSection keeps them
static thr_t w1, w2, foreign; static _Atomic int in1, out1, in2, out2, got;
static void svc(int num, uint64_t *r) { uint64_t regs[100] = {0}; memcpy(regs, r, 32); thr_svc_enter(regs, 0); svc_thread(num, regs); thr_svc_leave(); memcpy(r, regs, 32); }
static void lock(uint32_t *l) {          // InternalCriticalSection::Enter / Leave
    uint32_t me = cur()->handle, v = 0;
    while (!cas32((uint64_t)l, &v, me)) {
        if (!(v & WAITERS_BIT) && !cas32((uint64_t)l, &v, v | WAITERS_BIT)) { v = 0; continue; }
        uint64_t r[4] = {v & ~WAITERS_BIT, (uint64_t)l, me}; svc(0x1A, r); assert(!r[0]);
        if ((ld32((uint64_t)l) & ~WAITERS_BIT) == me) return;
        v = 0;
    }
}
static void unlock(uint32_t *l) { uint32_t v = cur()->handle; if (!cas32((uint64_t)l, &v, 0)) { uint64_t r[4] = {(uint64_t)l}; svc(0x1B, r); } }
static void *run1(void *a) {             // is handed `heap` while stopped, and needs `inner` inside that section
    (void)a; pthread_setspecific(g_keythr, &w1);
    lock(&heap); in1 = 1; lock(&inner); unlock(&inner); unlock(&heap); out1 = 1; return NULL;
}
static void *run2(void *a) { (void)a; pthread_setspecific(g_keythr, &w2); lock(&inner); in2 = 1; unlock(&inner); out2 = 1; return NULL; }
static void *run3(void *a) { (void)a; pthread_setspecific(g_keythr, &foreign); lock(&heap); got = 1; unlock(&heap); return NULL; }
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER; static thr_t w4, w5; static _Atomic int in4, go4, in5, out5;   // OBS_LOCK: a lock taken by a gate in the game's own code
static void *run4(void *a) { (void)a; pthread_setspecific(g_keythr, &w4); uint64_t f[100] = {0}; dm_gate_lock(&gate, f); in4 = 1; while (!go4) { uint64_t r[4] = {100000}; svc(0x0B, r); } pthread_mutex_unlock(&gate); return NULL; }
static void *run5(void *a) { (void)a; pthread_setspecific(g_keythr, &w5); uint64_t f[100] = {0}; in5 = 1; dm_gate_lock(&gate, f); out5 = 1; pthread_mutex_unlock(&gate); return NULL; }
static pthread_t begin(thr_t *t, void *(*f)(void *)) {
    pthread_cond_init(&t->cv, NULL); pthread_cond_init(&t->pcv, NULL); t->started = 1; t->prio = 44; t->core = 1; t->mask = 0x3f;
    pthread_mutex_lock(&G); t->handle = h_new(O_THREAD, t); t->all = g_all; g_all = t; pthread_mutex_unlock(&G);
    assert(!pthread_create(&t->pt, NULL, f, NULL)); return t->pt;
}
static void until_waiting(thr_t *t) { for (int k = 0;; usleep(100)) { pthread_mutex_lock(&G); k = t->wkind; pthread_mutex_unlock(&G); if (k == 1) return; } }
static void activity(thr_t *t, int stop) { uint64_t r[4] = {t->handle, stop}; svc(0x32, r); assert(!r[0]); }
static void stopped(thr_t *t) { static uint8_t ctx[0x320]; uint64_t r[4] = {(uint64_t)ctx, t->handle}; svc(0x33, r); assert(!r[0]); }   // GetThreadContext3 takes stopped threads only
int main(void) {
    alarm(10);                           // the fault is a wait without an end
    svc_thread_main_init();
    lock(&heap); lock(&inner);
    pthread_t p1 = begin(&w1, run1), p2 = begin(&w2, run2); until_waiting(&w1); until_waiting(&w2);
    activity(&w1, 1); activity(&w2, 1);
    unlock(&inner); unlock(&heap);       // both are handed over to stopped threads
    pthread_t p3 = begin(&foreign, run3); until_waiting(&foreign); usleep(20000);
    assert(!in1 && !in2 && !got);        // a thread that stopped nobody waits like anyone else
    lock(&heap);                         // w1 runs to its unlock, and for that w2 to its own
    assert(in1 && in2);
    stopped(&w1); stopped(&w2); usleep(20000); assert(!out1 && !out2);
    unlock(&heap); activity(&w1, 0); activity(&w2, 0);
    pthread_join(p1, NULL); pthread_join(p2, NULL); pthread_join(p3, NULL);
    assert(out1 && out2 && got && !heap && !inner);
    pthread_t p4 = begin(&w4, run4); while (!in4) usleep(100);   // the owner of a gate lock is stopped, then the thread that waits for it
    pthread_t p5 = begin(&w5, run5); while (!in5) usleep(100); usleep(20000);
    activity(&w4, 1); activity(&w5, 1); stopped(&w5); go4 = 1; usleep(20000); assert(!out5);
    activity(&w4, 0); activity(&w5, 0); pthread_join(p4, NULL); pthread_join(p5, NULL); assert(out5);
    puts("PASS: a stopped thread gives the lock back to the thread that stopped it, and stays stopped");
    fflush(stdout); _exit(0);
}
