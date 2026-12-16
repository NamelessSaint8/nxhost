// Optional identity-based timing alongside the historical positional buckets.
// A render category includes its ordered shader transitions, not the pass's
// frame index. Different programs cannot silently inherit one another's label.
static uint64_t g_pass_first[3],g_pass_previous[3],g_pass_sequence;
static int pass_keys_on(void) {
    static int on=-1;if(on<0){const char *e=getenv("DM_VK_PASS_KEYS");on=e?atoi(e):0;if(on<0)on=0;}return on;   // N > 1: the report lists the N costliest (24 otherwise)
}
void vk_pass_program(const uint64_t keys[3]) {
    if(!g_pass_selected || !pass_keys_on() || !memcmp(keys,g_pass_previous,sizeof g_pass_previous))return;
    if(!g_pass_sequence){memcpy(g_pass_first,keys,sizeof g_pass_first);g_pass_sequence=1469598103934665603ull;}
    for(unsigned i=0;i<3;i++){g_pass_sequence^=keys[i];g_pass_sequence*=1099511628211ull;}
    memcpy(g_pass_previous,keys,sizeof g_pass_previous);
}
typedef struct { uint64_t compute,first[3],sequence;uint32_t w,h,fmt,scissor_divisor; } pass_identity;
typedef struct { pass_identity identity;double ms;uint64_t calls,draws; } pass_key_stat;
static pass_key_stat g_pass_keys[1024];static unsigned g_pass_key_count;static uint64_t g_pass_key_overflow;
// Called with g_pass_stats_mu held, including from the completion thread.
static void pass_keys_add(const pass_meta *m,double ms) {
    if(!pass_keys_on())return;
    pass_identity key={.compute=m->compute,.sequence=m->sequence,.w=m->w,.h=m->h,.fmt=m->fmt,.scissor_divisor=m->scissor_divisor};
    memcpy(key.first,m->first,sizeof key.first);unsigned i;
    for(i=0;i<g_pass_key_count;i++)if(!memcmp(&g_pass_keys[i].identity,&key,sizeof key))break;
    if(i==g_pass_key_count){if(i==1024){g_pass_key_overflow++;return;}g_pass_keys[i]=(pass_key_stat){.identity=key};g_pass_key_count++;}
    g_pass_keys[i].ms+=ms;g_pass_keys[i].calls++;g_pass_keys[i].draws+=m->draws&65535;
}
static void pass_keys_report(void) {
    if(!pass_keys_on() || !g_pass_key_count)return;
    unsigned order[1024];for(unsigned i=0;i<g_pass_key_count;i++)order[i]=i;
    for(unsigned i=0;i<g_pass_key_count;i++)for(unsigned j=i+1;j<g_pass_key_count;j++)
        if(g_pass_keys[order[j]].ms>g_pass_keys[order[i]].ms){unsigned t=order[i];order[i]=order[j];order[j]=t;}
    unsigned shown=pass_keys_on()>1?(unsigned)pass_keys_on():24;   // OoT's forest has ~250 steps a frame and the first 24 held 37 of its 88 ms
    for(unsigned i=0;i<g_pass_key_count && i<shown;i++){
        pass_key_stat *s=&g_pass_keys[order[i]];pass_identity *k=&s->identity;
        VKLOG("GPU keyed step: %s=%016llx/%016llx/%016llx shape=%ux%u/%u sequence=%016llx calls=%llu draws=%llu total_ms=%.3f mean_ms=%.5f scissor_divisor=%u",
            k->compute?"compute":"first-shaders",(unsigned long long)(k->compute?k->compute:k->first[0]),
            (unsigned long long)k->first[1],(unsigned long long)k->first[2],k->w,k->h,k->fmt,(unsigned long long)k->sequence,
            (unsigned long long)s->calls,(unsigned long long)s->draws,s->ms,s->ms/s->calls,k->scissor_divisor);
    }
    if(g_pass_key_overflow)VKLOG("GPU keyed step: capacity exceeded, %llu samples omitted",(unsigned long long)g_pass_key_overflow);
    memset(g_pass_keys,0,sizeof g_pass_keys);g_pass_key_count=0;g_pass_key_overflow=0;
}
