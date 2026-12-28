// NVN's alpha test (ColorStateSetAlphaTest, SetAlphaRef): Maxwell compares the alpha a pixel shader writes to colour 0 with a reference and drops the fragment when the
// comparison fails, before blending. Vulkan has no such stage, so a draw that tests takes a variant of its fragment shader that does it before each return of the entry
// point, as dmsh_alpha.py does for Metal. The function is in the code (a game uses one or two), the reference is a push constant (a dissolve moves it every frame).
// Valkyria Chronicles 4 draws its grass and flowers this way: without the test they were solid squares.
// This file has no Vulkan dependency so the exact transform is tested with the host compiler and spirv-val (engine/gfx/tests/test_android_alpha.py).
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { SPV_ALPHA_PUSH_OFFSET = 8 };   // after the mesh stages' push constants (vk_pipeline_layout)
typedef struct { uint32_t ep, epfn, firsttype, fn, out, f32, v4, boolean, integer, zero; } spva_info;
// What the transform needs to know; out: the vec4 float output at location 0 (index 0), 0 when the module has none or already has push constants
static int spva_scan(const uint32_t *w, uint32_t nw, spva_info *s) {
    memset(s, 0, sizeof *s); s->fn = nw; if (nw < 5 || w[0] != 0x07230203) return 0;
    for (uint32_t i = 5; i < nw;) { uint32_t n = w[i] >> 16, op = w[i] & 0xffff; if (!n || n > nw - i) return 0;
        if (op == 15) { if (s->ep || n < 3 || w[i + 1] != 4) return 0; s->ep = i; s->epfn = w[i + 2]; }   // one entry point, a Fragment one
        if (!s->firsttype && ((op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == 59)) s->firsttype = i;   // the annotations end here
        if (op == 59 && n >= 4 && w[i + 3] == 9) return 0;   // a PushConstant variable
        if (op == 20) s->boolean = w[i + 1];
        if (op == 21 && n == 4 && w[i + 2] == 32 && !s->integer) s->integer = w[i + 1];
        if (op == 54) { s->fn = i; break; }
        i += n; }
    if (!s->ep || !s->firsttype || s->fn == nw) return 0;
    for (uint32_t i = 5; i < s->fn; i += w[i] >> 16) {
        if ((w[i] & 0xffff) == 43 && w[i] >> 16 == 4 && s->integer && w[i + 1] == s->integer && !w[i + 3]) s->zero = w[i + 2];
        if ((w[i] & 0xffff) != 71 || w[i] >> 16 != 4 || w[i + 2] != 30 || w[i + 3]) continue;   // OpDecorate Location 0
        uint32_t var = w[i + 1], ptr = 0, vec = 0, f = 0, first = 1;
        for (uint32_t j = 5; j < s->fn; j += w[j] >> 16) {
            if ((w[j] & 0xffff) == 59 && w[j + 2] == var && w[j + 3] == 3) ptr = w[j + 1];
            if ((w[j] & 0xffff) == 71 && w[j] >> 16 == 4 && w[j + 1] == var && (w[j + 2] == 31 || w[j + 2] == 32) && w[j + 3]) first = 0;   // Component, Index (the second source of a blend)
        }
        if (!ptr || !first) continue;
        for (uint32_t j = 5; j < s->fn; j += w[j] >> 16) if ((w[j] & 0xffff) == 32 && w[j + 1] == ptr) vec = w[j + 3];
        for (uint32_t j = 5; j < s->fn; j += w[j] >> 16) if ((w[j] & 0xffff) == 23 && w[j + 1] == vec && w[j + 3] == 4) f = w[j + 2];
        for (uint32_t j = 5; j < s->fn; j += w[j] >> 16) if ((w[j] & 0xffff) == 22 && w[j + 1] == f && w[j + 2] == 32) { s->out = var; s->f32 = f; s->v4 = vec; }
    }
    return s->out != 0;
}
// func: NVN_ALPHA_FUNC_NEVER (1) to _GEQUAL (7). NULL when the module is not as expected
static uint32_t *spv_alpha_test(const uint32_t *w, uint32_t nw, uint32_t func, uint32_t *onw) {
    static const uint16_t compare[8] = {0, 184, 184, 180, 188, 186, 183, 190};   // OpFOrdLessThan (NEVER: alpha < alpha), LessThan, Equal, LessThanEqual, GreaterThan, OpFUnordNotEqual, GreaterThanEqual
    spva_info s; *onw = 0; if (!func || func > 7 || !spva_scan(w, nw, &s)) return NULL;
    uint32_t nret = 0; for (uint32_t i = s.fn; i < nw;) { uint32_t n = w[i] >> 16; if (!n || n > nw - i) return NULL; nret += (w[i] & 0xffff) == 253; i += n; }
    uint32_t *o = malloc(((size_t)nw + 48 + 36 * (size_t)nret) * 4), no = 5, id = w[3]; if (!o) return NULL;
    memcpy(o, w, 20);
    #define PUT(...) do { const uint32_t x_[] = {__VA_ARGS__}; memcpy(&o[no], x_, sizeof x_); no += sizeof x_ / 4; } while (0)
    uint32_t block = id++, pblock = id++, pf = id++, var = id++; int listed = w[1] >= 0x10400;   // from SPIR-V 1.4 the entry point lists every variable
    for (uint32_t i = 5; i < s.fn;) { uint32_t n = w[i] >> 16;
        if (i == s.firsttype) PUT(3u << 16 | 71, block, 2, 5u << 16 | 72, block, 0, 35, SPV_ALPHA_PUSH_OFFSET);   // Block; member 0 at the offset
        memcpy(&o[no], &w[i], n * 4); if (i == s.ep && listed) { o[no] = (n + 1) << 16 | 15; o[no + n] = var; no++; } no += n; i += n; }
    if (!s.boolean) { s.boolean = id++; PUT(2u << 16 | 20, s.boolean); }
    if (!s.integer) { s.integer = id++; PUT(4u << 16 | 21, s.integer, 32, 1); }
    if (!s.zero) { s.zero = id++; PUT(4u << 16 | 43, s.integer, s.zero, 0); }
    PUT(3u << 16 | 30, block, s.f32, 4u << 16 | 32, pblock, 9, block, 4u << 16 | 32, pf, 9, s.f32, 4u << 16 | 59, pblock, var, 9);
    int in_ep = 0;
    for (uint32_t i = s.fn; i < nw;) { uint32_t n = w[i] >> 16, op = w[i] & 0xffff;
        if (op == 54) in_ep = w[i + 2] == s.epfn; else if (op == 56) in_ep = 0;
        if (op == 253 && in_ep) { uint32_t c = id++, a = id++, p = id++, r = id++, t = id++, pass = id++, drop = id++;
            PUT(4u << 16 | 61, s.v4, c, s.out, 5u << 16 | 81, s.f32, a, c, 3, 5u << 16 | 65, pf, p, var, s.zero, 4u << 16 | 61, s.f32, r, p,   // colour 0's alpha, the reference
                5u << 16 | compare[func], s.boolean, t, a, func == 1 ? a : r, 3u << 16 | 247, pass, 0, 4u << 16 | 250, t, pass, drop, 2u << 16 | 248, drop, 1u << 16 | 252, 2u << 16 | 248, pass); }
        memcpy(&o[no], &w[i], n * 4); no += n; i += n; }
    #undef PUT
    o[3] = id; *onw = no; return o;
}
