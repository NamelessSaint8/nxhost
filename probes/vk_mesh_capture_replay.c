// Bounded mesh-stage isolation from gfx_vk_mesh_capture.inc manifests.
// NDK clang -O1 -Wall -Wextra -Werror -I<headers> this.c -lvulkan -o replay
// replay capture-prefix [replacement.mesh.spv] [discard|real]
// "real" restores the captured fragment buffers and BC3 texture array. The
// attachment formats match the selected fixture. DM_MESH_DEPTH_IN initializes
// the D32 attachment from a tightly packed 854x480 depth image.
// DM_MESH_CAPTURE_VIEWPORT=positive|negative uses the captured depth-prepass
// raster rows. The effective viewport Y direction is not in the manifest.
// DM_MESH_CLIP_NEGATIVE_ONE=1 supplies the NVN near=-w depth convention.
// DM_MESH_FRAGMENT_SPV overrides only the fragment module (also in real mode).
// DM_MESH_INDIRECT=1 uses the production converter and mesh module transform.
// DM_MESH_COLOR_OUT enables color writes for a controlled coverage fragment
// and saves the packed color image alongside the ordinary depth readback.
// This diagnoses draw completion and does not establish game pixel equivalence.
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "../nxnative/dm/android/gfx_vk_spv_mesh_indirect.inc"
#include "../nxnative/dm/android/gfx_vk_mesh_indirect_spv.inc"

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"invalid capture: %s\n",#x); exit(2); } } while (0)
#define VK(x) do { VkResult r_=(x); if(r_) { fprintf(stderr,"%s: %d\n",#x,r_); exit(3); } } while(0)
static VkDevice dev;
static int use_address;
static VkPhysicalDeviceMemoryProperties memory;
static unsigned errors;
static VkBuffer allocated_buffers[64];static VkDeviceMemory allocated_memory[64];static unsigned allocated_count;
static VKAPI_ATTR VkBool32 VKAPI_CALL message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type,const VkDebugUtilsMessengerCallbackDataEXT *data,void *user) {
    (void)type; (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) errors++;
    fprintf(stderr,"validation: %s\n",data->pMessage); return VK_FALSE;
}
static void *load(const char *path,size_t *size) {
    FILE *f=fopen(path,"rb"); if(!f) {perror(path);exit(2);}
    CHECK(!fseek(f,0,SEEK_END)); long n=ftell(f); CHECK(n>0); rewind(f);
    void *p=malloc((size_t)n); CHECK(p && fread(p,1,(size_t)n,f)==(size_t)n && !fclose(f));
    *size=(size_t)n; return p;
}
enum { DEPTH_WIDTH = 854, DEPTH_HEIGHT = 480, DEPTH_PIXELS = DEPTH_WIDTH * DEPTH_HEIGHT };
static float *load_depth_input(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) { perror(path); exit(2); }
    float *depth = malloc(DEPTH_PIXELS * sizeof *depth);
    CHECK(depth && fread(depth, sizeof *depth, DEPTH_PIXELS, file) == DEPTH_PIXELS);
    CHECK(fgetc(file) == EOF && !ferror(file) && !fclose(file));
    for (unsigned i = 0; i < DEPTH_PIXELS; i++)
        CHECK(isfinite(depth[i]) && depth[i] >= 0.0f && depth[i] <= 1.0f);
    return depth;
}
static uint32_t memtype(uint32_t bits,VkMemoryPropertyFlags flags) {
    for(unsigned i=0;i<memory.memoryTypeCount;i++)
        if((bits & (1u<<i)) && (memory.memoryTypes[i].propertyFlags & flags)==flags)return i;
    CHECK(0);return 0;
}
static VkBuffer buffer_with_usage(size_t bytes,const void *data,VkBufferUsageFlags extra) {
    VkBuffer b; VkDeviceMemory m;
    VkBufferCreateInfo ci={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=bytes,
        .usage=extra|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|
            (use_address?VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT:0)};
    VK(vkCreateBuffer(dev,&ci,NULL,&b)); VkMemoryRequirements req; vkGetBufferMemoryRequirements(dev,b,&req);
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=use_address?&flags:NULL,.allocationSize=req.size,
        .memoryTypeIndex=memtype(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VK(vkAllocateMemory(dev,&ai,NULL,&m));VK(vkBindBufferMemory(dev,b,m,0));void *mapped;
    VK(vkMapMemory(dev,m,0,bytes,0,&mapped));memcpy(mapped,data,bytes);vkUnmapMemory(dev,m);
    CHECK(allocated_count<64);allocated_buffers[allocated_count]=b;allocated_memory[allocated_count++]=m;return b;
}
static VkBuffer buffer(size_t bytes,const void *data) { return buffer_with_usage(bytes,data,0); }

typedef struct {
    VkBuffer command;
    VkDeviceMemory command_memory;
    VkDeviceAddress snapshot_address;
    VkPipeline pipeline;
    VkPipelineLayout layout;
} indirect_draw;

static VkDeviceAddress buffer_address(VkBuffer buf) {
    VkBufferDeviceAddressInfo info = {.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=buf};
    VkDeviceAddress address = vkGetBufferDeviceAddress(dev, &info);
    CHECK(address);
    return address;
}

static indirect_draw convert_mesh_command(VkCommandBuffer cb, uint32_t count, uint32_t first,
                                          uint32_t limit) {
    // Use the host's actual GPU conversion. The first three destination words
    // form the EXT indirect command; the last two hold the immutable NV input.
    const uint32_t nv_args[2] = {count, first}, empty[5] = {0};
    VkBuffer source = buffer(sizeof nv_args, nv_args);
    indirect_draw draw = {0};
    draw.command = buffer_with_usage(sizeof empty, empty, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    draw.command_memory = allocated_memory[allocated_count-1];
    VkDeviceAddress addresses[] = {buffer_address(source), buffer_address(draw.command)};
    draw.snapshot_address = addresses[1] + 12;
    uint32_t constants[5];
    memcpy(constants, addresses, sizeof addresses);
    constants[4] = limit;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof constants};
    VkPipelineLayoutCreateInfo layout = {.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount=1,.pPushConstantRanges=&range};
    VK(vkCreatePipelineLayout(dev,&layout,NULL,&draw.layout));
    VkShaderModuleCreateInfo info = {.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=sizeof mesh_indirect_convert_spv,.pCode=mesh_indirect_convert_spv};
    VkShaderModule shader;
    VK(vkCreateShaderModule(dev,&info,NULL,&shader));
    VkComputePipelineCreateInfo pipeline = {.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=shader,.pName="main"},
        .layout=draw.layout};
    VK(vkCreateComputePipelines(dev,VK_NULL_HANDLE,1,&pipeline,NULL,&draw.pipeline));
    vkDestroyShaderModule(dev,shader,NULL);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,draw.pipeline);
    vkCmdPushConstants(cb,draw.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof constants,constants);
    vkCmdDispatch(cb,1,1,1);
    VkMemoryBarrier ready = {.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_SHADER_READ_BIT};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT,
                         0,1,&ready,0,NULL,0,NULL);
    return draw;
}
typedef struct {VkImage image;VkDeviceMemory memory;VkImageView view;} image;
static image make_image(unsigned fmt,unsigned w,unsigned h,unsigned levels,unsigned layers,unsigned aspect,unsigned type,unsigned usage,const unsigned swz[4]) {
    image out;VkImageCreateInfo ci={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,.format=fmt,
        .extent={w,h,1},.mipLevels=levels,.arrayLayers=layers,.samples=1,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=usage};
    VK(vkCreateImage(dev,&ci,NULL,&out.image));VkMemoryRequirements req;vkGetImageMemoryRequirements(dev,out.image,&req);
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=memtype(req.memoryTypeBits,0)};
    VK(vkAllocateMemory(dev,&ai,NULL,&out.memory));VK(vkBindImageMemory(dev,out.image,out.memory,0));
    VkImageViewCreateInfo vi={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=out.image,.viewType=type,.format=fmt,
        .subresourceRange={aspect,0,levels,0,layers}};
    if(swz)vi.components=(VkComponentMapping){swz[0],swz[1],swz[2],swz[3]};
    VK(vkCreateImageView(dev,&vi,NULL,&out.view));return out;
}
static void free_image(image im) {vkDestroyImageView(dev,im.view,NULL);vkDestroyImage(dev,im.image,NULL);vkFreeMemory(dev,im.memory,NULL);}
static void transition(VkCommandBuffer cb,VkImage im,unsigned aspect,unsigned levels,unsigned layers) {
    VkImageMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout=VK_IMAGE_LAYOUT_UNDEFINED,.newLayout=VK_IMAGE_LAYOUT_GENERAL,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=im,.subresourceRange={aspect,0,levels,0,layers}};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&barrier);
}

typedef struct {
    VkViewport viewport;
    VkRect2D scissor;
    VkCullModeFlags cull;
    VkFrontFace front;
    unsigned rows;
} depth_raster;

static void read_depth_raster_row(depth_raster *state, const char *line) {
    unsigned row = 0;
    if (!strncmp(line, "attachments ", 12)) {
        unsigned colors, depth_format, samples, width, height;
        CHECK(sscanf(line, "attachments %u %u %u %u %u", &colors, &depth_format,
                     &samples, &width, &height) == 5);
        CHECK(colors == 1 && depth_format == VK_FORMAT_D32_SFLOAT && samples == 1 &&
              width == 854 && height == 480);
        row = 1;
    } else if (!strncmp(line, "color ", 6)) {
        unsigned attachment, format, mask;
        CHECK(sscanf(line, "color %u %u %u", &attachment, &format, &mask) == 3);
        CHECK(attachment == 0 && format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && mask == 0);
        row = 2;
    } else if (!strncmp(line, "raster ", 7)) {
        unsigned cull, front, mode, test, write, compare;
        CHECK(sscanf(line, "raster %u %u %u %u %u %u", &cull, &front, &mode,
                     &test, &write, &compare) == 6);
        CHECK(cull <= VK_CULL_MODE_FRONT_AND_BACK && front <= 1 && mode == 2 &&
              test == 1 && write == 1 && compare == 2); // NVN LESS
        state->cull = cull;
        state->front = front ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
        row = 4;
    } else if (!strncmp(line, "viewport ", 9)) {
        VkViewport *vp = &state->viewport;
        CHECK(sscanf(line, "viewport %f %f %f %f %f %f", &vp->x, &vp->y,
                     &vp->width, &vp->height, &vp->minDepth, &vp->maxDepth) == 6);
        // With a full-size viewport, the two host Y-flip paths produce the
        // same rectangle. For a subrectangle we would need the origin mode.
        CHECK(vp->x == 0 && vp->y == 0 && vp->width == 854 && vp->height == 480 &&
              vp->minDepth >= 0 && vp->minDepth <= 1 && vp->maxDepth >= 0 && vp->maxDepth <= 1);
        row = 8;
    } else if (!strncmp(line, "scissor ", 8)) {
        VkRect2D *sc = &state->scissor;
        CHECK(sscanf(line, "scissor %d %d %u %u", &sc->offset.x, &sc->offset.y,
                     &sc->extent.width, &sc->extent.height) == 4);
        CHECK(sc->offset.x >= 0 && sc->offset.y >= 0 &&
              (uint64_t)sc->offset.x + sc->extent.width <= 854 &&
              (uint64_t)sc->offset.y + sc->extent.height <= 480);
        row = 16;
    }
    CHECK(!(state->rows & row));
    state->rows |= row;
}

int main(int argc,char **argv) {
    CHECK(argc>=2 && argc<=4);setbuf(stdout,NULL);
    int discard=argc==4 && !strcmp(argv[3],"discard");
    int real=argc==4 && !strcmp(argv[3],"real");
    const char *depth_path = getenv("DM_MESH_DEPTH_IN");
    float *initial_depth = depth_path ? load_depth_input(depth_path) : NULL;
    const size_t depth_bytes = DEPTH_PIXELS * sizeof(float);
    const char *viewport_direction = getenv("DM_MESH_CAPTURE_VIEWPORT");
    const char *clip_mode = getenv("DM_MESH_CLIP_NEGATIVE_ONE");
    if (clip_mode) CHECK(!strcmp(clip_mode, "0") || !strcmp(clip_mode, "1"));
    int negative_one = clip_mode && !strcmp(clip_mode, "1");
    const char *indirect_mode = getenv("DM_MESH_INDIRECT");
    if (indirect_mode) CHECK(!strcmp(indirect_mode,"0") || !strcmp(indirect_mode,"1"));
    int indirect = indirect_mode && !strcmp(indirect_mode,"1");
    uint32_t first = 0;
    depth_raster state = {.viewport = {0,0,854,480,0,1}, .scissor = {{0,0},{854,480}},
                          .front = VK_FRONT_FACE_COUNTER_CLOCKWISE};
    if (viewport_direction)
        CHECK(!discard && (!strcmp(viewport_direction, "positive") || !strcmp(viewport_direction, "negative")));
    char path[2048],line[2048];snprintf(path,sizeof path,"%s.tsv",argv[1]);FILE *f=fopen(path,"r");CHECK(f);
    unsigned dynamic=getenv("DM_MESH_DYNAMIC") && atoi(getenv("DM_MESH_DYNAMIC"));
    struct {unsigned stage,binding,type;size_t bytes,offset;char name[128];VkBuffer buf;VkDeviceMemory memory;} inputs[32];unsigned count=0,groups=0;
    // V2 pool fixtures are read-only: descriptor copies need not alias raw
    // pools. Their preparer proves guest inputs have no shader stores; every
    // pool and descriptor is also dumped for an unchanged-input comparison.
    struct {uint64_t guest;size_t bytes;char name[128];VkBuffer buffer;VkDeviceMemory memory;void *before;} pools[16];
    unsigned npool=0,version=1,readonly_pools=0;int map_binding=-1;
    unsigned texture_binding=0,texture_fmt=0,texture_w=0,texture_h=0,texture_type=0,texture_aspect=0,texture_levels=0,texture_layers=0,texture_swz[4];
    char texture_name[128]="",sampler_name[128]="";
    while(fgets(line,sizeof line,f)) {
        if (viewport_direction) read_depth_raster_row(&state, line);
        unsigned stage,binding,type;unsigned long long offset,bytes;char name[128];
        if(sscanf(line,"capture %u",&version)==1){CHECK(version==1 || version==2);continue;}
        if(sscanf(line,"readonly_pools %u",&readonly_pools)==1){CHECK(version==2 && readonly_pools==1);continue;}
        if(!strncmp(line,"pool ",5)){
            unsigned index;unsigned long long guest;
            CHECK(version==2 && npool<16 && sscanf(line,"pool %u %llu %llu %127s",&index,&guest,&bytes,name)==4 && index==npool && bytes && bytes<=64u*1024u*1024u && guest+bytes>=guest);
            for(unsigned i=0;i<npool;i++)CHECK(guest>=pools[i].guest+pools[i].bytes || pools[i].guest>=guest+bytes);
            pools[npool].guest=guest;pools[npool].bytes=(size_t)bytes;strcpy(pools[npool++].name,name);continue;
        }
        if(!strncmp(line,"global_memory ",14)){
            char kind[16];CHECK(version==2 && map_binding<0 && sscanf(line,"global_memory %u %u %15s",&stage,&binding,kind)==3 && stage==7 && !strcmp(kind,"map"));map_binding=(int)binding;continue;
        }
        CHECK(strncmp(line,"alias ",6)); // writable/aliased fixtures use vk_compute_replay
        if(sscanf(line,"args %u %u",&groups,&first)>=1)continue;
        if(sscanf(line,"buffer %u %u %u %llu %llu %127s",&stage,&binding,&type,&offset,&bytes,name)==6 && (stage==7 || (real && stage==1))) {
            CHECK(count<32 && strcmp(name,"omitted") && (type==6 || type==7));
            inputs[count].stage=stage;inputs[count].binding=binding;inputs[count].type=type;inputs[count].bytes=bytes;inputs[count].offset=0;
            if(dynamic && type==6 && !(stage==1 && binding==0)){inputs[count].type=8;inputs[count].offset=offset;}
            strcpy(inputs[count++].name,name);
        }
        if(real && !strncmp(line,"image ",6)) {
            unsigned view_fmt,base_level,base_layer,storage;
            CHECK(!texture_fmt && sscanf(line,"image %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %127s %127s",
                &stage,&texture_binding,&texture_fmt,&view_fmt,&texture_w,&texture_h,&texture_type,&texture_aspect,&base_level,&texture_levels,
                &base_layer,&texture_layers,&texture_swz[0],&texture_swz[1],&texture_swz[2],&texture_swz[3],&storage,texture_name,sampler_name)==19);
            CHECK(stage==1 && !storage && texture_fmt==view_fmt && texture_fmt==VK_FORMAT_BC3_SRGB_BLOCK && !base_level && !base_layer && texture_levels<=32);
            CHECK(strcmp(texture_name,"omitted") && strcmp(sampler_name,"omitted"));
        }
    }CHECK(!fclose(f) && count && groups && (!npool || (readonly_pools && map_binding>=0)));
    if (real && !texture_fmt) {
        fprintf(stderr, "real-fragment replay requires the captured BC3 image and sampler row\n");
        return 2;
    }
    if (viewport_direction) {
        CHECK(state.rows == 31);
        if (!strcmp(viewport_direction, "negative")) {
            state.viewport.y += state.viewport.height;
            state.viewport.height = -state.viewport.height;
        }
        printf("captured depth raster: viewport=%s cull=%u front=%u scissor=%d,%d %ux%u\n",
               viewport_direction, state.cull, state.front, state.scissor.offset.x, state.scissor.offset.y,
               state.scissor.extent.width, state.scissor.extent.height);
    }
    if(map_binding>=0){unsigned found=0;CHECK(npool);for(unsigned i=0;i<count;i++)found+=inputs[i].stage==7 && (int)inputs[i].binding==map_binding;CHECK(found==1);}
    const char *layer="VK_LAYER_KHRONOS_validation",*debug=VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="mesh capture isolation",.apiVersion=VK_API_VERSION_1_2};
    VkInstanceCreateInfo ici={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app,
        .enabledLayerCount=1,.ppEnabledLayerNames=&layer,.enabledExtensionCount=1,.ppEnabledExtensionNames=&debug};
    VkInstance instance;VK(vkCreateInstance(&ici,NULL,&instance));
    PFN_vkCreateDebugUtilsMessengerEXT create_debug=(PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT");CHECK(create_debug);
    VkDebugUtilsMessengerCreateInfoEXT mi={.sType=VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
        .messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,.pfnUserCallback=message};
    VkDebugUtilsMessengerEXT messenger;VK(create_debug(instance,&mi,NULL,&messenger));
    unsigned n=1;VkPhysicalDevice pd;VK(vkEnumeratePhysicalDevices(instance,&n,&pd));CHECK(n);
    vkGetPhysicalDeviceMemoryProperties(pd,&memory);
    VkPhysicalDeviceDepthClipControlFeaturesEXT clip_features = {
        .sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT};
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
        .pNext=negative_one ? &clip_features : NULL};
    VkPhysicalDeviceVulkan12Features available12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&mesh};
    VkPhysicalDeviceFeatures2 features={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&available12};
    vkGetPhysicalDeviceFeatures2(pd,&features);CHECK(mesh.meshShader);
    CHECK(!negative_one || clip_features.depthClipControl);
    mesh.taskShader=mesh.multiviewMeshShader=mesh.primitiveFragmentShadingRateMeshShader=mesh.meshShaderQueries=0;
    CHECK(!real || features.features.textureCompressionBC);
    unsigned robust=getenv("DM_MESH_ROBUST") && atoi(getenv("DM_MESH_ROBUST"));
    CHECK(!robust || features.features.robustBufferAccess);
    const char *output_prefix=getenv("DM_MESH_OUTPUT_PREFIX");
    CHECK(!output_prefix || features.features.vertexPipelineStoresAndAtomics);
    use_address=npool!=0 || indirect;
    CHECK(!use_address || available12.bufferDeviceAddress);
    CHECK(!npool || features.features.shaderInt64);
    VkPhysicalDeviceMeshShaderPropertiesEXT mesh_props = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props = {.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&mesh_props};
    vkGetPhysicalDeviceProperties2(pd,&props);
    uint32_t group_limit=mesh_props.maxMeshWorkGroupTotalCount;
    if(mesh_props.maxMeshWorkGroupCount[0]<group_limit)group_limit=mesh_props.maxMeshWorkGroupCount[0];
    CHECK(groups<=group_limit && first<=UINT32_MAX-(groups-1));
    VkPhysicalDeviceFeatures enabled={.robustBufferAccess=robust,.textureCompressionBC=real,
        .vertexPipelineStoresAndAtomics=output_prefix!=NULL,
        .shaderInt64=npool!=0,
        .shaderImageGatherExtended=features.features.shaderImageGatherExtended};
    VkQueueFamilyProperties queues[32];n=32;vkGetPhysicalDeviceQueueFamilyProperties(pd,&n,queues);unsigned qf=0;
    VkQueueFlags required=VK_QUEUE_GRAPHICS_BIT|(indirect?VK_QUEUE_COMPUTE_BIT:0);
    while(qf<n && (queues[qf].queueFlags&required)!=required)qf++;CHECK(qf<n);
    float priority=1;VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=qf,.queueCount=1,.pQueuePriorities=&priority};
    const char *extensions[]={VK_EXT_MESH_SHADER_EXTENSION_NAME,VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME};
    VkPhysicalDeviceVulkan12Features enabled12={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,.pNext=&mesh,.bufferDeviceAddress=use_address};
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=&enabled12,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi,
        .enabledExtensionCount=negative_one ? 2u : 1u,.ppEnabledExtensionNames=extensions,.pEnabledFeatures=&enabled};
    VK(vkCreateDevice(pd,&di,NULL,&dev));VkQueue queue;vkGetDeviceQueue(dev,qf,0,&queue);
    for(unsigned i=0;i<npool;i++){
        snprintf(path,sizeof path,"%s.%s",argv[1],pools[i].name);size_t bytes;pools[i].before=load(path,&bytes);CHECK(bytes==pools[i].bytes);
        pools[i].buffer=buffer(bytes,pools[i].before);pools[i].memory=allocated_memory[allocated_count-1];
    }
    VkDescriptorSetLayoutBinding bindings[2][32];unsigned nbindings[2]={0};VkDescriptorBufferInfo infos[32];VkWriteDescriptorSet writes[32];
    for(unsigned i=0;i<count;i++) {
        snprintf(path,sizeof path,"%s.%s",argv[1],inputs[i].name);size_t bytes;void *data=load(path,&bytes);CHECK(bytes==inputs[i].bytes);
        if(inputs[i].stage==7 && (int)inputs[i].binding==map_binding){
            CHECK(inputs[i].type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && (bytes==4096u*32u || bytes==8192u*32u));uint64_t *table=data;
            for(size_t row=0;row<bytes/32;row++){
                uint64_t lo=table[row*4],hi=table[row*4+1];table[row*4+2]=0;if(lo>=hi)continue;
                unsigned i=0;while(i<npool && (pools[i].guest!=lo || pools[i].guest+pools[i].bytes!=hi))i++;CHECK(i<npool);
                VkBufferDeviceAddressInfo address={.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=pools[i].buffer};uint64_t actual=vkGetBufferDeviceAddress(dev,&address);CHECK(actual);table[row*4+2]=actual-lo;
            }
        }
        if(inputs[i].offset){void *padded=calloc(1,bytes+inputs[i].offset);CHECK(padded);memcpy((char *)padded+inputs[i].offset,data,bytes);inputs[i].buf=buffer(bytes+inputs[i].offset,padded);free(padded);}
        else inputs[i].buf=buffer(bytes,data);
        inputs[i].memory=allocated_memory[allocated_count-1];free(data);
        unsigned s=inputs[i].stage==7;bindings[s][nbindings[s]++]=(VkDescriptorSetLayoutBinding){.binding=inputs[i].binding,.descriptorType=inputs[i].type,.descriptorCount=1,.stageFlags=s?VK_SHADER_STAGE_MESH_BIT_EXT:VK_SHADER_STAGE_FRAGMENT_BIT};
        infos[i]=(VkDescriptorBufferInfo){inputs[i].buf,0,bytes};
    }
    VkDescriptorSetLayout layouts[3];VkDescriptorSetLayoutCreateInfo li={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    VK(vkCreateDescriptorSetLayout(dev,&li,NULL,&layouts[0]));
    if(real)bindings[0][nbindings[0]++]=(VkDescriptorSetLayoutBinding){texture_binding,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL};
    for(unsigned i=0;i<2;i++){li.bindingCount=nbindings[i];li.pBindings=bindings[i];VK(vkCreateDescriptorSetLayout(dev,&li,NULL,&layouts[i+1]));}
    VkPushConstantRange push={VK_SHADER_STAGE_MESH_BIT_EXT,0,8};VkPipelineLayout layout;
    VkPipelineLayoutCreateInfo pli={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=3,.pSetLayouts=layouts,.pushConstantRangeCount=1,.pPushConstantRanges=&push};
    VK(vkCreatePipelineLayout(dev,&pli,NULL,&layout));
    VkDescriptorPoolSize sizes[4]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,32},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,32},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,32}};
    VkDescriptorPoolCreateInfo dpi={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=2,.poolSizeCount=4,.pPoolSizes=sizes};
    VkDescriptorPool pool;VK(vkCreateDescriptorPool(dev,&dpi,NULL,&pool));VkDescriptorSet sets[2];
    VkDescriptorSetAllocateInfo dai={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=pool,.descriptorSetCount=2,.pSetLayouts=&layouts[1]};
    VK(vkAllocateDescriptorSets(dev,&dai,sets));
    for(unsigned i=0;i<count;i++)writes[i]=(VkWriteDescriptorSet){.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[inputs[i].stage==7],.dstBinding=inputs[i].binding,.descriptorCount=1,.descriptorType=inputs[i].type,.pBufferInfo=&infos[i]};
    vkUpdateDescriptorSets(dev,count,writes,0,NULL);
    snprintf(path,sizeof path,"%s.stage7.spv",argv[1]);size_t bytes;void *code=load(argc>=3?argv[2]:path,&bytes);CHECK(!(bytes&3));
    if(indirect){
        CHECK(bytes/4<=UINT32_MAX);
        uint32_t words=0;
        uint32_t *transformed=spv_mesh_indirect(code,(uint32_t)(bytes/4),&words);
        CHECK(transformed && words);
        free(code);code=transformed;bytes=(size_t)words*4;
    }
    VkShaderModuleCreateInfo si={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=bytes,.pCode=code};VkShaderModule shader;
    VK(vkCreateShaderModule(dev,&si,NULL,&shader));free(code);
    // Attachmentless pass exercises mesh output assembly without game textures.
    snprintf(path,sizeof path,"%s.stage1.spv",argv[1]);
    const char *fragment_path = getenv("DM_MESH_FRAGMENT_SPV");
    const char *color_out = getenv("DM_MESH_COLOR_OUT");
    CHECK(!color_out || (!discard && fragment_path));
    if (!fragment_path) fragment_path = real ? path : "mesh-isolate.frag.spv";
    code=load(fragment_path,&bytes);si.codeSize=bytes;si.pCode=code;VkShaderModule fragment;
    VK(vkCreateShaderModule(dev,&si,NULL,&fragment));free(code);
    image color=make_image(VK_FORMAT_B10G11R11_UFLOAT_PACK32,854,480,1,1,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_VIEW_TYPE_2D,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|(color_out?VK_IMAGE_USAGE_TRANSFER_SRC_BIT:0),NULL);
    VkImageUsageFlags depth_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (initial_depth) depth_usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image depth=make_image(VK_FORMAT_D32_SFLOAT,DEPTH_WIDTH,DEPTH_HEIGHT,1,1,VK_IMAGE_ASPECT_DEPTH_BIT,VK_IMAGE_VIEW_TYPE_2D,depth_usage,NULL);
    VkAttachmentDescription attachments[2]={
        {.format=VK_FORMAT_B10G11R11_UFLOAT_PACK32,.samples=1,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_GENERAL},
        {.format=VK_FORMAT_D32_SFLOAT,.samples=1,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_GENERAL}};
    VkAttachmentReference cr={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},dr={1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,.colorAttachmentCount=1,.pColorAttachments=&cr,.pDepthStencilAttachment=&dr};
    VkRenderPassCreateInfo ri={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,.attachmentCount=2,.pAttachments=attachments,.subpassCount=1,.pSubpasses=&subpass};
    VkSubpassDependency load_dependency = {
        .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    if (initial_depth) {
        attachments[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
        attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ri.dependencyCount = 1;
        ri.pDependencies = &load_dependency;
    }
    VkRenderPass pass;VK(vkCreateRenderPass(dev,&ri,NULL,&pass));
    VkImageView views[2]={color.view,depth.view};
    VkFramebufferCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=pass,.attachmentCount=2,.pAttachments=views,.width=854,.height=480,.layers=1};VkFramebuffer framebuffer;
    VK(vkCreateFramebuffer(dev,&fi,NULL,&framebuffer));
    VkPipelineViewportDepthClipControlCreateInfoEXT clip = {
        .sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT,.negativeOneToOne=VK_TRUE};
    VkPipelineViewportStateCreateInfo vp={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .pNext=negative_one ? &clip : NULL,.viewportCount=1,.pViewports=&state.viewport,.scissorCount=1,.pScissors=&state.scissor};
    VkPipelineRasterizationStateCreateInfo raster={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.rasterizerDiscardEnable=discard,.polygonMode=VK_POLYGON_MODE_FILL,.cullMode=state.cull,.frontFace=state.front,.lineWidth=1};
    VkPipelineMultisampleStateCreateInfo samples={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=1};
    VkPipelineDepthStencilStateCreateInfo ds={.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,.depthTestEnable=1,.depthWriteEnable=1,.depthCompareOp=VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState ba={.colorWriteMask=color_out ?
        VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT : 0};
    VkPipelineColorBlendStateCreateInfo blend={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,.pAttachments=&ba};
    VkPipelineShaderStageCreateInfo stages[2]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_MESH_BIT_EXT,.module=shader,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=fragment,.pName="main"}};
    VkGraphicsPipelineCreateInfo pi={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.stageCount=discard?1u:2u,.pStages=stages,.pViewportState=&vp,.pRasterizationState=&raster,.pMultisampleState=&samples,.pDepthStencilState=&ds,.pColorBlendState=&blend,.layout=layout,.renderPass=pass};
    VkPipeline pipeline;VK(vkCreateGraphicsPipelines(dev,VK_NULL_HANDLE,1,&pi,NULL,&pipeline));
    CHECK(!errors);VkCommandPool cp;VkCommandPoolCreateInfo ci={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=qf};VK(vkCreateCommandPool(dev,&ci,NULL,&cp));
    VkCommandBuffer cb;VkCommandBufferAllocateInfo cai={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=cp,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};VK(vkAllocateCommandBuffers(dev,&cai,&cb));
    VkCommandBufferBeginInfo bi={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};VK(vkBeginCommandBuffer(cb,&bi));
    VkBufferImageCopy depth_copy = {.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1},
        .imageExtent={DEPTH_WIDTH,DEPTH_HEIGHT,1}};
    if (initial_depth) {
        VkBuffer upload = buffer(depth_bytes, initial_depth);
        transition(cb, depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, 1, 1);
        vkCmdCopyBufferToImage(cb, upload, depth.image, VK_IMAGE_LAYOUT_GENERAL, 1, &depth_copy);
    }
    image texture={0};VkSampler sampler=VK_NULL_HANDLE;
    if(real) {
        texture=make_image(texture_fmt,texture_w,texture_h,texture_levels,texture_layers,texture_aspect,texture_type,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,texture_swz);
        snprintf(path,sizeof path,"%s.%s",argv[1],texture_name);void *data=load(path,&bytes);VkBuffer upload=buffer(bytes,data);free(data);
        transition(cb,texture.image,texture_aspect,texture_levels,texture_layers);
        VkBufferImageCopy copies[32];size_t offset=0;
        for(unsigned i=0;i<texture_levels;i++) {
            unsigned w=texture_w>>i,h=texture_h>>i;w=w?w:1;h=h?h:1;offset=(offset+15)&~(size_t)15;
            copies[i]=(VkBufferImageCopy){.bufferOffset=offset,.imageSubresource={texture_aspect,i,0,texture_layers},.imageExtent={w,h,1}};
            offset+=(size_t)((w+3)/4)*((h+3)/4)*16*texture_layers;
        }CHECK(offset==bytes);
        vkCmdCopyBufferToImage(cb,upload,texture.image,VK_IMAGE_LAYOUT_GENERAL,texture_levels,copies);
        VkMemoryBarrier mb={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_SHADER_READ_BIT};
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&mb,0,NULL,0,NULL);
        typedef struct {uint8_t minf,magf,ws,wt,wr,cmp_mode,cmp_func,reduction;float lod_min,lod_max,lod_bias,aniso,border[4];} sampler_parameters;
        snprintf(path,sizeof path,"%s.%s",argv[1],sampler_name);sampler_parameters *sp=load(path,&bytes);
        CHECK(bytes==sizeof *sp && sp->ws==1 && sp->wt==1 && sp->wr==1 && sp->aniso<=1 && !sp->cmp_mode && !sp->reduction);
        VkSamplerCreateInfo sci={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.magFilter=sp->magf?VK_FILTER_LINEAR:VK_FILTER_NEAREST,
            .minFilter=(sp->minf==1 || sp->minf==3 || sp->minf==5)?VK_FILTER_LINEAR:VK_FILTER_NEAREST,
            .mipmapMode=sp->minf>=4?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT,.addressModeV=VK_SAMPLER_ADDRESS_MODE_REPEAT,.addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .mipLodBias=sp->lod_bias,.minLod=sp->lod_min,.maxLod=sp->minf<=1?.25f:sp->lod_max};
        VK(vkCreateSampler(dev,&sci,NULL,&sampler));free(sp);
        VkDescriptorImageInfo ii={sampler,texture.view,VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[0],.dstBinding=texture_binding,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&ii};
        vkUpdateDescriptorSets(dev,1,&wr,0,NULL);
    }
    VkClearValue clears[2]={{{{0,0,0,0}}},{.depthStencil={1,0}}};
    indirect_draw converted={0};
    if(indirect)converted=convert_mesh_command(cb,groups,first,group_limit);
    VkRenderPassBeginInfo begin={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=pass,.framebuffer=framebuffer,.renderArea={{0,0},{854,480}},.clearValueCount=2,.pClearValues=clears};
    vkCmdBeginRenderPass(cb,&begin,VK_SUBPASS_CONTENTS_INLINE);vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    uint32_t offsets[32];unsigned noffsets=0;
    for(unsigned stage_index=0;stage_index<2;stage_index++)for(unsigned binding=0;binding<256;binding++)for(unsigned i=0;i<count;i++)
        if(inputs[i].type==8 && (inputs[i].stage==7)==stage_index && inputs[i].binding==binding){CHECK(inputs[i].offset<=UINT32_MAX);offsets[noffsets++]=(uint32_t)inputs[i].offset;}
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,1,2,sets,noffsets,offsets);
    if(indirect){
        vkCmdPushConstants(cb,layout,VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof converted.snapshot_address,&converted.snapshot_address);
        PFN_vkCmdDrawMeshTasksIndirectEXT draw=(PFN_vkCmdDrawMeshTasksIndirectEXT)vkGetDeviceProcAddr(dev,"vkCmdDrawMeshTasksIndirectEXT");
        CHECK(draw);draw(cb,converted.command,0,1,sizeof(VkDrawMeshTasksIndirectCommandEXT));
    }else{
        uint32_t args[2]={first,groups};
        vkCmdPushConstants(cb,layout,VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof args,args);
        PFN_vkCmdDrawMeshTasksEXT draw=(PFN_vkCmdDrawMeshTasksEXT)vkGetDeviceProcAddr(dev,"vkCmdDrawMeshTasksEXT");
        CHECK(draw);draw(cb,groups,1,1);
    }
    vkCmdEndRenderPass(cb);
    size_t readback_bytes=color_out ? depth_bytes*2 : depth_bytes;
    void *empty=calloc(1,readback_bytes);CHECK(empty);VkBuffer readback=buffer(readback_bytes,empty);free(empty);
    VkDeviceMemory readback_memory=allocated_memory[allocated_count-1];
    VkImageMemoryBarrier rb={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout=VK_IMAGE_LAYOUT_GENERAL,.newLayout=VK_IMAGE_LAYOUT_GENERAL,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .image=depth.image,.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&rb);
    vkCmdCopyImageToBuffer(cb,depth.image,VK_IMAGE_LAYOUT_GENERAL,readback,1,&depth_copy);
    if(color_out){
        VkImageMemoryBarrier color_ready=rb;
        color_ready.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        color_ready.image=color.image;
        color_ready.subresourceRange.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,0,NULL,0,NULL,1,&color_ready);
        VkBufferImageCopy color_copy=depth_copy;
        color_copy.bufferOffset=depth_bytes;
        color_copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
        vkCmdCopyImageToBuffer(cb,color.image,VK_IMAGE_LAYOUT_GENERAL,readback,1,&color_copy);
    }
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
    VK(vkEndCommandBuffer(cb));CHECK(!errors);
    VkFence fence;VkFenceCreateInfo fci={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VK(vkCreateFence(dev,&fci,NULL,&fence));
    VkSubmitInfo submit={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cb};
    printf("submitting %u groups first=%u discard=%d robust=%u dynamic=%u clip_negative_one=%d indirect=%d\n",
           groups,first,discard,robust,dynamic,negative_one,indirect);VK(vkQueueSubmit(queue,1,&submit,fence));
    VkResult result=vkWaitForFences(dev,1,&fence,VK_TRUE,10000000000ull);
    printf("fence result=%d validation_errors=%u\n",result,errors);
    if(result || errors)return 1;
    if(indirect){
        const uint32_t expected[5]={groups,1,1,groups,first};
        void *mapped;
        VK(vkMapMemory(dev,converted.command_memory,0,sizeof expected,0,&mapped));
        CHECK(!memcmp(mapped,expected,sizeof expected));
        vkUnmapMemory(dev,converted.command_memory);
        printf("verified EXT command {%u,1,1} and NV snapshot {%u,%u}\n",groups,groups,first);
        vkDestroyPipeline(dev,converted.pipeline,NULL);vkDestroyPipelineLayout(dev,converted.layout,NULL);
    }
    void *pixels;VK(vkMapMemory(dev,readback_memory,0,readback_bytes,0,&pixels));
    uint64_t hash=14695981039346656037ull;unsigned changed=0,nonfinite=0;
    for(size_t i=0;i<depth_bytes;i++)hash=(hash^((unsigned char *)pixels)[i])*1099511628211ull;
    for(size_t i=0;i<depth_bytes/4;i++){
        float z=((float *)pixels)[i];
        changed+=initial_depth ? memcmp((float *)pixels+i,initial_depth+i,sizeof z)!=0 : z!=1.0f;
        nonfinite+=!isfinite(z);
    }
    free(initial_depth);
    printf("depth hash=%016llx changed=%u nonfinite=%u\n",(unsigned long long)hash,changed,nonfinite);
    const char *depth_out=getenv("DM_MESH_DEPTH_OUT");
    if(depth_out){FILE *output=fopen(depth_out,"wb");CHECK(output && fwrite(pixels,1,depth_bytes,output)==depth_bytes && !fclose(output));}
    if(color_out){
        FILE *output=fopen(color_out,"wb");
        CHECK(output && fwrite((char *)pixels+depth_bytes,1,depth_bytes,output)==depth_bytes && !fclose(output));
    }
    vkUnmapMemory(dev,readback_memory);
    if(output_prefix)for(unsigned i=0;i<count;i++){
        void *mapped;VK(vkMapMemory(dev,inputs[i].memory,0,inputs[i].bytes+inputs[i].offset,0,&mapped));
        snprintf(path,sizeof path,"%s.s%u.b%u.after.bin",output_prefix,inputs[i].stage,inputs[i].binding);
        FILE *output=fopen(path,"wb");CHECK(output && fwrite((char*)mapped+inputs[i].offset,1,inputs[i].bytes,output)==inputs[i].bytes && !fclose(output));
        vkUnmapMemory(dev,inputs[i].memory);
    }
    for(unsigned i=0;i<npool;i++){
        void *mapped;VK(vkMapMemory(dev,pools[i].memory,0,pools[i].bytes,0,&mapped));CHECK(!memcmp(mapped,pools[i].before,pools[i].bytes));
        if(output_prefix){snprintf(path,sizeof path,"%s.p%u.after.bin",output_prefix,i);FILE *output=fopen(path,"wb");CHECK(output && fwrite(mapped,1,pools[i].bytes,output)==pools[i].bytes && !fclose(output));}
        vkUnmapMemory(dev,pools[i].memory);free(pools[i].before);
    }
    VK(vkDeviceWaitIdle(dev));vkDestroyFence(dev,fence,NULL);vkDestroyCommandPool(dev,cp,NULL);
    vkDestroyPipeline(dev,pipeline,NULL);vkDestroyShaderModule(dev,shader,NULL);vkDestroyShaderModule(dev,fragment,NULL);
    vkDestroyFramebuffer(dev,framebuffer,NULL);vkDestroyRenderPass(dev,pass,NULL);free_image(color);free_image(depth);
    if(real){vkDestroySampler(dev,sampler,NULL);free_image(texture);}
    vkDestroyDescriptorPool(dev,pool,NULL);vkDestroyPipelineLayout(dev,layout,NULL);
    for(unsigned i=0;i<3;i++)vkDestroyDescriptorSetLayout(dev,layouts[i],NULL);
    for(unsigned i=0;i<allocated_count;i++){vkDestroyBuffer(dev,allocated_buffers[i],NULL);vkFreeMemory(dev,allocated_memory[i],NULL);}
    vkDestroyDevice(dev,NULL);
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_debug=(PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT");
    destroy_debug(instance,messenger,NULL);vkDestroyInstance(instance,NULL);return errors?1:0;
}
