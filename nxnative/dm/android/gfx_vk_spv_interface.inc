// Match the varying ABI as well as locations. A fragment vec4[N] and N
// separate vertex vec4 outputs do not have equivalent SPIR-V types. Keep the
// shader's indexing in a private array; expose one varying per location.
static uint32_t *spv_flat_interface_one(const uint32_t *w,uint32_t nw,unsigned stage,uint32_t *onw) {
    if(stage!=0 && stage!=1)return NULL;
    uint32_t bound=w[3],storage=stage==0?3:1,first_type=0,variable=0,at_variable=0,array=0,element=0,length=0,location=0,entries=0;
    uint32_t *definition=calloc(bound,sizeof(uint32_t)),*private_pointer=calloc(bound,sizeof(uint32_t));
    uint8_t *affected=calloc(bound,1);if(!definition || !private_pointer || !affected)goto unchanged;
    for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16,op=w[i]&0xffff;if(!n || i+n>nw)goto unchanged;
        if(op>=19 && op<=39){if(!first_type)first_type=i;if(w[i+1]<bound)definition[w[i+1]]=i;}
        if(op==43 && n==4 && w[i+2]<bound)definition[w[i+2]]=i;if(op==15)entries++;i+=n;}
    if(entries!=1)goto unchanged;
    for(uint32_t i=5;i<nw && !variable;){uint32_t n=w[i]>>16,op=w[i]&0xffff;
        if(op==59 && n>=4 && w[i+3]==storage && w[i+1]<bound){
            uint32_t ptr=definition[w[i+1]],ar=ptr?w[ptr+3]:0,a=ar<bound?definition[ar]:0;
            if(a && (w[a]&0xffff)==28){uint32_t e=w[a+2],v=e<bound?definition[e]:0,c=w[a+3]<bound?definition[w[a+3]]:0;
                uint32_t scalar=v && (w[v]&0xffff)==23?w[v+2]:0,f=scalar<bound?definition[scalar]:0;
                if(v && (w[v]&0xffff)==23 && w[v+3]==4 && f && (w[f]&0xffff)==22 && w[f+2]==32 && c && w[c+3] && w[c+3]<=32){
                    int has_location=0,unsupported=0;uint32_t loc=0;
                    for(uint32_t d=5;d<first_type;){uint32_t z=w[d]>>16;if((w[d]&0xffff)==71 && z>=3 && w[d+1]==w[i+2]){
                            unsigned deco=w[d+2];if(deco==30 && z==4){has_location=1;loc=w[d+3];}
                            else if(deco!=0 && deco!=13 && deco!=14 && deco!=16 && deco!=17 && deco!=18)unsupported=1;
                        }d+=z;}
                    if(has_location && !unsupported && loc<32 && w[c+3]<=32-loc){variable=w[i+2];at_variable=i;array=ar;element=e;length=w[c+3];location=loc;}
                }
            }
        }i+=n;}
    if(!variable || variable>=bound)goto unchanged;
    affected[variable]=1;uint32_t next=bound;private_pointer[w[at_variable+1]]=next++;
    // GLSL varying arrays use access chains, loads/stores and pointer copies.
    // Refuse pointer merges/calls instead of changing an unproven alias graph.
    for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16,op=w[i]&0xffff;
        if((op==65 || op==66 || op==83) && n>=4 && w[i+3]<bound && affected[w[i+3]]){
            uint32_t type=w[i+1],p=type<bound?definition[type]:0;
            if(!p || (w[p]&0xffff)!=32 || w[p+2]!=storage || w[i+2]>=bound)goto unchanged;
            if(!private_pointer[type])private_pointer[type]=next++;affected[w[i+2]]=1;
        }
        if(op==57 || op==169 || op==245)for(uint32_t k=3;k<n;k++)if(w[i+k]<bound && affected[w[i+k]])goto unchanged;
        if((op==67 || op==70) && n>=4 && w[i+3]<bound && affected[w[i+3]])goto unchanged;
        i+=n;}
    uint32_t varying_pointer=next++,ids[32];for(unsigned k=0;k<length;k++)ids[k]=next++;
    unsigned returns=0;for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16;if((w[i]&0xffff)==253)returns++;i+=n;}
    size_t capacity=(size_t)nw+bound*4ull+length*(16ull+8ull*returns)+128;
    uint32_t *o=malloc(capacity*4);if(!o)goto unchanged;uint32_t no=5;memcpy(o,w,20);
    uint32_t entry=0;int main_function=0,entry_block=0,initialized=0;
    for(uint32_t i=5;i<nw;){uint32_t n=w[i]>>16,op=w[i]&0xffff;
        if(i==first_type){
            for(uint32_t d=5;d<first_type;){uint32_t z=w[d]>>16;if((w[d]&0xffff)==71 && z>=3 && w[d+1]==variable){
                    for(unsigned k=0;k<length;k++){memcpy(o+no,w+d,z*4);o[no+1]=ids[k];if(w[d+2]==30)o[no+3]=location+k;no+=z;}
                }d+=z;}
        }
        if(i==at_variable){
            for(uint32_t t=0;t<bound;t++)if(private_pointer[t]){uint32_t p=definition[t];o[no++]=4u<<16|32;o[no++]=private_pointer[t];o[no++]=6;o[no++]=w[p+3];}
            o[no++]=4u<<16|32;o[no++]=varying_pointer;o[no++]=storage;o[no++]=element;
            for(unsigned k=0;k<length;k++){o[no++]=4u<<16|59;o[no++]=varying_pointer;o[no++]=ids[k];o[no++]=storage;}
        }
        if(op==54)main_function=w[i+2]==entry;
        if(stage==1 && entry_block && !initialized && op!=59 && op!=8 && op!=317){
            uint32_t values[32];for(unsigned k=0;k<length;k++){values[k]=next++;o[no++]=4u<<16|61;o[no++]=element;o[no++]=values[k];o[no++]=ids[k];}
            uint32_t whole=next++;o[no++]=(3u+length)<<16|80;o[no++]=array;o[no++]=whole;for(unsigned k=0;k<length;k++)o[no++]=values[k];
            o[no++]=3u<<16|62;o[no++]=variable;o[no++]=whole;initialized=1;
        }
        if(stage==0 && main_function && op==253){
            uint32_t whole=next++;o[no++]=4u<<16|61;o[no++]=array;o[no++]=whole;o[no++]=variable;
            for(unsigned k=0;k<length;k++){uint32_t value=next++;o[no++]=5u<<16|81;o[no++]=element;o[no++]=value;o[no++]=whole;o[no++]=k;o[no++]=3u<<16|62;o[no++]=ids[k];o[no++]=value;}
        }
        int drop=op==71 && n>=3 && w[i+1]==variable && w[i+2]!=0;
        if(op==15){
            entry=w[i+2];uint32_t start=no,first=3;while(first<n && !memchr(w+i+first,0,4))first++;first++;
            memcpy(o+no,w+i,first*4);no+=first;
            for(uint32_t k=first;k<n;k++)if(w[i+k]!=variable || w[1]>=0x10400)o[no++]=w[i+k];
            for(unsigned k=0;k<length;k++)o[no++]=ids[k];o[start]=(no-start)<<16|15;
        }
        else if(!drop){uint32_t start=no;memcpy(o+no,w+i,n*4);no+=n;
            if(op==59 && w[i+2]==variable){o[start+1]=private_pointer[w[i+1]];o[start+3]=6;}
            else if((op==65 || op==66 || op==83) && n>=4 && w[i+2]<bound && affected[w[i+2]])o[start+1]=private_pointer[w[i+1]];
        }
        if(main_function && op==248 && !initialized)entry_block=1;i+=n;
    }
    o[3]=next;*onw=no;free(definition);free(private_pointer);free(affected);return o;
unchanged:
    free(definition);free(private_pointer);free(affected);return NULL;
}
static uint32_t *spv_flat_interface(const uint32_t *w,uint32_t nw,unsigned stage,uint32_t *onw) {
    uint32_t *result=NULL;
    for(unsigned i=0;i<32;i++){uint32_t count=0,*next=spv_flat_interface_one(result?result:w,nw,stage,&count);if(!next)break;free(result);result=next;nw=count;}
    if(result)*onw=nw;return result;
}
