// CPU wrapper around the exact production interface transform (synthetic SPIR-V).
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "../nxnative/dm/android/gfx_vk_spv_interface.inc"
int main(int argc,char **argv) {
    if(argc!=4)return 1;FILE *file=fopen(argv[1],"rb");if(!file)return 2;
    fseek(file,0,SEEK_END);long bytes=ftell(file);rewind(file);if(bytes<20 || bytes%4){fclose(file);return 3;}
    uint32_t *words=malloc((size_t)bytes);if(!words){fclose(file);return 4;}
    if(fread(words,1,(size_t)bytes,file)!=(size_t)bytes){free(words);fclose(file);return 5;}fclose(file);
    uint32_t count=0,*out=spv_flat_interface(words,(uint32_t)bytes/4,(unsigned)strtoul(argv[3],NULL,10),&count);
    file=fopen(argv[2],"wb");if(!file){free(out);free(words);return 6;}
    size_t wanted=out?(size_t)count*4:(size_t)bytes;int ok=fwrite(out?out:words,1,wanted,file)==wanted;
    fclose(file);free(out);free(words);return ok?0:7;
}
