// Independent per-tile expectations and complete-image equality against the
// ordered one-conversion-per-draw path. Commands and argument writes are real.
static uint64_t mesh_batch_case(unsigned mode, int batched, uint8_t pixels[64*64*4]) {
    uint8_t *memory=mmap(NULL,131072,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(memory==MAP_FAILED)abort();mtl_pool_add(memory,131072);
    tex_t target={.magic=MAGIC('T','E','X',0),.serial=95000+mode*2+batched,
        .d={.width=64,.height=64,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8}};
    prog_t plain={.serial=95200,.nstage=2},task=plain,writer={.serial=95202,.nstage=1};
    plain.sd[0].data=4;plain.sd[1].data=5;task.serial++;task.nstage=3;
    task.sd[0].data=3;task.sd[1].data=6;task.sd[2].data=1;writer.sd[0].data=92;
    size_t used=0;
#define BATCH_EMIT(OP,X) do{size_t z=(8+sizeof(X)+7)&~7ull;op_hdr h={OP,(uint32_t)z};memcpy(memory+used,&h,8);memcpy(memory+used+8,&(X),sizeof(X));used+=z;}while(0)
    p_set_rt rt={.n=1};rt.color[0]=&target;BATCH_EMIT(OP_SET_RT,rt);
    p_viewports full={.n=1};full.v[0][2]=full.v[0][3]=64;BATCH_EMIT(OP_VIEWPORTS,full);
    p_scissor whole={0,0,64,64};BATCH_EMIT(OP_SCISSOR,whole);
    p_clear_color clear={.mask=15,.rgba={0,0,1,1}};BATCH_EMIT(OP_CLEAR_COLOR,clear);
    for(unsigned stage=6;stage<=7;stage++){
        uint32_t *cb=(uint32_t*)(memory+65536+stage*512),*sb=cb+64;cb[0]=stage;sb[0]=stage+10;
        p_bind_buf uniform={.stage=stage,.addr=(uint64_t)cb,.size=64};BATCH_EMIT(OP_BIND_UBO,uniform);
        p_bind_buf storage={.stage=stage,.addr=(uint64_t)sb,.size=64};BATCH_EMIT(OP_BIND_SSBO,storage);
    }
    const unsigned count=mode==0?40:6;
    uint64_t arguments=(uint64_t)(memory+98304);
    uint64_t *report=(uint64_t*)(memory+114688);report[0]=UINT64_MAX;
    for(unsigned i=0;i<count;i++){
        uint32_t n=mode==0 && i%5==0?0:1;
        if(mode==0 && i==7)n=UINT32_MAX;
        if(mode==0 && i==11)n=2;
        if((mode==4 || mode==8) && i==3)n=0;
        p_clear_buf group={.addr=arguments+i*256,.size=4,.value=n};BATCH_EMIT(OP_CLEAR_BUF,group);
        p_clear_buf first={.addr=arguments+i*256+4,.size=4,.value=mode==0&&i==11?UINT32_MAX:i%3==0?0x3f000000u:0x3f800000u};BATCH_EMIT(OP_CLEAR_BUF,first);
    }
    for(unsigned i=0;i<count;i++){
        size_t resume=0;
        if(mode>=7){
            uint64_t child=(uint64_t)(memory+32768+i*1024);BATCH_EMIT(OP_CALL,child);
            resume=used;used=32768+i*1024;
            if(i&1){
                uint64_t nested=(uint64_t)(memory+49152+i*1024);
                if(mode==9){
                    BATCH_EMIT(OP_JUMP,nested);
                    p_clear_buf dead={.addr=arguments+i*256,.size=4,.value=0};BATCH_EMIT(OP_CLEAR_BUF,dead);
                }else{BATCH_EMIT(OP_CALL,nested);}
                op_hdr end={OP_END,8};memcpy(memory+used,&end,8);used=49152+i*1024;
            }
        }
        if(i==3){
            if(mode==1){p_clear_buf write={.addr=arguments+i*256+4,.size=4,.value=0x3f800000u};BATCH_EMIT(OP_CLEAR_BUF,write);}
            if(mode==2){struct{uint64_t addr,size;uint32_t value,pad;}update={arguments+i*256+4,4,0x3f800000u,0};BATCH_EMIT(OP_UPDATE_UB,update);}
            if(mode==3){uint64_t barrier=~0ull;BATCH_EMIT(OP_BARRIER,barrier);}
            if(mode==4 || mode==8){
                p_bind_program bind={&writer,255};BATCH_EMIT(OP_BIND_PROGRAM,bind);
                p_bind_buf out={.stage=0,.addr=arguments+i*256,.size=8};BATCH_EMIT(OP_BIND_SSBO,out);
                p_rast_discard discard={1};BATCH_EMIT(OP_RAST_DISCARD,discard);
                p_draw producer={.prim=4,.count=3,.instances=1};BATCH_EMIT(OP_DRAW,producer);
                discard.on=0;BATCH_EMIT(OP_RAST_DISCARD,discard);
            }
            if(mode==5){op_hdr end={OP_END,8};memcpy(memory+used,&end,8);used+=8;}
            if(mode==6){
                uint64_t reset=NVN_COUNTER_TYPE_SAMPLES_PASSED;BATCH_EMIT(OP_RESET_COUNTER,reset);
                struct{uint64_t type,addr;}counter={NVN_COUNTER_TYPE_TIMESTAMP,(uint64_t)report};BATCH_EMIT(OP_REPORT_COUNTER,counter);
            }
        }
        p_bind_program bind={i&1?&task:&plain,255};BATCH_EMIT(OP_BIND_PROGRAM,bind);
        p_viewports view={.n=1};view.v[0][0]=(float)(i%8*8);view.v[0][1]=(float)(i/8*8);view.v[0][2]=view.v[0][3]=8;BATCH_EMIT(OP_VIEWPORTS,view);
        p_scissor sc={(int)(i%8*8),(int)(i/8*8),8,8};BATCH_EMIT(OP_SCISSOR,sc);
        p_draw_mesh_indirect draw={.args=arguments+i*256};BATCH_EMIT(OP_DRAW_MESH_INDIRECT,draw);
        if(mode>=7){op_hdr end={OP_END,8};memcpy(memory+used,&end,8);used=resume;}
    }
    if(used+8>=65536)abort();op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef BATCH_EMIT
    setenv("DM_VK_MESH_INDIRECT_BATCH",batched?"1":"0",1);
    extern void vk_mesh_batch_counts(uint64_t*,uint64_t*,uint64_t*);
    uint64_t before[3],after[3];vk_mesh_batch_counts(before,before+1,before+2);
    mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();
    vk_mesh_batch_counts(after,after+1,after+2);
    if(mode==6){int published=report[0]==0 && report[1]!=0;checks++;failed+=!published;printf("batch completion-only report enabled=%d %s\n",batched,published?"PASS":"FAIL");}
    if(mode==4)printf("batch graphics producer enabled=%d final_count=%u\n",batched,((volatile uint32_t*)(memory+98304))[192]);
    NVNcopyRegion region={.width=64,.height=64,.depth=1};mtl_read_texels(&target,0,0,&region,pixels,256,64*64*4);
    int good=1;
    for(unsigned i=0;i<count;i++){
        const uint8_t *pixel=pixels+((i/8*8+4)*64+i%8*8+4)*4;
        int empty=(mode==0 && (i%5==0 || i==7 || i==11))||(mode==5 && i>=3);
        int red=i%3==0 && !(i==3 && (mode==1||mode==2));
        uint8_t expected[4]={!empty&&red?255:0,!empty&&!red?255:0,empty?255:0,255};
        if(memcmp(pixel,expected,4))printf("batch pixel mode=%u enabled=%d tile=%u got=%u,%u,%u,%u expected=%u,%u,%u,%u\n",mode,batched,i,pixel[0],pixel[1],pixel[2],pixel[3],expected[0],expected[1],expected[2],expected[3]);
        good&=!memcmp(pixel,expected,4);
    }
    checks++;failed+=!good;
    printf("mesh batch mode=%u enabled=%d %s runs=%llu prepared=%llu reused=%llu\n",mode,batched,good?"PASS":"FAIL",
        (unsigned long long)(after[0]-before[0]),(unsigned long long)(after[1]-before[1]),(unsigned long long)(after[2]-before[2]));
    if(batched){uint64_t expected_runs=mode>=5 && mode!=8?1:2;int reduced=after[0]-before[0]==expected_runs;checks++;failed+=!reduced;}
    mtl_pool_del(memory);munmap(memory,131072);return after[0]-before[0];
}
static void mesh_batch_tests(void) {
    uint8_t baseline[64*64*4],candidate[64*64*4];
    for(unsigned mode=0;mode<10;mode++){
        mesh_batch_case(mode,0,baseline);mesh_batch_case(mode,1,candidate);
        int same=!memcmp(baseline,candidate,sizeof baseline);checks++;failed+=!same;
        printf("mesh batch whole image mode=%u %s\n",mode,same?"PASS":"FAIL");
    }
    unsetenv("DM_VK_MESH_INDIRECT_BATCH");
}
