"""Retain per-invocation depth-pool selection with a complete compact map.

Only a single read-only storage source per sampled handle is accepted. Replay
enumerates every word in that bound range, applying the exact outer integer
expression; invocation-dependent address calculations remain on the GPU.
The 256-entry descriptor ABI fails explicitly on overflow, never truncates.
"""
import re
import struct
import subprocess
from pathlib import Path

import texture_expr as expr

MAGIC = 0x31485350  # PSH1
ENTRY_FLAG = 64
CAPACITY = 256


class Template(expr.Expression):
    def __init__(self, module, resources):
        super().__init__(module, resources)
        self.parameters = set()
        self.source = None
        self.scalar_source = None

    def storage_source(self, ident):
        x = self.defs.get(ident, [])
        components = ()
        while x and x[0] & 65535 in (81, 83, 124):
            if x[0] & 65535 == 81:
                components = tuple(x[4:]) + components
            ident = x[3]
            x = self.defs.get(ident, [])
        if not x or x[0] & 65535 != 61 or len(x) != 4:
            return None
        pointer = x[3]
        while pointer not in self.m.vars:
            p = self.defs.get(pointer, [])
            if not p or p[0] & 65535 not in (65, 66, 83):
                raise ValueError('shadow handle has an unsupported pointer')
            pointer = p[3]
        binding = self.m.decos.get(pointer, {}).get(33, [None])[0]
        resource = self.resources.get(binding, {})
        if resource.get('kind') == 'sbuf' and not resource.get('rw'):
            reg = resource.get('reg')
            if reg is not None and 0 <= reg < 16:
                return (4, reg, 0), (ident, components)
        return None

    def value(self, ident):
        source = self.storage_source(ident)
        if source is not None:
            ty = self.m.types[self.defs[ident][1]]
            if ty[0] & 65535 not in (21, 22) or ty[2] != 32:
                raise ValueError('shadow source must be a 32-bit scalar')
            source, scalar = source
            if self.source is not None and source != self.source:
                raise ValueError('shadow handle uses multiple storage sources')
            if self.scalar_source is not None and scalar != self.scalar_source:
                raise ValueError('shadow index combines multiple storage values')
            self.source = source
            self.scalar_source = scalar
            self.parameters.add(ident)
            return self.node(expr.LOAD, 0, 0, 0, self.const(0))
        return super().value(ident)


def _replace_access(source, old, new, helper):
    pattern = re.compile(r'\b' + re.escape(old) + r'\s*\[')
    result, start, count = [], 0, 0
    while match := pattern.search(source, start):
        at, depth = match.end(), 1
        end = at
        while end < len(source) and depth:
            depth += (source[end] == '[') - (source[end] == ']')
            end += 1
        if depth:
            raise ValueError('unterminated shadow-pool access')
        index = source[at:end-1]
        result.extend((source[start:match.start()], new + '[nonuniformEXT(' + helper + '(uint(' + index + ')))]'))
        start, count = end, count + 1
    result.append(source[start:])
    if not count:
        raise ValueError('shadow pool has no indexed accesses')
    return ''.join(result)


def lower(binary, resources, work, writable=False):
    if writable:
        raise ValueError('compact shadow pools require read-only shader storage')
    binary = subprocess.run(['spirv-opt', '--ssa-rewrite', '-o', '-', '-'], input=binary,
                            capture_output=True, check=True).stdout
    m = expr.spv.Module(binary)
    if m.entry[1] != 4:
        raise ValueError('compact shadow pools currently support fragment shaders')
    pools = {v for v in m.vars if m.names.get(v, '').endswith('_cb0_40000000')}
    images, samplers = [], []
    for v in pools:
        ty = m.pointee(m.vars[v][0])[1]
        array = m.types[ty]
        if array[0] & 65535 != 28:
            raise ValueError('shadow pool is not a fixed source array')
        item = m.types[array[2]]
        if item[0] & 65535 == 25 and item[3] == 1 and item[4] in (0, 1) and item[5:8] == [0, 0, 1]:
            images.append(v)
        elif item[0] & 65535 == 26:
            samplers.append(v)
        else:
            raise ValueError('only nonmultisampled 2D depth pools can be compacted')
    if len(images) != 1 or len(samplers) != 1:
        raise ValueError('compact shadow pools require one depth and one sampler array')
    defs = {x[2]: x for x in m.ins if len(x) >= 3 and x[1] in m.types
            and x[0] & 65535 not in range(19, 40)}
    # Repeat the write proof independently of resource reflection.
    for x in m.ins:
        op = x[0] & 65535
        if op == 99 or 227 <= op <= 242 or op in (318, 319, 5614, 5615, 6035):
            raise ValueError('image writes/atomics prevent shadow-pool compaction')
        if op in (62, 63, 64):
            pointer = x[1]
            ty = m.vars[pointer][0] if pointer in m.vars else defs.get(pointer, [0, None])[1]
            if ty in m.types and m.op(ty) == 32 and m.pointee(ty)[0] in (2, 12, 5349):
                raise ValueError('shader storage writes prevent shadow-pool compaction')

    compared = set()
    for x in m.ins:
        if x[0] & 65535 != 86:
            continue
        # All pooled uses must be the checked depth/sampler pair. Ordinary
        # combined sampled images have no OpSampledImage construction here.
        image, sampler = defs.get(x[3], []), defs.get(x[4], [])
        if not image or not sampler:
            continue
        access = defs.get(image[3], []) if image[0] & 65535 == 61 else []
        sampler_access = defs.get(sampler[3], []) if sampler[0] & 65535 == 61 else []
        pooled_image = len(access) >= 4 and access[3] in pools
        pooled_sampler = len(sampler_access) >= 4 and sampler_access[3] in pools
        if not pooled_image and not pooled_sampler:
            continue
        if not pooled_image or not pooled_sampler:
            raise ValueError('pooled sample does not use paired shadow arrays')
        sampled = m.types[x[1]]
        if sampled[0] & 65535 != 27 or m.types[sampled[2]][4] != 1:
            raise ValueError('pooled sampled image is not a depth-comparison image')
        compared.add(access[3])
    if compared != set(images):
        raise ValueError('shadow pool has no proven depth-comparison use')
    # Enumerate every pool access, including image queries, independently.
    # Texture and sampler selections need not read the same packed word.
    zero = next((i for i, (ty, words) in m.consts.items() if words == [0]
                 and m.types[ty][0] & 65535 == 21 and m.types[ty][2] == 32), None)
    if zero is None:
        raise ValueError('shadow pool has no integer zero constant')
    records = []
    for x in m.ins:
        if x[0] & 65535 not in (65, 66) or len(x) < 4 or x[3] not in pools:
            continue
        if len(x) != 5:
            raise ValueError('shadow pool has a nonscalar descriptor access')
        template = Template(m, resources)
        tape = template.program(x[4] if x[3] == images[0] else zero,
                                x[4] if x[3] == samplers[0] else zero)
        source = template.source or (0, 0, 0)
        record = struct.pack('<4I', *source, len(tape)) + tape
        if record not in records:
            records.append(record)
    if not records:
        raise ValueError('no proven shadow-handle source')
    metadata = struct.pack('<4I', MAGIC, CAPACITY, len(records), 0) + b''.join(records)
    bindings = sorted({d[33][0] for d in m.decos.values() if 33 in d})
    remap = {old: new for new, old in enumerate(bindings)}
    for x in m.ins:
        if x[0] & 65535 == 71 and x[2] == 33:
            x[3] = remap[x[3]]
    binary = m.data()
    work = Path(work)
    original = Path(str(work) + '.source.spv')
    original.write_bytes(binary)
    cross = Path(__file__).resolve().parents[2] / 'gfx/tools/spirv_cross_bin/spirv-cross'
    source = subprocess.run([str(cross), str(original), '--vulkan-semantics', '--version', '460'],
                            capture_output=True, text=True, check=True).stdout
    binding = 1 + max(remap[d[33][0]] for v, d in m.decos.items() if 33 in d and v not in pools)
    for v, name, helper in [(images[0], 'dm_shadow_images', 'dm_shadow_image_index'),
                            (samplers[0], 'dm_shadow_samplers', 'dm_shadow_sampler_index')]:
        old = m.names[v]
        pattern = r'layout\s*\([^)]*\)\s*uniform\s+(\w+)\s+' + re.escape(old) + r'\s*\[\s*\d+\s*\]\s*;'
        source, n = re.subn(pattern, lambda match, binding=binding, name=name: f'layout(set=0,binding={binding}) uniform {match[1]} {name}[{CAPACITY}];', source)
        if n != 1:
            raise ValueError('shadow-pool declaration was not uniquely found')
        binding += 1
        source = _replace_access(source, old, name, helper)
        if re.search(r'\b' + re.escape(old) + r'\b', source):
            raise ValueError('shadow pool has an unproven whole-array use')
    helper = f'''
#extension GL_EXT_nonuniform_qualifier : require
layout(set=0,binding={binding},std140) uniform dm_shadow_map {{uvec4 header;uvec4 ids[{CAPACITY}];}} dm_shadow_meta;
uint dm_shadow_image_index(uint id){{for(uint i=1u;i<=dm_shadow_meta.header.x;i++)if(dm_shadow_meta.ids[i].x==id)return i;return 0u;}}
uint dm_shadow_sampler_index(uint id){{for(uint i=1u;i<=dm_shadow_meta.header.y;i++)if(dm_shadow_meta.ids[i].y==id)return i;return 0u;}}
'''
    # Extension directives must precede declarations. Keep the source's own
    # extensions before the helper declarations too.
    lines = source.splitlines(True)
    at = 1
    while at < len(lines) and (not lines[at].strip() or lines[at].lstrip().startswith('#')):
        at += 1
    lines[at:at] = [helper]
    source = ''.join(lines)
    glsl = Path(str(work) + '.frag')
    target = Path(str(work) + '.spv')
    glsl.write_text(source)
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', str(glsl), '-o', str(target)],
                   capture_output=True, check=True)
    subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], capture_output=True, check=True)
    return target.read_bytes(), {'dm_shadow_map': metadata}
