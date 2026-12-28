"""Extract proven uniform, read-only texture-handle expressions.

Each pooled sampled-image construction becomes one ordinary combined image
binding. A bounded uint32 expression DAG records exactly how its image and
sampler IDs are read from draw constants/read-only buffers. Invocation inputs,
unhandled operations and writable storage are rejected, never approximated.
"""
import struct
import subprocess

import hmma_spv as spv

ENTRY_FLAG = 32
MAGIC = 0x31505845  # EXP1
CONSTANT, LOAD = 1000, 1001
SOURCES = {'cbuf': 1, 'drvcb': 3, 'sbuf': 4, 'ubo_ptr': 5, 'sbuf_ubo': 6}
BINARY = {128, 130, 132, 134, 135, 137, 138, 139, 164, 165, 166, 167,
          170, 171, 172, 173, 174, 175, 176, 177, 178, 179, 194, 195, 196, 197, 198, 199}


def instruction(op, *args):
    return [(len(args)+1) << 16 | op, *args]


class Expression:
    def __init__(self, module, resources):
        self.m, self.resources = module, resources
        self.nodes, self.cache, self.values, self.visiting = [], {}, {}, set()
        self.defs = {x[2]: x for x in module.ins if len(x) >= 3 and x[1] in module.types
                     and x[0] & 65535 not in range(19, 40)}
        self.offsets = {(x[1], x[2]): x[4] for x in module.ins
                        if x[0] & 65535 == 72 and len(x) == 5 and x[3] == 35}
        self.imports = {x[1]: spv.string_at(x, 2)[0] for x in module.ins if x[0] & 65535 == 11}
        function = block = None
        self.blocks = {}
        self.entry_block = None
        for x in module.ins:
            op = x[0] & 65535
            if op == 54:
                function = x[2]
            elif op == 248:
                block = x[1]
                if function == module.entry[2] and self.entry_block is None:
                    self.entry_block = block
            elif op == 61:
                self.blocks[x[2]] = (function, block)

    def node(self, op, *args):
        row = (op, *args, *([0]*(5-len(args))))
        row = tuple(x & 0xffffffff for x in row)
        if row not in self.cache:
            if len(self.nodes) >= 512:
                raise ValueError('texture expression exceeds 512 nodes')
            self.cache[row] = len(self.nodes)
            self.nodes.append(row)
        return self.cache[row]

    def const(self, value):
        return self.node(CONSTANT, value)

    def pointer(self, ident):
        if ident in self.m.vars:
            ptr, storage = self.m.vars[ident]
            if storage not in (2, 12):
                raise ValueError('handle expression reads storage '+str(storage)+' ('+self.m.names.get(ident, str(ident))+')')
            return ident, self.const(0), self.m.pointee(ptr)[1]
        x = self.defs.get(ident)
        if not x:
            raise ValueError('unresolved texture expression pointer')
        op = x[0] & 65535
        if op == 83:
            return self.pointer(x[3])
        if op not in (65, 66):
            raise ValueError('texture expression pointer opcode '+str(op))
        base, offset, ty = self.pointer(x[3])
        for index in x[4:]:
            t = self.m.types[ty]
            kind = t[0] & 65535
            if kind == 30:
                member = self.m.consts.get(index, (None, []))[1]
                if len(member) != 1 or (ty, member[0]) not in self.offsets:
                    raise ValueError('nonconstant/unreflected handle struct member')
                offset = self.node(128, offset, self.const(self.offsets[ty, member[0]]))
                ty = t[2+member[0]]
            elif kind in (28, 29, 23):
                stride = 4 if kind == 23 else self.m.decos.get(ty, {}).get(6, [None])[0]
                if stride is None:
                    raise ValueError('handle array has no reflected stride')
                offset = self.node(128, offset, self.node(132, self.value(index), self.const(stride)))
                ty = t[2]
            else:
                raise ValueError('unsupported handle pointer aggregate')
        return base, offset, ty

    def loaded(self, ident, components=()):
        x = self.defs.get(ident)
        if not x:
            raise ValueError('unresolved handle load')
        op = x[0] & 65535
        if op in (83, 124):
            return self.loaded(x[3], components)
        if op == 80 and components:
            return self.value(x[3+components[0]])
        if op != 61:
            raise ValueError('texture handle aggregate is not a buffer load')
        if len(x) != 4:
            raise ValueError('texture handle load has memory operands')
        base, offset, ty = self.pointer(x[3])
        for component in components:
            t = self.m.types[ty]
            if t[0] & 65535 != 23 or component >= t[3]:
                raise ValueError('unsupported handle composite extraction')
            offset = self.node(128, offset, self.const(4*component))
            ty = t[2]
        t = self.m.types[ty]
        if t[0] & 65535 not in (21, 22) or t[2] != 32:
            raise ValueError('handle load must be a 32-bit scalar')
        binding = self.m.decos.get(base, {}).get(33, [None])[0]
        resource = self.resources.get(binding, {})
        kind, reg = resource.get('kind'), resource.get('reg')
        if kind == 'drvcb':
            reg = resource.get('bank', 0)
        if kind not in SOURCES or reg is None or reg < 0 or resource.get('rw'):
            raise ValueError('handle load is not an understood read-only draw resource')
        # A storage read the shader may skip (inside a branch) is read anyway, marked speculative (word 5): its address is proven the same for the whole
        # draw, so it is the value the shader reads whenever the branch runs, and the texture is not sampled when it does not. The evaluator takes a failed
        # speculative read as 0, as robust buffer access does (Ocarina of Time: 2,462 refused pixel shaders, its environment faces among them).
        speculative = kind not in ('cbuf', 'drvcb') and self.blocks.get(ident) != (self.m.entry[2], self.entry_block)
        return self.node(LOAD, SOURCES[kind], reg, resource.get('off') or 0, offset, int(speculative))

    def value(self, ident):
        if ident in self.values:
            return self.values[ident]
        if ident in self.visiting:
            raise ValueError('cyclic texture-handle expression')
        self.visiting.add(ident)
        x = self.defs.get(ident)
        if not x:
            raise ValueError('unresolved handle expression value '+str(ident))
        op = x[0] & 65535
        ty = self.m.types[x[1]]
        if not (ty[0] & 65535 == 20 or ty[0] & 65535 in (21, 22) and ty[2] == 32):
            raise ValueError('handle expression is not a 32-bit scalar')
        if op == 43 and len(x) == 4:
            result = self.const(x[3])
        elif op in (41, 42):
            result = self.const(op == 41)
        elif op in (83, 113, 114, 124):
            result = self.value(x[3])
        elif op == 61:
            result = self.loaded(ident)
        elif op == 81:
            result = self.loaded(x[3], tuple(x[4:]))
        elif op in BINARY:
            result = self.node(op, self.value(x[3]), self.value(x[4]))
        elif op in (110, 168, 200):   # 110: OpConvertFToS, an index the game keeps as a float
            result = self.node(op, self.value(x[3]))
        elif op == 169:
            result = self.node(op, *(self.value(y) for y in x[3:6]))
        elif op == 12 and self.imports.get(x[3]) == 'GLSL.std.450' and x[4] in (38, 39, 41, 42):
            result = self.node(2000+x[4], self.value(x[5]), self.value(x[6]))
        else:
            raise ValueError('unsupported/nonuniform handle expression opcode '+str(op))
        self.visiting.remove(ident)
        self.values[ident] = result
        return result

    def program(self, image_index, sampler_index):
        image, sampler = self.value(image_index), self.value(sampler_index)
        words = [MAGIC, len(self.nodes), image, sampler, *(y for x in self.nodes for y in x)]
        return struct.pack('<'+'I'*len(words), *words)


def lower(binary, resources, writable=False):
    m = spv.Module(binary)
    pools = {v for v, name in m.names.items() if name.endswith('_cb0_40000000') and v in m.vars}
    if not pools:
        return binary, {}
    if writable:
        raise ValueError('pooled handle extraction requires read-only shader storage')
    # Promote function temporaries into SSA; their definitions stay in their
    # original control-flow blocks. This is not expression propagation.
    binary = subprocess.run(['spirv-opt', '--ssa-rewrite', '-o', '-', '-'], input=binary,
                            capture_output=True, check=True).stdout
    m = spv.Module(binary)
    for x in m.ins:
        op = x[0] & 65535
        if op == 99 or 227 <= op <= 242:
            raise ValueError('image writes/atomics prevent read-only handle extraction')
        if op in (62, 63, 64):
            pointer = x[1]
            ty = m.vars[pointer][0] if pointer in m.vars else None
            if ty is None:
                definition = next((y for y in m.ins if len(y)>=3 and y[2]==pointer and y[1] in m.types), None)
                ty = definition[1] if definition else None
            if ty in m.types and m.op(ty)==32 and m.pointee(ty)[0] in (2,12,5349):
                raise ValueError('shader storage writes prevent handle extraction')
    defs = {x[2]: x for x in m.ins if len(x) >= 3 and x[1] in m.types
            and x[0] & 65535 not in range(19, 40)}

    def pool_load(ident):
        load = defs.get(ident, [])
        if not load or load[0] & 65535 != 61:
            return None
        access = defs.get(load[3], [])
        if len(access) == 5 and access[0] & 65535 in (65, 66) and access[3] in pools:
            return access[3], access[4]
        return None

    replacements, variables, recipes, unique, annotations, names = {}, [], {}, {}, [], []
    next_binding = 1+max((d[33][0] for d in m.decos.values() if 33 in d), default=0)
    for x in list(m.ins):
        if x[0] & 65535 != 86:
            continue
        image, sampler = pool_load(x[3]), pool_load(x[4])
        if not image and not sampler:
            continue
        if not image or not sampler:
            raise ValueError('pool sample does not use a paired image/sampler pool')
        expr = Expression(m, resources).program(image[1], sampler[1])
        identity = (x[1], expr)
        if identity not in unique:
            ptr = m.add_type(32, 0, x[1])
            variable = m.new_id()
            name = 'dm_tex_expr_'+str(len(recipes))
            recipes[name] = expr
            variables.append(variable)
            m._insert_decl(instruction(59, ptr, variable, 0))
            raw = name.encode()+b'\0';raw += bytes(-len(raw) % 4)
            names.append(instruction(5, variable, *struct.unpack('<'+'I'*(len(raw)//4), raw)))
            annotations.extend((instruction(71, variable, 34, 0), instruction(71, variable, 33, next_binding)))
            next_binding += 1
            unique[identity] = variable
        replacements[x[2]] = instruction(61, x[1], x[2], unique[identity])
    if not recipes:
        raise ValueError('pool references have no extractable sampled-image construction')
    m.ins = [replacements.get(x[2], x) if len(x) >= 3 and x[0] & 65535 == 86 else x for x in m.ins]
    first_annotation = next(i for i, x in enumerate(m.ins) if x[0] & 65535 in (71, 72))
    m.ins[first_annotation:first_annotation] = names
    last_annotation = max(i for i, x in enumerate(m.ins) if x[0] & 65535 in (71, 72))
    m.ins[last_annotation+1:last_annotation+1] = annotations
    if m.header[1] >= 0x10400:
        m.entry.extend(variables);m.entry[0] += len(variables) << 16
    result = subprocess.run(['spirv-opt', '--eliminate-dead-code-aggressive', '--eliminate-dead-variables',
                             '--remove-unused-interface-variables', '-o', '-', '-'],
                            input=m.data(), capture_output=True, check=True).stdout
    cleaned = spv.Module(result)
    if any(name.endswith('_cb0_40000000') for v, name in cleaned.names.items() if v in cleaned.vars):
        raise ValueError('unhandled pool use remains after handle extraction')
    bindings = sorted({d[33][0] for d in cleaned.decos.values() if 33 in d})
    remap = {old: new for new, old in enumerate(bindings)}
    for x in cleaned.ins:
        if x[0] & 65535 == 71 and x[2] == 33:
            x[3] = remap[x[3]]
    return cleaned.data(), recipes
