// EXP1 uint32 DAG evaluator shared by replay and the portable regression probe.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
typedef int (*tex_expr_load_fn)(void *,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t *);
typedef struct {const uint8_t *program;unsigned count;tex_expr_load_fn load;void *context;uint32_t value[512];uint8_t ready[512];} tex_expr_machine;
static int tex_expr_visit(tex_expr_machine *m,unsigned i) {
        if(i>=m->count)return 0;if(m->ready[i])return 1;
        uint32_t x[6],a=0,b=0,result=0;memcpy(x,m->program+16+(size_t)i*24,sizeof x);
        if(x[0]==1000){m->value[i]=x[1];m->ready[i]=1;return 1;}
        // word 5 bit 0: a speculative read (texture_expr.py: a storage read the shader may skip), whose failure reads 0 as robust buffer access does
        if(x[0]==1001){if(x[4]>=i || !tex_expr_visit(m,x[4]) || !m->load)return 0;if(!m->load(m->context,x[1],x[2],x[3],m->value[x[4]],&result)){if(!(x[5]&1))return 0;result=0;}
            m->value[i]=result;m->ready[i]=1;return 1;}
        if(x[1]>=i || !tex_expr_visit(m,x[1]))return 0;a=m->value[x[1]];
        if(x[0]==169){if(x[2]>=i || x[3]>=i)return 0;unsigned selected=a?x[2]:x[3];if(!tex_expr_visit(m,selected))return 0;m->value[i]=m->value[selected];m->ready[i]=1;return 1;}
        if(x[0]!=110 && x[0]!=168 && x[0]!=200){if(x[2]>=i || !tex_expr_visit(m,x[2]))return 0;b=m->value[x[2]];}
        switch(x[0]){
        case 128:result=a+b;break;case 130:result=a-b;break;case 132:result=a*b;break;
        case 134:if(!b)return 0;result=a/b;break;
        case 135:{int64_t aa=(int32_t)a,bb=(int32_t)b;if(!bb || (aa==INT32_MIN && bb==-1))return 0;result=(uint32_t)(aa/bb);break;}
        case 137:if(!b)return 0;result=a%b;break;
        case 138:case 139:{int64_t aa=(int32_t)a,bb=(int32_t)b;if(!bb)return 0;int64_t r=aa%bb;if(x[0]==139 && r && ((r<0)!=(bb<0)))r+=bb;result=(uint32_t)r;break;}
        case 164:result=!!a==!!b;break;case 165:result=!!a!=!!b;break;case 166:result=!!a||!!b;break;case 167:result=!!a&&!!b;break;
        case 168:result=!a;break;
        case 170:result=a==b;break;case 171:result=a!=b;break;
        case 172:result=a>b;break;case 173:result=(int32_t)a>(int32_t)b;break;
        case 174:result=a>=b;break;case 175:result=(int32_t)a>=(int32_t)b;break;
        case 176:result=a<b;break;case 177:result=(int32_t)a<(int32_t)b;break;
        case 178:result=a<=b;break;case 179:result=(int32_t)a<=(int32_t)b;break;
        case 194:if(b>=32)return 0;result=a>>b;break;
        case 195:if(b>=32)return 0;result=(a>>b)|(b && (a&0x80000000u)?(~0u<<(32-b)):0);break;
        case 196:if(b>=32)return 0;result=a<<b;break;
        case 197:result=a|b;break;case 198:result=a^b;break;case 199:result=a&b;break;case 200:result=~a;break;
        case 110:{float f;memcpy(&f,&a,sizeof f);result=f!=f?0:f>=2147483648.f?0x7fffffffu:f<=-2147483648.f?0x80000000u:(uint32_t)(int32_t)f;break;}   // OpConvertFToS, saturating, NaN 0
        case 2038:result=a<b?a:b;break;case 2039:result=(int32_t)a<(int32_t)b?a:b;break;
        case 2041:result=a>b?a:b;break;case 2042:result=(int32_t)a>(int32_t)b?a:b;break;
        default:return 0;
        }
        m->value[i]=result;m->ready[i]=1;return 1;
}
static int tex_expr_eval(const void *program,size_t bytes,tex_expr_load_fn load,void *context,uint32_t *texture,uint32_t *sampler) {
    uint32_t header[4];if(bytes<sizeof header)return 0;memcpy(header,program,sizeof header);
    unsigned count=header[1];if(header[0]!=0x31505845u || !count || count>512 || header[2]>=count || header[3]>=count || bytes!=16+(size_t)count*24)return 0;
    // Values are written before ready is set. Initialize only the active
    // readiness bytes: shadow candidate enumeration can evaluate a tiny tape
    // tens of thousands of times, without touching the unused 512-node tail.
    tex_expr_machine m;m.program=program;m.count=count;m.load=load;m.context=context;memset(m.ready,0,count);
    if(!tex_expr_visit(&m,header[2]) || !tex_expr_visit(&m,header[3]))return 0;
    *texture=m.value[header[2]];*sampler=m.value[header[3]];return 1;
}
