#version 450
// The window picture enlarged to the screen with AMD FidelityFX Super Resolution 1.0's EASU (MIT licence, Copyright (c) 2021 Advanced Micro Devices, Inc.):
// twelve texels, weighed along the edge they show, so an outline comes out as a line where the bilinear blit keeps its stair-steps. Colours and weights are
// half floats (as in AMD's own 16-bit version), positions and gradients full ones
precision mediump float;
layout(location = 0) in highp vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(push_constant) uniform Q { highp vec4 pos; highp vec4 uv; highp float srgb; } q;   // srgb 1: the texture reads as linear light, and the filter wants a perceptual scale
highp ivec2 lo, hi;   // the texels that hold the picture (the crop)
vec3 tap(highp ivec2 p) { vec3 c = texelFetch(tex, clamp(p, lo, hi), 0).rgb; return q.srgb > 0.5 ? sqrt(c) : c; }
float luma(vec3 c) { return 0.5 * (c.r + c.b) + c.g; }
void edge(inout highp vec2 dir, inout float len, float w, float a, float b, float c, float d, float e) {   // around c: a above, b left, d right, e below
    float dx = d - b, dy = e - a;
    vec2 s = clamp(abs(vec2(dx, dy)) / max(vec2(max(abs(d - c), abs(c - b)), max(abs(e - c), abs(c - a))), 1.0 / 1024.0), 0.0, 1.0);
    dir += vec2(dx, dy) * w; len += dot(s, s) * w;
}
void add(inout vec4 sum, vec2 off, vec2 dir, vec2 len2, float lob, vec3 c) {
    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len2; float d2 = min(dot(v, v), 1.0 / lob), b = 0.4 * d2 - 1.0, k = lob * d2 - 1.0;
    sum += vec4(c, 1.0) * ((25.0 / 16.0 * b * b - 9.0 / 16.0) * k * k);
}
void main() {
    highp vec2 size = vec2(textureSize(tex, 0)); lo = ivec2(round(min(q.uv.xy, q.uv.zw) * size)); hi = ivec2(round(max(q.uv.xy, q.uv.zw) * size)) - 1;
    highp vec2 at = uv * size - 0.5; highp ivec2 p = ivec2(floor(at)); vec2 pp = fract(at);
    vec3 b = tap(p + ivec2(0, -1)), c = tap(p + ivec2(1, -1)), e = tap(p + ivec2(-1, 0)), f = tap(p), g = tap(p + ivec2(1, 0)), h = tap(p + ivec2(2, 0));
    vec3 i = tap(p + ivec2(-1, 1)), j = tap(p + ivec2(0, 1)), k = tap(p + ivec2(1, 1)), l = tap(p + ivec2(2, 1)), n = tap(p + ivec2(0, 2)), o = tap(p + ivec2(1, 2));
    float fL = luma(f), gL = luma(g), jL = luma(j), kL = luma(k), len = 0.0; highp vec2 dir = vec2(0.0);
    edge(dir, len, (1.0 - pp.x) * (1.0 - pp.y), luma(b), luma(e), fL, gL, jL); edge(dir, len, pp.x * (1.0 - pp.y), luma(c), fL, gL, luma(h), kL);
    edge(dir, len, (1.0 - pp.x) * pp.y, fL, luma(i), jL, kL, luma(n)); edge(dir, len, pp.x * pp.y, gL, jL, kL, luma(l), luma(o));
    highp float r = dot(dir, dir); dir = r < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir * inversesqrt(r);
    len *= 0.5; len *= len; float lob = 0.5 - 0.29 * len; vec2 len2 = vec2(1.0 + (1.0 / max(abs(dir.x), abs(dir.y)) - 1.0) * len, 1.0 - 0.5 * len); vec4 sum = vec4(0.0);
    add(sum, vec2(0, -1) - pp, dir, len2, lob, b); add(sum, vec2(1, -1) - pp, dir, len2, lob, c); add(sum, vec2(-1, 1) - pp, dir, len2, lob, i); add(sum, vec2(0, 1) - pp, dir, len2, lob, j);
    add(sum, -pp, dir, len2, lob, f); add(sum, vec2(-1, 0) - pp, dir, len2, lob, e); add(sum, vec2(1, 1) - pp, dir, len2, lob, k); add(sum, vec2(2, 1) - pp, dir, len2, lob, l);
    add(sum, vec2(2, 0) - pp, dir, len2, lob, h); add(sum, vec2(1, 0) - pp, dir, len2, lob, g); add(sum, vec2(1, 2) - pp, dir, len2, lob, o); add(sum, vec2(0, 2) - pp, dir, len2, lob, n);
    vec3 v = clamp(sum.rgb / sum.w, min(min(f, g), min(j, k)), max(max(f, g), max(j, k)));   // no ringing past the four texels around the point
    color = vec4(q.srgb > 0.5 ? v * v : v, 1.0);
}
