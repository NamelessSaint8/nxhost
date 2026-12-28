#include "gfx_vk_mesh_indirect_spv.inc"
// NV arguments are GPU-written {count,first}; EXT consumes {x,y,z}. Convert
// into per-draw scratch, retaining a count/first snapshot for shader loads.
// Replay keeps every dependency on the queue without a CPU argument wait.
// Optional occlusion completion validates the retained snapshot after its fence.
static VkPipeline g_mesh_convert_pipeline;
static VkPipelineLayout g_mesh_convert_layout;
static void mesh_convert_init(void) {
    if(g_mesh_convert_pipeline)return;
    VkPushConstantRange range={VK_SHADER_STAGE_COMPUTE_BIT,0,20};
    VkPipelineLayoutCreateInfo layout={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.pushConstantRangeCount=1,.pPushConstantRanges=&range};
    VKCHK(vkCreatePipelineLayout(V.dev,&layout,NULL,&g_mesh_convert_layout));
    VkShaderModule module;VkShaderModuleCreateInfo sm={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof mesh_indirect_convert_spv,.pCode=mesh_indirect_convert_spv};
    VKCHK(vkCreateShaderModule(V.dev,&sm,NULL,&module));
    VkComputePipelineCreateInfo pipeline={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=module,.pName="main"},.layout=g_mesh_convert_layout};
    VKCHK(vkCreateComputePipelines(V.dev,V.pcache,1,&pipeline,NULL,&g_mesh_convert_pipeline));vkDestroyShaderModule(V.dev,module,NULL);
}
static uint64_t mesh_buffer_address(VkBuffer buffer,VkDeviceSize offset) {
    VkBufferDeviceAddressInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=buffer};
    VkDeviceAddress address=vkGetBufferDeviceAddress(V.dev,&info);if(!address)die("[RED] indirect mesh buffer has no device address");return address+offset;
}
#include "gfx_vk_mesh_batch.inc"
static int draw_mesh_indirect_gpu(const uint8_t *op,uint64_t args,VkBuffer source,VkDeviceSize from) {
    if(!V.has_bda || !vkCmdDrawMeshTasksIndirectEXT)return 0;
    vkshader_t *mesh=S.sh[7],*task=S.sh[6];
    if(!V.has_mesh || !mesh || mesh->mesh.task_input!=(task!=NULL) ||
       (task && (!V.has_task || task->mesh.payload_bytes!=mesh->mesh.payload_bytes)))return 0;
    if(!vk_shader_module(mesh,0,0,0,0,0,0,0,1,0) || (task && !vk_shader_module(task,0,0,0,0,0,0,0,1,0))){
        VKRED_ONCE(106,"native mesh push ABI cannot use device arguments; retaining ordered readback");return 0;
    }
    int batch=mesh_batch_on();
    mesh_batch_entry *entry=NULL;
    if(batch && g_mesh_batch.epoch==g_set_epoch)for(unsigned i=0;i<g_mesh_batch.count;i++){
        mesh_batch_entry *candidate=&g_mesh_batch.entries[i];
        if(!candidate->used && candidate->op==op && candidate->args==args && candidate->mesh==mesh->key &&
           candidate->task==(task?task->key:0) && candidate->limit==mesh_batch_limit(task)){
            entry=candidate;g_mesh_batch.reused++;break;
        }
    }
    if(!entry){
        if(batch){if(!mesh_batch_plan(op,args))return 0;}
        else {
            // The default path already validated/resolved this record. Retain
            // its original one-conversion work without scanning or resolving it again.
            g_mesh_batch.count=1;
            g_mesh_batch.entries[0]=(mesh_batch_entry){.op=op,.args=args,.mesh=mesh->key,
                .task=task?task->key:0,.limit=mesh_batch_limit(task),.source=source,.from=from};
        }
        mesh_convert_init();vk_end_pass_land();
        VkCommandBuffer cb=vk_cmd();vk_img_barrier_all(cb);
        vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,g_mesh_convert_pipeline);
        for(unsigned i=0;i<g_mesh_batch.count;i++){
            mesh_batch_entry *next=&g_mesh_batch.entries[i];
            vk_scratch(20,4,&next->converted,&next->to);
            uint64_t addresses[2]={mesh_buffer_address(next->source,next->from),mesh_buffer_address(next->converted,next->to)};
            uint32_t constants[5];memcpy(constants,addresses,sizeof addresses);constants[4]=next->limit;
            next->snapshot=addresses[1]+12;
            vkCmdPushConstants(cb,g_mesh_convert_layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof constants,constants);
            vkCmdDispatch(cb,1,1,1);
        }
        vk_img_barrier_all(cb);g_mesh_batch.epoch=g_set_epoch;
        g_mesh_batch.runs++;g_mesh_batch.draws+=g_mesh_batch.count;
        entry=&g_mesh_batch.entries[0];
    }
    entry->used=1;
    if(!batch)g_mesh_batch.count=0;
    g_draw_binst=0;
    // mesh bit 1 selects the device-argument module variant, while bit 0
    // retains the native task/mesh pipeline and its original eight-byte ABI.
    int iso=isolate_select(mesh,S.sh[1]);
    if(!prepare_draw(4,0,3,NULL,NULL)){if(iso)isolate_finish_draw(0);return 1;}
    int issued=0;
    int allowed=draw_allowed();if(!(dbg_draw()&1) && allowed){
        uint64_t snapshot=entry->snapshot;
        VkShaderStageFlags stages=VK_SHADER_STAGE_MESH_BIT_EXT|(V.has_task?VK_SHADER_STAGE_TASK_BIT_EXT:0);
        vkCmdPushConstants(vk_cmd(),g_draw_layout,stages,0,sizeof snapshot,&snapshot);
        uint32_t query=vk_occ_begin(vk_cmd());
        vkCmdDrawMeshTasksIndirectEXT(vk_cmd(),entry->converted,entry->to,1,12);
        vk_occ_end_mesh(vk_cmd(),query,entry->converted,entry->to,entry->limit);
        issued=1;
    }
    if(iso)isolate_finish_draw(issued);
    return 1;
}
