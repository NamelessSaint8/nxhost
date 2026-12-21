#include "gfx_vk_texture_expr_eval.inc"
static uint64_t g_expr_handles[8][96],g_expr_evaluations,g_expr_loads,g_expr_waits;
typedef struct {int stage,driver_bank;uint8_t driver[0x1000];} expr_context;
static int expr_word_at(uint64_t address,uint32_t *value) {
    if(!address || !vk_pool_of(address,4))return 0;
    g_expr_loads++;
    if(vk_gpu_pending(address,4)){
        // Correct ordered fallback for GPU-produced material data. Most
        // material handles are CPU-authored and take the shadow-aware read.
        vk_end_pass_land();VkBuffer source,target;VkDeviceSize from,to;
        if(!vk_buf_at(address,4,&source,&from))return 0;
        const void *mapped=vk_scratch(4,4,&target,&to);VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);VkBufferCopy copy={from,to,4};vkCmdCopyBuffer(cb,source,target,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();memcpy(value,mapped,4);g_expr_waits++;
    }else{rw_note(4,0,16,address,4);vk_ubd_read(address,4,(uint8_t*)value);}   // DM_VK_X_RACEWATCH=2 watches the word (gfx_vk_racewatch.inc)
    return 1;
}
static int expr_load(void *opaque,uint32_t kind,uint32_t reg,uint32_t extra,uint32_t offset,uint32_t *value) {
    expr_context *c=opaque;int st=c->stage;
    if(kind==RK_DRV){if(reg!=0 && reg!=2 && ((unsigned)reg - DMSH_PUSH_BANK >= DMSH_PUSH_BANKS))return 0;if(offset>sizeof c->driver-4)return 0;
        if(c->driver_bank!=(int)reg){drv_segment(st,(int)reg,c->driver);c->driver_bank=(int)reg;}memcpy(value,c->driver+offset,4);return 1;}
    if(reg>=16)return 0;
    if(kind==RK_CBUF){p_bind_buf u=S.ubo[st][reg];if(!u.addr || (uint64_t)offset+4>(u.size?u.size:4) || !vk_pool_of(u.addr+offset,4)){*value=0;return 1;}return expr_word_at(u.addr+offset,value);}
    p_bind_buf b={0};
    if(kind==RK_SBUF)b=S.ssbo[st][reg];else if(kind==RK_UBO_PTR)b=S.ubo[st][reg];
    else if(kind==RK_SBUF_UBO){uint32_t lo,hi;if(extra>UINT32_MAX-4 || !expr_load(c,RK_CBUF,reg,0,extra,&lo) || !expr_load(c,RK_CBUF,reg,0,extra+4,&hi))return 0;b.addr=(uint64_t)lo|(uint64_t)hi<<32;}
    else return 0;
    vkpool_t *pool=b.addr?vk_pool_of(b.addr,1):NULL;
    if(!pool){if(offset>65532)return 0;*value=0;return 1;} // replay binds the same zero buffer for an absent source
    uint64_t alignment=b.addr%SB_ALIGN,base=b.addr-alignment,range=pool->hi-base;
    if(b.size && b.size+alignment<range)range=b.size+alignment;
    if((uint64_t)offset+4>range)return 0;
    if(base>UINT64_MAX-offset)return 0;return expr_word_at(base+offset,value);
}
static int texture_expr_prepare(int st,vkshader_t *shader) {
    if(!shader || !shader->expressions)return 1;
    expr_context context={.stage=st,.driver_bank=-1};
    for(int i=0;i<shader->nbind;i++)if(shader->b[i].kind==RK_TEX_EXPR && (shader->b[i].flags&16)){vk_atlas_require();break;}
    for(int i=0;i<shader->nbind && i<96;i++)if(shader->b[i].kind==RK_TEX_EXPR){
        const dmsv_bind *b=&shader->b[i];uint32_t texture,sampler;
        if(!tex_expr_eval(shader->expressions+b->off,(size_t)b->samp_arg,expr_load,&context,&texture,&sampler)){
            VKRED_ONCE(109,"texture handle expression failed: shader %016llx binding %u",(unsigned long long)shader->key,b->binding);return 0;}
        g_expr_evaluations++;
        uint32_t tn=S.tex_pool?(uint32_t)S.tex_pool->n:1048576,sn=S.samp_pool?(uint32_t)S.samp_pool->n:4096;
        uint64_t tid=texture && texture<tn?(uint64_t)texture+S.tex_base:0,sid=sampler && sampler<sn?(uint64_t)sampler+S.samp_base:0;
        g_expr_handles[st][i]=tid|(sid<<20);
        const char *trace=getenv("DM_VK_TEX_EXPR_TRACE"),*after=trace?strchr(trace,'#'):NULL;static unsigned printed;
        if(trace && strtoull(trace,NULL,16)==shader->key && (!after || g_tex_frame>=strtoull(after+1,NULL,10)) && printed++<12)
            VKLOG("texture expression: shader=%016llx stage=%d binding=%u texture=%u sampler=%u global=%#llx",(unsigned long long)shader->key,st,b->binding,texture,sampler,(unsigned long long)g_expr_handles[st][i]);
    }
    return 1;
}
void vk_texture_expr_report(void) {
    const char *e=getenv("DM_VK_TEX_EXPR_METRICS");if(!e || !atoi(e))return;
    VKLOG("texture expressions: evaluations=%llu buffer_reads=%llu GPU_input_waits=%llu",(unsigned long long)g_expr_evaluations,(unsigned long long)g_expr_loads,(unsigned long long)g_expr_waits);
    g_expr_evaluations=g_expr_loads=g_expr_waits=0;
}
