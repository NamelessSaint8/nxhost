// Opt-in, bounded compute capture. Raw GPU copies preserve packed texel
// bits; no colour conversion or substitution. Included by gfx_vk_exec.c.
// DM_VK_CAPTURE_CS=<key>#<minimum-present>, once per request, under DM_ROOT.
// DM_VK_CAPTURE_FRAME=N captures each dispatch of one frame. FRAME_KEY limits
// that frame to one shader. POOLS=1 adds v2 full pools and descriptor aliases;
// POOL_ADDRS supplies extra indirect destinations. POOLS=slices captures v3
// descriptor ranges and explicit POOL_SLICES=address+byte_count ranges.
// POOL_LAYOUT=offset+size,... matches a relative layout in the current raw table.
// All versions deliberately refuse arrays, mip chains, compressed/depth images,
// atlas bindings and indirect dispatches rather than writing an incomplete replay.
enum { CSC_SLICES = 32, CSC_WHOLE_POOLS = 16, CSC_MIB = 1024 * 1024 };
typedef struct {
    vkpool_t *pool;
    VkDeviceSize begin, end;
    VkDeviceSize offset;
    void *data;
    int output;
} cscap_span;
static struct {
    FILE *file; char base[1024]; unsigned n, version, npool;
    int map_binding;
    cscap_span pools[CSC_SLICES];
    struct {
        unsigned binding, type, image, bytes_per_pixel;
        VkDescriptorBufferInfo buffer;
        vkimg_t *im; VkImageViewCreateInfo view;
        VkDeviceSize size, offset; VkBuffer staging; void *data;
    } item[32];
} g_cscap;
static void cscap_write(const char *suffix, const void *data, size_t size) {
    char path[1200]; snprintf(path,sizeof path,"%s.%s",g_cscap.base,suffix);
    FILE *f=fopen(path,"wb"); if(!f)die("[RED] compute capture cannot write %s",path);
    if(fwrite(data,1,size,f)!=size)die("[RED] short compute capture write: %s",path);
    if(fclose(f))die("[RED] compute capture close failed: %s",path);
}
static int cscap_begin(const vkshader_t *cs, const p_dispatch *d) {
    const char *e=getenv("DM_VK_CAPTURE_CS"); static char done[128];
    const char *frame=getenv("DM_VK_CAPTURE_FRAME");int all=frame&&*frame;static unsigned sequence;
    uint64_t key=cs->key,present=0;
    if(all){
        char *end;present=strtoull(frame,&end,10);
        if(end==frame || *end || present!=g_tex_frame)return 0;
        const char *filter=getenv("DM_VK_CAPTURE_FRAME_KEY");
        if(filter && *filter){
            key=strtoull(filter,&end,16);
            if(end==filter || *end || key!=cs->key)return 0;
        }
    }
    else{
        if(!e || !*e || !strcmp(e,done))return 0;
        char *end;key=strtoull(e,&end,16);
        if(end==e)return 0;
        if(*end=='#'){char *last;present=strtoull(end+1,&last,10);if(last==end+1 || *last)return 0;}
        else if(*end)return 0;
    }
    if(key!=cs->key || g_tex_frame<present)return 0;
    if((!all&&strlen(e)>=sizeof done) || d->ind || cs->atlas_specs)die("[RED] unsupported compute capture request");
    const char *root=getenv("DM_ROOT");if(!root)die("[RED] compute capture needs DM_ROOT");
    memset(&g_cscap,0,sizeof g_cscap);if(!all)snprintf(done,sizeof done,"%s",e);
    snprintf(g_cscap.base,sizeof g_cscap.base,"%s/capture_%016llx_%llu",root,(unsigned long long)key,(unsigned long long)g_tex_frame);
    if(all){size_t len=strlen(g_cscap.base);snprintf(g_cscap.base+len,sizeof g_cscap.base-len,"_%u",sequence++);}
    const char *pools=getenv("DM_VK_CAPTURE_POOLS");
    g_cscap.version=pools && !strcmp(pools,"slices")?3:pools && atoi(pools)?2:1;
    char path[1100];
    snprintf(path,sizeof path,"%s.tsv",g_cscap.base);
    if(g_cscap.version==3){
        // An interrupted retry must not publish new bytes under an old manifest.
        if(unlink(path) && errno!=ENOENT)die("[RED] cannot replace compute slice manifest");
        snprintf(path,sizeof path,"%s.tsv.tmp",g_cscap.base);
    }
    g_cscap.file=fopen(path,"w");
    if(!g_cscap.file)die("[RED] cannot create compute capture manifest");
    fprintf(g_cscap.file,"capture %u\ndispatch %016llx %u %u %u\n",g_cscap.version,(unsigned long long)key,d->x,d->y,d->z);
    g_cscap.map_binding=-1;
    for(int i=0;i<cs->nbind;i++)if(cs->b[i].kind==RK_GMEM_MAP || cs->b[i].kind==RK_GMEM_LOG){
        if(cs->b[i].kind==RK_GMEM_MAP)g_cscap.map_binding=cs->b[i].binding;
        fprintf(g_cscap.file,"global_memory %u %s\n",cs->b[i].binding,cs->b[i].kind==RK_GMEM_MAP?"map":"log"); // old replay tools reject unrelocated device pointers
    }
    cscap_write("push.bin",S.push[1],DMSH_PUSH_SIZE);
    VKLOG("compute capture begin: %s",g_cscap.base);return 1;
}
static void cscap_buffer(unsigned binding, unsigned type, const VkDescriptorBufferInfo *info) {
    if(!g_cscap.file)return;
    if(g_cscap.n==32 || !info->range || info->range>64*1024*1024 || info->range%4)die("[RED] unsupported compute capture buffer");
    unsigned i=g_cscap.n++;g_cscap.item[i].binding=binding;g_cscap.item[i].type=type;g_cscap.item[i].buffer=*info;g_cscap.item[i].size=info->range;
    fprintf(g_cscap.file,"buffer %u %u %llu\n",binding,type,(unsigned long long)info->range);
}
static void cscap_cpu(unsigned binding, uint64_t address, uint64_t size) {
    if(!g_cscap.file || !address || !size || size>64*1024*1024)return;
    char suffix[64];snprintf(suffix,sizeof suffix,"b%u.cpu.bin",binding);cscap_write(suffix,(const void *)(uintptr_t)address,(size_t)size);
}
static void cscap_image(const dmsv_bind *b, vkimg_t *im, VkImageView view, VkSampler sampler, int storage) {
    if(!g_cscap.file)return;
    if(g_cscap.n==32 || b->count!=1 || !im || im->samples!=1 || im->layers!=1 || im->d!=1 || im->levels!=1 || im->aspect!=VK_IMAGE_ASPECT_COLOR_BIT)
        die("[RED] unsupported compute capture image shape");
    unsigned i=g_cscap.n++;typeof(g_cscap.item[0]) *x=&g_cscap.item[i];
    if(!vk_tex_view_description(im,view,&x->view) || x->view.viewType!=VK_IMAGE_VIEW_TYPE_2D || x->view.subresourceRange.baseMipLevel || x->view.subresourceRange.baseArrayLayer)
        die("[RED] unsupported compute capture view");
    const vkfmt_t *f=vk_fmt(im->nvn_format);
    if(!f || f->compressed || f->vk!=im->fmt || !f->bpb)die("[RED] unsupported compute capture texel encoding");
    x->binding=b->binding;x->image=1;x->im=im;x->bytes_per_pixel=f->bpb;x->size=(uint64_t)im->w*im->h*f->bpb;
    x->type=storage?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    if(x->size>64*1024*1024)die("[RED] compute capture image exceeds limit");
    VkComponentMapping s=x->view.components;
    fprintf(g_cscap.file,"image %u %u %u %u %u %u %u %u %u %u %u\n",b->binding,x->type,im->w,im->h,im->fmt,x->view.format,f->bpb,s.r,s.g,s.b,s.a);
    if(!storage){samp_par p;if(!vk_samp_parameters(sampler,&p))die("[RED] compute capture sampler unknown");
        char suffix[64];snprintf(suffix,sizeof suffix,"b%u.sampler.bin",b->binding);cscap_write(suffix,&p,sizeof p);}
}
static void cscap_add_span(vkpool_t *pool, VkDeviceSize begin, VkDeviceSize length, int output){
    if(!pool)die("[RED] raw capture references an unregistered pool");
    VkDeviceSize capacity=pool->hi-pool->lo;
    if(!length || begin>capacity || length>capacity-begin)
        die("[RED] raw capture slice exceeds its registered pool");
    VkDeviceSize end=begin+length;
    if(g_cscap.version==3){
        // Keep descriptor offsets aligned after rebasing them to the slice.
        VkDeviceSize align=4096;
        if(V.props.limits.minUniformBufferOffsetAlignment>align)align=V.props.limits.minUniformBufferOffsetAlignment;
        if(V.props.limits.minStorageBufferOffsetAlignment>align)align=V.props.limits.minStorageBufferOffsetAlignment;
        begin &= ~(align-1);
        VkDeviceSize pad=(0-end)&(align-1);
        end += pad>capacity-end?capacity-end:pad;
    }
    if((begin|end)&3)die("[RED] raw capture requires word-aligned pool bounds");
    for(unsigned i=0;i<g_cscap.npool;){
        cscap_span *span=&g_cscap.pools[i];
        if(span->pool!=pool || span->end<begin || end<span->begin){i++;continue;}
        if(g_cscap.version==2)return;
        if(span->begin<begin)begin=span->begin;
        if(span->end>end)end=span->end;
        output|=span->output;
        memmove(span,span+1,(--g_cscap.npool-i)*sizeof *span);
    }
    unsigned limit=g_cscap.version==2?CSC_WHOLE_POOLS:CSC_SLICES;
    if(g_cscap.npool==limit)die("[RED] raw capture exceeds the %u span limit",limit);
    vk_pool_buffer(pool);
    g_cscap.pools[g_cscap.npool++]=(cscap_span){.pool=pool,.begin=begin,.end=end,.output=output};
}
static void cscap_add_pool(vkpool_t *pool){
    if(!pool)die("[RED] raw capture references an unregistered pool");
    cscap_add_span(pool,0,pool->hi-pool->lo,1);
}
static void cscap_explicit_slices(void){
    const char *cursor=getenv("DM_VK_CAPTURE_POOL_SLICES");
    while(cursor && *cursor){
        char *end;uint64_t address=strtoull(cursor,&end,0);
        if(end==cursor || *end!='+')die("[RED] raw capture slices require address+byte_count");
        cursor=end+1;uint64_t bytes=strtoull(cursor,&end,0);
        if(end==cursor || (*end && (*end!=',' || !end[1])))die("[RED] invalid raw capture slice size");
        vkpool_t *pool=vk_pool_of(address,bytes);
        if(!pool)die("[RED] raw capture slice lies outside a registered pool");
        cscap_add_span(pool,address-pool->lo,bytes,1);
        cursor=*end?end+1:NULL;
    }
}
static unsigned cscap_find_table_start(const uint64_t (*table)[4], unsigned count, uint64_t address){
    unsigned low=1,high=count;
    while(low<high){
        unsigned mid=low+(high-low)/2;
        if(table[mid][0]<address)low=mid+1;
        else high=mid;
    }
    return low;
}
static void cscap_table_layout(void){
    const char *cursor=getenv("DM_VK_CAPTURE_POOL_LAYOUT");
    if(!cursor || !*cursor)return;
    const VkDescriptorBufferInfo *buffer=NULL;
    for(unsigned i=0;i<g_cscap.n;i++)
        if(!g_cscap.item[i].image && (int)g_cscap.item[i].binding==g_cscap.map_binding)
            buffer=&g_cscap.item[i].buffer;
    if(!buffer || (buffer->range!=4096*32 && buffer->range!=8192*32))
        die("[RED] raw capture layout requires a raw address table");
    const uint64_t (*table)[4]=vk_scratch_read(buffer->buffer,buffer->offset,buffer->range);
    if(!table)die("[RED] raw capture address table is not in submission scratch");
    struct {uint64_t offset,bytes;} shape[CSC_SLICES];
    unsigned n=0;
    uint64_t previous_end=0;
    while(cursor && *cursor){
        char *end;uint64_t offset=strtoull(cursor,&end,0);
        if(end==cursor || *end!='+' || n==CSC_SLICES || (!n && offset))
            die("[RED] raw capture layout requires offset+size beginning at offset zero");
        cursor=end+1;uint64_t bytes=strtoull(cursor,&end,0);
        if(end==cursor || !bytes || offset<previous_end || bytes>UINT64_MAX-offset ||
           (*end && (*end!=',' || !end[1])))die("[RED] invalid raw capture layout range");
        shape[n++]=(typeof(shape[0])){offset,bytes};
        previous_end=offset+bytes;
        cursor=*end?end+1:NULL;
    }
    unsigned entries=(unsigned)(buffer->range/32),match=0;
    for(unsigned i=1;i<entries && table[i][0]!=UINT64_MAX;i++){
        uint64_t start=table[i][0];
        if(table[i][1]-start!=shape[0].bytes || previous_end>UINT64_MAX-start)continue;
        unsigned j=1;
        for(;j<n;j++){
            uint64_t lo=start+shape[j].offset;
            unsigned at=cscap_find_table_start(table,entries,lo);
            if(at==entries || table[at][0]!=lo || table[at][1]-lo!=shape[j].bytes)break;
        }
        if(j!=n)continue;
        if(match)die("[RED] raw capture layout matches more than one origin");
        match=i;
    }
    if(!match)die("[RED] raw capture layout does not match the live address table");
    for(unsigned i=0;i<n;i++){
        uint64_t lo=table[match][0]+shape[i].offset;
        vkpool_t *pool=vk_pool_of(lo,shape[i].bytes);
        if(!pool || pool->lo!=lo || pool->hi-lo!=shape[i].bytes)
            die("[RED] raw capture layout does not match its registered pool");
        cscap_add_span(pool,0,shape[i].bytes,1);
    }
}
static void cscap_prepare_pools(void){
    if(g_cscap.version==1)return;
    if(g_cscap.version==2){
        // Raw stores can target slots without an explicit storage descriptor.
        for(int i=0;i<16;i++)if(S.ssbo[5][i].addr)cscap_add_pool(vk_pool_of(S.ssbo[5][i].addr,1));
    }else{
        cscap_explicit_slices();
        cscap_table_layout();
    }
    for(unsigned i=0;i<g_cscap.n;i++)if(!g_cscap.item[i].image){
        const VkDescriptorBufferInfo *buffer=&g_cscap.item[i].buffer;
        vkpool_t *pool=vk_pool_of_buffer(buffer->buffer);
        if(pool){
            if(g_cscap.version==2)cscap_add_pool(pool);
            else cscap_add_span(pool,buffer->offset,buffer->range,
                                g_cscap.item[i].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        }else if(g_cscap.version==3){
            for(unsigned j=0;j<i;j++){
                const VkDescriptorBufferInfo *other=&g_cscap.item[j].buffer;
                if(!g_cscap.item[j].image && other->buffer==buffer->buffer &&
                   (g_cscap.item[i].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                    g_cscap.item[j].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) &&
                   buffer->offset<other->offset+other->range &&
                   other->offset<buffer->offset+buffer->range)
                    die("[RED] overlapping writable scratch descriptors are unsupported in raw slice capture");
            }
        }
    }
    if(g_cscap.version==2){
        const char *extra=getenv("DM_VK_CAPTURE_POOL_ADDRS");
        while(extra && *extra){char *end;uint64_t address=strtoull(extra,&end,16);if(end==extra)die("[RED] invalid extra raw capture pool address");cscap_add_pool(vk_pool_of(address,1));if(!*end)break;if(*end!=',')die("[RED] invalid extra raw capture pool separator");extra=end+1;}
    }
    uint64_t total=0;
    for(unsigned j=0;j<g_cscap.npool;j++){
        const cscap_span *span=&g_cscap.pools[j];
        uint64_t bytes=span->end-span->begin;
        total+=bytes;
        if(bytes>64*CSC_MIB || total>256*CSC_MIB)
            die("[RED] raw capture exceeds byte limits (span %.2f MiB, total %.2f MiB)",(double)bytes/CSC_MIB,(double)total/CSC_MIB);
        fprintf(g_cscap.file,"pool %u %llu %llu%s\n",j,(unsigned long long)(span->pool->lo+span->begin),
                (unsigned long long)bytes,span->output?"":" input");
    }
    for(unsigned i=0;i<g_cscap.n;i++)if(!g_cscap.item[i].image){
        const VkDescriptorBufferInfo *buffer=&g_cscap.item[i].buffer;
        for(unsigned j=0;j<g_cscap.npool;j++){
            const cscap_span *span=&g_cscap.pools[j];
            if(buffer->buffer==span->pool->buf && buffer->offset>=span->begin &&
               buffer->offset<=span->end && buffer->range<=span->end-buffer->offset)
                fprintf(g_cscap.file,"alias %u %u %llu\n",g_cscap.item[i].binding,j,(unsigned long long)(buffer->offset-span->begin));
        }
    }
}
static void cscap_copy(int after) {
    VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);
    for(unsigned i=0;i<g_cscap.npool;i++){
        cscap_span *p=&g_cscap.pools[i];VkDeviceSize bytes=p->end-p->begin;VkBuffer staging;
        if(after && !p->output)continue;
        p->data=vk_scratch(bytes,16,&staging,&p->offset);
        VkBufferCopy copy={p->begin,p->offset,bytes};vkCmdCopyBuffer(cb,p->pool->buf,staging,1,&copy);
    }
    for(unsigned i=0;i<g_cscap.n;i++){
        typeof(g_cscap.item[0]) *x=&g_cscap.item[i];
        if(after && x->type!=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && x->type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)continue;
        x->data=vk_scratch(x->size,16,&x->staging,&x->offset);
        if(x->image){VkBufferImageCopy copy={.bufferOffset=x->offset,.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={x->im->w,x->im->h,1}};
            vkCmdCopyImageToBuffer(cb,x->im->img,VK_IMAGE_LAYOUT_GENERAL,x->staging,1,&copy);
        }else{VkBufferCopy copy={x->buffer.offset,x->offset,x->size};vkCmdCopyBuffer(cb,x->buffer.buffer,x->staging,1,&copy);}
    }
    vk_img_barrier_all(cb);vk_cmd_sync_host();
    for(unsigned i=0;i<g_cscap.npool;i++){
        if(after && !g_cscap.pools[i].output)continue;
        char suffix[64];snprintf(suffix,sizeof suffix,"p%u.%s.bin",i,after?"after":"before");
        cscap_write(suffix,g_cscap.pools[i].data,(size_t)(g_cscap.pools[i].end-g_cscap.pools[i].begin));
    }
    for(unsigned i=0;i<g_cscap.n;i++){
        typeof(g_cscap.item[0]) *x=&g_cscap.item[i];
        if(after && x->type!=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && x->type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)continue;
        char suffix[64];snprintf(suffix,sizeof suffix,"b%u.%s.bin",x->binding,after?"after":"before");cscap_write(suffix,x->data,(size_t)x->size);
    }
    if(after){
        if(fclose(g_cscap.file))die("[RED] compute capture manifest close failed");
        g_cscap.file=NULL;
        if(g_cscap.version==3){
            char staging[1100],manifest[1100];
            snprintf(staging,sizeof staging,"%s.tsv.tmp",g_cscap.base);
            snprintf(manifest,sizeof manifest,"%s.tsv",g_cscap.base);
            if(rename(staging,manifest))die("[RED] cannot publish compute slice manifest");
        }
        VKLOG("compute capture complete: %s",g_cscap.base);
    }
}
