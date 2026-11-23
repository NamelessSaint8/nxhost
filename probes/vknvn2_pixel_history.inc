// Literal colour/depth ownership, including a depth-rejected draw.
static void pixel_history_tests(void) {
    uint8_t *memory=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(memory==MAP_FAILED)abort();mtl_pool_add(memory,65536);
    tex_t colour={.magic=MAGIC('T','E','X',0),.serial=89000,.d={.width=8,.height=8,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8}};
    tex_t depth=colour;depth.serial++;depth.d.format=NVN_FORMAT_DEPTH32F;
    prog_t front={.serial=89100,.nstage=2},back={.serial=89101,.nstage=2};front.sd[0].data=84;back.sd[0].data=85;front.sd[1].data=back.sd[1].data=10;
    size_t used=0;
#define HISTORY_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr h={OP,(uint32_t)n};memcpy(memory+used,&h,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
    p_set_rt rt={.n=1,.depth=&depth};rt.color[0]=&colour;HISTORY_EMIT(OP_SET_RT,rt);
    p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=8;HISTORY_EMIT(OP_VIEWPORTS,vp);p_scissor sc={0,0,8,8};HISTORY_EMIT(OP_SCISSOR,sc);
    p_clear_color cc={.mask=15,.rgba={0,0,1,1}};HISTORY_EMIT(OP_CLEAR_COLOR,cc);p_clear_ds cd={.depth=1,.depth_mask=1};HISTORY_EMIT(OP_CLEAR_DS,cd);
    ds_st ds={.dt=1,.dw=1,.df=2};p_bind_state state={.kind=5};memcpy(state.bytes,&ds,sizeof ds);HISTORY_EMIT(OP_BIND_STATE,state);
    p_bind_program bind={&front,0xff};HISTORY_EMIT(OP_BIND_PROGRAM,bind);p_draw draw={.prim=4,.count=3,.instances=1};HISTORY_EMIT(OP_DRAW,draw);
    bind.prog=&back;HISTORY_EMIT(OP_BIND_PROGRAM,bind);HISTORY_EMIT(OP_DRAW,draw);
    ds.df=8;memcpy(state.bytes,&ds,sizeof ds);HISTORY_EMIT(OP_BIND_STATE,state);HISTORY_EMIT(OP_DRAW,draw);
    op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef HISTORY_EMIT
    mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();vk_pixel_history_finish();
    NVNcopyRegion region={0,0,0,8,8,1};uint8_t pixels[256];float depths[64];mtl_read_texels(&colour,0,0,&region,pixels,32,sizeof pixels);mtl_read_texels(&depth,0,0,&region,(uint8_t*)depths,32,sizeof depths);
    int colours_ok=1,depths_ok=1;for(unsigned i=0;i<64;i++){colours_ok&=pixels[i*4]==255 && !pixels[i*4+1] && !pixels[i*4+2] && pixels[i*4+3]==255;depths_ok&=depths[i]==.75f;}
    checks++;failed+=!colours_ok;printf("pixel history final colour %s\n",colours_ok?"PASS":"FAIL");checks++;failed+=!depths_ok;printf("pixel history final depth %s\n",depths_ok?"PASS":"FAIL");
    char path[1100];snprintf(path,sizeof path,"%s/pixel-history.tsv",getenv("DM_ROOT"));FILE *file=fopen(path,"r");if(!file)abort();
    unsigned side=getenv("DM_VK_PIXEL_HISTORY_GRID")?(unsigned)strtoul(getenv("DM_VK_PIXEL_HISTORY_GRID"),NULL,10):1,points=side*side;
    if(side<1 || side>8)side=1;points=side*side;
    unsigned xs[64],ys[64];
    for(unsigned i=0;i<points;i++){xs[i]=side==1?4:8*(2*(i%side)+1)/(2*side);ys[i]=side==1?4:8*(2*(i/side)+1)/(2*side);}
    if(getenv("DM_VK_PIXEL_HISTORY_POINTS")){
        if(strcmp(getenv("DM_VK_PIXEL_HISTORY_POINTS"),"1,1;2,3;4,4;6,6"))abort();
        points=4;unsigned expected_x[]={1,2,4,6},expected_y[]={1,3,4,6};
        memcpy(xs,expected_x,sizeof expected_x);memcpy(ys,expected_y,sizeof expected_y);
    }
    unsigned rows=0;int values_ok=1,keys_ok=1;char line[1024];uint32_t colours[]={0xff00ff00u,0xff00ff00u,0xff0000ffu},zwords[]={0x3e800000u,0x3e800000u,0x3f400000u};
    while(fgets(line,sizeof line,file)){if(line[0]<'0' || line[0]>'9')continue;char *saved,*token=strtok_r(line,"\t\n",&saved);unsigned column=0;
        while(token){if(rows>=3*points){values_ok=keys_ok=0;break;}unsigned event=rows/points;if(column==4)keys_ok&=strtoull(token,NULL,16)==(event?85u:84u);if(column==5)keys_ok&=strtoull(token,NULL,16)==10;
            if(column==11)values_ok&=strtoul(token,NULL,10)==3;if(column==12)values_ok&=strtoul(token,NULL,16)==colours[event];if(column==13)values_ok&=strtoul(token,NULL,16)==zwords[event];
            if(column==18)values_ok&=strtoul(token,NULL,10)==xs[rows%points];if(column==19)values_ok&=strtoul(token,NULL,10)==ys[rows%points];
            column++;token=strtok_r(NULL,"\t\n",&saved);}rows++;}
    fclose(file);checks++;failed+=rows!=3*points;printf("pixel history sample count %s (%u)\n",rows==3*points?"PASS":"FAIL",rows);checks++;failed+=!values_ok;printf("pixel history front/rejected/overwrite and coordinates %s\n",values_ok?"PASS":"FAIL");checks++;failed+=!keys_ok;printf("pixel history original shader identities %s\n",keys_ok?"PASS":"FAIL");
    mtl_pool_del(memory);munmap(memory,65536);
}
