// A fragment array occupies consecutive locations; sparse and array outputs
// must both link without overlapping declarations or missing-location errors.
static void interface_array_tests(void) {
    uint8_t *memory=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(memory==MAP_FAILED)abort();mtl_pool_add(memory,65536);
    vkshader_t *fragment=vk_shader(91,1);checks++;failed+=!fragment || fragment->in_locs!=0xffff;printf("fragment array location span %s\n",fragment && fragment->in_locs==0xffff?"PASS":"FAIL");
    for(unsigned phase=0;phase<3;phase++) {
        const char *name=phase==0?"sparse":phase==1?"array":"separate";
        vkshader_t *vertex=vk_shader(phase==2?92:89+phase,0);uint32_t expected=phase?0xffff:0xd5ff;
        checks++;failed+=!vertex || vertex->out_locs!=expected;printf("vertex %s location span %s\n",name,vertex && vertex->out_locs==expected?"PASS":"FAIL");
        tex_t target={.magic=MAGIC('T','E','X',0),.serial=91000+phase,.d={.width=8,.height=8,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8}};
        prog_t program={.serial=91100+phase,.nstage=2};program.sd[0].data=phase==2?92:89+phase;program.sd[1].data=91;size_t used=0;
#define ARRAY_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr hdr={OP,(uint32_t)n};memcpy(memory+used,&hdr,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
        p_set_rt rt={.n=1};rt.color[0]=&target;ARRAY_EMIT(OP_SET_RT,rt);p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=8;ARRAY_EMIT(OP_VIEWPORTS,vp);p_scissor sc={0,0,8,8};ARRAY_EMIT(OP_SCISSOR,sc);
        p_bind_program bind={&program,0xff};ARRAY_EMIT(OP_BIND_PROGRAM,bind);p_draw draw={.prim=4,.count=3,.instances=1};ARRAY_EMIT(OP_DRAW,draw);op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef ARRAY_EMIT
        mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();NVNcopyRegion region={0,0,0,8,8,1};uint8_t pixels[256];mtl_read_texels(&target,0,0,&region,pixels,32,sizeof pixels);
        int ok=1;for(unsigned i=0;i<64;i++)ok&=!pixels[i*4] && pixels[i*4+1]==255 && !pixels[i*4+2] && pixels[i*4+3]==255;
        checks++;failed+=!ok;printf("vertex %s to fragment array pixels %s (first %u,%u,%u,%u)\n",name,ok?"PASS":"FAIL",pixels[0],pixels[1],pixels[2],pixels[3]);
    }
    mtl_pool_del(memory);munmap(memory,65536);
}
