// Literal per-pixel depth comparisons through the production compact pool.
static void shadow_pool_tests(void){
    if(!V.has_shadow_pool){memory_check(0,"compact shadow-pool feature enabled");return;}
    tex_t depth[2];memset(depth,0,sizeof depth);
    mtl_sub_begin();
    for(unsigned i=0;i<2;i++){
        depth[i]=(tex_t){.magic=MAGIC('T','E','X',0),.serial=180000+i,
            .d={.target=NVN_TEXTURE_TARGET_2D,.format=NVN_FORMAT_DEPTH32F,.width=1,.height=1,.depth=1,.levels=1,.samples=1}};
        vkimg_t *image=vk_tex(&depth[i]);VkCommandBuffer cb=vk_cmd();vk_tex_prepare(cb,image);vk_img_barrier_all(cb);
        VkClearDepthStencilValue clear={i?.75f:.25f,0};VkImageSubresourceRange range={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        vkCmdClearDepthStencilImage(cb,image->img,VK_IMAGE_LAYOUT_GENERAL,&clear,1,&range);vk_tex_mark_gpu_write(image);vk_img_barrier_all(cb);
        mtl_reg_tex(17+(int)i,&depth[i],NULL);
    }
    if(!mtl_wait(mtl_sub_commit(),10000000000ull))abort();
    samp_par sampler={.ws=7,.wt=7,.lod_max=0,.aniso=1,.minf=1,.cmp_mode=1,.cmp_func=4};mtl_reg_samp(1,&sampler);sampler.cmp_func=5;mtl_reg_samp(2,&sampler);
    for(unsigned phase=0;phase<10;phase++){
        occ_fixture f;occ_test_init(&f);occ_test_setup(&f,0);
        uint32_t *cb=(uint32_t*)(f.memory+65536),*words=(uint32_t*)(f.memory+69632);memset(cb,0,16);
        for(unsigned i=0;i<300;i++)words[i]=0;
        uint32_t sid=phase==2?2:1;words[0]=(sid<<20)|17;words[1]=(sid<<20)|18;
        uint64_t address=(uint64_t)words;size_t bytes=8;
        if(phase==3){address+=64;cb[0]=16;words[16]=words[0];words[17]=words[1];bytes=8;}
        if(phase==5){address=0;bytes=0;}
        if(phase==7){for(unsigned i=0;i<258;i++){mtl_reg_tex(2000+(int)i,&depth[0],NULL);words[i]=(1u<<20)|(2000+i);}bytes=258*4;}
        // The robust zero result selects a valid descriptor absent from every
        // actual source word. This requires the explicit zero candidate.
        if(phase==9){cb[0]=16;words[0]=words[1]=64;}
#define SHADOW_EMIT(OP,X) occ_test_emit(&f,OP,&(X),sizeof(X))
        p_set_pool pool={0};SHADOW_EMIT(OP_SET_TEX_POOL,pool);SHADOW_EMIT(OP_SET_SAMP_POOL,pool);
        if(phase==1){p_clear_buf a={.addr=(uint64_t)words,.size=4,.value=(1u<<20)|18},b={.addr=(uint64_t)(words+1),.size=4,.value=(1u<<20)|17};SHADOW_EMIT(OP_CLEAR_BUF,a);SHADOW_EMIT(OP_CLEAR_BUF,b);}
        prog_t program={.serial=181000+phase,.nstage=2};program.sd[0].data=23;program.sd[1].data=phase==9?94:93;
        p_bind_program bind={&program,255};SHADOW_EMIT(OP_BIND_PROGRAM,bind);
        p_bind_buf uniform={.stage=1,.addr=(uint64_t)cb,.size=16},storage={.stage=1,.addr=address,.size=bytes};SHADOW_EMIT(OP_BIND_UBO,uniform);SHADOW_EMIT(OP_BIND_SSBO,storage);
        if(phase==4){p_scissor left={0,0,16,32};SHADOW_EMIT(OP_SCISSOR,left);}
        occ_test_draw(&f);
        if(phase==4){
            p_clear_buf a={.addr=(uint64_t)words,.size=4,.value=(1u<<20)|18},b={.addr=(uint64_t)(words+1),.size=4,.value=(1u<<20)|17};SHADOW_EMIT(OP_CLEAR_BUF,a);SHADOW_EMIT(OP_CLEAR_BUF,b);
            p_scissor right={16,0,16,32};SHADOW_EMIT(OP_SCISSOR,right);occ_test_draw(&f);
        }
        occ_test_submit(&f,1);
#undef SHADOW_EMIT
        uint8_t pixels[32*32*4];NVNcopyRegion region={.width=32,.height=32,.depth=1};mtl_read_texels(&f.color,0,0,&region,pixels,128,sizeof pixels);
        int ok=1;for(unsigned y=0;y<32;y++)for(unsigned x=0;x<32;x++){
            int red=(x&1)!=0;if(phase==1 || phase==2 || (phase==4 && x>=16))red=!red;if(phase==5 || phase==9)red=0;
            const uint8_t *p=pixels+(y*32+x)*4;
            ok&=p[0]==(phase==7?0:red?255:0) && p[1]==(phase==7?0:red?0:255) && p[2]==(phase==7?255:0) && p[3]==255;
        }
        printf("shadow pool phase=%u %s first=%u,%u,%u\n",phase,ok?"PASS":"FAIL",pixels[0],pixels[1],pixels[2]);
        memory_check(ok,"complete per-pixel shadow image matches literal comparison outcomes");occ_test_drop(&f);
    }
}
