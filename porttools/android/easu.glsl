// AMD FidelityFX Super Resolution 1.0, EASU (edge-adaptive upscaling), MIT licence, Copyright (c) 2021 Advanced Micro Devices, Inc.; written with plain floats.
// For a program reworked by a profile (shader_vk.py rework): DM_TEXEL(p), the colour of texel p, comes from the program it goes into.
// The filter wants values in 0..1 in a perceptual scale: dm_to / dm_from squeeze the scene's linear light and undo it.
vec3 dm_to(vec3 c) { c = max(c, vec3(0.0)); return sqrt(c / (1.0 + max(c.r, max(c.g, c.b)))); }
vec3 dm_from(vec3 c) { c *= c; return c / max(1.0 - max(c.r, max(c.g, c.b)), 1.0 / 1024.0); }
void dm_easu_set(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE) {
    float dc = lD - lC, cb = lC - lB, dx = lD - lB, x = clamp(abs(dx) / max(max(abs(dc), abs(cb)), 1e-6), 0.0, 1.0);
    float ec = lE - lC, ca = lC - lA, dy = lE - lA, y = clamp(abs(dy) / max(max(abs(ec), abs(ca)), 1e-6), 0.0, 1.0);
    dir += vec2(dx, dy) * w; len += (x * x + y * y) * w;
}
void dm_easu_tap(inout vec3 c, inout float a, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 s) {
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len2; float d2 = min(dot(v, v), clp), b = 0.4 * d2 - 1.0, k = lob * d2 - 1.0;
    float w = (25.0 / 16.0 * b * b - 9.0 / 16.0) * k * k; c += s * w; a += w;
}
vec3 dm_easu(vec2 pp, ivec2 lo, ivec2 hi) {   // pp: the position in texels, a texel's centre at a whole number; lo..hi: the texels that hold the picture
    vec2 fp = floor(pp); pp -= fp; ivec2 p = ivec2(fp);
#define T(x, y) dm_to(DM_TEXEL(clamp(p + ivec2(x, y), lo, hi)))
#define L(c) (0.5 * ((c).r + (c).b) + (c).g)
    vec3 b = T(0, -1), c = T(1, -1), e = T(-1, 0), f = T(0, 0), g = T(1, 0), h = T(2, 0), i = T(-1, 1), j = T(0, 1), k = T(1, 1), l = T(2, 1), n = T(0, 2), o = T(1, 2);
    float bL = L(b), cL = L(c), eL = L(e), fL = L(f), gL = L(g), hL = L(h), iL = L(i), jL = L(j), kL = L(k), lL = L(l), nL = L(n), oL = L(o);
    vec2 dir = vec2(0.0); float len = 0.0;
    dm_easu_set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL); dm_easu_set(dir, len, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
    dm_easu_set(dir, len, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL); dm_easu_set(dir, len, pp.x * pp.y, gL, jL, kL, lL, oL);
    float r = dot(dir, dir); dir = r < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir * inversesqrt(r);
    len *= 0.5; len *= len; float st = 1.0 / max(abs(dir.x), abs(dir.y)), lob = 0.5 - 0.29 * len, clp = 1.0 / lob; vec2 len2 = vec2(1.0 + (st - 1.0) * len, 1.0 - 0.5 * len);
    vec3 a = vec3(0.0); float w = 0.0;
#define A(x, y, t) dm_easu_tap(a, w, vec2(x, y) - pp, dir, len2, lob, clp, t)
    A(0, -1, b); A(1, -1, c); A(-1, 1, i); A(0, 1, j); A(0, 0, f); A(-1, 0, e); A(1, 1, k); A(2, 1, l); A(2, 0, h); A(1, 0, g); A(1, 2, o); A(0, 2, n);
    return dm_from(clamp(a / w, min(min(f, g), min(j, k)), max(max(f, g), max(j, k))));   // no ringing past the four texels around the point
#undef T
#undef L
#undef A
}
