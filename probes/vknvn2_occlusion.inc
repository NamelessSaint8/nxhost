// Real GPU coverage, cumulative report ordering, conditional rendering and
// report-address lifetimes. No game data or alternate renderer is involved.
typedef struct {
    uint8_t *memory;size_t used;uint64_t reports;
    tex_t color,depth;prog_t good,bad,mesh_bad;
} occ_fixture;
static void occ_test_check(int ok,const char *label){checks++;failed+=!ok;printf("occlusion %s %s\n",label,ok?"PASS":"FAIL");}
static void occ_test_emit(occ_fixture *f,unsigned op,const void *data,size_t size){
    size_t n=(size+15)&~7ull;if(f->used+n>32768)abort();op_hdr h={op,(uint32_t)n};
    memcpy(f->memory+f->used,&h,8);if(size)memcpy(f->memory+f->used+8,data,size);f->used+=n;
}
#define OCC_EMIT(F,OP,X) occ_test_emit(F,OP,&(X),sizeof(X))
static void occ_test_init(occ_fixture *f){
    memset(f,0,sizeof *f);f->memory=mmap(NULL,131072,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);if(f->memory==MAP_FAILED)abort();
    mtl_pool_add(f->memory,131072);f->reports=(uint64_t)(f->memory+65536);
    for(unsigned i=0;i<128;i++){uint64_t *p=(uint64_t*)(uintptr_t)(f->reports+i*32);p[0]=0x12345678;p[1]=p[2]=p[3]=0;}
    static uint64_t serial=120000;
    f->color=(tex_t){.magic=MAGIC('T','E','X',0),.serial=++serial,.d={.width=32,.height=32,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8}};
    f->depth=f->color;f->depth.serial=++serial;f->depth.d.format=NVN_FORMAT_DEPTH32F;
    f->good=(prog_t){.serial=++serial,.nstage=2};f->good.sd[0].data=9;f->good.sd[1].data=10;
    f->bad=f->good;f->bad.serial=++serial;f->bad.sd[1].data=999;
    f->mesh_bad=(prog_t){.serial=++serial,.nstage=3};f->mesh_bad.sd[0].data=4;f->mesh_bad.sd[1].data=5;f->mesh_bad.sd[2].data=1;
    uint32_t ix[]={0,1,2};memcpy(f->memory+98304,ix,sizeof ix);
}
static void occ_test_setup(occ_fixture *f,int depth){
    f->used=0;p_set_rt rt={.n=1,.depth=depth?&f->depth:NULL};rt.color[0]=&f->color;OCC_EMIT(f,OP_SET_RT,rt);
    p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=32;OCC_EMIT(f,OP_VIEWPORTS,vp);
    p_scissor sc={0,0,32,32};OCC_EMIT(f,OP_SCISSOR,sc);
    p_clear_color cc={.mask=15,.rgba={0,0,1,1}};OCC_EMIT(f,OP_CLEAR_COLOR,cc);
    if(depth){p_clear_ds cd={.depth=1,.depth_mask=1};OCC_EMIT(f,OP_CLEAR_DS,cd);}
    ds_st ds={.dt=depth,.dw=depth,.df=2};p_bind_state state={.kind=5};memcpy(state.bytes,&ds,sizeof ds);OCC_EMIT(f,OP_BIND_STATE,state);
    p_rast_discard discard={0};OCC_EMIT(f,OP_RAST_DISCARD,discard);
    p_bind_program bind={&f->good,255};OCC_EMIT(f,OP_BIND_PROGRAM,bind);
}
static void occ_test_reset(occ_fixture *f){uint64_t type=NVN_COUNTER_TYPE_SAMPLES_PASSED;OCC_EMIT(f,OP_RESET_COUNTER,type);}
static void occ_test_draw(occ_fixture *f){p_draw d={.prim=4,.count=3,.instances=1};OCC_EMIT(f,OP_DRAW,d);}
static uint64_t occ_test_address(occ_fixture *f,unsigned index){return f->reports+index*32;}
static void occ_test_report(occ_fixture *f,unsigned index,unsigned type){struct{uint64_t type,addr;}r={type,occ_test_address(f,index)};OCC_EMIT(f,OP_REPORT_COUNTER,r);}
static uint64_t occ_test_submit(occ_fixture *f,int wait){
    occ_test_emit(f,OP_END,NULL,0);mtl_sub_begin();mtl_exec(f->memory);uint64_t fence=mtl_sub_commit();
    if(wait && !mtl_wait(fence,10000000000ull))abort();return fence;
}
static void occ_test_result(occ_fixture *f,unsigned index,int known,uint64_t samples,const char *label){
    uint64_t value=UINT64_MAX,addr=occ_test_address(f,index);int actual=vk_occ_counter_value(addr,&value);
    uint64_t *record=(uint64_t*)(uintptr_t)addr;
    int good=actual==known && record[1]!=0 && (known?value==samples && record[0]==samples:record[0]!=0);
    if(!good)printf("occlusion result %s status=%d value=%llu raw=%llu wanted=%d/%llu\n",label,actual,(unsigned long long)value,(unsigned long long)record[0],known,(unsigned long long)samples);
    occ_test_check(good,label);
}
static void occ_test_conditional(occ_fixture *f,unsigned index,int green,const char *label){
    occ_test_setup(f,0);p_render_cond rc={.mode=1,.addr=occ_test_address(f,index)};OCC_EMIT(f,OP_RENDER_COND,rc);occ_test_draw(f);
    rc.mode=2;OCC_EMIT(f,OP_RENDER_COND,rc);occ_test_submit(f,1);
    uint8_t pixels[32*32*4];NVNcopyRegion region={.width=32,.height=32,.depth=1};mtl_read_texels(&f->color,0,0,&region,pixels,128,sizeof pixels);
    const uint8_t *p=pixels+(16*32+16)*4;occ_test_check(p[0]==0 && p[1]==(green?255:0) && p[2]==(green?0:255),label);
}
static void occ_test_drop(occ_fixture *f){mtl_pool_del(f->memory);munmap(f->memory,131072);}
static void occ_test_case(unsigned mode){
    occ_fixture f;occ_test_init(&f);occ_test_setup(&f,mode==1);
    if(mode==1)occ_test_draw(&f); // occluder precedes the reset
    occ_test_reset(&f);
    if(mode==7){p_bind_program bad={&f.bad,255};OCC_EMIT(&f,OP_BIND_PROGRAM,bad);}
    if(mode==8){p_bind_program bad={&f.mesh_bad,255};OCC_EMIT(&f,OP_BIND_PROGRAM,bad);p_draw_mesh d={.count=1};OCC_EMIT(&f,OP_DRAW_MESH,d);}
    else if(mode==9){p_draw_idx d={.prim=4,.itype=2,.count=3,.instances=1,.ibuf=(uint64_t)(f.memory+98304)};OCC_EMIT(&f,OP_DRAW_IDX,d);}
    else if(mode!=2)occ_test_draw(&f);
    occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    if(mode==3 || mode==5){if(mode==5){uint64_t barrier=~0ull;OCC_EMIT(&f,OP_BARRIER,barrier);}occ_test_draw(&f);occ_test_report(&f,1,NVN_COUNTER_TYPE_SAMPLES_PASSED);}
    if(mode==4){occ_test_reset(&f);occ_test_report(&f,1,NVN_COUNTER_TYPE_SAMPLES_PASSED);}
    if(mode==10){p_bind_program bad={&f.bad,255};OCC_EMIT(&f,OP_BIND_PROGRAM,bad);occ_test_draw(&f);occ_test_report(&f,1,NVN_COUNTER_TYPE_SAMPLES_PASSED);}
    if(mode==6 || mode==11){occ_test_submit(&f,0);occ_test_setup(&f,0);if(mode==11)occ_test_reset(&f);else occ_test_draw(&f);occ_test_report(&f,1,NVN_COUNTER_TYPE_SAMPLES_PASSED);}
    occ_test_submit(&f,1);
    int known=mode!=7 && mode!=8;uint64_t samples=mode==1 || mode==2?0:288;
    char label[64];snprintf(label,sizeof label,"mode %u first prefix",mode);occ_test_result(&f,0,known,samples,label);
    if(mode==3 || mode==5 || mode==6)occ_test_result(&f,1,1,576,"cumulative second report");
    if(mode==4 || mode==11)occ_test_result(&f,1,1,0,"reset keeps earlier epoch alive");
    if(mode==10)occ_test_result(&f,1,0,0,"later unsupported draw taints only later prefix");
    occ_test_conditional(&f,0,!known || samples!=0,"completed conditional result");occ_test_drop(&f);
}
static void occ_test_native(unsigned mode){
    occ_fixture f;occ_test_init(&f);occ_test_setup(&f,0);occ_test_reset(&f);
    prog_t native={.serial=130000+mode,.nstage=mode==5?3:2};native.sd[0].data=mode==5?3:4;native.sd[1].data=mode==5?6:5;if(mode==5)native.sd[2].data=1;
    p_bind_program bind={&native,255};OCC_EMIT(&f,OP_BIND_PROGRAM,bind);
    for(unsigned stage=6;stage<=7;stage++){
        uint32_t *cb=(uint32_t*)(f.memory+32768+stage*512),*sb=cb+64;cb[0]=stage;sb[0]=stage+10;
        p_bind_buf uniform={.stage=stage,.addr=(uint64_t)cb,.size=64};OCC_EMIT(&f,OP_BIND_UBO,uniform);
        p_bind_buf storage={.stage=stage,.addr=(uint64_t)sb,.size=64};OCC_EMIT(&f,OP_BIND_SSBO,storage);
    }
    uint64_t arg=(uint64_t)(f.memory+100352);uint32_t *args=(uint32_t*)(uintptr_t)arg;
    args[0]=mode==2?0:mode==3?UINT32_MAX:mode==4?2:1;args[1]=mode==4?UINT32_MAX:0x3f800000u;
    if(mode==0){p_draw_mesh draw={.first=0x3f800000u,.count=1};OCC_EMIT(&f,OP_DRAW_MESH,draw);}
    else{p_draw_mesh_indirect draw={arg};OCC_EMIT(&f,OP_DRAW_MESH_INDIRECT,draw);}
    if(mode==1 || mode==3){p_clear_buf later={.addr=arg,.size=4,.value=mode==1?UINT32_MAX:1};OCC_EMIT(&f,OP_CLEAR_BUF,later);}
    occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    if(mode==6){
        uint32_t *second=(uint32_t*)(uintptr_t)(arg+256);second[0]=0;second[1]=0x3f800000u;
        occ_test_reset(&f);p_draw_mesh_indirect draw={arg+256};OCC_EMIT(&f,OP_DRAW_MESH_INDIRECT,draw);occ_test_report(&f,1,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    }
    occ_test_submit(&f,1);
    uint8_t pixels[32*32*4];NVNcopyRegion region={.width=32,.height=32,.depth=1};mtl_read_texels(&f.color,0,0,&region,pixels,128,sizeof pixels);
    uint64_t green=0;for(unsigned i=0;i<32*32;i++)green+=pixels[4*i]==0 && pixels[4*i+1]==255 && pixels[4*i+2]==0;
    int known=mode!=3 && mode!=4;char label[64];snprintf(label,sizeof label,"native mode %u independent raster coverage",mode);
    occ_test_check(mode==2 || !known?green==0:green>0,label);occ_test_result(&f,0,known,green,"native snapshot count validity");
    if(mode==6){occ_test_result(&f,1,1,0,"batched future draw uses its own reset epoch");occ_test_conditional(&f,1,0,"batched zero query culls only its block");}
    occ_test_conditional(&f,0,!known || green!=0,"native completed conditional");occ_test_drop(&f);
}
typedef struct {VkSemaphore semaphore;PFN_vkSignalSemaphore signal;PFN_vkDestroySemaphore destroy;} occ_test_gate;
static occ_test_gate occ_test_block_queue(void){
    occ_test_gate gate={0};VkSemaphoreTypeCreateInfo type={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,.pNext=&type};VKCHK(vkCreateSemaphore(V.dev,&info,NULL,&gate.semaphore));
    gate.signal=(PFN_vkSignalSemaphore)vkGetDeviceProcAddr(V.dev,"vkSignalSemaphore");gate.destroy=(PFN_vkDestroySemaphore)vkGetDeviceProcAddr(V.dev,"vkDestroySemaphore");if(!gate.signal || !gate.destroy)abort();
    uint64_t value=1;VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo timeline={.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,.waitSemaphoreValueCount=1,.pWaitSemaphoreValues=&value};
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.pNext=&timeline,.waitSemaphoreCount=1,.pWaitSemaphores=&gate.semaphore,.pWaitDstStageMask=&stage};
    extern pthread_mutex_t g_vk_queue_mu;pthread_mutex_lock(&g_vk_queue_mu);VKCHK(vkQueueSubmit(V.q,1,&submit,VK_NULL_HANDLE));pthread_mutex_unlock(&g_vk_queue_mu);return gate;
}
static void occ_test_signal(occ_test_gate *gate){VkSemaphoreSignalInfo info={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO,.semaphore=gate->semaphore,.value=1};VKCHK(gate->signal(V.dev,&info));}
static void occ_test_lifetimes(void){
    occ_fixture f;occ_test_init(&f);occ_test_setup(&f,0);occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);occ_test_submit(&f,1);
    uint64_t *record=(uint64_t*)(uintptr_t)f.reports;record[0]=1;
    uint64_t value=0;occ_test_check(vk_occ_counter_value(f.reports,&value)==0,"CPU rearm invalidates completed sample value");
    occ_test_conditional(&f,0,1,"CPU-rearmed query remains visible");occ_test_drop(&f);

    occ_test_init(&f);occ_test_gate a=occ_test_block_queue();
    f.used=0;occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);uint64_t first=occ_test_submit(&f,0);
    occ_test_gate b=occ_test_block_queue();
    f.used=0;occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);uint64_t second=occ_test_submit(&f,0);
    record=(uint64_t*)(uintptr_t)f.reports;record[0]=0x76543210;
    occ_test_signal(&a);if(!mtl_wait(first,10000000000ull))abort();
    occ_test_check(record[0]==0x76543210,"superseded report cannot overwrite a new incarnation");
    occ_test_signal(&b);if(!mtl_wait(second,10000000000ull))abort();occ_test_result(&f,0,1,0,"latest report publishes after its own completion");
    a.destroy(V.dev,a.semaphore,NULL);b.destroy(V.dev,b.semaphore,NULL);occ_test_drop(&f);

    occ_test_init(&f);a=occ_test_block_queue();f.used=0;occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);first=occ_test_submit(&f,0);
    mtl_sub_begin();mtl_pool_del(f.memory);mtl_pool_add(f.memory,131072);record=(uint64_t*)(uintptr_t)f.reports;record[0]=0x34567890;record[1]=0;
    occ_test_signal(&a);second=mtl_sub_commit();if(!mtl_wait(second,10000000000ull))abort();
    occ_test_check(record[0]==0x34567890 && !vk_occ_counter_tracked(f.reports),"recycled pool rejects stale completion");
    a.destroy(V.dev,a.semaphore,NULL);occ_test_conditional(&f,0,1,"new pool uses its own CPU condition");occ_test_drop(&f);
}
static void occ_test_mixed_reports(void){
    occ_fixture f;occ_test_init(&f);f.used=0;occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);occ_test_submit(&f,1);
    f.used=0;occ_test_report(&f,0,NVN_COUNTER_TYPE_TIMESTAMP);occ_test_submit(&f,1);
    uint64_t value=UINT64_MAX;occ_test_check(vk_occ_counter_value(f.reports,&value)==1 && value==0,"timestamp replaces completed sample incarnation");
    uint64_t *record=(uint64_t*)(uintptr_t)f.reports;record[0]=1;
    occ_test_conditional(&f,0,1,"CPU timestamp condition survives prior sample address use");
    f.used=0;occ_test_reset(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);occ_test_submit(&f,1);
    occ_test_result(&f,0,1,0,"sample replaces timestamp incarnation");occ_test_conditional(&f,0,0,"replacement sample drives conditional");occ_test_drop(&f);
}
static void occ_test_capacity(void){
    occ_fixture f;occ_test_init(&f);mtl_sub_begin();vk_occ_reset();
    for(unsigned i=0;i<8192;i++){uint32_t q=vk_occ_begin(vk_cmd());vk_occ_end(vk_cmd(),q);}
    mtl_sub_counter(f.reports,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    uint32_t q=vk_occ_begin(vk_cmd());vk_occ_end(vk_cmd(),q);mtl_sub_counter(f.reports+32,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();
    occ_test_result(&f,0,1,0,"full query pool preserves earlier report");occ_test_result(&f,1,0,0,"query capacity overflow stays unknown");
    f.used=0;occ_test_reset(&f);occ_test_report(&f,2,NVN_COUNTER_TYPE_SAMPLES_PASSED);occ_test_submit(&f,1);
    occ_test_result(&f,2,1,0,"reset recovers after query capacity overflow");occ_test_drop(&f);
}
static void occ_test_bisection(void){
    occ_fixture f;occ_test_init(&f);occ_test_setup(&f,0);occ_test_reset(&f);occ_test_draw(&f);occ_test_report(&f,0,NVN_COUNTER_TYPE_SAMPLES_PASSED);
    extern int g_bis_on,g_bis_lo,g_bis_hi,g_bis_trace,g_bis_var;
    int saved[]={g_bis_on,g_bis_lo,g_bis_hi,g_bis_trace,g_bis_var};
    g_bis_on=1;g_bis_lo=g_bis_hi=0;occ_test_submit(&f,1);
    // Commit advances the real bisection state machine. Restore its trace and
    // variant as well as the active bit before running unrelated assertions.
    g_bis_on=saved[0];g_bis_lo=saved[1];g_bis_hi=saved[2];g_bis_trace=saved[3];g_bis_var=saved[4];
    occ_test_result(&f,0,0,0,"bisection omission cannot prove occlusion");occ_test_conditional(&f,0,1,"bisection-unknown query remains visible");occ_test_drop(&f);
}
static void occlusion_tests(void){
    setvbuf(stdout,NULL,_IOLBF,0);
    if(!vk_occ_enabled() || !DM_GAME_RENDER_COND){occ_test_check(0,"requires precise occlusion and render_cond profile");return;}
    for(unsigned mode=0;mode<12;mode++)occ_test_case(mode);
    for(unsigned mode=0;mode<7;mode++)occ_test_native(mode);
    occ_test_lifetimes();
    occ_test_mixed_reports();occ_test_capacity();occ_test_bisection();
    occ_fixture f;occ_test_init(&f);uint64_t fence=0;
    for(unsigned i=0;i<40;i++){occ_test_setup(&f,0);occ_test_reset(&f);occ_test_draw(&f);occ_test_report(&f,i,NVN_COUNTER_TYPE_SAMPLES_PASSED);fence=occ_test_submit(&f,0);}
    if(!mtl_wait(fence,10000000000ull))abort();
    for(unsigned i=0;i<40;i++)occ_test_result(&f,i,1,288,"submission-ring result retained");
    occ_test_drop(&f);
}
#undef OCC_EMIT
