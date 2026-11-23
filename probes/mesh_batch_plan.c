// CPU control-flow/hazard proof of the production planner. Vulkan resolution
// and shader/program objects are mocked; command records use the real NVN ABI.
// GPU image and argument semantics are checked by --mesh-batches separately.
#include <stdio.h>
#include <stdlib.h>
#include "nvn_obj.h"
typedef uint64_t VkBuffer, VkDeviceSize;
enum { RD_STORAGE=3, RD_STORAGE_TBUF=5, RK_GMEM_LOG=18 };
typedef struct { unsigned kind,desc,flags; } dmsv_bind;
typedef struct {
    uint64_t key; int xfb,raw_writer,nbind;
    const dmsv_bind *b;
    struct { unsigned task_input,payload_bytes; } mesh;
} vkshader_t;
static vkshader_t shaders[8];
static struct { vkshader_t *sh[8]; } S;
static struct { int has_task; struct { unsigned maxTaskWorkGroupCount[3],maxTaskWorkGroupTotalCount,maxMeshWorkGroupCount[3],maxMeshWorkGroupTotalCount; } mesh; } V;
static uint64_t g_set_epoch=1;
static int mesh_indirect_metrics(void) { return 0; }
#define VKLOG(...) do { printf(__VA_ARGS__); putchar('\n'); } while(0)
static int vk_buf_at(uint64_t a,uint64_t n,VkBuffer *buffer,VkDeviceSize *offset) {
    if(a<0x1000 || a>0x2000 || n>0x2000-a)return 0;
    *buffer=1;*offset=a-0x1000;return 1;
}
static uint64_t key64(const uint8_t *p) { uint64_t k;memcpy(&k,p,8);return k; }
int prog_key(const prog_t *p,unsigned i,uint8_t out[8]) {
    if(i>=p->nstage)return 0;memcpy(out,&p->sd[i].data,8);return 1;
}
int vk_shader_stage(uint64_t key) { return key==1?7:key==2?6:key==3?1:key==4?0:-1; }
int prog_stage(const prog_t *p,unsigned i) { return vk_shader_stage(p->sd[i].data); }
static vkshader_t *vk_shader(uint64_t key,int stage) { return key<8 && vk_shader_stage(key)==stage?&shaders[key]:NULL; }
#include "../nxnative/dm/android/gfx_vk_mesh_batch.inc"

static uint8_t commands[131072];static size_t used;static unsigned checks;
static void check(int good,const char *name) { checks++;if(!good){fprintf(stderr,"FAIL %s\n",name);exit(1);} }
static void emit(unsigned op,const void *data,size_t size) {
    size_t n=(size+15)&~7ull;op_hdr h={op,(uint32_t)n};
    memcpy(commands+used,&h,8);if(size && data)memcpy(commands+used+8,data,size);used+=n;
}
static void draw(uint64_t args) { p_draw_mesh_indirect d={args};emit(OP_DRAW_MESH_INDIRECT,&d,sizeof d); }
static void begin(void) {
    memset(commands,0,sizeof commands);used=0;memset(&g_mesh_batch,0,sizeof g_mesh_batch);
    mesh_batch_stream_begin();
    memset(shaders,0,sizeof shaders);memset(&S,0,sizeof S);
    for(unsigned i=1;i<8;i++)shaders[i].key=i;
    S.sh[7]=&shaders[1];S.sh[1]=&shaders[3];
    setenv("DM_VK_MESH_INDIRECT_BATCH","1",1);
}
static unsigned plan(void) { emit(OP_END,NULL,0);return mesh_batch_plan(commands,0x1000); }
int main(void) {
    V.has_task=1;V.mesh.maxMeshWorkGroupCount[0]=100;V.mesh.maxMeshWorkGroupTotalCount=80;
    V.mesh.maxTaskWorkGroupCount[0]=40;V.mesh.maxTaskWorkGroupTotalCount=50;
    begin();draw(0x1000);emit(OP_REPORT_COUNTER,NULL,16);emit(OP_RESET_COUNTER,NULL,8);draw(0x1010);
    check(plan()==2,"completion-only reports and counter resets");
    check(g_mesh_batch.entries[0].limit==80,"mesh device limit");
    for(unsigned op=0;op<OP_COUNT_;op++) {
        if(mesh_batch_state(op) || op==OP_DRAW || op==OP_DRAW_IDX || op==OP_DRAW_MESH || op==OP_DRAW_MESH_INDIRECT)continue;
        begin();draw(0x1000);emit(op,NULL,0);draw(0x1010);
        check(plan()==1,"non-state operation ends run");
    }
    begin();for(unsigned i=0;i<40;i++)draw(0x1000+i*8);check(plan()==32,"draw bound");
    begin();draw(0x1000);for(unsigned i=0;i<512;i++)emit(OP_BEGIN,NULL,0);draw(0x1010);
    check(plan()==1,"operation bound");
    begin();draw(0x1000);op_hdr huge={OP_BEGIN,65536};memcpy(commands+used,&huge,8);used+=65536;draw(0x1010);
    check(plan()==1,"byte bound");
    begin();draw(0x1000);draw(0x1001);check(plan()==1,"unaligned future record");
    begin();draw(0x1000);draw(0x2000);check(plan()==1,"future record outside pool");
    dmsv_bind effects[]={{.flags=4},{.desc=RD_STORAGE},{.desc=RD_STORAGE_TBUF},{.kind=RK_GMEM_LOG}};
    for(unsigned st=0;st<3;st++)for(unsigned effect=0;effect<6;effect++) {
        begin();vkshader_t *s=&shaders[st==0?1:st==1?2:3];
        S.sh[6]=&shaders[2];shaders[1].mesh.task_input=1;
        if(effect<4){s->b=&effects[effect];s->nbind=1;}else if(effect==4)s->xfb=1;else s->raw_writer=1;
        draw(0x1000);draw(0x1010);check(plan()==1,"mesh/task/pixel side effects stop run");
    }
    begin();draw(0x1000);p_bind_program zero={NULL,0};emit(OP_BIND_PROGRAM,&zero,sizeof zero);draw(0x1010);
    check(plan()==2,"zero stage mask preserves bindings");
    begin();draw(0x1000);prog_t task={.nstage=2};task.sd[0].data=1;task.sd[1].data=2;
    shaders[1].mesh.task_input=1;S.sh[6]=&shaders[2];
    p_bind_program task_bind={&task,(1<<7)|(1<<6)};emit(OP_BIND_PROGRAM,&task_bind,sizeof task_bind);draw(0x1010);
    check(plan()==2 && g_mesh_batch.entries[1].limit==40,"masked task binding and task limit");
    check(S.sh[1]==&shaders[3],"lookahead preserves live bindings");
    begin();draw(0x1000);prog_t missing={.nstage=1};missing.sd[0].data=99;
    p_bind_program bad={&missing,255};emit(OP_BIND_PROGRAM,&bad,sizeof bad);draw(0x1010);
    check(plan()==1,"unknown program stops lookahead");
    begin();draw(0x1000);draw(0x1010);setenv("DM_VK_MESH_INDIRECT_BATCH","0",1);
    check(plan()==1,"disabled batching");
    unsetenv("DM_VK_MESH_INDIRECT_BATCH");check(!mesh_batch_on(),"candidate defaults off");
    begin();
    const uint8_t *child=commands+8192,*grandchild=commands+16384;
    draw(0x1000);emit(OP_CALL,&child,8);draw(0x1018);emit(OP_END,NULL,0);
    used=8192;draw(0x1008);emit(OP_CALL,&grandchild,8);emit(OP_END,NULL,0);
    used=16384;draw(0x1010);emit(OP_END,NULL,0);
    check(mesh_batch_plan(commands,0x1000)==4,"nested calls resume both callers");
    check(g_mesh_batch.entries[1].args==0x1008 && g_mesh_batch.entries[2].args==0x1010 &&
        g_mesh_batch.entries[3].args==0x1018,"call traversal preserves draw order");
    begin();draw(0x1000);emit(OP_END,NULL,0);used=8192;draw(0x1010);emit(OP_END,NULL,0);
    mesh_batch_call_begin(child);
    check(mesh_batch_plan(commands,0x1000)==2,"lookahead starting inside child resumes live caller");
    check(g_mesh_depth==1 && g_mesh_returns[0]==child,"scan preserves live ancestry");
    mesh_batch_call_end();
    begin();draw(0x1000);emit(OP_CALL,&child,8);draw(0x1018);emit(OP_END,NULL,0);
    used=8192;draw(0x1008);emit(OP_UPDATE_UB,NULL,16);draw(0x1010);emit(OP_END,NULL,0);
    check(mesh_batch_plan(commands,0x1000)==2,"writer inside child stops lookahead before caller continuation");
    begin();draw(0x1000);emit(OP_JUMP,&child,8);draw(0x1018);emit(OP_END,NULL,0);
    used=8192;draw(0x1008);emit(OP_END,NULL,0);
    check(mesh_batch_plan(commands,0x1000)==2 && g_mesh_batch.entries[1].args==0x1008,"jump follows target instead of fallthrough");
    begin();draw(0x1000);const uint8_t *loop=commands+used;emit(OP_JUMP,&loop,8);
    check(mesh_batch_plan(commands,0x1000)==1,"jump loop is bounded");
    begin();draw(0x1000);loop=commands+used;emit(OP_CALL,&loop,8);
    check(mesh_batch_plan(commands,0x1000)==1,"recursive calls stop at depth bound");
    begin();draw(0x1000);draw(0x1010);emit(OP_END,NULL,0);
    for(unsigned i=0;i<=MESH_BATCH_DEPTH;i++)mesh_batch_call_begin(child);
    check(mesh_batch_plan(commands,0x1000)==1,"deep live ancestry retains single conversion");
    for(unsigned i=0;i<=MESH_BATCH_DEPTH;i++)mesh_batch_call_end();
    begin();draw(0x1000);draw(0x1010);check(plan()==2,"reuse setup");g_mesh_batch.epoch=g_set_epoch;
    mesh_batch_step(OP_VIEWPORTS);check(g_mesh_batch.count==2,"state retains entries");
    mesh_batch_step(OP_REPORT_COUNTER);check(g_mesh_batch.count==2,"report retains entries");
    mesh_batch_step(OP_RESET_COUNTER);check(g_mesh_batch.count==2,"reset retains entries");
    mesh_batch_step(OP_CALL);check(g_mesh_batch.count==2,"call retains planned entries");
    mesh_batch_call_begin(child);mesh_batch_step(OP_END);
    check(g_mesh_batch.count==2,"child return retains planned entries");mesh_batch_call_end();
    mesh_batch_step(OP_END);check(g_mesh_batch.count==0,"root end invalidates entries");
    g_mesh_batch.count=2;
    mesh_batch_step(OP_UPDATE_UB);check(g_mesh_batch.count==0,"writer invalidates entries");
    g_mesh_batch.count=2;g_set_epoch++;mesh_batch_step(OP_VIEWPORTS);
    check(g_mesh_batch.count==0,"new submission invalidates entries");
    printf("mesh batch planner: %u checks passed\n",checks);return 0;
}
