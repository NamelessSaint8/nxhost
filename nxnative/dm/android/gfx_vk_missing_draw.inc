// Bounded opt-in diagnosis of draws skipped before descriptor/pipeline setup.
// Capture explicitly synchronizes GPU-visible inputs; exclude it from timings.
#include <sys/stat.h>
static uint64_t g_material_indirect_args;
static void material_draw_debug(int mesh,int missing) {
    if(!g_x_draw_debug)return;   // x_read: none of its switches is set
    const char *trace=missing?getenv("DM_VK_MISSING_DRAWS"):NULL,*capture=getenv(missing?"DM_VK_CAPTURE_MISSING":"DM_VK_CAPTURE_DRAW");
    if(!trace && !capture)return;
    uint64_t after=trace?strtoull(trace,NULL,10):0;
    const char *frame=capture?strchr(capture,'#'):NULL;if(frame)after=strtoull(frame+1,NULL,10);
    if(g_tex_frame<after)return;
    unsigned stages[3]={mesh?7u:0u,1,mesh?6u:2u};
    uint64_t keys[3]={S.declared_sh[stages[0]],S.declared_sh[1],S.declared_sh[stages[2]]};
    uint64_t wanted=0;
    for(const char *p=capture;p && *p && *p!='#';){
        char *end;uint64_t key=strtoull(p,&end,16);if(end==p)break;
        if(key && (key==keys[0] || key==keys[1] || key==keys[2])){wanted=key;break;}
        if(*end!=',')break;p=end+1;
    }
    static uint64_t captured[2][4];static unsigned ncaptured[2];
    unsigned ci=!!missing;
    for(unsigned i=0;i<ncaptured[ci];i++)if(captured[ci][i]==wanted)return;
    if(!missing && (!wanted || ncaptured[ci]==4))return;
    static uint64_t seen[256][3];static unsigned nseen;unsigned i;
    for(i=0;i<nseen;i++)if(!memcmp(seen[i],keys,sizeof keys))break;
    if(i==nseen && nseen<256){memcpy(seen[nseen++],keys,sizeof keys);
        VKLOG("%s draw: present=%llu shaders=%016llx/%016llx/%016llx failed=%#x target=%ux%u formats=%u/%u discard=%d depth=%u/%u/%u",missing?"missing":"captured",
            (unsigned long long)g_tex_frame,(unsigned long long)keys[0],(unsigned long long)keys[1],(unsigned long long)keys[2],S.failed_sh,
            S.rt_n>0?S.rt_col[0].d.width:0,S.rt_n>0?S.rt_col[0].d.height:0,S.cfmt[0],S.dfmt,S.rast_discard,S.ds.dt,S.ds.dw,S.ds.df);}
    if(!capture)return;
    if(!wanted || ncaptured[ci]==4)return;
    captured[ci][ncaptured[ci]++]=wanted;
    const char *root=getenv("DM_ROOT");if(!root)return;char dir[1024],path[1152];snprintf(dir,sizeof dir,"%s/%s_%016llx",root,missing?"missing":"draw",(unsigned long long)wanted);mkdir(dir,0755);
    snprintf(path,sizeof path,"%s/buffers.tsv",dir);FILE *index=fopen(path,"w");if(!index)return;
    fprintf(index,"# shaders %016llx %016llx %016llx\n# stage kind slot guest bytes file\n",(unsigned long long)keys[0],(unsigned long long)keys[1],(unsigned long long)keys[2]);
    fprintf(index,"# pool bases texture %u sampler %u\n",S.tex_base,S.samp_base);
    for(unsigned k=0;k<3;k++)for(unsigned bank=0;bank<3;bank++){
        unsigned number=bank==0?0:bank==1?2:DMSH_PUSH_BANK;uint8_t driver[0x1000];drv_segment((int)stages[k],(int)number,driver);
        char name[64];snprintf(name,sizeof name,"stage%u_driver%u.bin",stages[k],number);snprintf(path,sizeof path,"%s/%s",dir,name);FILE *f=fopen(path,"wb");if(f){fwrite(driver,1,sizeof driver,f);fclose(f);}
        fprintf(index,"# driver %u %u %s\n",stages[k],number,name);
    }
    extern void vk_registry_dump(const char *directory);vk_registry_dump(dir);
    uint64_t remaining=64ull<<20;vk_end_pass_land();
    if(mesh && g_material_indirect_args){
        VkBuffer source,target;VkDeviceSize from,to;
        if(vk_buf_at(g_material_indirect_args,8,&source,&from)){
            void *data=vk_scratch(8,4,&target,&to);VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);
            VkBufferCopy copy={from,to,8};vkCmdCopyBuffer(cb,source,target,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();
            snprintf(path,sizeof path,"%s/indirect.bin",dir);FILE *f=fopen(path,"wb");if(f){fwrite(data,1,8,f);fclose(f);}
            fprintf(index,"# indirect %#llx indirect.bin (count,first)\n",(unsigned long long)g_material_indirect_args);
        }
    }
    for(unsigned k=0;k<3;k++)for(unsigned storage=0;storage<2;storage++)for(unsigned slot=0;slot<16;slot++){
        unsigned st=stages[k];p_bind_buf b=storage?S.ssbo[st][slot]:S.ubo[st][slot];if(!b.addr || !b.size || !remaining)continue;
        uint64_t bytes=b.size,limit=storage?16ull<<20:65536;if(bytes>limit)bytes=limit;if(bytes>remaining)bytes=remaining;
        VkBuffer source,target;VkDeviceSize from,to;if(!vk_buf_at(b.addr,bytes,&source,&from))continue;
        void *data=vk_scratch(bytes,4,&target,&to);VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);VkBufferCopy copy={from,to,bytes};vkCmdCopyBuffer(cb,source,target,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();
        char name[64];snprintf(name,sizeof name,"stage%u_%s%u.bin",st,storage?"ssbo":"ubo",slot);snprintf(path,sizeof path,"%s/%s",dir,name);FILE *f=fopen(path,"wb");if(f){fwrite(data,1,(size_t)bytes,f);fclose(f);}
        fprintf(index,"%u\t%s\t%u\t%#llx\t%llu\t%s\n",st,storage?"ssbo":"ubo",slot,(unsigned long long)b.addr,(unsigned long long)bytes,name);remaining-=bytes;
    }
    const char *raw=getenv("DM_VK_CAPTURE_RAW_POOL"),*raw_cursor=raw;
    uint64_t raw_lo[4],raw_hi[4];unsigned raw_count=0;
    for(unsigned request=0;raw_cursor && *raw_cursor && request<4;request++){
        const char *end=strchr(raw_cursor,',');size_t n=end?(size_t)(end-raw_cursor):strlen(raw_cursor);
        char item[64];if(n>=sizeof item)break;memcpy(item,raw_cursor,n);item[n]=0;raw_cursor=end?end+1:NULL;
        unsigned raw_stage,raw_slot,raw_word=0;int fields=sscanf(item,"%u:%u:%u",&raw_stage,&raw_slot,&raw_word);
        if(fields<2 || raw_stage>=8 || raw_slot>=16)continue;
        p_bind_buf bound=S.ssbo[raw_stage][raw_slot];uint64_t address=bound.addr;
        if(fields==3){
            VkBuffer source,target;VkDeviceSize from,to;
            if(raw_word<32 && (uint64_t)raw_word*8+8<=bound.size && vk_buf_at(address+(uint64_t)raw_word*8,8,&source,&from)){
                void *data=vk_scratch(8,4,&target,&to);VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);
                VkBufferCopy copy={from,to,8};vkCmdCopyBuffer(cb,source,target,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();memcpy(&address,data,8);
                fprintf(index,"# raw_pointer %u %u %u %#llx\n",raw_stage,raw_slot,raw_word,(unsigned long long)address);
            }else address=0;
        }
        vkpool_t *pool=address?vk_pool_of(address,1):NULL;if(!pool)continue;
        int duplicate=0;for(unsigned i=0;i<raw_count;i++)if(address>=raw_lo[i] && address<raw_hi[i])duplicate=1;if(duplicate)continue;
        uint64_t window=strchr(raw,',')?(16ull<<20):(32ull<<20),half=window/2;
        uint64_t lo=address-pool->lo>half?address-half:pool->lo,bytes=pool->hi-lo;if(bytes>window)bytes=window;
        if(bytes && bytes<=remaining){
            VkBuffer source=vk_pool_buffer(pool),target;VkDeviceSize to;
            void *data=vk_scratch(bytes,4,&target,&to);VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);
            VkBufferCopy copy={lo-pool->lo,to,bytes};vkCmdCopyBuffer(cb,source,target,1,&copy);vk_img_barrier_all(cb);vk_cmd_sync_host();
            char name[32];snprintf(name,sizeof name,"raw-pool%u.bin",raw_count);snprintf(path,sizeof path,"%s/%s",dir,name);
            FILE *f=fopen(path,"wb");if(f){fwrite(data,1,(size_t)bytes,f);fclose(f);}
            fprintf(index,"# raw_pool %#llx %llu %s\n",(unsigned long long)lo,(unsigned long long)bytes,name);
            raw_lo[raw_count]=lo;raw_hi[raw_count++]=lo+bytes;remaining-=bytes;
        }else fprintf(index,"# raw_pool not captured: range %llu exceeds remaining budget %llu\n",(unsigned long long)bytes,(unsigned long long)remaining);
    }
    fclose(index);VKLOG("%s draw inputs captured: %s",missing?"missing":"available",dir);
}
