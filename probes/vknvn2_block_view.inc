// Write real BC blocks through integer attachments, then read both the bytes
// and their native compressed decoding. Odd extents expose framebuffer sizing.
static void block_view_tests(void) {
    uint8_t *memory=mmap(NULL,65536,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(memory==MAP_FAILED)abort();mtl_pool_add(memory,65536);
    for(unsigned phase=0;phase<4;phase++) {
        unsigned wide=phase&1,level=phase>>1,w=10u>>level,h=6u>>level,bw=(w+3)/4,bh=(h+3)/4,bytes=wide?16:8;
        tex_t block={.magic=MAGIC('T','E','X',0),.serial=90000+phase,.d={.width=10,.height=6,.depth=2,.samples=1,.levels=2,.target=NVN_TEXTURE_TARGET_2D_ARRAY,.format=wide?NVN_FORMAT_RGTC2_UNORM:NVN_FORMAT_RGTC1_UNORM}};
        view_t attachment={.set_format=1,.format=wide?NVN_FORMAT_RGBA32UI:NVN_FORMAT_RGBA16UI,.set_levels=1,.base_level=level,.nlevels=1,.set_layers=1,.min_layer=1,.nlayers=1};
        view_t sample={.set_levels=1,.base_level=level,.nlevels=1,.set_layers=1,.min_layer=1,.nlayers=1,.set_target=1,.target=NVN_TEXTURE_TARGET_2D};
        tex_t colour={.magic=MAGIC('T','E','X',0),.serial=90100+phase,.d={.width=w,.height=h,.depth=1,.samples=1,.levels=1,.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8}};
        mtl_reg_tex(201,&block,&sample);samp_par sampler={.ws=7,.wt=7,.lod_max=1000,.aniso=1};mtl_reg_samp(1,&sampler);
        prog_t encoder={.serial=90200+phase,.nstage=2},decoder={.serial=90300+phase,.nstage=2};encoder.sd[0].data=decoder.sd[0].data=23;encoder.sd[1].data=wide?88:86;decoder.sd[1].data=87;
        size_t used=0;
#define BLOCK_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr hdr={OP,(uint32_t)n};memcpy(memory+used,&hdr,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
        p_set_rt rt={.n=1};rt.color[0]=&block;rt.has_cview[0]=1;rt.cview[0]=attachment;BLOCK_EMIT(OP_SET_RT,rt);
        p_viewports vp={.n=1};vp.v[0][2]=bw;vp.v[0][3]=bh;BLOCK_EMIT(OP_VIEWPORTS,vp);p_scissor sc={0,0,(int)bw,(int)bh};BLOCK_EMIT(OP_SCISSOR,sc);
        p_bind_program bind={&encoder,0xff};BLOCK_EMIT(OP_BIND_PROGRAM,bind);p_draw draw={.prim=4,.count=3,.instances=1};BLOCK_EMIT(OP_DRAW,draw);
        rt.color[0]=&colour;rt.has_cview[0]=0;BLOCK_EMIT(OP_SET_RT,rt);vp.v[0][2]=w;vp.v[0][3]=h;BLOCK_EMIT(OP_VIEWPORTS,vp);sc.w=w;sc.h=h;BLOCK_EMIT(OP_SCISSOR,sc);
        bind.prog=&decoder;BLOCK_EMIT(OP_BIND_PROGRAM,bind);p_bind_handles tex={.stage=1,.n=1};tex.h[0]=201u|(1u<<20);BLOCK_EMIT(OP_BIND_TEX,tex);BLOCK_EMIT(OP_DRAW,draw);op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef BLOCK_EMIT
        mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();
        uint8_t raw[96]={0},pixels[240]={0};NVNcopyRegion region={0,0,0,(int)w,(int)h,1};mtl_read_texels(&block,level,1,&region,raw,bw*bytes,bw*bh*bytes);mtl_read_texels(&colour,0,0,&region,pixels,w*4,w*h*4);
        int raw_ok=1,pixel_ok=1;for(unsigned y=0;y<bh;y++)for(unsigned x=0;x<bw;x++)for(unsigned b=0;b<bytes;b++){uint8_t expected=b==0?32+x+8*y:wide&&b==8?96+x+8*y:0;raw_ok&=raw[(y*bw+x)*bytes+b]==expected;}
        for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){unsigned i=(y*w+x)*4,v=32+x/4+8*(y/4);pixel_ok&=pixels[i]==v && pixels[i+1]==(wide?v+64:0) && pixels[i+2]==0 && pixels[i+3]==255;}
        checks++;failed+=!raw_ok;printf("BC%u mip %u layer 1 encoded block bytes %s\n",wide?5:4,level,raw_ok?"PASS":"FAIL");checks++;failed+=!pixel_ok;printf("BC%u mip %u native sampled pixels %s (first %u,%u,%u,%u)\n",wide?5:4,level,pixel_ok?"PASS":"FAIL",pixels[0],pixels[1],pixels[2],pixels[3]);
    }
    mtl_pool_del(memory);munmap(memory,65536);
}
