#!/usr/bin/env python3
"""Cache raw pool lookups per invocation, retaining the complete miss path.

Only GlobalToStorage's recognized table search changes: the translator's
straight-line form, or the branching form glslang gives it. Reusing an
index requires both guest-address bounds to pass on the immutable current map.
The cached index is private to an invocation and begins at empty entry zero.
"""
import hmma_spv as spv


def ins(op,*args):
    return [((len(args)+1)<<16)|op,*args]


def lower_sparse_loads(binary, bindings, disassembly):
    """Keep the original material IR and replace only verified u32 loads."""
    import re

    module = spv.Module(binary)
    if 5347 not in module.caps:
        raise ValueError('sparse load lowering requires an existing physical pointer ABI')
    if not any(line[0] & 65535 == 14 and line[1] == 5348 for line in module.ins):
        raise ValueError('sparse load lowering requires physical storage addressing')
    u32 = module.add_type(spv.OP_TYPE_INT, 32, 0)
    u64 = module.add_type(spv.OP_TYPE_INT, 64, 0)
    boolean = module.add_type(spv.OP_TYPE_BOOL)
    ptr = module.add_type(spv.OP_TYPE_POINTER, 5349, u32)
    signature = module.add_type(spv.OP_TYPE_FUNCTION_, u32, u32)
    zero, one, two, three, four = [module.add_const(u32, i) for i in range(5)]
    max_index = module.add_const(u32, 0x3fffffff)
    shift64 = module.new_id()
    module._insert_decl(ins(spv.OP_CONSTANT, u64, shift64, 32, 0))
    helpers, replacements, chains = [], {}, set()

    def uses(identifier):
        return re.findall(rf'^.*(?<!\w)%{identifier}(?!\d).*$', disassembly, re.MULTILINE)

    for binding in bindings:
        variables = [v for v, d in module.decos.items() if v in module.vars and d.get(33) == [binding]]
        if len(variables) != 1:
            raise ValueError(f'expected one sparse load descriptor at binding {binding}')
        var = variables[0]
        storage, block = module.pointee(module.vars[var][0])
        decoration = {spv.SC_UNIFORM: 3, spv.SC_STORAGE_BUFFER: 2}.get(storage)
        fields = module.types[block]
        array = module.types.get(fields[2], []) if len(fields) == 3 and module.op(block) == spv.OP_TYPE_STRUCT else []
        if decoration not in module.decos.get(block, {}) or len(array) != 3 or array[0] & 65535 != spv.OP_TYPE_RUNTIME_ARRAY or \
                array[2] != u32 or module.decos.get(array[1], {}).get(6) != [4]:
            raise ValueError('sparse load descriptor must contain a tightly packed u32 runtime array')
        access = {x[2]: x for x in module.ins if x[0] & 65535 in (65, 66) and x[3] == var}
        if not access or any(not re.search(r'\bOp(?:Name|Decorate|EntryPoint|AccessChain|InBoundsAccessChain|Variable)\b', s) for s in uses(var)):
            raise ValueError(f'binding {binding} is not a scalar sparse read')
        for ident, x in access.items():
            if len(x) != 6 or module.consts.get(x[4], (None, []))[1] != [0] or module.pointee(x[1]) != (storage, u32):
                raise ValueError('sparse load needs a single u32 runtime array')
            if any(not re.search(r'\bOp(?:Name|Decorate|Load|AccessChain|InBoundsAccessChain)\b', s) for s in uses(ident)):
                raise ValueError('sparse load pointer escapes its access chain')
            if any(re.search(rf'\bOp(?:AccessChain|InBoundsAccessChain)\b.*%{ident}(?!\d)', s) for s in uses(ident)):
                raise ValueError('sparse load pointer is used as another base')

        storage_ptr = next(iter(access.values()))[1]
        function, parameter, entry, search, done, loop, body, next_step, hit, miss, finished = [module.new_id() for _ in range(11)]
        cursor, following = module.new_id(), module.new_id()
        code = [ins(54, u32, function, 2, signature), ins(55, u32, parameter), ins(248, entry)]

        def emit(op, ty, *args):
            result = module.new_id()
            code.append(ins(op, ty, result, *args))
            return result

        def word(index):
            location = emit(65, storage_ptr, var, zero, index)
            return emit(61, u32, location)

        offset = emit(132, u32, parameter, four)
        valid = emit(178, boolean, parameter, max_index)
        code.extend([ins(247, done, 0), ins(250, valid, search, done), ins(248, search)])
        count = word(zero)
        code.extend([ins(249, loop), ins(248, loop), ins(245, u32, cursor, zero, search, following, next_step)])
        more = emit(176, boolean, cursor, count)
        code.extend([ins(246, finished, next_step, 0), ins(250, more, body, finished), ins(248, body)])
        base = emit(128, u32, four, emit(132, u32, cursor, four))
        low = word(emit(128, u32, base, two))
        high = word(emit(128, u32, base, three))
        within = emit(167, boolean, emit(174, boolean, offset, low), emit(176, boolean, offset, high))
        code.extend([ins(247, miss, 0), ins(250, within, hit, miss), ins(248, hit)])
        address_lo = emit(113, u64, word(base))
        address_hi = emit(113, u64, word(emit(128, u32, base, one)))
        address = emit(197, u64, address_lo, emit(196, u64, address_hi, shift64))
        relative = emit(113, u64, emit(130, u32, offset, low))
        destination = emit(120, ptr, emit(128, u64, address, relative))
        result = emit(61, u32, destination, 2, 4)  # Aligned 4
        code.extend([ins(254, result), ins(248, miss), ins(249, next_step),
                     ins(248, next_step), ins(128, u32, following, cursor, one), ins(249, loop),
                     ins(248, finished), ins(249, done), ins(248, done), ins(254, zero), ins(56)])
        helpers.extend(code)
        for x in module.ins:
            if x[0] & 65535 != 61 or x[3] not in access:
                continue
            if x[1] != u32 or len(x) != 4:
                raise ValueError('sparse load pointer carries non-scalar or ordered memory semantics')
            index = access[x[3]][5]
            cast = module.new_id()
            replacements[x[2]] = [ins(124, u32, cast, index), ins(57, u32, x[2], function, cast)]
        if not any(x[2] in replacements for x in module.ins if x[0] & 65535 == 61 and x[3] in access):
            raise ValueError('sparse descriptor has no loads')
        chains.update(access)

    output = []
    for x in module.ins:
        op = x[0] & 65535
        if (op in (65, 66) and x[2] in chains) or (op in (5, 71) and x[1] in chains):
            continue
        output.extend(replacements.get(x[2], [x]) if op == 61 else [x])
    module.ins = output + helpers
    return module.data()


def cache_lookup(binary, map_binding=None, require_mixed=False, map_log2=12):
    m = spv.Module(binary)
    functions = [x[2] for x in m.ins if x[0]&65535==54]
    targets = [];access_kinds=set()
    descriptors={v for v,d in m.decos.items() if d.get(33)==[map_binding]} if map_binding is not None else None
    for fid in functions:
        a,b = m.function_range(fid)
        body = m.ins[a:b+1]
        scales = [i for i,x in enumerate(body) if x[0]&65535==132 and
                  any(m.consts.get(v,(None,None))[1]==[8] for v in x[3:])]
        if not scales:
            continue
        # The map helper scales each probe and the final index.
        if len(scales)!=map_log2+1:
            continue
        physical = [x for x in body if x[0]&65535==120 and
                    m.types.get(x[1],[0,0,0])[2]==5349]
        if not physical:
            continue
        accesses=[x for x in body[scales[0]:scales[-1]] if x[0]&65535==65]
        if not accesses or (descriptors is not None and any(x[3] not in descriptors for x in accesses)):
            continue
        pointers={x[2] for x in physical}
        access_kinds.update('read' for x in body if x[0]&65535==61 and x[3] in pointers)
        access_kinds.update('write' for x in body if x[0]&65535==62 and x[1] in pointers)
        # A native mesh program's helper comes back from glslang with each 64-bit compare as short-circuit branches
        # (Ocarina of Time: all 27, 13.55 ms a frame on the Adreno 840). The cached path skips the search as one region,
        # so the region must be closed: no loop, switch, return, kill or call in it, every branch stays inside,
        # nothing jumps in, and it ends in its last block.
        inner=body[scales[0]:scales[-1]]
        labels={x[1] for x in inner if x[0]&65535==248}
        jumps=lambda code:{t for x in code for t in ((x[1],) if x[0]&65535 in (247,249) else x[2:4] if x[0]&65535==250 else ())}
        tail=inner[max((i for i,x in enumerate(inner) if x[0]&65535==248),default=0):]
        if (any(x[0]&65535 in (57,246,251,252,253,254,255) for x in inner) or jumps(inner)-labels or
                jumps(body[:scales[0]]+body[scales[-1]:])&labels or any(x[0]&65535 in (247,249,250) for x in tail)):
            raise ValueError('raw lookup is not a closed binary search')
        # It may write only its own locals, and the code after it may not read one of them before writing it again:
        # on the cached path those stores do not happen.
        local={x[2] for x in body if x[0]&65535==59 and x[3]==7}
        written={x[1] for x in inner if x[0]&65535==62};fresh=set();block=fresh
        if written-local:
            raise ValueError('raw lookup stores outside its own locals')
        for x in body[scales[-1]:]:
            op=x[0]&65535
            if op==248: block=set()
            elif op==62: block.add(x[1])
            elif op==61 and x[3] in written and x[3] not in fresh and x[3] not in block:
                raise ValueError('raw lookup leaves its result in a local the cached path does not write')
        targets.append((fid,scales))
    # Store-only kernels have less opportunity to reuse a lookup. Keep their
    # existing form; the mixed load/store form has independent tablet coverage.
    if not targets or (require_mixed and access_kinds!={'read','write'}):
        return binary,0

    u32=m.add_type(21,32,0);u64=m.add_type(21,64,0);boolean=m.add_type(20)
    a,_=m.function_range(targets[0][0]);index_type=m.ins[a+targets[0][1][0]][1]
    if m.int_type(index_type)!=(32,1):
        raise ValueError('expected signed 32-bit lookup indices')
    private_ptr=m.add_type(32,6,index_type);cache=m.new_id()
    zero=m.add_const(index_type,0);eight=m.add_const(index_type,8)
    m._insert_decl(ins(59,private_ptr,cache,6,zero))
    if m.header[1]>=0x10400:
        m.entry.append(cache);m.entry[0]+=1<<16
    shift=m.new_id();m._insert_decl(ins(43,u64,shift,32,0))
    offsets=[m.add_const(index_type,i) for i in range(4)]

    for fid,_ in targets:
        a,b=m.function_range(fid);body=m.ins[a:b+1]
        scales=[i for i,x in enumerate(body) if x[0]&65535==132 and
                any(m.consts.get(v,(None,None))[1]==[8] for v in x[3:])]
        start,end=scales[0],scales[-1]
        last=body[end];old_index=next(v for v in last[3:] if v!=eight)
        args=[x for x in body if x[0]&65535==55]
        if len(args)<2 or any(m.types[x[1]][2:]!=[7,index_type] for x in args[:2]):
            raise ValueError('expected low/high address pointer parameters')
        access=next(x for x in body[start:end] if x[0]&65535==65)
        pointer_type,descriptor,field=access[1],access[3],access[4]
        if m.types[pointer_type][3]!=u32:
            raise ValueError('expected uint32 map words')
        prefix=[]
        def emit(op,ty,*values,output=prefix):
            ident=m.new_id();output.append(ins(op,ty,ident,*values));return ident
        def pair(low,high):
            return emit(197,u64,emit(113,u64,low),emit(196,u64,emit(113,u64,high),shift))
        low=emit(124,u32,emit(61,index_type,args[0][2]))
        high=emit(124,u32,emit(61,index_type,args[1][2]))
        address=pair(low,high)
        cached=emit(61,index_type,cache);entry=emit(132,index_type,cached,eight)
        def word(offset,entry=entry,pointer_type=pointer_type,descriptor=descriptor,field=field):
            index=emit(128,index_type,entry,offsets[offset])
            return emit(61,u32,emit(65,pointer_type,descriptor,field,index))
        lo=pair(word(0),word(1));hi=pair(word(2),word(3))
        hit=emit(167,boolean,emit(174,boolean,address,lo),emit(176,boolean,address,hi))
        hit_label,miss_label,join=m.new_id(),m.new_id(),m.new_id()
        selected=m.new_id()
        prefix.extend([ins(247,join,0),ins(250,hit,hit_label,miss_label),
                       ins(248,hit_label),ins(249,join),ins(248,miss_label)])
        original_label=next(x[1] for x in reversed(body[:start]) if x[0]&65535==248)
        inner_labels=[x[1] for x in body[start:end] if x[0]&65535==248]
        search_end=inner_labels[-1] if inner_labels else miss_label   # the block a miss reaches the join from
        suffix=[ins(249,join),ins(248,join),
                ins(245,index_type,selected,cached,hit_label,old_index,search_end),
                ins(62,cache,selected)]
        last[:]=[last[0],last[1],last[2],*(selected if v==old_index else v for v in last[3:])]
        # The search's first block now starts at the miss label, and what followed its last block starts at the join.
        for code,was,now in ((body[start:end],original_label,miss_label),
                             (body[end:],inner_labels[-1] if inner_labels else original_label,join)):
            for x in code:
                if x[0]&65535==245:
                    for i in range(4,len(x),2):
                        if x[i]==was:x[i]=now
        m.ins[a:b+1]=body[:start]+prefix+body[start:end]+suffix+body[end:]
    return m.data(),len(targets)
