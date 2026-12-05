"""Carry NVN2 raw vertex attributes through a Vulkan geometry stage."""
import struct
import subprocess

import dmsv_pad


ENTRY_FLAG = 128
RAW_BASE = 32
BARYCENTRIC = RAW_BASE + 32 * 3


def build(fragment, target):
    words = dmsv_pad._words(fragment)
    ins = dmsv_pad._chunks(words)
    locations = dmsv_pad._io_locations(ins, dmsv_pad.SC_INPUT)
    synthetic = sorted(i for i in locations if i >= RAW_BASE)
    if not synthetic:
        return fragment, b''

    regular = sorted(i for i in locations if i < RAW_BASE)
    qualifiers = {}
    decorations, inputs = {}, set()
    for c in ins:
        op = dmsv_pad._op(c)
        if op == dmsv_pad.OP_DECORATE:
            decorations.setdefault(c[1], {})[c[2]] = c[3] if len(c) > 3 else 1
        elif op == dmsv_pad.OP_VARIABLE and c[3] == dmsv_pad.SC_INPUT:
            inputs.add(c[2])
    for ident in inputs:
        deco = decorations.get(ident, {})
        if 30 not in deco:
            continue
        loc = deco[30]
        kind = 'int' if RAW_BASE <= loc < BARYCENTRIC else 'float'
        if locations.get(loc) != (kind, 32, 4, False) or 31 in deco:
            raise ValueError(f'unsupported fragment varying at location {loc}')
        qualifiers[loc] = ('flat ' if 14 in deco else 'noperspective ' if 13 in deco else '')

    if synthetic[-1] > BARYCENTRIC or any(i >= 28 for i in regular):
        raise ValueError('raw vertex bridge exceeds the 112-component fragment interface')
    free = [i for i in range(28) if i not in regular]
    if len(synthetic) > len(free):
        raise ValueError('raw vertex bridge exceeds the 112-component fragment interface')
    mapping = dict(zip(synthetic, free))
    source_locations = set(regular)
    source_locations.update((i - RAW_BASE) // 3 for i in synthetic if i != BARYCENTRIC)

    glsl = ['#version 450', 'layout(triangles) in;', 'layout(triangle_strip, max_vertices=3) out;',
            'in gl_PerVertex { vec4 gl_Position; float gl_PointSize; } gl_in[];',
            'out gl_PerVertex { vec4 gl_Position; };']
    for loc in sorted(source_locations):
        glsl.append(f'layout(location={loc}) in vec4 a{loc}[];')
    for loc in regular:
        glsl.append(f'layout(location={loc}) {qualifiers[loc]}out vec4 v{loc};')
    for loc, actual in mapping.items():
        mode = 'noperspective' if loc == BARYCENTRIC else 'flat'
        vector = 'vec4' if loc == BARYCENTRIC else 'uvec4'
        glsl.append(f'layout(location={actual}) {mode} out {vector} v{loc};')
    glsl.extend(['void main() {', '    for (int i = 0; i < 3; i++) {',
                 '        gl_Position = gl_in[i].gl_Position;',
                 '        gl_PrimitiveID = gl_PrimitiveIDIn;'])
    for loc in regular:
        glsl.append(f'        v{loc} = a{loc}[i];')
    for loc in synthetic:
        if loc == BARYCENTRIC:
            glsl.extend(['        float r = 1.0 / gl_Position.w;',
                         f'        v{loc} = vec4(0.0, 0.0, 0.0, r);',
                         f'        v{loc}[i] = r;'])
        else:
            source, vertex = divmod(loc - RAW_BASE, 3)
            glsl.append(f'        v{loc} = floatBitsToUint(a{source}[{vertex}]);')
    glsl.extend(['        EmitVertex();', '    }', '    EndPrimitive();', '}'])
    source = target.with_suffix('.geom')
    source.write_text('\n'.join(glsl) + '\n')
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', '-S', 'geom',
                    str(source), '-o', str(target)], check=True, capture_output=True)
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True, capture_output=True)

    for c in ins:
        if (dmsv_pad._op(c) == dmsv_pad.OP_DECORATE and c[1] in inputs and c[2] == 30 and c[3] in mapping):
            c[3] = mapping[c[3]]
    fragment = dmsv_pad._blob(words[:5] + [word for c in ins for word in c])
    gs = target.read_bytes()
    # The footer bounds the geometry SPIR-V at the end of the reflection.
    return fragment, gs + struct.pack('<4sI', b'TRM1', len(gs))
