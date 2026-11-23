// DM_VK_ISOLATE_MESH=<mesh key>[/<fragment key>],... (start-up): these indirect mesh draws are recorded in a primary command buffer of
// their own (gfx_vk_isolate_primary.inc), in a render pass of their own. Ocarina of Time's leaf depth prepass and forest meshes wrote long
// false triangles over the scene on the Adreno 840 until each was isolated; which draws need it is the game's data (its android.tsv env).
// Without a fragment key every fragment shader matches. Unset: nothing is isolated. DM_VK_ISOLATE_TRACE=1 logs every isolated draw
extern int isolate_primary_open(void);
extern void isolate_primary_close(void);
extern void isolate_primary_issued(uint64_t frame,int trace);
enum { ISOLATE_KEYS = 16 };
static int isolate_n=-1,isolate_trace,isolate_request,isolate_opened;
static uint64_t isolate_mesh[ISOLATE_KEYS],isolate_frag[ISOLATE_KEYS];
static uint64_t isolate_selected,isolate_issued,isolate_done,isolate_missed;
static void isolate_read(void) {
    const char *e=getenv("DM_VK_ISOLATE_MESH"),*t=getenv("DM_VK_ISOLATE_TRACE");isolate_trace=t && atoi(t);isolate_n=0;
    for(const char *p=e;p && *p;){
        char *end;uint64_t mesh=strtoull(p,&end,16),frag=0;
        if(end==p || !mesh)die("[RED] DM_VK_ISOLATE_MESH: no mesh key at \"%s\"",p);
        if(*end=='/'){const char *f=end+1;frag=strtoull(f,&end,16);if(end==f || !frag)die("[RED] DM_VK_ISOLATE_MESH: no fragment key at \"%s\"",f);}
        if(*end && *end!=',')die("[RED] DM_VK_ISOLATE_MESH: unexpected \"%s\"",end);
        if(isolate_n==ISOLATE_KEYS)die("[RED] DM_VK_ISOLATE_MESH: more than %d keys",ISOLATE_KEYS);
        isolate_mesh[isolate_n]=mesh;isolate_frag[isolate_n++]=frag;p=*end?end+1:end;
    }
    if(isolate_n)VKLOG("isolated mesh draws: %d keys",isolate_n);
}
static int isolate_select(const vkshader_t *mesh,const vkshader_t *frag) {
    if(isolate_n<0)isolate_read();
    int i=0;while(i<isolate_n && (isolate_mesh[i]!=mesh->key || (isolate_frag[i] && (!frag || frag->key!=isolate_frag[i]))))i++;
    if(i==isolate_n)return 0;
    isolate_selected++;isolate_request=1;
    if(S.pass_open==1)vk_end_pass();   // the draw starts a pass of its own, inside its own primary
    return 1;
}
static void isolate_try_open(void) {
    if (isolate_request && S.pass_open==2) isolate_opened=isolate_primary_open();
}
static void isolate_finish_draw(int issued) {
    if (issued) {
        isolate_issued++;
        if (isolate_opened) { isolate_primary_issued(g_tex_frame,isolate_trace); isolate_done++; }
        else isolate_missed++;   // no part left in the submission (MAIN_CBS): drawn in the shared primary
    }
    if (isolate_opened) { vk_end_pass(); isolate_primary_close(); }
    if (isolate_trace || isolate_selected<=2 || isolate_selected%1024==0)
        VKLOG("isolated mesh draws: frame=%llu selected=%llu issued=%llu isolated=%llu missed=%llu",(unsigned long long)g_tex_frame,
            (unsigned long long)isolate_selected,(unsigned long long)isolate_issued,(unsigned long long)isolate_done,(unsigned long long)isolate_missed);
    isolate_request=isolate_opened=0;
}
