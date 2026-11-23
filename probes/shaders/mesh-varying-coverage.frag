#version 460
// Six vec4 producer interface, or seven with EXTRA_NOPERSPECTIVE=1. Emit a
// fixed red coverage bit pattern and a green/blue checksum of every input.
layout(location=0) flat in vec4 packed0;
#if EXTRA_NOPERSPECTIVE
layout(location=1) noperspective in vec4 packed1;
layout(location=6) in vec4 packed6;
#else
layout(location=1) in vec4 packed1;
#endif
layout(location=2) in vec4 packed2;
layout(location=3) in vec4 packed3;
layout(location=4) in vec4 packed4;
layout(location=5) in vec4 packed5;
layout(location=0) out vec4 color;

uint mix_inputs(uint hash, vec4 input_value) {
    uvec4 bits = floatBitsToUint(input_value);
    for (int component = 0; component < 4; ++component)
        hash = (hash ^ bits[component]) * 16777619u;
    return hash;
}

void main() {
    uint hash = mix_inputs(2166136261u, packed0);
    hash = mix_inputs(hash, packed1);
    hash = mix_inputs(hash, packed2);
    hash = mix_inputs(hash, packed3);
    hash = mix_inputs(hash, packed4);
    hash = mix_inputs(hash, packed5);
#if EXTRA_NOPERSPECTIVE
    hash = mix_inputs(hash, packed6);
#endif
    // Use high-order bits after the final mix so each input bit can affect
    // the stored checksum. All channel values are representable in B10G11R11.
    color = vec4(1.0, float(hash >> 26u) / 64.0,
                 float((hash >> 21u) & 31u) / 32.0, 1.0);
}
