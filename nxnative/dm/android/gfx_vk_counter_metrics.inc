// Read-only inventory; no query, report publication or render decision changes.
static int g_counter_metrics_on;
static _Atomic uint64_t g_counter_resets[33],g_counter_reports[33],g_counter_conditions[4];
static _Atomic uint64_t g_counter_unknown,g_counter_skipped;
static void counter_metrics_init(void) { const char *e=getenv("DM_VK_COUNTER_METRICS");g_counter_metrics_on=e && atoi(e); }
static int counter_metrics_on(void) { static pthread_once_t once=PTHREAD_ONCE_INIT;pthread_once(&once,counter_metrics_init);return g_counter_metrics_on; }
static void counter_metric(uint64_t type,int reset) {
    if(!counter_metrics_on())return;
    unsigned slot=type<32?(unsigned)type:32;
    atomic_fetch_add_explicit(reset?&g_counter_resets[slot]:&g_counter_reports[slot],1,memory_order_relaxed);
}
static void counter_condition_metric(unsigned mode,int known,int skip) {
    if(!counter_metrics_on())return;
    atomic_fetch_add_explicit(&g_counter_conditions[mode<4?mode:3],1,memory_order_relaxed);
    if(mode<2){if(!known)atomic_fetch_add_explicit(&g_counter_unknown,1,memory_order_relaxed);
        if(skip)atomic_fetch_add_explicit(&g_counter_skipped,1,memory_order_relaxed);}
}
void vk_counter_metrics_report(void) {
    if(!counter_metrics_on())return;
    for(unsigned t=0;t<33;t++) {
        uint64_t reset=atomic_exchange_explicit(&g_counter_resets[t],0,memory_order_relaxed);
        uint64_t report=atomic_exchange_explicit(&g_counter_reports[t],0,memory_order_relaxed);
        if(reset || report)VKLOG("NVN counters: type=%u resets=%llu reports=%llu (last 600 presents; type 32 is overflow)",t,(unsigned long long)reset,(unsigned long long)report);
    }
    uint64_t c[4];for(unsigned i=0;i<4;i++)c[i]=atomic_exchange_explicit(&g_counter_conditions[i],0,memory_order_relaxed);
    uint64_t unknown=atomic_exchange_explicit(&g_counter_unknown,0,memory_order_relaxed),skipped=atomic_exchange_explicit(&g_counter_skipped,0,memory_order_relaxed);
    VKLOG("NVN conditions: equal=%llu not_equal=%llu enable=%llu disable=%llu unknown=%llu conditional_blocks_skipped=%llu (last 600 presents)",
        (unsigned long long)c[0],(unsigned long long)c[1],(unsigned long long)c[2],(unsigned long long)c[3],(unsigned long long)unknown,(unsigned long long)skipped);
}
