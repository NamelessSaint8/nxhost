// Optional lossless retention of inactive GPU images. Keep ownership and image
// metadata, but save every mip/layer/aspect before releasing completed storage.
// The next lookup restores GPU bytes before any new command can use the image.
#include <fcntl.h>
#define IF_STAGE (8u<<20)
typedef struct image_file_span {uint64_t offset,bytes;struct image_file_span *next;} image_file_span;
static image_file_span *g_if_free;
static int g_if_fd=-1;static uint64_t g_if_end,g_if_slots,g_if_paged,g_if_saved,g_if_loaded;
static uint64_t g_if_restored_count,g_if_restored_bytes,g_if_restore_ns;
static uint64_t g_if_cleared_count,g_if_cleared_bytes;
static uint64_t image_file_clock(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000ull+t.tv_nsec;}
static VkCommandPool g_if_pool;static VkCommandBuffer g_if_cmd;static VkFence g_if_fence;
static VkBuffer g_if_buffer;static VkDeviceMemory g_if_memory;static uint8_t *g_if_map;
extern pthread_mutex_t g_vk_queue_mu;
static struct {vkimg_t *im;uint64_t used,last_use;} image_pending;
static void image_finish_snapshot(int wait,int discard);
enum { IF_RESTORE_SLOTS = 2 };
typedef struct {
    VkCommandBuffer cmd;
    VkFence fence;
    VkBuffer buffer;
    VkDeviceMemory memory;
    uint8_t *map;
    vkimg_t *im;
} image_restore_slot;
static image_restore_slot image_restore_ring[IF_RESTORE_SLOTS];
static unsigned image_restore_next;
static int image_restore_disabled;

static int image_restore_complete(image_restore_slot *slot,int wait){
    if(!slot->im)return 1;
    VkResult result=vkWaitForFences(V.dev,1,&slot->fence,VK_TRUE,wait?10000000000ull:0);
    if(!wait && result==VK_TIMEOUT)return 0;
    if(result!=VK_SUCCESS)die("[RED] queued GPU image restore did not finish: %d",result);
    slot->im=NULL;
    return 1;
}
static void image_restore_finish(vkimg_t *im){
    for(unsigned i=0;i<IF_RESTORE_SLOTS;i++)if(image_restore_ring[i].im==im)image_restore_complete(&image_restore_ring[i],1);
}
static void image_restore_slot_release(image_restore_slot *slot){
    image_restore_complete(slot,1);
    if(slot->map)vkUnmapMemory(V.dev,slot->memory);
    if(slot->buffer)vkDestroyBuffer(V.dev,slot->buffer,NULL);
    if(slot->memory)vk_memory_free(V.dev,slot->memory,NULL);
    if(slot->fence)vkDestroyFence(V.dev,slot->fence,NULL);
    // The command buffer belongs to g_if_pool, which is destroyed with the file.
    memset(slot,0,sizeof *slot);
}
static int image_restore_slot_init(image_restore_slot *slot){
    if(slot->cmd)return 1;
    VkBufferCreateInfo buffer={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=IF_STAGE,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    VkBuffer staging;
    if(vkCreateBuffer(V.dev,&buffer,NULL,&staging)!=VK_SUCCESS)goto fail;
    slot->buffer=staging;
    VkMemoryRequirements req;vkGetBufferMemoryRequirements(V.dev,slot->buffer,&req);
    uint32_t type=vk_mem_type(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,0);
    if(type==UINT32_MAX)goto fail;
    VkMemoryAllocateInfo memory={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=type};
    VkDeviceMemory allocation;
    if(vk_memory_allocate(V.dev,&memory,NULL,&allocation)!=VK_SUCCESS)goto fail;
    slot->memory=allocation;
    void *mapped;
    if(vkBindBufferMemory(V.dev,slot->buffer,slot->memory,0)!=VK_SUCCESS || vkMapMemory(V.dev,slot->memory,0,IF_STAGE,0,&mapped)!=VK_SUCCESS)goto fail;
    slot->map=mapped;
    VkFenceCreateInfo fence={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence ready;
    if(vkCreateFence(V.dev,&fence,NULL,&ready)!=VK_SUCCESS)goto fail;
    slot->fence=ready;
    VkCommandBufferAllocateInfo command={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=g_if_pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    VkCommandBuffer cb;
    if(vkAllocateCommandBuffers(V.dev,&command,&cb)!=VK_SUCCESS)goto fail;
    slot->cmd=cb;
    return 1;
fail:
    image_restore_slot_release(slot);
    image_restore_disabled=1;
    VKLOG("queued GPU image restore staging unavailable, using synchronous copies");
    return 0;
}
static image_restore_slot *image_restore_take(uint64_t *wait_ns){
    // Poll both slots first. Only wait if both still own a submitted copy.
    for(unsigned i=0;i<IF_RESTORE_SLOTS;i++){
        unsigned index=(image_restore_next+i)%IF_RESTORE_SLOTS;
        image_restore_slot *slot=&image_restore_ring[index];
        if(!image_restore_complete(slot,0))continue;
        if(!image_restore_slot_init(slot))return NULL;
        image_restore_next=(index+1)%IF_RESTORE_SLOTS;
        return slot;
    }
    image_restore_slot *slot=&image_restore_ring[image_restore_next];
    uint64_t start=wait_ns?image_file_clock():0;
    image_restore_complete(slot,1);
    if(wait_ns)*wait_ns+=image_file_clock()-start;
    image_restore_next=(image_restore_next+1)%IF_RESTORE_SLOTS;
    return slot;
}
static uint64_t image_file_budget(void){
    static uint64_t value=UINT64_MAX;
    if(value==UINT64_MAX){const char *e=getenv("DM_VK_IMAGE_BUDGET_MB");value=e && strtoull(e,NULL,10)>0?strtoull(e,NULL,10)<<20:0;}
    return value;
}
static void image_file_init(void){
    if(g_if_fd>=0)return;const char *directory=getenv("DM_TEMP");if(!directory || !*directory)die("[RED] GPU image backing requires private DM_TEMP");
    char path[1200];if(snprintf(path,sizeof path,"%s/nvn-images-XXXXXX",directory)>=(int)sizeof path)die("[RED] GPU image backing path is too long");
    g_if_fd=mkstemp(path);if(g_if_fd<0)die("[RED] create GPU image backing: %s",strerror(errno));if(unlink(path))die("[RED] unlink private GPU image backing: %s",strerror(errno));fcntl(g_if_fd,F_SETFD,FD_CLOEXEC);
    VkCommandPoolCreateInfo pool={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,.queueFamilyIndex=V.qf};VKCHK(vkCreateCommandPool(V.dev,&pool,NULL,&g_if_pool));
    VkCommandBufferAllocateInfo command={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=g_if_pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};VKCHK(vkAllocateCommandBuffers(V.dev,&command,&g_if_cmd));
    VkFenceCreateInfo fence={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VKCHK(vkCreateFence(V.dev,&fence,NULL,&g_if_fence));
    VkBufferCreateInfo buffer={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=IF_STAGE,.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};VKCHK(vkCreateBuffer(V.dev,&buffer,NULL,&g_if_buffer));
    VkMemoryRequirements req;vkGetBufferMemoryRequirements(V.dev,g_if_buffer,&req);VkMemoryAllocateInfo memory={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=vk_mem_type(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,0)};VKCHK(vk_memory_allocate(V.dev,&memory,NULL,&g_if_memory));VKCHK(vkBindBufferMemory(V.dev,g_if_buffer,g_if_memory,0));VKCHK(vkMapMemory(V.dev,g_if_memory,0,IF_STAGE,0,(void**)&g_if_map));
}
static uint64_t image_file_allocate(uint64_t bytes){
    uint64_t rounded=(bytes+4095)&~4095ull;image_file_span **at=&g_if_free;
    while(*at){image_file_span *span=*at;if(span->bytes>=rounded){uint64_t offset=span->offset;span->offset+=rounded;span->bytes-=rounded;if(!span->bytes){*at=span->next;free(span);}g_if_slots++;return offset;}at=&span->next;}
    if(rounded>INT64_MAX-g_if_end)die("[RED] GPU image backing size overflow");uint64_t offset=g_if_end;g_if_end+=rounded;g_if_slots++;return offset;
}
static void image_file_release(vkimg_t *im){
    if(image_pending.im==im) image_finish_snapshot(1,1);
    // A standalone restore submission has its own fence and may precede
    // the NVN fence for the replay that requested it. Never free this image
    // or its backing resources before that transfer actually finishes.
    image_restore_finish(im);
    if(!im->file_bytes)return;if(im->file_paged)g_if_paged-=im->file_bytes;
    image_file_span *span=malloc(sizeof*span);if(!span)die("[RED] GPU image backing free-list allocation failed");*span=(image_file_span){im->file_offset,(im->file_bytes+4095)&~4095ull,g_if_free};g_if_free=span;im->file_bytes=0;
    if(!--g_if_slots){close(g_if_fd);g_if_fd=-1;g_if_end=0;while(g_if_free){span=g_if_free;g_if_free=span->next;free(span);}
        for(unsigned i=0;i<IF_RESTORE_SLOTS;i++)image_restore_slot_release(&image_restore_ring[i]);
        image_restore_next=0;image_restore_disabled=0;
        vkUnmapMemory(V.dev,g_if_memory);vkDestroyBuffer(V.dev,g_if_buffer,NULL);vk_memory_free(V.dev,g_if_memory,NULL);vkDestroyFence(V.dev,g_if_fence,NULL);
        PFN_vkDestroyCommandPool destroy=(PFN_vkDestroyCommandPool)vkGetDeviceProcAddr(V.dev,"vkDestroyCommandPool");destroy(V.dev,g_if_pool,NULL);g_if_pool=VK_NULL_HANDLE;g_if_map=NULL;
    }
}
static void image_file_io_at(uint64_t offset,uint8_t *data,size_t bytes,int restore){
    for(size_t done=0;done<bytes;){ssize_t n=restore?pread(g_if_fd,data+done,bytes-done,(off_t)(offset+done)):pwrite(g_if_fd,data+done,bytes-done,(off_t)(offset+done));
        if(n<0 && errno==EINTR)continue;if(n<=0)die("[RED] %s GPU image backing: %s",restore?"read":"write",n<0?strerror(errno):"short file");done+=(size_t)n;}
}
static void image_file_io(uint64_t offset,size_t bytes,int restore){image_file_io_at(offset,g_if_map,bytes,restore);}
static unsigned image_file_bpp(const vkimg_t *im,VkImageAspectFlags aspect){
    if(aspect==VK_IMAGE_ASPECT_STENCIL_BIT)return 1;
    if(aspect==VK_IMAGE_ASPECT_DEPTH_BIT)return im->fmt==VK_FORMAT_D16_UNORM?2:4;
    const vkfmt_t *f=vk_fmt(im->nvn_format);return f && !f->compressed && !f->bc?f->bpb:0;
}
static uint64_t image_file_size(const vkimg_t *im){
    if(im->samples!=1 || !im->levels || !im->layers)return 0;uint64_t bytes=0;unsigned bpp=0;
    for(unsigned aspect=1;aspect<=VK_IMAGE_ASPECT_STENCIL_BIT;aspect<<=1)if(im->aspect&aspect){unsigned n=image_file_bpp(im,aspect);if(!n)return 0;bpp+=n;}
    if((uint64_t)im->w*bpp>IF_STAGE)return 0;
    for(unsigned mip=0;mip<im->levels;mip++){uint64_t w=im->w>>mip,h=im->h>>mip,d=im->d>>mip;if(!w)w=1;if(!h)h=1;if(!d)d=1;uint64_t n=w*h*d*im->layers*bpp;if(n>INT64_MAX-bytes)return 0;bytes+=n;}
    return bytes;
}
static void image_file_transfer(vkimg_t *im,VkBufferImageCopy *region,int restore,int defer){
    if(image_pending.im) die("[RED] image transfer attempted to reuse a pending snapshot");
    VKCHK(vkResetCommandBuffer(g_if_cmd,0));VKCHK(vkResetFences(V.dev,1,&g_if_fence));VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};VKCHK(vkBeginCommandBuffer(g_if_cmd,&begin));
    VkImageMemoryBarrier image={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.srcAccessMask=im->layout==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,.dstAccessMask=restore?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_TRANSFER_READ_BIT,.oldLayout=im->layout,.newLayout=VK_IMAGE_LAYOUT_GENERAL,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=im->img,.subresourceRange={im->aspect,0,im->levels,0,im->layers}};
    vkCmdPipelineBarrier(g_if_cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&image);im->layout=VK_IMAGE_LAYOUT_GENERAL;
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=restore?VK_ACCESS_HOST_WRITE_BIT:VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=restore?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_HOST_READ_BIT};
    if(restore){vkCmdPipelineBarrier(g_if_cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&host,0,NULL,0,NULL);vkCmdCopyBufferToImage(g_if_cmd,g_if_buffer,im->img,VK_IMAGE_LAYOUT_GENERAL,1,region);vk_img_barrier_all(g_if_cmd);}
    else{vkCmdCopyImageToBuffer(g_if_cmd,im->img,VK_IMAGE_LAYOUT_GENERAL,g_if_buffer,1,region);vkCmdPipelineBarrier(g_if_cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
        if(defer)vk_img_barrier_all(g_if_cmd); }
    VKCHK(vkEndCommandBuffer(g_if_cmd));VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&g_if_cmd};pthread_mutex_lock(&g_vk_queue_mu);VkResult result=vkQueueSubmit(V.q,1,&submit,g_if_fence);pthread_mutex_unlock(&g_vk_queue_mu);VKCHK(result);if(defer)return;result=vkWaitForFences(V.dev,1,&g_if_fence,VK_TRUE,10000000000ull);if(result!=VK_SUCCESS)die("[RED] GPU image backing transfer did not finish: %d",result);
}
typedef struct {
    uint64_t alloc_ns, snapshot_ns, read_ns, transfer_ns, enqueue_ns, ring_wait_ns;
    unsigned transfers;
    int queued, audit;
} image_restore_timing;

// Both restored-image contents and staging remain valid even if the following
// main command buffer is refused. The copy has its own submission and fence.
// A paged image has no recorded uses since eviction (which requires its last
// fence retired), so issuing this transfer now preserves the ordinary order
// before the later consumer submissions on the same queue. A separate staging
// ring also avoids waiting for an unrelated pending snapshot. Keep the ordinary
// waited transfer for complex layouts and lookups outside a replay submission.
static int image_file_restore_queued(vkimg_t *im,image_restore_timing *timing){
    const char *flag=getenv("DM_VK_IMAGE_RESTORE_QUEUED");
    if(!flag || strcmp(flag,"1") || image_restore_disabled || !vk_sub_open() || im->levels!=1 || im->layers!=1 || im->d!=1 || im->samples!=1 ||
       (im->aspect!=VK_IMAGE_ASPECT_COLOR_BIT && im->aspect!=VK_IMAGE_ASPECT_DEPTH_BIT) ||
       !im->file_bytes || im->file_bytes>IF_STAGE || im->layout!=VK_IMAGE_LAYOUT_UNDEFINED ||
       !(im->usage&VK_IMAGE_USAGE_TRANSFER_DST_BIT))return 0;
    unsigned bpp=image_file_bpp(im,im->aspect);
    // Both the exact byte length and the single-aspect copy must agree.
    if(!bpp || bpp>16 || 16%bpp || image_file_size(im)!=im->file_bytes)return 0;
    uint64_t start=timing?image_file_clock():0;
    image_restore_slot *slot=image_restore_take(timing?&timing->ring_wait_ns:NULL);
    if(!slot)return 0;
    if(timing){uint64_t end=image_file_clock();timing->enqueue_ns+=end-start-timing->ring_wait_ns;start=end;}
    image_file_io_at(im->file_offset,slot->map,(size_t)im->file_bytes,1);
    if(timing){uint64_t end=image_file_clock();timing->read_ns+=end-start;start=end;}
    // Diagnostic only: verify the first four requested restores by reading
    // the pixels straight back through the same completed slot. The source
    // snapshot lives only until the audit's own fence signals.
    static unsigned audited;
    uint8_t *reference=NULL;
    const char *audit=getenv("DM_VK_IMAGE_RESTORE_AUDIT");
    if(audit && !strcmp(audit,"1") && audited<4){
        reference=malloc((size_t)im->file_bytes);
        if(!reference)die("[RED] allocate queued image restore audit reference");
        memcpy(reference,slot->map,(size_t)im->file_bytes);
    }
    VkCommandBuffer cb=slot->cmd;
    VKCHK(vkResetCommandBuffer(cb,0));VKCHK(vkResetFences(V.dev,1,&slot->fence));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};VKCHK(vkBeginCommandBuffer(cb,&begin));
    vk_tex_prepare(cb,im);
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&host,0,NULL,0,NULL);
    VkBufferImageCopy region={.imageSubresource={im->aspect,0,0,1},.imageExtent={im->w,im->h,1}};
    vkCmdCopyBufferToImage(cb,slot->buffer,im->img,VK_IMAGE_LAYOUT_GENERAL,1,&region);
    vk_img_barrier_all(cb);
    if(reference){
        vkCmdCopyImageToBuffer(cb,im->img,VK_IMAGE_LAYOUT_GENERAL,slot->buffer,1,&region);
        VkMemoryBarrier readback={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&readback,0,NULL,0,NULL);
        vk_img_barrier_all(cb);
    }
    VKCHK(vkEndCommandBuffer(cb));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cb};
    pthread_mutex_lock(&g_vk_queue_mu);VkResult result=vkQueueSubmit(V.q,1,&submit,slot->fence);pthread_mutex_unlock(&g_vk_queue_mu);VKCHK(result);
    slot->im=im;
    if(timing){timing->enqueue_ns+=image_file_clock()-start;timing->queued=1;timing->transfers=1;}
    if(reference){
        uint64_t audit_start=timing?image_file_clock():0;
        image_restore_complete(slot,1);
        if(memcmp(reference,slot->map,(size_t)im->file_bytes)){
            size_t byte=0;while(reference[byte]==slot->map[byte])++byte;
            die("[RED] queued GPU image restore audit mismatch at present %llu, %ux%u format %u, byte %zu of %llu",
                (unsigned long long)g_tex_frame,im->w,im->h,(unsigned)im->fmt,byte,(unsigned long long)im->file_bytes);
        }
        free(reference);++audited;
        VKLOG("queued GPU image restore audit: %u/4 exact bytes=%llu present=%llu %ux%u format=%u",
            audited,(unsigned long long)im->file_bytes,(unsigned long long)g_tex_frame,im->w,im->h,(unsigned)im->fmt);
        if(timing){timing->audit=1;timing->transfer_ns=image_file_clock()-audit_start;}
    }
    return 1;
}

static void image_file_pixels(vkimg_t *im,int restore,image_restore_timing *timing){
    // A restore's pread overwrites staging before its transfer starts.
    // Collect the preceding GPU snapshot before either action can use it.
    if(image_pending.im){
        uint64_t start=timing?image_file_clock():0;
        image_finish_snapshot(1,0);
        if(timing)timing->snapshot_ns+=image_file_clock()-start;
    }
    uint64_t offset=im->file_offset;
    for(unsigned mip=0;mip<im->levels;mip++){uint32_t w=im->w>>mip,h=im->h>>mip,d=im->d>>mip;if(!w)w=1;if(!h)h=1;if(!d)d=1;
        for(unsigned layer=0;layer<im->layers;layer++)for(unsigned aspect=1;aspect<=VK_IMAGE_ASPECT_STENCIL_BIT;aspect<<=1)if(im->aspect&aspect){unsigned bpp=image_file_bpp(im,aspect);size_t row=(size_t)w*bpp;uint32_t rows=(uint32_t)(IF_STAGE/row);
            for(unsigned z=0;z<d;z++)for(unsigned y=0;y<h;){uint32_t n=h-y<rows?h-y:rows;size_t bytes=row*n;VkBufferImageCopy region={.imageSubresource={aspect,mip,layer,1},.imageOffset={0,(int32_t)y,(int32_t)z},.imageExtent={w,n,1}};
                uint64_t start=timing?image_file_clock():0;
                if(restore){
                    image_file_io(offset,bytes,1);
                    if(timing){uint64_t end=image_file_clock();timing->read_ns+=end-start;start=end;}
                }
                // This covers command recording, the queue lock, submit and
                // the fence wait, including older work already on that queue.
                image_file_transfer(im,&region,restore,0);
                if(timing){timing->transfer_ns+=image_file_clock()-start;timing->transfers++;}
                if(!restore)image_file_io(offset,bytes,0);
                offset+=bytes;y+=n;
            }
        }
    }
    if(offset-im->file_offset!=im->file_bytes)die("[RED] GPU image backing layout mismatch");
}
static vkimg_t *image_file_new_image(vkimg_t *im){
    tex_t t={.d={.width=im->w,.height=im->h,.depth=im->target==NVN_TEXTURE_TARGET_3D?im->d:im->layers,.levels=im->levels,.samples=im->samples,.target=im->target,.format=im->nvn_format,.flags=im->flags}};
    if(im->target==NVN_TEXTURE_TARGET_1D_ARRAY)t.d.height=im->layers;
    return img_new(&t,vk_fmt(im->nvn_format),im->vtype);
}
static int image_file_matching_image(const vkimg_t *im,const vkimg_t *fresh){
    return fresh->w==im->w && fresh->h==im->h && fresh->d==im->d && fresh->layers==im->layers && fresh->fmt==im->fmt;
}
static void image_file_adopt_image(vkimg_t *im,vkimg_t *fresh){
    im->img=fresh->img;im->mem=fresh->mem;im->sub=fresh->sub;im->device_bytes=fresh->device_bytes;im->layout=fresh->layout;im->usage=fresh->usage;im->cflags=fresh->cflags;im->fixed_fmt=fresh->fixed_fmt;im->fmt2=fresh->fmt2;free(fresh);
}
static void image_file_restore(vkimg_t *im){
    uint64_t start=image_file_clock();
    // Live diagnostic: allow DM_CTL to turn the extra clock reads and logs
    // on for a bounded profiling window. Keep the aggregate timer unchanged.
    const char *trace=getenv("DM_VK_IMAGE_RESTORE_TRACE");
    image_restore_timing timing={0};
    image_restore_timing *detail=trace && !strcmp(trace,"1")?&timing:NULL;
    uint64_t alloc_start=detail?image_file_clock():0;
    vkimg_t *fresh=image_file_new_image(im);if(!fresh)die("[RED] restore GPU image allocation failed");
    if(detail)detail->alloc_ns=image_file_clock()-alloc_start;
    if(!image_file_matching_image(im,fresh))die("[RED] restored GPU image layout differs");
    image_file_adopt_image(im,fresh);
    if(!image_file_restore_queued(im,detail))image_file_pixels(im,1,detail);
    im->file_paged=0;g_if_paged-=im->file_bytes;g_if_loaded+=im->file_bytes;g_if_restored_bytes+=im->file_bytes;g_if_restored_count++;
    uint64_t total=image_file_clock()-start;g_if_restore_ns+=total;
    if(detail){
        // A shared storage-keyed image can have several texture serials. Use
        // its pool/offset and live backing-file offset to identify that image.
        uint64_t serial=0;
        for(uint32_t i=0;i<g_by_serial.cap;i++)if(g_by_serial.vals[i]==im){
            memcpy(&serial,g_by_serial.keys+(size_t)i*g_by_serial.klen,sizeof serial);break;
        }
        uint64_t age=g_tex_frame>=im->used?g_tex_frame-im->used:0;
        VKLOG("GPU image restore detail: present=%llu age=%llu serial=%llu pool=%#llx offset=%lld file_offset=%llu shape=%ux%ux%u layers=%u levels=%u samples=%u fmt=%u nvn_fmt=%#x allocated=%llu bytes=%llu transfers=%u alloc_ms=%.3f pending_ms=%.3f pread_ms=%.3f transfer_ms=%.3f total_ms=%.3f mode=%s enqueue_ms=%.3f ring_wait_ms=%.3f audit=%d",
            (unsigned long long)g_tex_frame,(unsigned long long)age,(unsigned long long)serial,(unsigned long long)im->pool,(long long)im->off,(unsigned long long)im->file_offset,
            im->w,im->h,im->d,im->layers,im->levels,im->samples,(unsigned)im->fmt,(unsigned)im->nvn_format,(unsigned long long)im->device_bytes,(unsigned long long)im->file_bytes,timing.transfers,
            timing.alloc_ns/1e6,timing.snapshot_ns/1e6,timing.read_ns/1e6,timing.transfer_ns/1e6,total/1e6,timing.queued?"queued":"sync",timing.enqueue_ns/1e6,timing.ring_wait_ns/1e6,timing.audit);
    }
}

// The caller proves the actual guest command fully clears the exact D32
// image and precreates its attachment view before submitting this clear.
// Reuse the independent restore fence so dropping the later ordinary render
// pass cannot leave the newly resident image with undefined contents. The
// subsequent pass retains its original CLEAR load op (including LRZ behavior).
static void image_file_clear_depth(vkimg_t *im,vkimg_t *fresh,image_restore_slot *slot,float depth){
    image_file_adopt_image(im,fresh);
    VkCommandBuffer cb=slot->cmd;
    VKCHK(vkResetCommandBuffer(cb,0));VKCHK(vkResetFences(V.dev,1,&slot->fence));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};VKCHK(vkBeginCommandBuffer(cb,&begin));
    vk_tex_prepare(cb,im);
    VkClearDepthStencilValue value={depth,0};
    VkImageSubresourceRange range={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
    vkCmdClearDepthStencilImage(cb,im->img,VK_IMAGE_LAYOUT_GENERAL,&value,1,&range);
    vk_img_barrier_all(cb);
    VKCHK(vkEndCommandBuffer(cb));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cb};
    pthread_mutex_lock(&g_vk_queue_mu);VkResult result=vkQueueSubmit(V.q,1,&submit,slot->fence);pthread_mutex_unlock(&g_vk_queue_mu);VKCHK(result);
    slot->im=im;
    im->file_paged=0;g_if_paged-=im->file_bytes;
    ++g_if_cleared_count;g_if_cleared_bytes+=im->file_bytes;
}
static void image_file_after_save(vkimg_t *im){
        // Both writes and restores use this live, unlinked file descriptor: the kernel gives pread the completed pwrite bytes before
        // writeback reaches storage, so no fdatasync is needed. DM_VK_IMAGE_FSYNC=1 (start-up, A/B) waits for the storage as before
        static int fsync_wait=-1;
        if(fsync_wait<0){const char *e=getenv("DM_VK_IMAGE_FSYNC");fsync_wait=e && atoi(e);}
        // DM_VK_IMAGE_FILE_KEEP_CACHE=1 (live, A/B) leaves saved ranges
        // eligible for normal kernel caching and reclaim. DONTNEED is advisory;
        // skipping it changes neither snapshot contents nor GPU residency.
        const char *e=getenv("DM_VK_IMAGE_FILE_KEEP_CACHE");
        int keep_cache=e && !strcmp(e,"1");
        if(fsync_wait && fdatasync(g_if_fd))die("[RED] sync GPU image backing: %s",strerror(errno));
        if(!keep_cache)posix_fadvise(g_if_fd,(off_t)im->file_offset,(off_t)im->file_bytes,POSIX_FADV_DONTNEED);
}

// One retired, single-subresource image can transfer into the existing staging buffer while replay continues; only a completed snapshot
// of the same image use becomes its backing file (from OoT's private benchmark host, OOT_IMAGE_RETIRE_ASYNC). DM_VK_IMAGE_RETIRE_SYNC=1
// (start-up, A/B) saves every retired image synchronously as before; DM_VK_IMAGE_RETIRE_AUDIT=1 saves each one both ways and compares
static uint64_t image_retire_scheduled, image_retire_saved, image_retire_canceled;
static int image_retire_audit;
static uint64_t image_retire_compared;

static VkBufferImageCopy image_single_region(const vkimg_t *im) {
    return (VkBufferImageCopy){
        .imageSubresource = {im->aspect, 0, 0, 1},
        .imageExtent = {im->w, im->h, 1},
    };
}

static int image_retire_async_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *flag = getenv("DM_VK_IMAGE_RETIRE_SYNC");
        enabled = !(flag && atoi(flag));
        const char *audit = getenv("DM_VK_IMAGE_RETIRE_AUDIT");
        image_retire_audit = enabled && audit && !strcmp(audit, "1");
        VKLOG("asynchronous retired image save=%d audit=%d", enabled, image_retire_audit);
    }
    return enabled;
}

static void image_publish_eviction(vkimg_t *im, uint64_t bytes) {
    image_restore_finish(im);
    vk_lrz_forget(im);
    vk_tex_view_drop_all_mode(im, 1);
    if (im->full) {
        vkDestroyImageView(V.dev, im->full, NULL);
        im->full = VK_NULL_HANDLE;
    }
    vk_free_completed_image(im->img, im->mem, im->sub);
    im->img = VK_NULL_HANDLE;
    im->mem = VK_NULL_HANDLE;
    im->sub = NULL;
    im->file_paged = 1;
    if (im->file_saves < 3) im->file_saves++;
    g_if_paged += bytes;
    g_if_saved += bytes;
}

static void image_finish_snapshot(int wait, int discard) {
    vkimg_t *im = image_pending.im;
    if (!im) return;
    VkResult result = vkWaitForFences(V.dev, 1, &g_if_fence, VK_TRUE, wait ? 10000000000ull : 0);
    if (!wait && result == VK_TIMEOUT) return;
    VKCHK(result);
    image_pending.im = NULL;
    if (discard || im->used != image_pending.used || im->last_use != image_pending.last_use ||
        im->layout != VK_IMAGE_LAYOUT_GENERAL) {
        ++image_retire_canceled;
    } else {
        if (image_retire_audit) {
            size_t bytes = (size_t)im->file_bytes;
            uint8_t *saved = malloc(bytes);
            if (!saved) die("[RED] allocate image retire audit snapshot");
            memcpy(saved, g_if_map, bytes);
            VkBufferImageCopy region = image_single_region(im);
            image_file_transfer(im, &region, 0, 0);
            if (memcmp(saved, g_if_map, bytes)) {
                size_t first = 0;
                while (saved[first] == g_if_map[first]) ++first;
                die("[RED] asynchronous image save changed original pixel bytes at present %llu, %ux%u format %u, offset %zu of %zu",
                    (unsigned long long)g_tex_frame, im->w, im->h, (unsigned)im->fmt, first, bytes);
            }
            free(saved);
            image_retire_compared += bytes;
        }
        image_file_io(im->file_offset, (size_t)im->file_bytes, 0);
        image_file_after_save(im);
        image_publish_eviction(im, im->file_bytes);
        ++image_retire_saved;
    }
    uint64_t completed = image_retire_saved + image_retire_canceled;
    if (completed <= 4 || !(completed % 32)) {
        VKLOG("retired image saves queued=%llu written=%llu canceled=%llu compared_bytes=%llu",
              (unsigned long long)image_retire_scheduled, (unsigned long long)image_retire_saved,
              (unsigned long long)image_retire_canceled, (unsigned long long)image_retire_compared);
    }
}

static int image_try_snapshot(vkimg_t *im, uint64_t bytes) {
    if (!image_retire_async_enabled() || image_pending.im || im->levels != 1 ||
        im->layers != 1 || im->d != 1 || bytes > IF_STAGE ||
        (im->aspect != VK_IMAGE_ASPECT_COLOR_BIT && im->aspect != VK_IMAGE_ASPECT_DEPTH_BIT))
        return 0;

    VkBufferImageCopy region = image_single_region(im);
    image_file_transfer(im, &region, 0, 1);
    image_pending.im = im;
    image_pending.used = im->used;
    image_pending.last_use = im->last_use;
    ++image_retire_scheduled;
    return 1;
}

// DM_VK_IMAGE_SUPERSEDED_KEEP=<presents> (live, off by default): a GPU-written image that another image over its memory was written after
// (image_superseded: on the Switch those texels are gone) is dropped once the GPU is done with it and it went unused this many presents, as
// evict_overlaps drops one, instead of being kept 60 presents and then saved to the file. Sparse versions are kept (their remaps check them).
// Ocarina of Time (Y700, 2026-12-20): in the first camera turn the GPU-written images grew from 731 to 1,339 MiB (tn10a), 676 MiB of them
// per-frame targets in a CPU-less virtual pool, idle and written over later (tn12a), and the kernel swapped out 2 GB of the game. With 8 the
// first turn swapped out 14 MiB, not 1.7-2.0 GB, but its frames on time stayed 93.9% (93.0-94.8%), and 40 s turns alternating 0 / 8 gave
// 89.0/86.3, 92.2/85.6, 88.7/87.3%: the targets come back at their offsets and are made again (43,902 drops in 10 minutes, tn14a). Off by default
static uint64_t image_superseded_dropped,image_superseded_bytes;
static void image_drop_superseded(uint64_t done){
    const char *e=getenv("DM_VK_IMAGE_SUPERSEDED_KEEP");uint64_t keep=e?strtoull(e,NULL,10):0;if(!keep)return;
    akey ks[64];unsigned n=0;uint64_t bytes=0;
    for(uint32_t i=0;i<g_by_key.cap && n<64;i++){vkimg_t *im=g_by_key.vals[i];
        if(!im || !im->gpu_w || im->sparse_versions || im->last_use>done || g_tex_frame<im->used+keep || (im->img && im->layout!=VK_IMAGE_LAYOUT_GENERAL) || !image_superseded(im))continue;
        memcpy(&ks[n++],g_by_key.keys+(size_t)i*g_by_key.klen,sizeof(akey));}
    for(unsigned j=0;j<n;j++){vkimg_t *im=nvn_hm_get(&g_by_key,&ks[j]);if(!im)continue;bytes+=im->img?im->device_bytes:0;nvn_hm_del(&g_by_key,&ks[j]);img_drop(im);g_img_evicted++;}
    if(!n)return;image_superseded_dropped+=n;image_superseded_bytes+=bytes;
    static unsigned said;if(++said<=4 || !(said%32))VKLOG("GPU image cache: dropped %llu images written over later, %.2f MiB of GPU memory, since start",(unsigned long long)image_superseded_dropped,image_superseded_bytes/1048576.0);
}
// Idle long enough to be saved: 60 presents without a use, or 5 s since the last one. An image that came back after a save waits four
// times as long before the next one (240, 960, 3840 presents at most). Ocarina of Time (Y700, 2026-12-20) holds 1,460 MiB of images
// against a 768 MiB budget, so every sweep saved what had idled 60 presents: one D32F target whose side steps 514..526 texels was saved
// and read back from the microSD (17.6 ms median, on the replay thread) 45 times a minute.
static int image_file_idle(const vkimg_t *im,uint64_t now){
    return g_tex_frame>=im->used+(60ull<<2*im->file_saves) || (im->touch_ns && now>=im->touch_ns && now-im->touch_ns>=(5000000000ull<<2*im->file_saves));
}
static void image_file_trim(void){
    uint64_t budget=image_file_budget(),resident=0,done=vk_fence_done();if(!budget)return;
    image_finish_snapshot(0,0);
    image_drop_superseded(done);
    for(int table=0;table<2;table++){nvn_hmap *map=table?&g_by_serial:&g_by_key;for(uint32_t i=0;i<map->cap;i++){vkimg_t *im=map->vals[i];if(im && im->img)resident+=im->device_bytes;}}
    uint64_t before=resident,start=image_file_clock(),written=0;unsigned evicted=0,rebuild=0;
    while(resident>budget){vkimg_t *old=NULL;uint64_t bytes=0;nvn_hmap *old_map=NULL;uint32_t old_index=0;
        for(int table=0;table<2;table++){nvn_hmap *map=table?&g_by_serial:&g_by_key;for(uint32_t i=0;i<map->cap;i++){vkimg_t *im=map->vals[i];
            if(!im || !im->img || im->layout!=VK_IMAGE_LAYOUT_GENERAL || im->last_use>done || im->used==g_tex_frame || im->device_bytes<(1u<<20))continue;
            if(!image_file_idle(im,start))continue;
            uint64_t n=im->gpu_w?image_file_size(im):0;
            // Packaged CPU images can be reconstructed from their live pool's
            // canonical bytes. GPU-written images always require a pixel save.
            if(n || (!table && !im->gpu_w && im->packaged && im->samples==1)){
                if(old && (im->gpu_w>old->gpu_w || (im->gpu_w==old->gpu_w && im->used>=old->used)))continue;
                old=im;bytes=n;old_map=map;old_index=i;}
        }}
        if(!old)break;
        if(!old->gpu_w){akey key;memcpy(&key,old_map->keys+(size_t)old_index*old_map->klen,sizeof key);nvn_hm_del(old_map,&key);resident-=old->device_bytes;img_drop_completed(old);rebuild++;if(rebuild+evicted>=8 || image_file_clock()-start>=8000000ull)break;continue;}
        if(image_pending.im)break;
        image_file_init();if(!old->file_bytes){old->file_offset=image_file_allocate(bytes);old->file_bytes=bytes;}else if(old->file_bytes!=bytes)die("[RED] GPU image backing size changed");
        if(image_try_snapshot(old,bytes))break;
        image_file_pixels(old,0,NULL);

        image_file_after_save(old);
        image_publish_eviction(old,bytes);
        resident-=old->device_bytes;written+=bytes;evicted++;
        // Spread transitions across presents instead of saving gigabytes in a
        // single sweep. An image remains atomic; its pixels cannot be dropped.
        if(written>=(32u<<20) || evicted+rebuild>=8 || image_file_clock()-start>=8000000ull)break;
    }
    if(evicted)VKLOG("GPU image file cache: saved %u inactive images, resident %.2f -> %.2f MiB, retained file pixels %.2f MiB, save %.2f ms",evicted,before/1048576.0,resident/1048576.0,g_if_paged/1048576.0,(image_file_clock()-start)/1e6);
    if(rebuild)VKLOG("CPU image cache: released %u inactive copies, resident %.2f -> %.2f MiB (canonical source retained)",rebuild,before/1048576.0,resident/1048576.0);
    if(g_if_restored_count){VKLOG("GPU image file cache: restored %llu images, %.2f MiB in %.2f ms since last sweep",(unsigned long long)g_if_restored_count,g_if_restored_bytes/1048576.0,g_if_restore_ns/1e6);g_if_restored_count=g_if_restored_bytes=g_if_restore_ns=0;}
    if(g_if_cleared_count){VKLOG("GPU image file cache: cleared %llu fully overwritten images without reading %.2f MiB of backing",(unsigned long long)g_if_cleared_count,g_if_cleared_bytes/1048576.0);g_if_cleared_count=g_if_cleared_bytes=0;}
}
void vk_image_file_stats(uint64_t *paged,uint64_t *saved,uint64_t *loaded){pthread_mutex_lock(&g_img_mu);*paged=g_if_paged;*saved=g_if_saved;*loaded=g_if_loaded;pthread_mutex_unlock(&g_img_mu);}
