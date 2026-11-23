// Buffer-only transaction proof for v3 compute captures. Shader bindings
// reference staging or read-only buffers. Only the commit pipeline sees the
// canonical write destinations.
typedef struct {
    uint64_t source, destination;
    uint32_t words, end_tile;
} tx_copy;
typedef struct {
    uint64_t guard, indirect, list;
    uint32_t tiles;
} tx_job;
typedef struct {
    buffer staging;
    const void *before;
    size_t offset;
} tx_range;
typedef struct {
    tx_range ranges[RAW_REPLAY_SLICES+32];
    unsigned count;
    size_t bytes;
    buffer canonical, consumer, list, indirect;
    tx_job job;
    VkPipelineLayout layout;
    VkPipeline prepare, publish;
} compute_tx;

_Static_assert(sizeof(tx_copy)==24 && offsetof(tx_job,tiles)==24,"transaction shader ABI");

static uint32_t tx_write_mask(unsigned pools){
    const char *value=getenv("DM_REPLAY_TX_WRITE_MASK");
    if(!value)return 0;
    char *end;
    unsigned long long mask=strtoull(value,&end,0);
    REQUIRE(*value && !*end && mask<(UINT64_C(1)<<pools));
    return (uint32_t)mask;
}

static void tx_add(compute_tx *tx,buffer staging,const void *before){
    REQUIRE(tx->count<sizeof tx->ranges/sizeof *tx->ranges);
    REQUIRE(staging.size && !(staging.size%4) && !staging.offset);
    tx->ranges[tx->count++]=(tx_range){staging,before,tx->bytes};
    tx->bytes+=staging.size;
}

static uint64_t tx_address(buffer b){
    VkBufferDeviceAddressInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=b.buf};
    uint64_t address=vkGetBufferDeviceAddress(dev,&info);
    REQUIRE(address && !(address%4));
    return address;
}

static void tx_init(compute_tx *tx,const char *shader,buffer guard,
                    uint32_t max_tiles,unsigned ahb){
    REQUIRE(tx->count && tx->bytes);
    tx->canonical=ahb?make_ahb_pool(tx->bytes):make_buffer(tx->bytes);
    tx->consumer=make_buffer(tx->bytes);
    tx->list=make_buffer(tx->count*sizeof(tx_copy));
    tx->indirect=make_buffer_with_usage(sizeof(VkDispatchIndirectCommand),VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    tx->job=(tx_job){.guard=tx_address(guard),.indirect=tx_address(tx->indirect),.list=tx_address(tx->list)};
    uint64_t canonical=tx_address(tx->canonical);
    tx_copy *copies=tx->list.map;
    for(unsigned i=0;i<tx->count;i++){
        const tx_range *r=&tx->ranges[i];
        memcpy((uint8_t*)tx->canonical.map+r->offset,r->before,r->staging.size);
        tx->job.tiles+=(uint32_t)((r->staging.size+4095)/4096);
        copies[i]=(tx_copy){tx_address(r->staging),canonical+r->offset,
                            (uint32_t)(r->staging.size/4),tx->job.tiles};
    }
    REQUIRE(tx->job.tiles<=max_tiles);

    size_t size;
    void *code=load(shader,&size);
    REQUIRE(!(size%4));
    VkShaderModuleCreateInfo module_info={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=size,.pCode=code};
    VkShaderModule module;
    VK(vkCreateShaderModule(dev,&module_info,NULL,&module));
    free(code);
    VkPushConstantRange push={.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT,.size=28};
    VkPipelineLayoutCreateInfo layout={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                       .pushConstantRangeCount=1,.pPushConstantRanges=&push};
    VK(vkCreatePipelineLayout(dev,&layout,NULL,&tx->layout));
    VkBool32 publish=VK_FALSE;
    VkSpecializationMapEntry entry={.constantID=0,.size=sizeof publish};
    VkSpecializationInfo spec={.mapEntryCount=1,.pMapEntries=&entry,.dataSize=sizeof publish,.pData=&publish};
    VkComputePipelineCreateInfo pipeline={
        .sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.layout=tx->layout,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,
                .module=module,.pName="main",.pSpecializationInfo=&spec}};
    VK(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&pipeline,NULL,&tx->prepare));
    publish=VK_TRUE;
    VK(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&pipeline,NULL,&tx->publish));
    vkDestroyShaderModule(dev,module,NULL);
}

static void tx_destroy(compute_tx *tx){
    vkDestroyPipeline(dev,tx->publish,NULL);
    vkDestroyPipeline(dev,tx->prepare,NULL);
    vkDestroyPipelineLayout(dev,tx->layout,NULL);
    free_buffer(&tx->indirect);
    free_buffer(&tx->list);
    free_buffer(&tx->consumer);
    free_buffer(&tx->canonical);
}

static const void *tx_output(const compute_tx *tx,buffer src){
    for(unsigned i=0;i<tx->count;i++){
        const tx_range *r=&tx->ranges[i];
        if(src.buf==r->staging.buf)return (const uint8_t*)tx->consumer.map+r->offset+src.offset;
    }
    return src.map;
}

static void tx_stage(VkCommandBuffer cmd,const compute_tx *tx){
    for(unsigned i=0;i<tx->count;i++){
        const tx_range *r=&tx->ranges[i];
        VkBufferCopy copy={.srcOffset=r->offset,.size=r->staging.size};
        vkCmdCopyBuffer(cmd,tx->canonical.buf,r->staging.buf,1,&copy);
    }
    barrier(cmd);
}

static void tx_publish(VkCommandBuffer cmd,const compute_tx *tx){
    vkCmdPushConstants(cmd,tx->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,28,&tx->job);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,tx->prepare);
    vkCmdDispatch(cmd,1,1,1);
    VkBufferMemoryBarrier indirect={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=tx->indirect.buf,.size=sizeof(VkDispatchIndirectCommand)};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                        0,0,NULL,1,&indirect,0,NULL);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,tx->publish);
    vkCmdDispatchIndirect(cmd,tx->indirect.buf,0);
    barrier(cmd);
}

static unsigned tx_check(const compute_tx *tx,int fault){
    const VkDispatchIndirectCommand *args=tx->indirect.map;
    REQUIRE(args->x==(fault?0:tx->job.tiles) && args->y==1 && args->z==1);
    REQUIRE(!memcmp(tx->canonical.map,tx->consumer.map,tx->bytes));
    unsigned changed=0;
    for(unsigned i=0;i<tx->count;i++){
        const tx_range *r=&tx->ranges[i];
        REQUIRE(!memcmp(tx_output(tx,r->staging),fault?r->before:r->staging.map,r->staging.size));
        int differs=memcmp(r->staging.map,r->before,r->staging.size)!=0;
        changed+=differs;
        if(fault && differs)printf("rejected staged range %u changed (%zu bytes reserved)\n",i,r->staging.size);
    }
    return changed;
}

typedef struct {
    VkQueue queue;
    VkCommandBuffer cmd;
    VkFence fence;
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkDescriptorSet set;
    VkQueryPool queries;
    unsigned ndyn;
    const uint32_t *offsets, *groups;
    uint64_t tick_mask;
    float tick_ns;
} tx_dispatch;

static void tx_run(const compute_tx *tx,const tx_dispatch *work,double ms[3]){
    VkCommandBuffer cmd=work->cmd;
    VK(vkResetCommandBuffer(cmd,0));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(vkBeginCommandBuffer(cmd,&begin));
    vkCmdResetQueryPool(cmd,work->queries,0,4);
    vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,work->queries,0);
    barrier(cmd);
    tx_stage(cmd,tx);
    vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,work->queries,1);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,work->pipeline);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,work->layout,0,1,&work->set,work->ndyn,work->offsets);
    vkCmdDispatch(cmd,work->groups[0],work->groups[1],work->groups[2]);
    barrier(cmd);
    vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,work->queries,2);
    tx_publish(cmd,tx);
    vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,work->queries,3);
    VkBufferCopy copy={.size=tx->bytes};
    vkCmdCopyBuffer(cmd,tx->canonical.buf,tx->consumer.buf,1,&copy);
    barrier(cmd);
    submit_wait(work->queue,cmd,work->fence);
    uint64_t ticks[4];
    VK(vkGetQueryPoolResults(dev,work->queries,0,4,sizeof ticks,ticks,sizeof ticks[0],VK_QUERY_RESULT_64_BIT));
    for(unsigned i=0;i<3;i++)ms[i]=(double)((ticks[i+1]-ticks[i])&work->tick_mask)*(double)work->tick_ns/1e6;
}

static int tx_execute(const compute_tx *tx,tx_dispatch *work,resource *guard,
                      resource *map,resource *log,const void *omitted_map,
                      unsigned deny_pool,unsigned report_misses){
    unsigned samples=count_env("DM_REPLAY_TX_SAMPLES",0);
    unsigned warmup=samples?count_env("DM_REPLAY_WARMUP",5):0;
    double *times=calloc(samples?samples:1,3*sizeof *times);
    REQUIRE(times);
    VkQueryPoolCreateInfo qci={.sType=VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                              .queryType=VK_QUERY_TYPE_TIMESTAMP,.queryCount=4};
    VK(vkCreateQueryPool(dev,&qci,NULL,&work->queries));
    double ms[3];
    uint32_t *state=guard->data.map;
    // Withhold one backing range or permission to exercise the rejected path.
    // The next dispatch stages from those same canonical allocations.
    if(omitted_map || deny_pool){
        if(omitted_map)memcpy(map->data.map,omitted_map,map->size);
        if(deny_pool)state[1]&=~(UINT32_C(1)<<(deny_pool-1));
        tx_run(tx,work,ms);
        REQUIRE(state[2]==1);
        unsigned changed=tx_check(tx,1);
        REQUIRE(changed);
        printf("transaction rejected: faults %u, dispatch tiles 0, private changed ranges %u, canonical bytes unchanged %zu\n",
               state[0],changed,tx->bytes);
        if(omitted_map && report_misses){
            resource attempt=*map;
            attempt.before=(void*)omitted_map;
            report_raw_misses(&attempt);
        }
        printf("rejected GPU ms: stage %.6f, shader %.6f, publication %.6f\n",ms[0],ms[1],ms[2]);
    }

    unsigned iterations=samples?warmup+samples:1;
    for(unsigned i=0;i<iterations;i++){
        if(i)for(unsigned j=0;j<tx->count;j++){
            const tx_range *r=&tx->ranges[j];
            memcpy((uint8_t*)tx->canonical.map+r->offset,r->before,r->staging.size);
        }
        memcpy(map->data.map,map->before,map->size);
        memcpy(guard->data.map,guard->before,guard->size);
        if(log)memcpy(log->data.map,log->before,log->size);
        tx_run(tx,work,ms);
        if(state[2]){
            fprintf(stderr,"transaction unexpectedly rejected: faults %u\n",state[0]);
            if(report_misses)report_raw_misses(map);
            unsigned changed=tx_check(tx,1);
            printf("private changed ranges %u, canonical bytes unchanged %zu\n",changed,tx->bytes);
            vkDestroyQueryPool(dev,work->queries,NULL);
            free(times);
            return 6;
        }
        unsigned changed=tx_check(tx,0);
        if(i>=warmup)for(unsigned stage=0;stage<3;stage++)
            times[stage*(samples?samples:1)+i-warmup]=ms[stage];
        if(i==iterations-1)printf("transaction published: faults 0, dispatch tiles %u, changed ranges %u, bytes checked by consumer %zu\n",
                                  tx->job.tiles,changed,tx->bytes);
    }
    const char *stages[]={"stage","dispatch","publication"};
    unsigned n=samples?samples:1;
    for(unsigned stage=0;stage<3;stage++){
        double *values=times+stage*n;
        qsort(values,n,sizeof *values,compare_time);
        printf("transaction GPU %s: %u samples, median %.6f ms, p95 %.6f ms\n",
               stages[stage],n,values[n/2],values[(n*95+99)/100-1]);
    }
    vkDestroyQueryPool(dev,work->queries,NULL);
    free(times);
    return 0;
}
