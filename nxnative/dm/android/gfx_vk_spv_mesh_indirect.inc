// Native mesh/task wrappers have an eight-byte {first,count} push block.
// For the indirect pipeline variant those bytes carry a device address of an
// immutable GPU snapshot {count,first}. Only loads of that declared ABI change;
// the translated body, outputs, descriptors and direct module stay untouched.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static uint32_t *spv_mesh_indirect(const uint32_t *w,uint32_t nw,uint32_t *onw) {
    *onw=0;if(nw<5 || w[0]!=0x07230203u || !w[3])return NULL;
    uint32_t bound=w[3],pc=0,pt=0,st=0,ut=0,fn=nw,v2=0,offset[2]={UINT32_MAX,UINT32_MAX};
    uint32_t *at=calloc(bound,sizeof *at),*constant=calloc(bound,sizeof *constant);
    int8_t *field=malloc(bound);uint8_t *is_constant=calloc(bound,1);
    uint32_t *out=NULL;int physical_cap=0,physical_ext=0;unsigned loads=0;
    if(!at || !constant || !field || !is_constant)goto done;memset(field,-1,bound);
    for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16,op=w[i]&65535;if(!n || n>nw-i)goto done;
        if(op>=19 && op<=39 && n>=2){if(w[i+1]>=bound)goto done;at[w[i+1]]=i;}
        if(op==43 && n==4){if(w[i+2]>=bound)goto done;constant[w[i+2]]=w[i+3];is_constant[w[i+2]]=1;}
        if(op==17 && n==2 && w[i+1]==5347)physical_cap=1;
        if(op==10 && (n-1)*4>=sizeof("SPV_KHR_physical_storage_buffer") && !memcmp(w+i+1,"SPV_KHR_physical_storage_buffer",sizeof("SPV_KHR_physical_storage_buffer")))physical_ext=1;
        if(op==59 && n>=4 && w[i+3]==9){if(pc || w[i+2]>=bound)goto done;pc=w[i+2];pt=w[i+1];}
        if(op==54){fn=i;break;}i+=n;
    }
    if(!pc){out=malloc((size_t)nw*4);if(out){memcpy(out,w,(size_t)nw*4);*onw=nw;}goto done;}
    if(fn==nw || pt>=bound || !at[pt] || (w[at[pt]]&65535)!=32 || w[at[pt]+2]!=9)goto done;
    st=w[at[pt]+3];if(st>=bound || !at[st] || (w[at[st]]&65535)!=30 || w[at[st]]>>16!=4)goto done;
    ut=w[at[st]+2];if(w[at[st]+3]!=ut || ut>=bound || !at[ut] || w[at[ut]]!=(4u<<16|21) || w[at[ut]+2]!=32 || w[at[ut]+3])goto done;
    for(uint32_t i=5;i<fn;){uint32_t n=w[i]>>16,op=w[i]&65535;
        if(op==72 && n==5 && w[i+1]==st && w[i+2]<2 && w[i+3]==35)offset[w[i+2]]=w[i+4];
        if(op==23 && n==4 && w[i+2]==ut && w[i+3]==2)v2=w[i+1];i+=n;
    }
    if(offset[0] || offset[1]!=4)goto done;
    field[pc]=3;
    for(uint32_t i=fn;i<nw;){uint32_t n=w[i]>>16,op=w[i]&65535;if(!n || n>nw-i)goto done;
        if((op==65 || op==66) && n>=4 && w[i+3]<bound && field[w[i+3]]>=0){
            if(n!=5 || field[w[i+3]]!=3 || w[i+2]>=bound || w[i+4]>=bound || !is_constant[w[i+4]] || constant[w[i+4]]>1)goto done;
            field[w[i+2]]=(int8_t)constant[w[i+4]];
        }else if(op==83 && n==4 && w[i+3]<bound && field[w[i+3]]>=0){if(w[i+2]>=bound)goto done;field[w[i+2]]=field[w[i+3]];
        }else if(op==61 && n>=4 && w[i+3]<bound && field[w[i+3]]>=0){
            if(n!=4 || w[i+2]>=bound)goto done;
            int f=field[w[i+3]];
            if(f==3 && w[i+1]==st)field[w[i+2]]=2;
            else if(f>1 || w[i+1]!=ut)goto done;loads++;
        }else{
            // Unknown uses of a push pointer reject the variant. Whole loaded
            // structs remain ordinary values and can retain all their uses.
            for(uint32_t j=1;j<n;j++)if(w[i+j]<bound && field[w[i+j]]>=0 && field[w[i+j]]!=2)goto done;
        }
        i+=n;
    }
    if(!loads){out=malloc((size_t)nw*4);if(out){memcpy(out,w,(size_t)nw*4);*onw=nw;}goto done;}
    out=malloc(((size_t)nw*5+512)*4);if(!out)goto done;memcpy(out,w,20);
    uint32_t no=5,next=bound;if(!v2)v2=next++;
    uint32_t physical=next++,ft=next++,helper=next++;int cap_done=physical_cap,ext_done=physical_ext,declared=0;
#define MI_EMIT(...) do{uint32_t words[]={__VA_ARGS__};memcpy(out+no,words,sizeof words);no+=(uint32_t)(sizeof words/4);}while(0)
    for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16,op=w[i]&65535;
        if(!cap_done && op!=17){MI_EMIT(2u<<16|17,5347);cap_done=1;}
        if(!ext_done && op!=17 && op!=10){
            static const char name[]="SPV_KHR_physical_storage_buffer";uint32_t length=(uint32_t)(sizeof name+3)/4;
            out[no++]=(length+1)<<16|10;memset(out+no,0,length*4);memcpy(out+no,name,sizeof name);no+=length;ext_done=1;
        }
        if(!declared && i==fn){
            if(v2>=bound)MI_EMIT(4u<<16|23,v2,ut,2);
            MI_EMIT(4u<<16|32,physical,5349,st);MI_EMIT(3u<<16|33,ft,v2);declared=1;
        }
        if(op==14){MI_EMIT(3u<<16|14,5348,w[i+2]);}
        else if(i>=fn && op==61 && w[i+3]<bound && field[w[i+3]]>=0){
            uint32_t result=w[i+2],value=next++;MI_EMIT(4u<<16|57,v2,value,helper);
            if(field[w[i+3]]==3){uint32_t first=next++,count=next++;
                MI_EMIT(5u<<16|81,ut,first,value,0);MI_EMIT(5u<<16|81,ut,count,value,1);MI_EMIT(5u<<16|80,st,result,first,count);
            }else MI_EMIT(5u<<16|81,ut,result,value,(uint32_t)field[w[i+3]]);
        }else{memcpy(out+no,w+i,n*4);no+=n;}i+=n;
    }
    {
        uint32_t label=next++,push=next++,lo=next++,hi=next++,address=next++,pointer=next++,args=next++,first=next++,count=next++,value=next++;
        MI_EMIT(5u<<16|54,v2,helper,0,ft);MI_EMIT(2u<<16|248,label);
        MI_EMIT(4u<<16|61,st,push,pc);MI_EMIT(5u<<16|81,ut,lo,push,0);MI_EMIT(5u<<16|81,ut,hi,push,1);
        MI_EMIT(5u<<16|80,v2,address,lo,hi);MI_EMIT(4u<<16|124,physical,pointer,address);
        MI_EMIT(6u<<16|61,st,args,pointer,2,4);
        MI_EMIT(5u<<16|81,ut,first,args,1);MI_EMIT(5u<<16|81,ut,count,args,0);
        MI_EMIT(5u<<16|80,v2,value,first,count);MI_EMIT(2u<<16|254,value);MI_EMIT(1u<<16|56);
    }
#undef MI_EMIT
    out[3]=next;*onw=no;
done:
    free(at);free(constant);free(field);free(is_constant);return out;
}
