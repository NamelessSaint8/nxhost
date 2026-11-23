// NVN counters are queue-cumulative. Completion consumes query/invalid/report
// posts in recorded order, so reports see exactly their prefix, even across
// submissions. Reset allocates a new epoch; pending posts retain the old one.
// No query result is waited for here: the existing submission fence has passed.
struct occ_epoch {
    _Atomic unsigned refs;
    uint64_t samples;                 // completion thread only
    int completed_bad;               // completion thread only
    int scheduled_bad;               // replay thread only
};
static occ_epoch *g_occ_current;
enum { OCC_QUERIES=8192 };
static int g_occ_requested;
static _Atomic uint64_t g_occ_queries,g_occ_known,g_occ_unknown,g_occ_zero,g_occ_stale;
static void occ_init(void){const char *e=getenv("DM_VK_OCCLUSION");g_occ_requested=e && atoi(e);}
int vk_occ_enabled(void){static pthread_once_t once=PTHREAD_ONCE_INIT;pthread_once(&once,occ_init);return g_occ_requested && V.has_precise_occ;}
static occ_epoch *occ_retain(occ_epoch *e){if(e)atomic_fetch_add_explicit(&e->refs,1,memory_order_relaxed);return e;}
static void occ_release(occ_epoch *e){if(e && atomic_fetch_sub_explicit(&e->refs,1,memory_order_acq_rel)==1)free(e);}
void vk_occ_reset(void){
    if(!vk_occ_enabled())return;
    occ_epoch *e=calloc(1,sizeof *e);if(!e)die("[vk] occlusion epoch allocation failed");atomic_init(&e->refs,1);
    occ_epoch *old=g_occ_current;g_occ_current=e;occ_release(old);
}
void vk_occ_unknown(void){
    if(!vk_occ_enabled() || !g_occ_current || g_occ_current->scheduled_bad)return;
    g_occ_current->scheduled_bad=1;post((post_op){.kind=4,.q=-1,.occ=occ_retain(g_occ_current)});
}
static void occ_sub_begin(vksub_t *s){
    s->noq=0;s->occ_ready=0;
}
uint32_t vk_occ_begin(VkCommandBuffer cb){
    if(!vk_occ_enabled() || !g_occ_current || g_occ_current->scheduled_bad)return 0;
    vksub_t *s=cur();
    if(!s->occ_ready){
        uint32_t reset=s->occ_highwater;
        if(!s->oq){VkQueryPoolCreateInfo info={.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,.queryType=VK_QUERY_TYPE_OCCLUSION,.queryCount=OCC_QUERIES};
            VKCHK(vkCreateQueryPool(V.dev,&info,NULL,&s->oq));reset=OCC_QUERIES;}
        // Upload commands precede this part's main commands on the same queue.
        // Reset outside render passes without splitting the graphics pass.
        if(reset){VkCommandBuffer up=vk_upload_cmd();vkCmdResetQueryPool(up,s->oq,0,reset);vk_img_barrier_all(up);}
        s->occ_ready=1;
    }
    if(s->noq==OCC_QUERIES){VKRED_ONCE(116,"occlusion query capacity exceeded; affected reports remain unknown");vk_occ_unknown();return 0;}
    uint32_t q=s->noq++;if(s->noq>s->occ_highwater)s->occ_highwater=s->noq;
    atomic_fetch_add_explicit(&g_occ_queries,1,memory_order_relaxed);
    vkCmdBeginQuery(cb,s->oq,q,VK_QUERY_CONTROL_PRECISE_BIT);return q+1;
}
void vk_occ_end(VkCommandBuffer cb,uint32_t query){
    if(!query)return;
    vkCmdEndQuery(cb,cur()->oq,query-1);
    post((post_op){.kind=3,.q=(int)(query-1),.occ=occ_retain(g_occ_current)});
}
void vk_occ_end_mesh(VkCommandBuffer cb,uint32_t query,VkBuffer args,VkDeviceSize offset,uint32_t limit){
    if(!query)return;
    const void *snapshot=vk_scratch_read(args,offset+12,8);
    vkCmdEndQuery(cb,cur()->oq,query-1);
    if(!snapshot)die("[vk] indirect occlusion snapshot is not submission scratch");
    post((post_op){.kind=3,.q=(int)(query-1),.occ=occ_retain(g_occ_current),.addr=(uint64_t)(uintptr_t)snapshot,.mode=limit,.v=1});
}
static uint64_t *occ_results(VkQueryPool pool,uint32_t count,int valid){
    if(!count || !valid)return NULL;
    uint64_t *values=calloc((size_t)count*2,sizeof *values);if(!values)die("[vk] occlusion readback allocation failed");
    VkResult r=vkGetQueryPoolResults(V.dev,pool,0,count,(size_t)count*16,values,16,VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if(r!=VK_SUCCESS && r!=VK_NOT_READY)memset(values,0,(size_t)count*16);
    return values;
}

// Address incarnations live only as long as their registered pool. Tickets
// reject superseded reports; the published bytes must still match before a
// completed sample result can drive a later conditional-render decision.
typedef struct occ_record {
    uint64_t addr,ticket,pool,submit,record[2];
    uint32_t type;int state; // 0 pending, 1 known, 2 unknown
    struct occ_record *next;
} occ_record;
typedef struct occ_pool_tag {uint64_t serial;struct occ_pool_tag *next;} occ_pool_tag;
static pthread_mutex_t g_occ_mu=PTHREAD_MUTEX_INITIALIZER;
static occ_record **g_occ_records;static size_t g_occ_buckets,g_occ_count;
static occ_pool_tag *g_occ_pools;static uint64_t g_occ_ticket;
static size_t occ_hash(uint64_t addr){return (size_t)((addr>>4)*0x9e3779b97f4a7c15ull);}
static occ_record *occ_find(uint64_t addr){
    if(!g_occ_buckets)return NULL;
    for(occ_record *r=g_occ_records[occ_hash(addr)&(g_occ_buckets-1)];r;r=r->next)if(r->addr==addr)return r;
    return NULL;
}
static void occ_grow(void){
    size_t n=g_occ_buckets?g_occ_buckets*2:1024;
    occ_record **b=calloc(n,sizeof *b);if(!b)die("[vk] counter registry allocation failed");
    for(size_t i=0;i<g_occ_buckets;i++)for(occ_record *r=g_occ_records[i],*next;r;r=next){next=r->next;size_t at=occ_hash(r->addr)&(n-1);r->next=b[at];b[at]=r;}
    free(g_occ_records);g_occ_records=b;g_occ_buckets=n;
}
// Caller holds g_pool_mu. Lookups never materialize a lazy GPU buffer.
static vkpool_t *occ_pool(uint64_t addr,uint64_t serial){
    if(addr>UINT64_MAX-16)return NULL;
    for(int i=g_npool-1;i>=0;i--){vkpool_t *p=g_pool[i];
        if(addr>=p->lo && addr+16<=p->hi && (!serial || p->serial==serial))return p;}
    return NULL;
}
static uint64_t occ_register(uint64_t addr,uint32_t type,uint64_t *serial){
    if(addr&7){*serial=0;return 0;}
    pthread_mutex_lock(&g_occ_mu);pthread_rwlock_rdlock(&g_pool_mu);
    vkpool_t *p=occ_pool(addr,0);*serial=p?p->serial:0;
    pthread_rwlock_unlock(&g_pool_mu);
    if(!*serial){pthread_mutex_unlock(&g_occ_mu);return 0;}
    occ_pool_tag *tag=g_occ_pools;while(tag && tag->serial!=*serial)tag=tag->next;
    if(!tag){tag=malloc(sizeof *tag);if(!tag)die("[vk] counter pool tag allocation failed");*tag=(occ_pool_tag){*serial,g_occ_pools};g_occ_pools=tag;}
    occ_record *r=occ_find(addr);
    if(!r){if(g_occ_count*4>=g_occ_buckets*3)occ_grow();r=calloc(1,sizeof *r);if(!r)die("[vk] counter record allocation failed");
        size_t at=occ_hash(addr)&(g_occ_buckets-1);r->addr=addr;r->next=g_occ_records[at];g_occ_records[at]=r;g_occ_count++;}
    r->ticket=++g_occ_ticket;r->pool=*serial;r->submit=g_fence+1;r->type=type;r->state=0;
    uint64_t ticket=r->ticket;pthread_mutex_unlock(&g_occ_mu);return ticket;
}
static void occ_pool_removed(uint64_t serial){
    if(!vk_occ_enabled())return;
    pthread_mutex_lock(&g_occ_mu);occ_pool_tag **tag=&g_occ_pools;
    while(*tag && (*tag)->serial!=serial)tag=&(*tag)->next;
    if(*tag){occ_pool_tag *gone=*tag;*tag=gone->next;free(gone);
        for(size_t i=0;i<g_occ_buckets;i++){occ_record **link=&g_occ_records[i];
            while(*link){occ_record *r=*link;if(r->pool==serial){*link=r->next;free(r);g_occ_count--;}else link=&r->next;}}}
    pthread_mutex_unlock(&g_occ_mu);
}
static void occ_publish(const post_op *o,const uint64_t record[2],int known){
    pthread_mutex_lock(&g_occ_mu);occ_record *r=occ_find(o->addr);
    if(r && r->ticket==o->ticket && r->pool==o->pool_serial){
        pthread_rwlock_rdlock(&g_pool_mu);
        if(occ_pool(o->addr,o->pool_serial)){
            uint64_t *dst=(uint64_t *)(uintptr_t)o->addr;
            __atomic_store_n(dst+1,record[1],__ATOMIC_RELAXED);__atomic_store_n(dst,record[0],__ATOMIC_RELEASE);
            memcpy(r->record,record,16);r->state=known?1:2;
            if(o->type==NVN_COUNTER_TYPE_SAMPLES_PASSED){
                atomic_fetch_add_explicit(known?&g_occ_known:&g_occ_unknown,1,memory_order_relaxed);
                if(known && !record[0])atomic_fetch_add_explicit(&g_occ_zero,1,memory_order_relaxed);
            }
        }else r->state=2;
        pthread_rwlock_unlock(&g_pool_mu);
    }else atomic_fetch_add_explicit(&g_occ_stale,1,memory_order_relaxed);
    pthread_mutex_unlock(&g_occ_mu);
}
int vk_occ_counter_tracked(uint64_t addr){
    if(!vk_occ_enabled())return 0;
    pthread_mutex_lock(&g_occ_mu);int found=occ_find(addr)!=NULL;pthread_mutex_unlock(&g_occ_mu);return found;
}
int vk_occ_counter_value(uint64_t addr,uint64_t *value){
    if(!vk_occ_enabled())return -1;
    pthread_mutex_lock(&g_occ_mu);occ_record *r=occ_find(addr);int result=-1;
    if(r){
        pthread_rwlock_rdlock(&g_pool_mu);
        if(occ_pool(addr,r->pool)){
            int timestamp=r->type==NVN_COUNTER_TYPE_TIMESTAMP || r->type==0x10;
            if(timestamp && r->state==0 && g_cur>=0 && r->submit==g_fence+1){*value=0;result=1;}
            else if(r->state==0 || r->state==2)result=timestamp?-1:0;
            else{
                uint64_t *src=(uint64_t *)(uintptr_t)addr;
                uint64_t a=__atomic_load_n(src,__ATOMIC_ACQUIRE),b=__atomic_load_n(src+1,__ATOMIC_RELAXED);
                if(a==r->record[0] && b==r->record[1]){*value=a;result=1;}
                else result=timestamp?-1:0;
            }
        }
        pthread_rwlock_unlock(&g_pool_mu);
    }
    pthread_mutex_unlock(&g_occ_mu);return result;
}
void vk_occ_report(void){
    if(!vk_occ_enabled())return;
    uint64_t q=atomic_exchange_explicit(&g_occ_queries,0,memory_order_relaxed),k=atomic_exchange_explicit(&g_occ_known,0,memory_order_relaxed);
    uint64_t u=atomic_exchange_explicit(&g_occ_unknown,0,memory_order_relaxed),z=atomic_exchange_explicit(&g_occ_zero,0,memory_order_relaxed);
    uint64_t stale=atomic_exchange_explicit(&g_occ_stale,0,memory_order_relaxed);
    VKLOG("occlusion: GPU queries=%llu published known=%llu (zero=%llu) unknown=%llu superseded_or_recycled=%llu (last 600 presents)",
        (unsigned long long)q,(unsigned long long)k,(unsigned long long)z,(unsigned long long)u,(unsigned long long)stale);
}
