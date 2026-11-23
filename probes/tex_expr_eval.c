// Evaluate production EXP1 tapes against an external missing-draw capture.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "../nxnative/dm/android/gfx_vk_texture_expr_eval.inc"
typedef struct {uint8_t *data;uint64_t base;size_t bytes;} captured_buffer;
typedef struct {captured_buffer buffers[2][16];uint8_t driver[4096];} capture_context;
static uint8_t *read_file(const char *path,size_t *bytes){FILE *f=fopen(path,"rb");if(!f)return NULL;if(fseek(f,0,SEEK_END)){fclose(f);return NULL;}long n=ftell(f);if(n<0 || n>64*1024*1024){fclose(f);return NULL;}rewind(f);uint8_t *p=malloc((size_t)n+1);if(!p || fread(p,1,(size_t)n,f)!=(size_t)n){free(p);fclose(f);return NULL;}fclose(f);*bytes=(size_t)n;return p;}
static int read_word(void *opaque,uint32_t kind,uint32_t reg,uint32_t extra,uint32_t offset,uint32_t *value){
    capture_context *c=opaque;(void)extra;if(reg>=16)return 0;
    if(kind==3){if(reg || offset>sizeof c->driver-4)return 0;memcpy(value,c->driver+offset,4);return 1;}
    if(kind!=1 && kind!=4 && kind!=5)return 0;captured_buffer *b=&c->buffers[kind==4][reg];
    uint64_t skip=kind==1?0:b->base%256;if(offset<skip || (uint64_t)offset-skip+4>b->bytes || !b->data)return 0;
    memcpy(value,b->data+offset-skip,4);return 1;
}
int main(int argc,char **argv){
    if(argc!=4)return 2;unsigned stage=(unsigned)strtoul(argv[3],NULL,10);int base=stage==0?0x110:stage==1?0x510:stage==5?0x310:stage==6?0x670:stage==7?0x770:-1;if(base<0)return 2;
    capture_context c={0};char path[2048],line[2048];snprintf(path,sizeof path,"%s/buffers.tsv",argv[2]);FILE *f=fopen(path,"r");if(!f)return 2;
    while(fgets(line,sizeof line,f)){unsigned st,slot;char kind[16],name[128];unsigned long long address,bytes;
        if(sscanf(line,"%u %15s %u %llx %llu %127s",&st,kind,&slot,&address,&bytes,name)!=6 || st!=stage || slot>=16)continue;
        int storage=!strcmp(kind,"ssbo");captured_buffer *b=&c.buffers[storage][slot];snprintf(path,sizeof path,"%s/%s",argv[2],name);b->data=read_file(path,&b->bytes);if(!b->data || b->bytes!=bytes)return 2;b->base=address;
        if(storage){uint32_t n=(uint32_t)bytes;memcpy(c.driver+base+slot*16,&b->base,8);memcpy(c.driver+base+slot*16+8,&n,4);}
    }fclose(f);size_t size=0;uint8_t *program=read_file(argv[1],&size);uint32_t texture,sampler;
    int ok=program && tex_expr_eval(program,size,read_word,&c,&texture,&sampler);if(ok)printf("texture=%u sampler=%u\n",texture,sampler);else fprintf(stderr,"expression rejected\n");
    free(program);for(unsigned kind=0;kind<2;kind++)for(unsigned slot=0;slot<16;slot++)free(c.buffers[kind][slot].data);return ok?0:1;
}
