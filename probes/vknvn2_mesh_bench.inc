// Same 128 synthetic draws and complete image bytes for direct, ordered-host
// indirect and GPU-only indirect paths. Setup/JIT are outside timed samples.
static uint64_t mesh_bench_ns(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000ull+(uint64_t)t.tv_nsec;}
static int mesh_bench_compare(const void *a,const void *b){double x=*(const double*)a,y=*(const double*)b;return x>y?1:x<y?-1:0;}
static uint64_t mesh_bench_case(unsigned mode,unsigned count,double *encode,double *wall) {
    uint8_t *memory=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);if(memory==MAP_FAILED)abort();mtl_pool_add(memory,65536);
    tex_t target={.magic=MAGIC('T','E','X',0),.serial=40000+mode+count*10};
    target.d=(nvn_texdesc){.width=32,.height=32,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8};
    prog_t program={.serial=41000+mode,.nstage=2};program.sd[0].data=4;program.sd[1].data=5;
    size_t used=0;
#define MESH_BENCH_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr h={OP,(uint32_t)n};memcpy(memory+used,&h,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
    p_set_rt rt={.n=1};rt.color[0]=&target;MESH_BENCH_EMIT(OP_SET_RT,rt);
    p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=32;MESH_BENCH_EMIT(OP_VIEWPORTS,vp);
    p_scissor sc={0,0,32,32};MESH_BENCH_EMIT(OP_SCISSOR,sc);
    p_clear_color clear={.mask=15,.rgba={0,0,1,1}};MESH_BENCH_EMIT(OP_CLEAR_COLOR,clear);
    p_bind_program bind={&program,0xff};MESH_BENCH_EMIT(OP_BIND_PROGRAM,bind);
    for(unsigned stage=6;stage<=7;stage++){
        uint32_t *cb=(uint32_t*)(memory+4096+stage*512),*sb=cb+64;cb[0]=stage;sb[0]=stage+10;
        p_bind_buf uniform={.stage=stage,.index=0,.addr=(uint64_t)cb,.size=64};MESH_BENCH_EMIT(OP_BIND_UBO,uniform);
        p_bind_buf storage={.stage=stage,.index=0,.addr=(uint64_t)sb,.size=64};MESH_BENCH_EMIT(OP_BIND_SSBO,storage);
    }
    uint64_t address=(uint64_t)(memory+16384);
    p_clear_buf groups={.addr=address,.size=4,.value=count};MESH_BENCH_EMIT(OP_CLEAR_BUF,groups);
    p_clear_buf first={.addr=address+4,.size=4,.value=0x3f800000u};MESH_BENCH_EMIT(OP_CLEAR_BUF,first);
    for(unsigned draw=0;draw<128;draw++){
        if(mode==0){p_draw_mesh d={.first=0x3f800000u,.count=count};MESH_BENCH_EMIT(OP_DRAW_MESH,d);}
        else{p_draw_mesh_indirect d={.args=address};MESH_BENCH_EMIT(OP_DRAW_MESH_INDIRECT,d);}
    }
    op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef MESH_BENCH_EMIT
    if(mode==1)setenv("DM_VK_MESH_INDIRECT_CPU","1",1);else unsetenv("DM_VK_MESH_INDIRECT_CPU");
    mtl_sub_begin();uint64_t start=mesh_bench_ns();mtl_exec(memory);uint64_t encoded=mesh_bench_ns();
    if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();uint64_t finished=mesh_bench_ns();
    *encode=(encoded-start)/1e6;*wall=(finished-start)/1e6;
    uint8_t pixels[4096];NVNcopyRegion region={.width=32,.height=32,.depth=1};mtl_read_texels(&target,0,0,&region,pixels,128,sizeof pixels);
    const uint8_t *center=pixels+(16*32+16)*4;int ok=center[0]==0 && center[1]==(count?255:0) && center[2]==(count?0:255) && center[3]==255;
    if(!ok){fprintf(stderr,"mesh benchmark pixel mismatch\n");abort();}
    uint64_t hash=1469598103934665603ull;for(unsigned i=0;i<sizeof pixels;i++){hash^=pixels[i];hash*=1099511628211ull;}
    mtl_pool_del(memory);munmap(memory,65536);return hash;
}
static void mesh_indirect_benchmark(void) {
    const char *names[]={"direct","host-readback","gpu-indirect"};
    for(unsigned count=0;count<=1;count++){
        uint64_t reference=0;
        for(unsigned mode=0;mode<3;mode++){
            double encode[5],wall[5];uint64_t hash=0;
            for(unsigned sample=0;sample<7;sample++){
                double e,w;uint64_t current=mesh_bench_case(mode,count,&e,&w);if(sample && hash!=current)abort();hash=current;
                if(sample>=2){encode[sample-2]=e;wall[sample-2]=w;}
            }
            if(!mode)reference=hash;int ok=hash==reference;checks++;failed+=!ok;
            qsort(encode,5,sizeof *encode,mesh_bench_compare);qsort(wall,5,sizeof *wall,mesh_bench_compare);
            printf("mesh bench %s count=%u draws=128 encode_p50_ms=%.4f complete_p50_ms=%.4f image=%016llx %s\n",names[mode],count,encode[2],wall[2],(unsigned long long)hash,ok?"PASS":"FAIL");
        }
    }
    unsetenv("DM_VK_MESH_INDIRECT_CPU");
}
