// Offline validator entry for the production device-argument module transform.
#include <stdio.h>
#include "../nxnative/dm/android/gfx_vk_spv_mesh_indirect.inc"
int main(int argc,char **argv) {
    if(argc!=3){fprintf(stderr,"usage: spv_mesh_indirect input.spv output.spv\n");return 2;}
    FILE *file=fopen(argv[1],"rb");if(!file)return 2;
    if(fseek(file,0,SEEK_END)){fclose(file);return 2;}long size=ftell(file);rewind(file);
    if(size<20 || size%4){fclose(file);return 1;}
    uint32_t *words=malloc((size_t)size);if(!words){fclose(file);return 2;}
    if(fread(words,1,(size_t)size,file)!=(size_t)size){free(words);fclose(file);return 2;}fclose(file);
    uint32_t count=0,*output=spv_mesh_indirect(words,(uint32_t)(size/4),&count);free(words);
    if(!output){fprintf(stderr,"unsupported or malformed native push ABI\n");return 1;}
    file=fopen(argv[2],"wb");if(!file){free(output);return 2;}
    int ok=fwrite(output,4,count,file)==count;free(output);if(fclose(file))ok=0;
    return ok?0:2;
}
