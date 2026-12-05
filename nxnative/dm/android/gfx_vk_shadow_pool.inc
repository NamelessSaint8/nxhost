// Compact a complete, immutable range of packed handle candidates. The original
// fragment address arithmetic and texture choice remain on the GPU. No handle
// list is truncated: the fixed descriptor ABI rejects overflow explicitly.
enum { SHADOW_CAP=256 };
typedef struct {
    VkDescriptorImageInfo images[SHADOW_CAP],samplers[SHADOW_CAP];
    VkDescriptorBufferInfo map;
    VkDescriptorImageInfo array_images[SHADOW_CAP];
    uint32_t words[4+4*SHADOW_CAP];
    const vkshader_t *shader;
} shadow_state;
static shadow_state g_shadow[8];
typedef struct {expr_context draw;uint32_t parameter;} shadow_context;
static int shadow_load(void *opaque,uint32_t kind,uint32_t reg,uint32_t extra,uint32_t offset,uint32_t *value){
    shadow_context *c=opaque;if(!kind){*value=c->parameter;return 1;}
    return expr_load(&c->draw,kind,reg,extra,offset,value);
}
static VkSampler shadow_dummy_sampler(void){
    static VkSampler sampler;if(sampler)return sampler;
    VkSamplerCreateInfo ci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter=VK_FILTER_NEAREST,.minFilter=VK_FILTER_NEAREST,.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .compareEnable=VK_TRUE,.compareOp=VK_COMPARE_OP_LESS_OR_EQUAL,.maxLod=0};
    VKCHK(vkCreateSampler(V.dev,&ci,NULL,&sampler));return sampler;
}
static int shadow_add(shadow_state *state,unsigned axis,uint32_t id,unsigned mode){
    if(!id)return 1;
    uint32_t limit=axis?(S.samp_pool?(uint32_t)S.samp_pool->n:4096):(S.tex_pool?(uint32_t)S.tex_pool->n:1048576);
    if(id>=limit)return 1; // invalid NVN handle: the ordinary path binds its dummy
    uint32_t count=state->words[axis];
    for(unsigned i=1;i<=count;i++){
        if(state->words[4+4*i+axis]==id && state->words[4+4*i+axis+2]==mode)return 1;
    }
    VkDescriptorImageInfo info={.imageLayout=VK_IMAGE_LAYOUT_GENERAL};
    if(axis){
        info.sampler=vk_samp_by_id((int)(id+S.samp_base));samp_par parameters;
        if(!info.sampler || !vk_samp_parameters(info.sampler,&parameters))return 1;
        if((parameters.cmp_mode!=0)!=(mode==0 || mode==2))return 1;
    }else{
        const tex_t *texture;const view_t *view;
        if(!vk_tex_by_id((int)(id+S.tex_base),&view,&texture) || !texture)return 1;
        const vkfmt_t *format=vk_fmt(view && view->set_format?view->format:texture->d.format);
        unsigned target=view && view->set_target?view->target:texture->d.target;
        const unsigned expected=mode==3?NVN_TEXTURE_TARGET_2D_ARRAY:NVN_TEXTURE_TARGET_2D;
        if(!format || texture->d.samples>1 || target!=expected)return 1;
        if(mode==1 || mode==3){
            if(format->depth || format->stencil || format->is_int)return 1;
        }else if(!format->depth)return 1;
        // View creation can reuse the lookup's TLS copy. Retain it by value.
        tex_t saved=*texture;view_t saved_view;if(view)saved_view=*view;
        vkimg_t *image=NULL;info.imageView=vk_tex_view(&saved,view?&saved_view:NULL,1,mode==3,0,&image);
        if(!info.imageView || !image)return 0;
        vk_tex_note_use(image);vk_texdump_note(image);
    }
    // Slot zero handles missing depth/samplers. The typed ABI also
    // reserves its last slot for the ordinary non-comparison dummy sampler.
    unsigned slot_limit=SHADOW_CAP-(mode!=0);
    if(count+1==slot_limit){VKRED_ONCE(117,"compact shadow pool exceeds its descriptor capacity; draw remains unsupported");return 0;}
    state->words[axis]=++count;
    state->words[4+4*count+axis]=id;
    state->words[4+4*count+axis+2]=mode;
    if(axis)state->samplers[count]=info;
    else if(mode==3)state->array_images[count]=info;
    else state->images[count]=info;
    return 1;
}
#include "gfx_vk_shadow_distinct.inc"
// DM_VK_SHADOW_SNAPSHOT (start-up): how the handle words are read. cpu (default): from memory when vk_pool_cpu_exact says that is what the GPU
// would read now, else a GPU copy. gpu: always the GPU copy, which ends the pass and waits for the GPU (OoT's forest walk: 13.5 fps against
// 17.8 with the CPU read, private trial 2026-11-22). audit: both, with a [RED] line for any difference
enum { SNAPSHOT_CPU, SNAPSHOT_GPU, SNAPSHOT_AUDIT, SNAPSHOT_CPU_MAX = 8 << 20 };
// The last CPU read of each register and the distinct-word count worked out from it (g_shadow_kept, 0: none). OoT's forest reads the same ~7 MB
// about 9 times a frame: while memory still holds those words (memcmp) the read and the scan are not repeated
static uint32_t *g_shadow_host[16];static size_t g_shadow_host_bytes[16],g_shadow_kept[16];
static const uint32_t *shadow_snapshot(vkpool_t *pool,unsigned reg,VkDeviceSize from,VkDeviceSize bytes){
    static int mode=-1;static size_t capacity[16];static uint64_t reads,cpu,same,differ;
    if(mode<0){const char *e=getenv("DM_VK_SHADOW_SNAPSHOT");mode=e && !strcmp(e,"gpu")?SNAPSHOT_GPU:e && !strcmp(e,"audit")?SNAPSHOT_AUDIT:SNAPSHOT_CPU;}
    const uint64_t addr=pool->lo+from;const uint32_t *sample=NULL;
    if(mode!=SNAPSHOT_GPU && bytes<=SNAPSHOT_CPU_MAX && vk_pool_cpu_exact(pool,addr,bytes)){
        uint32_t *h=g_shadow_host[reg];
        if(h && g_shadow_host_bytes[reg]==bytes && vk_ubd_plain(addr,bytes) && !memcmp((const void *)(uintptr_t)addr,h,bytes)){sample=h;same++;}
        else{
            g_shadow_kept[reg]=0;g_shadow_host_bytes[reg]=0;
            if(capacity[reg]<bytes){uint32_t *grown=realloc(h,bytes);if(grown){g_shadow_host[reg]=h=grown;capacity[reg]=bytes;}}
            if(capacity[reg]>=bytes){vk_ubd_read(addr,bytes,(uint8_t *)h);g_shadow_host_bytes[reg]=bytes;sample=h;}
        }
        cpu+=sample!=NULL;
    }
    if(++reads<=2 || !(reads%4096))VKLOG("shadow snapshot: %llu reads, %llu from memory (%llu unchanged), %llu differing (mode %d)",(unsigned long long)reads,(unsigned long long)cpu,(unsigned long long)same,(unsigned long long)differ,mode);
    if(sample && mode==SNAPSHOT_CPU)return sample;
    VkBuffer buffer,target=vk_pool_buffer(pool);VkDeviceSize offset;
    vk_end_pass_land();const uint32_t *mapped=vk_scratch(bytes,4,&buffer,&offset);
    VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);VkBufferCopy copy={from,offset,bytes};
    vkCmdCopyBuffer(cb,target,buffer,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();
    if(sample && memcmp(sample,mapped,bytes)){size_t w=0;while(sample[w]==mapped[w])w++;differ++;
        VKLOG("[RED] shadow snapshot: the CPU read of %#llx +%llu differs from the GPU copy at word %zu (%08x, GPU %08x)",(unsigned long long)addr,(unsigned long long)bytes,w,sample[w],mapped[w]);}
    return mapped;
}
static uint32_t g_shadow_words[16][SHADOW_DISTINCT];
static int shadow_pool_prepare(int stage,const vkshader_t *shader,vkshader_t *const active[], int stage_count){
    if(!shader || !shader->shadow_map)return 1;
    if(!V.has_shadow_pool || stage!=1)return 0;
    // A vertex stage writing shared storage could change a handle after this
    // snapshot but before the fragment runs. Do not claim support for that case.
    for(int st=0;st<stage_count;st++)if(st!=1 && active[st]){
        const vkshader_t *other=active[st];if(other->raw_writer || other->xfb)return 0;
        for(int b=0;b<other->nbind;b++)if(other->b[b].flags&4)return 0;
    }
    shadow_state *state=&g_shadow[stage];memset(state,0,sizeof *state);state->shader=shader;
    VkSampler dummy=shadow_dummy_sampler();
    for(unsigned i=0;i<SHADOW_CAP;i++){
        state->images[i]=(VkDescriptorImageInfo){.imageLayout=VK_IMAGE_LAYOUT_GENERAL}; // enabled nullDescriptor
        state->samplers[i]=(VkDescriptorImageInfo){.sampler=dummy};
    }
    const uint8_t *at=shader->shadow_map,*end=at+shader->shadow_bytes;uint32_t header[4];memcpy(header,at,16);at+=16;
    if(header[0]!=0x31485350u || header[1]!=SHADOW_CAP || !header[2] || (header[3]!=0 && header[3]!=1 && header[3]!=5))return 0;
    const int typed=header[3]&1, arrays=header[3]&4;
    if(arrays)for(unsigned i=0;i<SHADOW_CAP;i++)
        state->array_images[i]=(VkDescriptorImageInfo){.imageLayout=VK_IMAGE_LAYOUT_GENERAL};
    if(typed)state->samplers[SHADOW_CAP-1]=(VkDescriptorImageInfo){.sampler=vk_dummy_sampler()};
    const uint32_t *snapshot[16]={0};size_t sizes[16]={0},distinct[16]={0};uint32_t zero=0;   // distinct: 0 not built, SIZE_MAX too many
    shadow_context context={.draw={.stage=stage,.driver_bank=-1}};
    for(unsigned record=0;record<header[2];record++){
        uint32_t source[4];if((size_t)(end-at)<16)return 0;memcpy(source,at,16);at+=16;
        unsigned mode=source[2];
        if(source[3]>(size_t)(end-at) || source[3]<16 || (source[0]!=0 && source[0]!=RK_SBUF) || source[1]>=16)return 0;
        if(typed?(mode<1 || mode>(arrays?3u:2u)):mode!=0)return 0;
        const uint32_t *data=&zero;size_t words=1;
        if(source[0]==RK_SBUF){
            unsigned reg=source[1];
            if(!snapshot[reg]){
                p_bind_buf bound=S.ssbo[stage][reg];vkpool_t *pool=bound.addr?vk_pool_of(bound.addr,1):NULL;
                if(!pool){snapshot[reg]=&zero;sizes[reg]=1;}
                else{
                    VkDeviceSize from=bound.addr-pool->lo,bytes=bound.size;
                    if(!bytes || bytes>pool->hi-bound.addr)bytes=pool->hi-bound.addr;
                    VkDeviceSize prefix=from%SB_ALIGN;from-=prefix;bytes=(bytes+prefix)&~3ull;
                    if(!bytes || bytes>V.props.limits.maxStorageBufferRange)return 0;
                    snapshot[reg]=shadow_snapshot(pool,reg,from,bytes);sizes[reg]=(size_t)(bytes/4);
                }
            }
            data=snapshot[reg];words=sizes[reg];
        }
        // Robust out-of-range shader reads can produce zero even when every
        // in-range word is nonzero. Include that result in the proven union.
        const uint32_t *list=NULL;size_t count=words+1;
        if(source[0]==RK_SBUF && shadow_parameter_only(at,source[3])){
            unsigned reg=source[1];
            if(!distinct[reg] && data==g_shadow_host[reg] && g_shadow_kept[reg])distinct[reg]=g_shadow_kept[reg];   // the same words as last time
            if(!distinct[reg]){distinct[reg]=shadow_distinct(data,words,g_shadow_words[reg]);g_shadow_kept[reg]=data==g_shadow_host[reg]?distinct[reg]:0;}
            if(distinct[reg]!=SIZE_MAX){list=g_shadow_words[reg];count=distinct[reg];}
        }
        for(size_t i=0;i<count;i++){
            uint32_t texture,sampler;context.parameter=list?list[i]:i<words?data[i]:0;
            if(!tex_expr_eval(at,source[3],shadow_load,&context,&texture,&sampler))return 0;
            if(!shadow_add(state,0,texture,mode) || !shadow_add(state,1,sampler,mode))return 0;
        }
        at+=source[3];
    }
    if(at!=end)return 0;
    if(typed){
        static unsigned reports;
        if(!reports || reports%300==0)
            VKLOG("typed texture pool shader=%016llx draws=%u color_or_depth=%u samplers=%u complete_sources=%u",
                  (unsigned long long)shader->key,reports+1,state->words[0],state->words[1],header[2]);
        reports++;
    }
    VkBuffer buffer;VkDeviceSize offset,alignment=V.props.limits.minUniformBufferOffsetAlignment;if(alignment<16)alignment=16;
    void *mapped=vk_scratch(sizeof state->words,alignment,&buffer,&offset);
    memcpy(mapped,state->words,sizeof state->words);state->map=(VkDescriptorBufferInfo){buffer,offset,sizeof state->words};
    const char *trace=getenv("DM_VK_SHADOW_POOL_TRACE");static unsigned printed;
    if(trace && atoi(trace) && printed++<16)VKLOG("compact shadow pool: shader=%016llx textures=%u samplers=%u sources=%u",(unsigned long long)shader->key,state->words[0],state->words[1],header[2]);
    return 1;
}
