// A missing declared fragment must not turn into a depth-only prepass.
// Read actual depth; clear-only colour would conceal the erroneous draw.
static void missing_fragment_case(unsigned mode) {
    uint8_t *memory=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(memory==MAP_FAILED)abort();mtl_pool_add(memory,65536);
    tex_t color={.magic=MAGIC('T','E','X',0),.serial=30000+mode*2},depth=color;depth.serial++;
    color.d=(nvn_texdesc){.width=32,.height=32,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8};
    depth.d=color.d;depth.d.format=NVN_FORMAT_DEPTH32F;
    prog_t program={.serial=31000+mode,.nstage=mode==1?1:2};program.sd[0].data=9;program.sd[1].data=999;
    prog_t pixel={.serial=32000+mode,.nstage=1};pixel.sd[0].data=10;
    size_t used=0;
#define MISSING_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr h={OP,(uint32_t)n};memcpy(memory+used,&h,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
    p_set_rt rt={.n=1,.depth=&depth};rt.color[0]=&color;MISSING_EMIT(OP_SET_RT,rt);
    p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=32;MISSING_EMIT(OP_VIEWPORTS,vp);
    p_scissor sc={0,0,32,32};MISSING_EMIT(OP_SCISSOR,sc);
    p_clear_color cc={.mask=15,.rgba={0,0,1,1}};MISSING_EMIT(OP_CLEAR_COLOR,cc);
    p_clear_ds cd={.depth=1,.depth_mask=1};MISSING_EMIT(OP_CLEAR_DS,cd);
    ds_st ds={.dt=1,.dw=1,.df=2};p_bind_state state={.kind=5};memcpy(state.bytes,&ds,sizeof ds);MISSING_EMIT(OP_BIND_STATE,state);
    p_bind_program bind={&program,3};MISSING_EMIT(OP_BIND_PROGRAM,bind);
    if(mode==2){p_bind_program restore={&pixel,2};MISSING_EMIT(OP_BIND_PROGRAM,restore);}
    p_draw draw={.prim=4,.count=3,.instances=1};MISSING_EMIT(OP_DRAW,draw);
    op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef MISSING_EMIT
    mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();
    float depths[32*32];NVNcopyRegion region={.width=32,.height=32,.depth=1};
    mtl_read_texels(&depth,0,0,&region,(uint8_t *)depths,128,sizeof depths);
    float actual=depths[16*32+16],wanted=mode==0?1.f:0.f;
    int ok=actual==wanted;checks++;failed+=!ok;
    printf("fragment %s %s depth=%g expected=%g\n",mode==0?"missing":mode==1?"intentional-none":"masked-restore",ok?"PASS":"FAIL",actual,wanted);
    mtl_pool_del(memory);munmap(memory,65536);
}
static void missing_stage_tests(void) {
    uint8_t control[0x880]={0},code[0x80]={0};uint32_t magic=0x98761234u,version=0xc9,word;
    memcpy(control,&magic,4);memcpy(control+4,&version,4);
    static const unsigned sph[]={1,2,3,4,5};static const int expected[]={0,3,4,2,1};
    for(unsigned i=0;i<5;i++){
        word=sph[i]<<10;memcpy(code,&word,4);int actual=nvn_shader_stage(control,code,sizeof code);
        checks++;failed+=actual!=expected[i];printf("NVN2 SPH stage %u %s\n",sph[i],actual==expected[i]?"PASS":"FAIL");
    }
    for(unsigned i=5;i<=7;i++){control[0x56]=(uint8_t)i;int actual=nvn_shader_stage(control,code,sizeof code);checks++;failed+=actual!=(int)i;}
    memset(control,0,sizeof control);word=0x12345678u;memcpy(code,&word,4);word=5u<<10;memcpy(code+0x30,&word,4);
    checks++;failed+=nvn_shader_stage(control,code,sizeof code)!=1;
    word=0x12345679u;memcpy(code,&word,4);checks++;failed+=nvn_shader_stage(control,code,sizeof code)!=5;
    checks++;failed+=nvn_shader_stage(control,code,0)!=-1;
    // SetShaders may release the caller's control immediately. Use the actual
    // NVN entry points and real pool-backed code to verify the sidecar cache.
    uint8_t *mapped=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);if(mapped==MAP_FAILED)abort();
    mtl_pool_add(mapped,65536);memset(control,0,sizeof control);memcpy(control,&magic,4);memcpy(control+4,&version,4);
    word=5u<<10;memcpy(mapped,&word,4);word=128;memcpy(control+0x44,&word,4);
    prog_t cached;NVNT_nvnProgramInitialize init=atlas_api("nvnProgramInitialize");NVNT_nvnProgramSetShaders set=atlas_api("nvnProgramSetShaders");NVNT_nvnProgramFinalize fini=atlas_api("nvnProgramFinalize");
    if(!init((NVNprogram*)&cached,NULL))abort();NVNshaderData shader={.data=(uint64_t)mapped,.control=control};
    if(!set((NVNprogram*)&cached,1,&shader))abort();memset(control,0,sizeof control);
    extern int __real_prog_stage(const prog_t *,unsigned);
    checks++;failed+=__real_prog_stage(&cached,0)!=1;
    checks++;failed+=__real_prog_stage(&cached,1)!=-1;
    if(!set((NVNprogram*)&cached,0,NULL))abort();checks++;failed+=__real_prog_stage(&cached,0)!=-1;
    fini((NVNprogram*)&cached);mtl_pool_del(mapped);munmap(mapped,65536);
    for(unsigned mode=0;mode<3;mode++)missing_fragment_case(mode);
}
