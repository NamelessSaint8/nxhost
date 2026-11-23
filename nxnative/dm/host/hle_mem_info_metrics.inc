// Read-only audit of the guest's memory-budget queries. Values are captured by
// GetInfo under its existing map lock; they are not resident host RAM figures.
static int g_mem_info_metrics_on;
static _Atomic uint64_t g_mem_info_counts[23];
static void mem_info_metrics_report(void) {
    const unsigned ids[]={I_TotalMem,I_UsedMem,I_TotalNonSys,I_UsedNonSys};
    for(unsigned i=0;i<4;i++) {
        unsigned id=ids[i];uint64_t n=atomic_load_explicit(&g_mem_info_counts[id],memory_order_relaxed);
        if(n)LOG("guest memory query totals: id=%u calls=%llu",id,(unsigned long long)n);
    }
}
static void mem_info_metrics_init(void) {
    const char *e=getenv("DM_MEM_INFO_METRICS");g_mem_info_metrics_on=e && atoi(e);
    if(g_mem_info_metrics_on)atexit(mem_info_metrics_report);
}
static void mem_info_metric(unsigned id,uint64_t value,uint64_t heap,uint64_t mapped,uint64_t base) {
    static pthread_once_t once=PTHREAD_ONCE_INIT;pthread_once(&once,mem_info_metrics_init);
    if(!g_mem_info_metrics_on)return;
    uint64_t n=atomic_fetch_add_explicit(&g_mem_info_counts[id],1,memory_order_relaxed)+1;
    if(n>4 && n%300)return;
    if(id==I_UsedMem || id==I_UsedNonSys)
        LOG("guest memory query: id=%u calls=%llu reported=%llu opened_heap=%llu alias_mapped=%llu profile_and_bss=%llu map_limit=%d",
            id,(unsigned long long)n,(unsigned long long)value,(unsigned long long)heap,(unsigned long long)mapped,(unsigned long long)base,DM_GAME_MEM_MAP_LIMIT);
    else LOG("guest memory query: id=%u calls=%llu reported=%llu",id,(unsigned long long)n,(unsigned long long)value);
}
