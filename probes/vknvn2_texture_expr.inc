// Real combined-sampler replay from CPU/GPU-produced material records.
static void texture_expression_tests(void) {
    size_t bytes=262144;uint8_t *memory=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);if(memory==MAP_FAILED)abort();
    NVNT_nvnMemoryPoolInitialize init=atlas_api("nvnMemoryPoolInitialize");NVNT_nvnMemoryPoolFinalize finalize=atlas_api("nvnMemoryPoolFinalize");
    NVNT_nvnMemoryPoolFlushMappedRange flush=atlas_api("nvnMemoryPoolFlushMappedRange");
    pool_t physical={0};pool_builder_t builder={.mem=memory,.size=bytes,.flags=0x24};if(!init((NVNmemoryPool*)&physical,(NVNmemoryPoolBuilder*)&builder))abort();
    tex_t images[2];memset(images,0,sizeof images);
    for(unsigned i=0;i<2;i++){tex_t *t=&images[i];t->magic=MAGIC('T','E','X',0);t->has_layout=1;t->serial=87000+i;t->d=(nvn_texdesc){.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8,.width=1,.height=1,.depth=1,.levels=1,.samples=1};
        nvn_tex_layout(&t->d,&t->L);t->pool=&physical;t->off=98304+(int64_t)i*4096;t->mem=memory+t->off;t->mem[i?1:0]=255;t->mem[3]=255;mtl_reg_tex(17+(int)i,t,NULL);}
    samp_par sampler={.ws=7,.wt=7,.lod_max=1000,.aniso=1};mtl_reg_samp(1,&sampler);
    pool_t virtual;pool_builder_t virtual_builder={.size=65536,.flags=0x200};if(!init((NVNmemoryPool*)&virtual,(NVNmemoryPoolBuilder*)&virtual_builder))abort();
    NVNT_nvnMemoryPoolMapVirtual map=atlas_api("nvnMemoryPoolMapVirtual");AtlasMapping mapping={(NVNmemoryPool*)&physical,196608,0,65536,0,0};if(!map((NVNmemoryPool*)&virtual,1,(NVNmappingRequest*)&mapping))abort();
    memory[196608]=memory[196611]=255;tex_t sparse=images[0];sparse.serial=87002;sparse.d.flags=NVN_TEXTURE_FLAGS_SPARSE;sparse.pool=&virtual;sparse.off=0;sparse.mem=virtual.mem;nvn_tex_layout(&sparse.d,&sparse.L);mtl_reg_tex(19,&sparse,NULL);
    NVNT_nvnTexturePoolInitialize texture_init=atlas_api("nvnTexturePoolInitialize");NVNT_nvnTexturePoolRegisterTexture register_texture=atlas_api("nvnTexturePoolRegisterTexture");
    NVNT_nvnSamplerPoolInitialize sampler_init=atlas_api("nvnSamplerPoolInitialize");NVNT_nvnSamplerPoolRegisterSamplerBuilder register_sampler=atlas_api("nvnSamplerPoolRegisterSamplerBuilder");
    dpool_t texture_pools[2],sampler_pools[2];samp_builder_t sb={.p=sampler};
    for(unsigned i=0;i<2;i++){if(!texture_init((NVNtexturePool*)&texture_pools[i],(NVNmemoryPool*)&physical,114688+i*4096,512) || !sampler_init((NVNsamplerPool*)&sampler_pools[i],(NVNmemoryPool*)&physical,122880+i*4096,512))abort();register_texture((NVNtexturePool*)&texture_pools[i],258,(NVNtexture*)&images[i],NULL);register_sampler((NVNsamplerPool*)&sampler_pools[i],258,(NVNsamplerBuilder*)&sb);}
    for(unsigned phase=0;phase<11;phase++){
        uint32_t *cb=(uint32_t*)(memory+65536),*material=(uint32_t*)(memory+69632);memset(cb,0,16);material[0]=(1u<<20)|17u;material[1]=(1u<<20)|18u;
        if(phase==5 || phase==6)material[0]=(258u<<20)|258u;
        if(phase==8)material[0]=(1u<<20)|19u;
        if(phase==9)material[0]=(1u<<20)|18u;
        flush((NVNmemoryPool*)&physical,65536,bytes-65536);
        tex_t target={.magic=MAGIC('T','E','X',0),.serial=88000+phase,.d={.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_RGBA8,.width=8,.height=8,.depth=1,.levels=1,.samples=1}};
        prog_t program={.serial=88100+phase,.nstage=2};program.sd[0].data=phase>=9?83:23;program.sd[1].data=phase>=9?10:80;prog_t writer={.serial=88200+phase,.nstage=1};writer.sd[0].data=phase==3?82:81;
        size_t used=0;
#define EXPR_EMIT(OP,X) do{size_t n=(8+sizeof(X)+7)&~7ull;op_hdr h={OP,(uint32_t)n};memcpy(memory+used,&h,8);memcpy(memory+used+8,&(X),sizeof(X));used+=n;}while(0)
        p_set_rt rt={.n=1};rt.color[0]=&target;EXPR_EMIT(OP_SET_RT,rt);p_clear_color clear={.mask=15,.rgba={0,0,1,1}};EXPR_EMIT(OP_CLEAR_COLOR,clear);
        p_viewports vp={.n=1};vp.v[0][2]=vp.v[0][3]=8;EXPR_EMIT(OP_VIEWPORTS,vp);p_scissor sc={0,0,8,8};EXPR_EMIT(OP_SCISSOR,sc);
        p_set_pool tp={.pool=(phase==5 || phase==6)?&texture_pools[phase-5]:NULL},sp={.pool=(phase==5 || phase==6)?&sampler_pools[phase-5]:NULL};EXPR_EMIT(OP_SET_TEX_POOL,tp);EXPR_EMIT(OP_SET_SAMP_POOL,sp);
        if(phase==1 || phase==7 || phase==10){p_clear_buf write={.addr=(uint64_t)material,.size=4,.value=(1u<<20)|18u};EXPR_EMIT(OP_CLEAR_BUF,write);}
        if(phase==7)for(unsigned i=0;i<1100;i++){p_clear_buf write={.addr=(uint64_t)(memory+73728+i*4),.size=4};EXPR_EMIT(OP_CLEAR_BUF,write);}
        if(phase==2 || phase==3){p_bind_program bind={&writer,0xff};EXPR_EMIT(OP_BIND_PROGRAM,bind);p_bind_buf storage={.stage=0,.addr=(uint64_t)material,.size=8};EXPR_EMIT(OP_BIND_SSBO,storage);p_rast_discard discard={1};EXPR_EMIT(OP_RAST_DISCARD,discard);p_draw draw={.prim=4,.count=3,.instances=1};EXPR_EMIT(OP_DRAW,draw);discard.on=0;EXPR_EMIT(OP_RAST_DISCARD,discard);}
        if(phase==4){struct{uint64_t address,size;uint32_t value,pad;} update={(uint64_t)cb,4,1,0};EXPR_EMIT(OP_UPDATE_UB,update);}
        p_bind_program bind={&program,0xff};EXPR_EMIT(OP_BIND_PROGRAM,bind);p_bind_buf uniform={.stage=phase>=9?0:1,.addr=(uint64_t)cb,.size=16},storage={.stage=phase>=9?0:1,.addr=(uint64_t)material,.size=8};EXPR_EMIT(OP_BIND_UBO,uniform);EXPR_EMIT(OP_BIND_SSBO,storage);p_draw draw={.prim=4,.count=3,.instances=1};EXPR_EMIT(OP_DRAW,draw);op_hdr end={OP_END,8};memcpy(memory+used,&end,8);
#undef EXPR_EMIT
        mtl_sub_begin();mtl_exec(memory);if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();uint8_t pixels[256];NVNcopyRegion region={0,0,0,8,8,1};mtl_read_texels(&target,0,0,&region,pixels,32,sizeof pixels);
        unsigned green=phase!=0 && phase!=3 && phase!=5 && phase!=8;int ok=1;for(unsigned i=0;i<64;i++)ok&=pixels[i*4]==(green?0:255) && pixels[i*4+1]==(green?255:0) && pixels[i*4+2]==0 && pixels[i*4+3]==255;
        checks++;failed+=!ok;printf("texture expression phase=%u %s pixel=%u,%u,%u,%u%s\n",phase,ok?"PASS":"FAIL",pixels[0],pixels[1],pixels[2],pixels[3],phase==3?" (negative: producer tracking deliberately absent)":"");
    }
    extern void vk_texture_expr_report(void);vk_texture_expr_report();finalize((NVNmemoryPool*)&virtual);finalize((NVNmemoryPool*)&physical);munmap(memory,bytes);
}
