"""Carry selected small layer indices as numeric floats through separate shader stages."""

import re

from hmma_spv import (
    Module, OP_ACCESS_CHAIN, OP_BITCAST, OP_EMIT_VERTEX, OP_ENTRY_POINT, OP_EXT_INST,
    OP_FUNCTION, OP_IADD, OP_IN_BOUNDS_ACCESS_CHAIN, OP_ISUB, OP_LOAD,
    OP_MEMBER_DECORATE, OP_STORE, OP_TYPE_ARRAY, OP_TYPE_STRUCT, OP_TYPE_VECTOR,
    SC_FUNCTION, SC_INPUT, SC_OUTPUT, string_at,
)


MODELS = {'vs': 0, 'gs': 3, 'ps': 4}
LOCATION, BUILTIN, FLAT = 30, 11, 14
LAYER, INSTANCE_INDEX, BASE_INSTANCE = 9, 43, 4425
BLOCK, POSITION, CLIP_DISTANCE, CULL_DISTANCE = 2, 0, 3, 4
OP_MEMBER_NAME, OP_GROUP_MEMBER_DECORATE, OP_MEMBER_DECORATE_STRING = 6, 75, 5633
F_TO_U, F_TO_S, S_TO_F, U_TO_F = 109, 110, 111, 112


def read_rules(path):
    rules = {}
    if not path.is_file():
        return rules
    for lineno, line in enumerate(path.read_text(encoding='utf-8').splitlines(), 1):
        fields = line.partition('#')[0].split()
        if not fields:
            continue
        if (len(fields) != 4 or not re.fullmatch(r'[0-9a-f]{16}', fields[0]) or
                fields[0] in rules or fields[1] not in MODELS or
                not re.fullmatch(r'[0-9]+', fields[2]) or fields[3] not in '0 1 2 3'.split()):
            raise ValueError(f'{path}:{lineno}: expected unique shader key, stage, location and component (0–3)')
        key, stage, location, component = fields
        rules[key] = stage, int(location), int(component)
    return rules


def lower(binary, stage, location, component):
    """Replace only the verified layer transport's bitcasts, preserving IDs and interfaces.

    The layer is small enough for an exact float conversion. A geometry shader
    writes BuiltIn Layer and may forward the numeric value to a fragment varying.
    """
    mod = Module(binary)
    entries = [ins for ins in mod.ins if ins[0] & 65535 == OP_ENTRY_POINT]
    if len(entries) != 1 or entries[0][1] != MODELS.get(stage):
        raise ValueError(f'expected one {stage} entry point')
    entry = entries[0]
    _, first_interface = string_at(entry, 3)
    interface = entry[first_interface:]
    lo, hi = mod.function_range(entry[2])
    ops = mod.ins[lo + 1:hi]
    float32 = mod.find_type(22, 32)
    signed = mod.find_type(21, 32, 1)
    unsigned = mod.find_type(21, 32, 0)
    values = {ins[2]: ins for ins in ops if ins[0] & 65535 in
              (OP_ACCESS_CHAIN, OP_IN_BOUNDS_ACCESS_CHAIN, OP_BITCAST, OP_LOAD, OP_IADD, OP_ISUB, U_TO_F)}

    def require(condition, description):
        if not condition:
            raise ValueError(f'layer varying {location}.{component}: {description}')

    def variable(storage, decoration, value, optional=False):
        matches = [var for var in interface if mod.vars.get(var, (0, None))[1] == storage and
                   mod.decos.get(var, {}).get(decoration) == [value]]
        if optional and not matches:
            return None
        require(len(matches) == 1, f'expected one interface variable with decoration {decoration}={value}')
        return matches[0]

    def varying(storage, arrayed=False, optional=False):
        var = variable(storage, LOCATION, location, optional=optional)
        if var is None:
            return set()
        typ = mod.pointee(mod.vars[var][0])[1]
        if arrayed:
            require(mod.op(typ) == OP_TYPE_ARRAY, 'expected a per-vertex input array')
            typ = mod.types[typ][2]
        require(mod.op(typ) == OP_TYPE_VECTOR and mod.types[typ][2] == float32 and
                component < mod.types[typ][3], 'expected a 32-bit float vector component')
        return {ins[2] for ins in values.values() if ins[0] & 65535 in (OP_ACCESS_CHAIN, OP_IN_BOUNDS_ACCESS_CHAIN)
                and len(ins) == (6 if arrayed else 5) and ins[3] == var and
                mod.consts.get(ins[-1], (None, None))[1] == [component]}

    def stores(pointers):
        return [ins[2] for ins in ops if ins[0] & 65535 == OP_STORE and ins[1] in pointers]

    def typed(value, opcode, typ):
        ins = values.get(value)
        require(ins is not None and ins[0] & 65535 == opcode and ins[1] == typ,
                f'expected opcode {opcode} of type {typ} at %{value}')
        return ins

    def from_varying(value, inputs):
        load = typed(value, OP_LOAD, float32)
        if mod.vars.get(load[3], (None, None))[1] == SC_FUNCTION:
            copies = stores({load[3]})
            require(len(copies) == 1, 'expected one assignment to the temporary layer value')
            load = typed(copies[0], OP_LOAD, float32)
        require(load[3] in inputs, 'layer value does not come from the selected input component')
        return load[2]

    if stage == 'vs':
        outputs = stores(varying(SC_OUTPUT))
        require(len(outputs) == 1, 'expected one store to the selected vertex output component')
        cast = typed(outputs[0], OP_BITCAST, float32)
        layer = typed(cast[3], OP_IADD, signed)
        terms = list(layer[3:])
        for value in layer[3:]:
            add = values.get(value, [0, 0])
            if add[0] & 65535 == OP_IADD and add[1] == signed:
                terms.extend(add[3:])
        instance = next((values.get(value, []) for value in terms
                         if values.get(value, [0])[0] & 65535 == OP_ISUB), [])
        require(len(instance) == 5 and instance[1] == signed, 'expected a relative instance index')
        for value, builtin in zip(instance[3:], (INSTANCE_INDEX, BASE_INSTANCE)):
            require(typed(value, OP_LOAD, signed)[3] == variable(SC_INPUT, BUILTIN, builtin),
                    'relative instance index does not use InstanceIndex and BaseInstance')
        edits = [cast], S_TO_F
    elif stage == 'gs':
        inputs = varying(SC_INPUT, arrayed=True)
        layer = variable(SC_OUTPUT, BUILTIN, LAYER)
        output = varying(SC_OUTPUT, optional=True)
        layer_stores, forwarded = stores({layer}), stores(output)
        emits = sum(ins[0] & 65535 == OP_EMIT_VERTEX for ins in ops)
        require(emits > 0 and len(layer_stores) == emits and (not output or len(forwarded) == emits),
                'expected one layer store per emitted vertex, including any forwarded varying')
        casts = [typed(value, OP_BITCAST, signed) for value in layer_stores]
        sources = [from_varying(cast[3], inputs) for cast in casts]
        if forwarded:
            require(sources == [from_varying(value, inputs) for value in forwarded],
                    'geometry output does not forward the same layer')
        edits = casts, F_TO_S
    else:
        varying_id = variable(SC_INPUT, LOCATION, location)
        require(FLAT in mod.decos[varying_id], 'layer input must be flat')
        inputs = varying(SC_INPUT)
        loads = {ins[2] for ins in values.values() if ins[0] & 65535 == OP_LOAD and ins[3] in inputs}
        casts = [ins for ins in values.values() if ins[0] & 65535 == OP_BITCAST and ins[3] in loads]
        require(len(loads) == len(casts) == 1 and casts[0][1] == unsigned,
                'expected one unsigned bitcast of the fragment layer input')
        require(any(ins[0] & 65535 == U_TO_F and ins[1] == float32 and ins[3] == casts[0][2]
                    for ins in values.values()), 'expected the fragment shader to use the layer as a numeric float')
        edits = casts, F_TO_U

    casts, opcode = edits
    for ins in casts:
        ins[0] = (ins[0] & ~65535) | opcode
    return mod.data()


def trim_per_vertex(binary, stage):
    """Drop unused trailing distances from both sides of the selected VS/GS interface.

    Android otherwise prunes just the vertex output at load time, leaving the
    geometry input with a different per-vertex block. Restrict this rewrite to
    the known block shape and direct member access to keep both interfaces in sync.
    """
    if stage == 'ps':
        return binary
    mod = Module(binary)
    if stage not in ('vs', 'gs') or not mod.entry or mod.entry[1] != MODELS[stage]:
        raise ValueError(f'expected a {stage} entry point for per-vertex block trimming')

    _, first_interface = string_at(mod.entry, 3)
    interface = set(mod.entry[first_interface:])
    builtins = {}
    for ins in mod.ins:
        if ins[0] & 65535 == OP_MEMBER_DECORATE and len(ins) == 5 and ins[3] == BUILTIN:
            builtins.setdefault(ins[1], {})[ins[2]] = ins[4]

    roots = {}
    trim = {}
    for root, (ptr, storage) in mod.vars.items():
        if storage not in (SC_INPUT, SC_OUTPUT):
            continue
        _, block = mod.pointee(ptr)
        arrayed = mod.op(block) == OP_TYPE_ARRAY
        if arrayed:
            block = mod.types[block][2]
        members = builtins.get(block, {})
        if POSITION not in members.values():
            continue
        cut = len(mod.types[block]) - 4
        if (root not in interface or mod.op(block) != OP_TYPE_STRUCT or
                BLOCK not in mod.decos.get(block, {}) or arrayed != (storage == SC_INPUT) or
                storage == SC_INPUT and stage != 'gs' or cut < 1 or
                members.get(cut) != CLIP_DISTANCE or members.get(cut + 1) != CULL_DISTANCE):
            raise ValueError('expected a per-vertex block ending with ClipDistance and CullDistance')
        roots[root] = storage, cut
        trim[block] = cut

    if sorted(storage for storage, _ in roots.values()) != ([SC_INPUT, SC_OUTPUT] if stage == 'gs' else [SC_OUTPUT]):
        raise ValueError(f'expected the {stage} per-vertex interface blocks')

    # Inspect all uses in functions. The block or its containing array must
    # never be loaded, copied, passed to a call or addressed without a member.
    in_functions = False
    kept = []
    for ins in mod.ins:
        op = ins[0] & 65535
        if op == OP_FUNCTION:
            in_functions = True
        if in_functions:
            for operand, value in enumerate(ins[1:], 1):
                if value not in roots or op == OP_EXT_INST and operand == 4:
                    continue
                storage, cut = roots[value]
                member = 5 if storage == SC_INPUT else 4
                if (op not in (OP_ACCESS_CHAIN, OP_IN_BOUNDS_ACCESS_CHAIN) or operand != 3 or
                        len(ins) <= member):
                    raise ValueError('unsupported whole-block use in the per-vertex interface')
                index_type, index = mod.consts.get(ins[member], (None, []))
                if mod.int_type(index_type) not in ((32, 0), (32, 1)) or len(index) != 1 or index[0] >= cut:
                    raise ValueError('per-vertex distances are in use or dynamically indexed')
        elif op == OP_GROUP_MEMBER_DECORATE and any(block in trim for block in ins[2::2]):
            raise ValueError('group decoration on a per-vertex block')
        elif op in (OP_MEMBER_NAME, OP_MEMBER_DECORATE, OP_MEMBER_DECORATE_STRING) and ins[1] in trim:
            if ins[2] >= trim[ins[1]]:
                continue
        elif op == OP_TYPE_STRUCT and ins[1] in trim:
            ins = ins[:-2]
            ins[0] = (len(ins) << 16) | op
        kept.append(ins)
    mod.ins = kept
    return mod.data()
