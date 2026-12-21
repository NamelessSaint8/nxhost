"""Fold NVN2 bindless pool accesses whose handles live at fixed UBO offsets."""

from collections import defaultdict, deque
from functools import cache
import subprocess

import hmma_spv as spv
from texture_expr import Expression, instruction

OP_SAMPLED_IMAGE = 86
OP_IMAGE_READ, OP_IMAGE_WRITE, OP_IMAGE_QUERY_SIZE = 98, 99, 104
HANDLE_USES = OP_SAMPLED_IMAGE, OP_IMAGE_READ, OP_IMAGE_WRITE, OP_IMAGE_QUERY_SIZE, spv.OP_IMAGE_TEXEL_POINTER
OP_LOGICAL_OR, OP_LOGICAL_AND, OP_LOGICAL_NOT, OP_SELECT, OP_INOT_EQUAL = 166, 167, 168, 169, 171
OP_PHI = 245
OP_BRANCH, OP_BRANCH_CONDITIONAL, OP_SWITCH = 249, 250, 251


def branch_guards(module, defs, facts_of):
    """Collect SSA predicates guaranteed on entry to each block and edge, by their latest value."""
    blocks, successors, predecessors, block = {}, defaultdict(dict), defaultdict(set), None
    for ins in module.ins:
        op = ins[0] & 0xffff
        if op == spv.OP_LABEL:
            block = ins[1]
            predecessors[block]
        elif op == OP_BRANCH:
            successors[block][ins[1]] = frozenset()
            predecessors[ins[1]].add(block)
        elif op == OP_BRANCH_CONDITIONAL:
            predicate, on_true, on_false = ins[1:4]
            for target, truth in ((on_true, True), (on_false, False)):
                successors[block][target] = facts_of(predicate, truth) if on_true != on_false else frozenset()
            predecessors[on_true].add(block)
            predecessors[on_false].add(block)
        elif op == OP_SWITCH:
            return {}, {}, {}, None
        blocks[id(ins)] = block

    roots = [block for block, sources in predecessors.items() if not sources]

    @cache
    def reachable(*todo, without=None):
        seen, todo = set(), [*todo]
        while todo:
            block = todo.pop()
            if block != without and block not in seen:
                seen.add(block)
                todo.extend(successors[block])
        return seen

    # In a loop a predicate is computed again. Its value at the last entry to a
    # block still holds at a use the block dominates when it is computed only
    # once, or always before that block.
    def lasts(predicate, block):
        start = blocks[id(defs[predicate])]
        return (start not in reachable(*successors[start]) or
                start != block and block not in reachable(*roots, without=start))

    # Every path must agree, so facts only shrink until they settle.
    ready = deque(roots)
    guards, edges = dict.fromkeys(ready, frozenset()), {}
    while ready:
        block = ready.popleft()
        leaving = {fact for fact in guards[block] if blocks[id(defs[abs(fact)])] != block}
        for target, learned in successors[block].items():
            edges[block, target] = learned | leaving
            facts = frozenset.intersection(*(edges[source, target] for source in predecessors[target] if (source, target) in edges))
            if guards.get(target) != facts:
                guards[target] = facts
                ready.append(target)
    if len(guards) != len(predecessors):
        return {}, {}, {}, None
    return blocks, guards, edges, lasts


def lower(binary, resources, c1=b''):
    original = spv.Module(binary)
    if (not original.entry or original.entry[1] != 5 or
            not any('_cb0_40000000' in name for name in original.names.values())):
        return binary
    module = spv.Module(subprocess.run(['spirv-opt', '--ssa-rewrite', '--ccp', '--simplify-instructions', '--redundancy-elimination', '-o', '-', '-'],
                                      input=binary, capture_output=True, check=True).stdout)
    expr = Expression(module, resources)
    defs = expr.defs

    def opcode(ins):
        return ins[0] & 0xffff if ins else -1

    def const(ident):
        ty, words = module.consts.get(ident, (None, ()))
        if len(words) != 1 or module.int_type(ty) not in ((32, 0), (32, 1)):
            return None
        return words[0]

    def binding(var):
        return resources.get(module.decos.get(var, {}).get(33, [None])[0], {})

    def uncast(ident):
        while opcode(defs.get(ident)) in (spv.OP_COPY_OBJECT, spv.OP_BITCAST):
            ident = defs[ident][3]
        return ident

    def operands(ident, op):
        ins = defs.get(uncast(ident))
        return ins[3:] if opcode(ins) == op else ()

    def facts_of(ident, truth):
        """Signed predicates known when `ident` is `truth`."""
        ident = uncast(ident)
        if negated := operands(ident, OP_LOGICAL_NOT):
            return facts_of(negated[0], not truth)
        # OpUndef need not produce the same boolean at two uses.
        facts = {ident if truth else -ident} if opcode(defs.get(ident)) != 1 else set()
        parts = [(part, truth) for part in operands(ident, OP_LOGICAL_AND if truth else OP_LOGICAL_OR)]
        test = operands(ident, OP_INOT_EQUAL)
        if test and const(test[1]) == 0:
            flags = packed_flags(test[0], 0xffffffff)
            if flags and (len(flags) == 1 or not truth):
                parts = [(flag, is_set == truth) for flag, is_set in flags]
        return frozenset(facts).union(*(facts_of(*part) for part in parts))

    def packed_flags(ident, mask):
        """Predicates the compiler keeps as bits, (p ? 1 : 0) | (q ? 2 : 0): those that decide whether `ident & mask` is zero."""
        value = const(ident)
        if value is not None:
            return None if value & mask else []
        raw, bits = constant_rhs(ident, spv.OP_BITWISE_AND)
        if bits is not None:
            return packed_flags(raw, mask & bits)
        if either := operands(ident, spv.OP_BITWISE_OR):
            left, right = (packed_flags(part, mask) for part in either)
            return None if left is None or right is None else left + right
        choice = operands(ident, OP_SELECT)
        picks = [const(pick) for pick in choice[1:]]
        if not choice or None in picks:
            return None
        on_true, on_false = (pick & mask != 0 for pick in picks)
        if on_true == on_false:
            return None if on_true else []
        return [(choice[0], on_true)]

    def static_word(ident):
        value = const(ident)
        if value is not None:
            return value
        load = operands(ident, spv.OP_LOAD)
        ptr = operands(load[0], spv.OP_ACCESS_CHAIN) if len(load) == 1 else ()
        if len(ptr) != 4 or binding(ptr[0]).get('kind') != 'c1':
            return None
        member, row, lane = (const(i) for i in ptr[1:])
        if member != 0 or row is None or lane not in (0, 1, 2, 3):
            return None
        offset = 16 * row + 4 * lane
        return int.from_bytes(c1[offset:offset + 4], 'little') if offset + 4 <= len(c1) else None

    def constant_rhs(ident, op):
        args = operands(ident, op)
        if len(args) == 2:
            right = static_word(args[1])
            if right is not None:
                return uncast(args[0]), right
            if op in (spv.OP_IADD, spv.OP_BITWISE_AND):
                left = static_word(args[0])
                if left is not None:
                    return uncast(args[1]), left
        return None, None

    def array_handle(ident):
        load = operands(ident, spv.OP_LOAD)
        return pointer_handle(load[0]) if len(load) == 1 else None

    def pointer_handle(ident):
        ptr = defs.get(ident)
        if opcode(ptr) not in (spv.OP_ACCESS_CHAIN, spv.OP_IN_BOUNDS_ACCESS_CHAIN) or len(ptr) != 5:
            return None
        var, index = ptr[3:]
        if '_cb0_40000000' not in module.names.get(var, ''):
            return None
        # The translator clamps separate texture, sampler, and storage image
        # arrays. A single descriptor uses the original pool ID before the clamp.
        args = operands(index, spv.OP_EXT_INST)
        if len(args) != 4 or expr.imports.get(args[0]) != 'GLSL.std.450' or args[1] != 38:
            raise ValueError('NVN2 pool index does not end in the predicted UMin')
        raw, mask = constant_rhs(args[2], spv.OP_BITWISE_AND)
        if mask == 0xfffff and const(args[3]) in (31, 0xfffff):
            return raw
        raw, shift = constant_rhs(args[2], spv.OP_SHR_LOGICAL)
        if shift == 20 and const(args[3]) in (31, 4095):
            return raw
        raise ValueError('NVN2 pool index does not have the predicted handle fields')

    def ubo_word(raw, use, known):
        load = operands(raw, spv.OP_LOAD)
        ptr = defs.get(load[0]) if len(load) == 1 else None
        if opcode(ptr) not in (spv.OP_ACCESS_CHAIN, spv.OP_IN_BOUNDS_ACCESS_CHAIN) or len(ptr) != 6 or const(ptr[4]) != 0:
            raise ValueError('handle is not loaded through one storage buffer word')
        resource = binding(ptr[3])
        if resource.get('kind') != 'ubo_ptr' or resource.get('rw') or not 0 <= resource['reg'] <= 13:
            raise ValueError('handle storage is not a reflected read-only compute UBO pointer')
        # Storage replay binds from the 256-byte boundary below the UBO.
        # Match ((base + byteOffset) - (base & -256)) >> 2, so the
        # descriptor is at byteOffset relative to the original UBO.
        relative, shift = constant_rhs(ptr[5], spv.OP_SHR_LOGICAL)
        parts = operands(relative, spv.OP_ISUB)
        if shift != 2 or len(parts) != 2:
            raise ValueError('handle pointer does not use the storage alignment bias')
        def driver_word(value):
            load = operands(value, spv.OP_LOAD)
            access = operands(load[0], spv.OP_ACCESS_CHAIN) if len(load) == 1 else ()
            if len(access) == 4 and binding(access[0]).get('bank') == 0:
                return tuple(const(i) for i in access[1:])
            return None

        base, mask = constant_rhs(parts[1], spv.OP_BITWISE_AND)
        expected = (0, 0x21 + resource['reg'], 0)
        if mask != 0xffffff00 or driver_word(base) != expected:
            raise ValueError('handle pointer does not use the reflected UBO address and alignment mask')

        def displacement(address, use, known, merged=()):
            offset = 0
            while driver_word(address) != expected:
                if opcode(defs.get(address)) == OP_PHI and address not in merged:
                    # The address register can hold something else on a path that never reads the handle.
                    return offset + fixed_location(address, use, lambda *path: displacement(*path, (*merged, address)), known)
                term, delta = constant_rhs(address, spv.OP_IADD)
                if delta is not None:
                    offset += delta
                else:
                    term, delta = constant_rhs(address, spv.OP_ISUB)
                    if delta is not None:
                        offset -= delta
                if term is None:
                    raise ValueError('handle address has a nonconstant displacement')
                address = term
            return offset

        offset = displacement(uncast(parts[0]), use, known) & 0xffffffff
        if offset & 3 or offset > 0xfffc:
            raise ValueError('handle address is not a supported word of the reflected UBO')
        return resource['reg'] + 3, offset // 4

    def handle_words(raw, use, known):
        # The shader ORs a separate sampler's word into the texture's. Nothing in
        # the OR names the two, so the texture must be first in both places seen
        # to agree: the operands and the game's table (textures, then samplers).
        pair = operands(raw, spv.OP_BITWISE_OR)
        if len(pair) != 2:
            return ubo_word(raw, use, known)
        texture, sampler = (fixed_location(uncast(word), use, ubo_word, known) for word in pair)
        if texture >= sampler:
            raise ValueError('cannot tell the texture word from the sampler word')
        return texture + sampler

    guards = None

    def fixed_location(raw, use, words=handle_words, known=None):
        nonlocal guards
        if opcode(defs.get(raw)) != OP_PHI:
            return words(raw, use, known)
        if guards is None:
            guards = branch_guards(module, defs, facts_of)
        blocks, entering, edges, lasts = guards
        if not blocks:
            raise ValueError('cannot prove a fixed NVN2 handle in this control-flow graph')
        todo = [(raw, entering[blocks[id(use)]] if known is None else known)]
        visited, locations = set(), set()
        while todo:
            value, conditions = todo.pop()
            if (value, conditions) in visited:
                continue
            visited.add((value, conditions))
            ins = defs.get(value)
            if opcode(ins) != OP_PHI:
                locations.add(words(value, use, conditions))
                continue
            block = blocks[id(ins)]
            conditions = frozenset(fact for fact in conditions if lasts(abs(fact), block))
            for source, predecessor in zip(ins[3::2], ins[4::2]):
                required = conditions | edges[predecessor, block]
                if not any(-predicate in required for predicate in required):
                    todo.append((uncast(source), required))
        if len(locations) != 1:
            raise ValueError('control flow does not prove a single NVN2 handle word')
        return locations.pop()

    replacements, variables, names, decorations = {}, {}, [], []
    next_binding = 1 + max(d[33][0] for d in module.decos.values() if 33 in d)

    def variable(kind, type_id, location):
        nonlocal next_binding
        key = (kind, type_id, location)
        if key not in variables:
            var = module.new_id()
            variables[key] = var
            ptr = module.add_type(spv.OP_TYPE_POINTER, spv.SC_UNIFORM_CONSTANT, type_id)
            module._insert_decl(instruction(spv.OP_VARIABLE, ptr, var, spv.SC_UNIFORM_CONSTANT))
            bank, word = location[:2]
            if len(location) == 4:   # the translator's name for a separate sampler (shader_vk.py classify): its bank + 1 in the high half, handle type 1
                bank, word = bank | (location[2] + 1) << 16, word | location[3] << 14 | 1 << 28
            names.append(instruction(spv.OP_NAME, var, *spv.lit_string(f'cp_{kind}_cb{bank}_{word:X}')))
            decorations.extend((instruction(spv.OP_DECORATE, var, 34, 0), instruction(spv.OP_DECORATE, var, 33, next_binding)))
            next_binding += 1
        return variables[key]

    def replace(ins, kind, location):
        replacements[id(ins)] = instruction(spv.OP_LOAD, ins[1], ins[2], variable(kind, ins[1], location))

    for ins in list(module.ins):
        op = opcode(ins)
        if op == OP_SAMPLED_IMAGE:
            image, sampler = (array_handle(src) for src in ins[3:5])
            if image is not None or sampler is not None:
                if image is None or sampler is None:
                    raise ValueError('pool sample does not use one combined UBO handle')
                location = fixed_location(image, ins)
                if image != sampler and location != fixed_location(sampler, ins):
                    raise ValueError('pool image and sampler come from different UBO words')
                replace(ins, 't', location)
        elif op in (OP_IMAGE_READ, OP_IMAGE_WRITE, OP_IMAGE_QUERY_SIZE):
            image = ins[1] if op == OP_IMAGE_WRITE else ins[3]
            handle = array_handle(image)
            if handle is not None:
                replace(defs[image], 'i', fixed_location(handle, ins, ubo_word))
        elif op == spv.OP_IMAGE_TEXEL_POINTER:   # an atomic names the image by pointer, without a load
            handle = pointer_handle(ins[3])
            if handle is not None:
                image_type = module.pointee(defs[ins[3]][1])[1]
                replacements[id(ins)] = [*ins[:3], variable('i', image_type, fixed_location(handle, ins, ubo_word)), *ins[4:]]
    if not replacements:
        return binary
    module.ins = [replacements.get(id(ins), ins) for ins in module.ins]
    first = next(i for i, x in enumerate(module.ins) if opcode(x) in (spv.OP_DECORATE, spv.OP_MEMBER_DECORATE))
    module.ins[first:first] = names + decorations
    if module.header[1] >= 0x10400:
        module.entry.extend(variables.values())
        module.entry[0] += len(variables) << 16
    result = subprocess.run(['spirv-opt', '--eliminate-dead-code-aggressive', '--eliminate-dead-variables',
                             '--remove-unused-interface-variables', '-o', '-', '-'],
                            input=module.data(), capture_output=True, check=True).stdout
    clean = spv.Module(result)
    if any('_cb0_40000000' in clean.names.get(var, '') for var in clean.vars):
        raise ValueError('NVN2 pool references remain after UBO handle lowering')
    bindings = sorted({d[33][0] for d in clean.decos.values() if 33 in d})
    remap = {old: new for new, old in enumerate(bindings)}
    for ins in clean.ins:
        if ins[0] & 0xffff == spv.OP_DECORATE and ins[2] == 33:
            ins[3] = remap[ins[3]]
    return clean.data()
