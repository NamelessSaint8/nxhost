#!/usr/bin/env python3
"""Observe EXT mesh position/index stores without changing their values.

The caller supplies a zero-initialized 64-word header followed by one record
per X workgroup. Records contain four count/reserved words, vec4 positions,
then uvec3 primitive indices. Unwritten fields should start with a sentinel.
Optional output locations append per-vertex varying arrays to each record.
The diagnostic requires a 1D dispatch and vertexPipelineStoresAndAtomics.
Word0 counts attempts to log beyond the supplied descriptor. All log writes
are atomic, including the workgroup-uniform SetMeshOutputs counts.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'nxnative/dm/android/tools'))
import hmma_spv as spv  # noqa: E402


def ins(op, *words):
    return [(len(words)+1) << 16 | op, *words]


def capture(binary, binding=31, descriptor_set=2, locations=()):
    m = spv.Module(binary)
    if sum((x[0] & 65535) == 15 for x in m.ins) != 1 or m.entry[1] != 5365:
        raise ValueError('requires one EXT mesh entry point')
    modes = {x[0]: x[1:] for x in m.modes}
    if 5298 not in modes or 26 not in modes or 5270 not in modes:
        raise ValueError('requires triangle mesh output with declared bounds')
    vertices, primitives = modes[26][0], modes[5270][0]
    if not vertices or not primitives:
        raise ValueError('empty mesh bounds')
    for d in m.decos.values():
        if d.get(33) == [binding] and d.get(34, [0]) == [descriptor_set]:
            raise ValueError('capture binding already exists')
    definitions = {x[2]: x for x in m.ins if len(x) >= 3 and x[1] in m.types
                   and x[0] & 65535 not in range(19, 40)}
    member_builtins = {(x[1], x[2]): x[4] for x in m.ins
                       if x[0] & 65535 == 72 and len(x) == 5 and x[3] == 11}
    outputs = {}
    varying_outputs = {}
    locations = set(locations)
    for var, (ptr, storage) in m.vars.items():
        if storage != 3:
            continue
        ty = m.pointee(ptr)[1]
        if m.op(ty) != 28:
            continue
        item = m.types[ty][2]
        location = m.decos.get(var, {}).get(30, [None])[0]
        if location in locations:
            if 5271 in m.decos.get(var, {}) or 31 in m.decos.get(var, {}):
                raise ValueError('varying capture requires per-vertex whole locations')
            width = m.types[item][3] if m.op(item) == 23 else 1
            scalar = m.types[item][2] if m.op(item) == 23 else item
            if m.op(scalar) not in (21, 22) or m.types[scalar][2] != 32 or width > 4:
                raise ValueError('varying capture requires scalar or vector 32-bit outputs')
            if location in varying_outputs:
                raise ValueError('ambiguous varying location')
            varying_outputs[location] = (var, width)
        if m.decos.get(var, {}).get(11) == [5296]:
            if m.consts.get(m.types[ty][3], (None, None))[1] != [primitives]:
                raise ValueError('primitive-index array does not match declared bound')
            outputs[var] = (1, None)
        elif m.op(item) == 30:
            position = [member for (structure, member), builtin in member_builtins.items()
                        if structure == item and builtin == 0]
            if position:
                if len(position) != 1:
                    raise ValueError('ambiguous mesh position block')
                if m.consts.get(m.types[ty][3], (None, None))[1] != [vertices]:
                    raise ValueError('position array does not match declared bound')
                outputs[var] = (0, position[0])
        if location in locations and m.consts.get(m.types[ty][3], (None, None))[1] != [vertices]:
            raise ValueError('varying array does not match declared vertex bound')
    if sorted(x[0] for x in outputs.values()) != [0, 1]:
        raise ValueError('requires unique position and triangle-index arrays')
    if set(varying_outputs) != locations:
        raise ValueError('requested varying locations were not found')
    # Each observed array gets a fixed per-vertex/primitive width and base.
    arrays = {var: (kind, member, 4 if kind == 0 else 3,
                    4 if kind == 0 else 4+vertices*4)
              for var, (kind, member) in outputs.items()}
    record_words = 4+vertices*4+primitives*3
    varying_metadata = []
    for location, (var, width) in sorted(varying_outputs.items()):
        arrays[var] = ('varying', None, width, record_words)
        varying_metadata.append(dict(location=location, width=width, offset=record_words))
        record_words += vertices*width

    void = m.add_type(19)
    u32 = m.add_type(21, 32, 0)
    boolean = m.add_type(20)
    v3u = m.add_type(23, u32, 3)
    input_ptr = m.add_type(32, 1, v3u)
    # Fresh aggregate types must not inherit NonWritable/member decorations
    # from an otherwise structurally identical source buffer block.
    words, block = m.new_id(), m.new_id()
    for x in (ins(29, words, u32), ins(30, block, words)):
        m._insert_decl(x)
        m.types[x[1]] = x
    buffer_ptr = m.add_type(32, 12, block)
    word_ptr = m.add_type(32, 12, u32)
    function_type = m.add_type(33, void, u32, u32)
    zero, one = m.add_const(u32, 0), m.add_const(u32, 1)
    record_size = m.add_const(u32, record_words)
    header = m.add_const(u32, 64)
    variable = m.new_id()
    m._insert_decl(ins(59, buffer_ptr, variable, 12))
    annotations = [ins(71, words, 6, 4), ins(71, block, 2), ins(72, block, 0, 35, 0),
                   ins(71, variable, 33, binding), ins(71, variable, 34, descriptor_set)]
    names = [ins(5, variable, *spv.lit_string('dm_mesh_export_capture'))]
    group = next((v for v in m.vars if m.decos.get(v, {}).get(11) == [26]), None)
    if group is None:
        group = m.new_id()
        m._insert_decl(ins(59, input_ptr, group, 1))
        annotations.append(ins(71, group, 11, 26))
        if m.header[1] >= 0x10400:
            m.entry.append(group)
            m.entry[0] += 1 << 16
    if m.header[1] >= 0x10400:
        m.entry.append(variable)
        m.entry[0] += 1 << 16

    # One bounded helper call after an original output store; no new caller
    # control flow, output initialization, geometry clamp or early return.
    function, address, value = m.new_id(), m.new_id(), m.new_id()
    begin, good, bad, end = [m.new_id() for _ in range(4)]
    length, fits, pointer, ignored, counter, added = [m.new_id() for _ in range(6)]
    helper = [ins(54, void, function, 0, function_type), ins(55, u32, address), ins(55, u32, value),
              ins(248, begin), ins(68, u32, length, variable, 0), ins(176, boolean, fits, address, length),
              ins(247, end, 0), ins(250, fits, good, bad), ins(248, good),
              ins(65, word_ptr, pointer, variable, zero, address),
              ins(229, u32, ignored, pointer, one, zero, value), ins(249, end), ins(248, bad),
              ins(65, word_ptr, counter, variable, zero, zero),
              ins(234, u32, added, counter, one, zero, one), ins(249, end),
              ins(248, end), ins(253), ins(56)]

    def uint_value(ident, generated):
        definition = definitions.get(ident)
        if ident in m.consts:
            ty = m.consts[ident][0]
        elif definition:
            ty = definition[1]
        else:
            raise ValueError('unresolved mesh output value')
        t = m.types[ty]
        if t[0] & 65535 not in (21, 22) or t[2] != 32:
            raise ValueError('mesh observation requires 32-bit scalars')
        if ty == u32:
            return ident
        result = m.new_id()
        generated.append(ins(124, u32, result, ident))
        return result

    def log(index, component, value, width, offset=0):
        generated = []
        g, x, base = m.new_id(), m.new_id(), m.new_id()
        generated += [ins(61, v3u, g, group), ins(81, u32, x, g, 0), ins(132, u32, base, x, record_size)]
        if width:
            index = uint_value(index, generated)
            scaled, shifted = m.new_id(), m.new_id()
            generated += [ins(132, u32, scaled, index, m.add_const(u32, width)),
                          ins(128, u32, shifted, base, scaled)]
            base = shifted
        component = uint_value(component, generated)
        a, b, c = m.new_id(), m.new_id(), m.new_id()
        generated += [ins(128, u32, a, base, m.add_const(u32, offset)),
                      ins(128, u32, b, a, component), ins(128, u32, c, b, header)]
        raw = uint_value(value, generated)
        generated.append(ins(57, void, m.new_id(), function, c, raw))
        return generated

    def root(pointer):
        indices = []
        while pointer not in m.vars:
            x = definitions.get(pointer, [])
            if not x:
                return None, []
            if x[0] & 65535 in (65, 66):
                indices = x[4:]+indices
            elif x[0] & 65535 != 83:
                return None, []
            pointer = x[3]
        return pointer, indices

    replacements, seen = {}, set()
    for x in list(m.ins):
        op = x[0] & 65535
        if op == 5295:
            replacements[id(x)] = [x]+log(None, zero, x[1], 0)+log(None, one, x[2], 0)
            seen.add('counts')
        elif op in (62, 63, 64):
            var, indices = root(x[1])
            if var is None:
                pointer = definitions.get(x[1], [])
                if pointer and m.op(pointer[1]) == 32 and m.types[pointer[1]][2] == 3:
                    raise ValueError('unresolved mesh output pointer')
            if var not in arrays:
                continue
            if op != 62:
                raise ValueError('mesh output copy is not supported')
            axis, member, width, offset = arrays[var]
            if not indices:
                raise ValueError('whole mesh-array stores are not supported')
            index, rest = indices[0], indices[1:]
            if member is not None:
                if not rest or rest[0] not in m.consts:
                    raise ValueError('mesh position member is not constant')
                if m.consts[rest[0]][1] != [member]:
                    continue
                rest = rest[1:]
            definition = definitions.get(x[2], [])
            ty = definition[1] if definition else None
            if ty is None:
                raise ValueError('unresolved stored mesh output')
            generated = []
            if m.op(ty) == 23 and not rest:
                scalar, count = m.types[ty][2:]
                if count != width:
                    raise ValueError('mesh output has an unexpected vector width')
                for component in range(count):
                    extracted = m.new_id()
                    definitions[extracted] = ins(81, scalar, extracted, x[2], component)
                    generated.append(definitions[extracted])
                    generated += log(index, m.add_const(u32, component), extracted, width, offset)
            elif len(rest) == 1:
                if axis == 1:
                    raise ValueError('partial primitive-index writes are not valid EXT mesh output')
                generated += log(index, rest[0], x[2], width, offset)
            elif not rest and width == 1:
                generated += log(index, zero, x[2], width, offset)
            else:
                raise ValueError('mesh output pointer has unsupported indices')
            replacements[id(x)] = [x]+generated
            seen.add(var)
    if seen != set(arrays) | {'counts'}:
        raise ValueError('mesh stores or SetMeshOutputs were not observed')
    # add_const can insert declarations while building store observations.
    m.ins = [part for x in m.ins for part in replacements.get(id(x), [x])]
    at = next(i for i, x in enumerate(m.ins) if x[0] & 65535 in (71, 72))
    m.ins[at:at] = names
    at = max(i for i, x in enumerate(m.ins) if x[0] & 65535 in (71, 72))
    m.ins[at+1:at+1] = annotations
    m.ins += helper
    metadata = dict(binding=binding,descriptor_set=descriptor_set,header_words=64,
                    max_vertices=vertices,max_primitives=primitives,words_per_group=record_words,
                    count_offset=0,position_offset=4,index_offset=4+vertices*4,
                    source_store_sites=len(replacements),varyings=varying_metadata)
    return m.data(), metadata


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--binding', type=int, default=31)
    parser.add_argument('--set', dest='descriptor_set', type=int, default=2)
    parser.add_argument('--locations', type=int, nargs='+', default=[], help='also observe these per-vertex output locations')
    args = parser.parse_args()
    binary, metadata = capture(args.input.read_bytes(), args.binding, args.descriptor_set, args.locations)
    args.output.write_bytes(binary)
    args.output.with_suffix('.json').write_text(json.dumps(metadata, indent=2)+'\n')


if __name__ == '__main__':
    main()
