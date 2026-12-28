# Walks over the 32 lanes of a warp as one clustered subgroup operation, for the Android Vulkan build.
#
# NVIDIA's compiler writes a warp-wide minimum or sum (WaveActiveMin / Sum) as 32 lane reads:
#     mask = ballot(true);  r = identity;  for i in 0..31: if (mask >> i & 1) r = op(r, shuffle(x, lane i))
# The translation keeps that one to one: 32 OpGroupNonUniformShuffle, each with its test. FSR 3's motion search does it twice for each of the four blocks of
# a group, 256 lane reads an invocation: 3.9 ms for its largest step in Stellar Blade on the Adreno 840, 2.8 ms with this pass (the scene 37.9 -> 36.2 ms).
# The value is a reduction over the active lanes of each cluster of 32: OpGroupNonUniform<op> ClusteredReduce 32.
#
# shortcut: other shapes of the walk (51 of that game's 98,334 shaders, none of them in its timings) stay as they are, extend step() when one shows up in one.
#
# lower(): matches the whole walk in one block (so the ballot and the reads see the same active lanes): lanes 0..31 each once and in one chain, index
# base | i with base = SubgroupLocalInvocationId & ~31 (or & 96), mask the matching word of ballot(true), start value the operation's identity. Integer
# operations only: the order of a float sum matters.
import struct
from hmma_spv import Module, OP_FUNCTION, OP_LABEL, OP_LOAD, OP_BITCAST, OP_CAPABILITY, OP_EXT_INST, OP_COMPOSITE_EXTRACT, OP_IADD, OP_BITWISE_AND, OP_BITWISE_OR, OP_SHR_LOGICAL, OP_GROUP_NON_UNIFORM_SHUFFLE

OP_GROUP_NON_UNIFORM_BALLOT, OP_SELECT, OP_INOT_EQUAL, OP_IEQUAL, OP_CONSTANT_TRUE, CAP_ARITHMETIC, CAP_CLUSTERED = 339, 169, 171, 170, 41, 63, 67   # caps: 61 basic, 62 vote, 63 arithmetic, 64 ballot, 65 shuffle, 66 relative, 67 clustered
GLSL_UMIN, GLSL_SMIN, GLSL_UMAX, GLSL_SMAX = 38, 39, 41, 42
BUILTIN, SUBGROUP_LANE = 11, 41
# operation -> (OpGroupNonUniform..., identity)
REDUCE = {('i', OP_IADD): (349, 0), ('x', GLSL_UMIN): (354, 0xffffffff), ('x', GLSL_SMIN): (353, 0x7fffffff), ('x', GLSL_UMAX): (357, 0), ('x', GLSL_SMAX): (356, 0x80000000),
          ('i', OP_BITWISE_AND): (359, 0xffffffff), ('i', OP_BITWISE_OR): (360, 0), ('i', 198): (361, 0)}
op = lambda x: x[0] & 65535


def lower(binary):
    """Returns (binary, number of walks replaced); the binary itself when there is none"""
    if binary.count(struct.pack('<I', 6 << 16 | OP_GROUP_NON_UNIFORM_SHUFFLE)) < 32: return binary, 0
    m = Module(binary)
    if m.entry is None or m.entry[1] != 5: return binary, 0   # GLCompute: which lanes count as active is plain there, a pixel shader has helper lanes
    ins = m.ins; n_ins = len(ins); D = {}; block = {}; b = 0
    lane = next((i for i, d in m.decos.items() if d.get(BUILTIN) == [SUBGROUP_LANE]), None); true = {x[2] for x in ins if op(x) == OP_CONSTANT_TRUE}
    start = next(k for k, x in enumerate(ins) if op(x) == OP_FUNCTION)
    for k in range(start, len(ins)):
        x = ins[k]; b += op(x) == OP_LABEL
        if len(x) > 2: D.setdefault(x[2], k); block[k] = b   # stores and branches have no result, but nothing below follows one
    const = lambda i: m.consts[i][1][0] if i in m.consts and len(m.consts[i][1]) == 1 else None

    def strip(i):   # through bitcasts
        while i in D and op(ins[D[i]]) == OP_BITCAST: i = ins[D[i]][3]
        return i

    def node(i):
        i = strip(i); return ins[D[i]] if i in D else None

    def pair(x, o):   # (id, constant) of a commutative operation with a constant side
        if x is None or op(x) != o: return None
        for p, q in ((x[3], x[4]), (x[4], x[3])):
            if (c := const(strip(q))) is not None: return p, c

    def is_lane(i): x = node(i); return x is not None and op(x) == OP_LOAD and x[3] == lane
    def is_base(i): p = pair(node(i), OP_BITWISE_AND); return p is not None and p[1] in (96, 0xffffffe0) and is_lane(p[0])

    def lane_index(i):
        if is_base(i): return 0
        p = pair(node(i), OP_BITWISE_OR); return p[1] if p and p[1] < 32 and is_base(p[0]) else None

    def word_of(i):   # n when i is word n of ballot(true)
        x = node(i)
        if x is None or op(x) != OP_COMPOSITE_EXTRACT or len(x) != 5: return None
        y = node(x[3]); return x[4] if y is not None and op(y) == OP_GROUP_NON_UNIFORM_BALLOT and y[4] in true else None

    def word_blocks(i, out):   # the ballot instructions behind a mask
        x = node(i); out.append(D[strip(x[3])])

    def is_mask(i, ballots):   # select(lane >> 5 == 3, w3, select(== 2, w2, select(== 1, w1, w0)))
        seen = set()
        while (w := word_of(i)) is None:
            x = node(i)
            if x is None or op(x) != OP_SELECT: return False
            c = pair(node(x[3]), OP_IEQUAL)
            if c is None or word_of(x[4]) != c[1]: return False
            s = node(c[0])
            if s is None or op(s) != OP_SHR_LOGICAL or const(strip(s[4])) != 5 or not is_lane(s[3]): return False
            seen.add(c[1]); word_blocks(x[4], ballots); i = x[5]
        word_blocks(i, ballots); return w == 0 and seen == {1, 2, 3}

    def bit(i):   # (mask id, n) of (mask >> n & 1) != 0
        c = pair(node(i), OP_INOT_EQUAL)
        if c is None or c[1] != 0: return None
        a = pair(node(c[0]), OP_BITWISE_AND)
        if a is None or a[1] != 1: return None
        s = node(a[0])
        if s is not None and op(s) == OP_SHR_LOGICAL and (n := const(strip(s[4]))) is not None: return strip(s[3]), n
        return strip(a[0]), 0

    def step(i):   # select(bit n, op(previous, shuffle n), previous) -> (previous, n, value, mask, operation); operation None for the first, select(bit, shuffle, identity)
        x = node(i)
        if x is None or op(x) != OP_SELECT: return None
        t = bit(x[3]); y = node(x[4])
        if t is None or y is None: return None
        if op(y) == OP_GROUP_NON_UNIFORM_SHUFFLE: return (x[5], t[1], strip(y[4]), t[0], None, D[strip(x[4])]) if lane_index(y[5]) == t[1] else None
        if op(y) == OP_EXT_INST and len(y) == 7: o, a = ('x', y[4]), y[5:7]
        elif len(y) == 5: o, a = ('i', op(y)), y[3:5]
        else: return None
        if o not in REDUCE: return None
        for p, q in (a, a[::-1]):
            s = node(q)
            if strip(p) == strip(x[5]) and s is not None and op(s) == OP_GROUP_NON_UNIFORM_SHUFFLE and lane_index(s[5]) == t[1]: return x[5], t[1], strip(s[4]), t[0], o, D[strip(q)]
        return None

    done = 0; edits = []
    for k in range(start, len(ins)):
        x = ins[k]
        if op(x) != OP_SELECT or (b31 := bit(x[3])) is None or b31[1] != 31: continue
        i, value, mask, oper, lanes, places = x[2], None, None, None, set(), []
        while (s := step(i)) is not None:
            if value not in (None, s[2]) or mask not in (None, s[3]) or (oper and s[4] and oper != s[4]) or s[1] in lanes: break
            value, mask, oper = s[2], s[3], oper or s[4]; lanes.add(s[1]); places.append(s[5]); i = s[0]
            if s[4] is None: break
        ballots = []
        if len(lanes) != 32 or oper is None or const(strip(i)) != REDUCE[oper][1] or not is_mask(mask, ballots): continue
        if any(block[p] != block[k] for p in places + ballots): continue
        edits.append((k, value, REDUCE[oper][0])); done += 1
    if not done: return binary, 0
    uint = m.add_type(21, 32, 0); c32 = m.add_const(uint, 32); scope = m.add_const(uint, 3); shift = len(m.ins) - n_ins; types = {x[2]: x[1] for x in ins if len(x) > 2 and op(x) in RESULT}
    for k, value, o in reversed(edits):   # the declarations went in before the functions
        x = ins[k + shift]; t = uint if o in (354, 357) else x[1]; new = []; v = value; r = x[2] if t == x[1] else m.new_id()
        if types.get(value) != t: v = m.new_id(); new.append([4 << 16 | OP_BITCAST, t, v, value])
        new.append([7 << 16 | o, t, r, scope, 3, v, c32])   # 3: ClusteredReduce
        if r != x[2]: new.append([4 << 16 | OP_BITCAST, x[1], x[2], r])
        ins[k + shift:k + shift + 1] = new
    _drop_dead(ins)
    for c in (CAP_ARITHMETIC, CAP_CLUSTERED):
        if c not in m.caps: ins.insert(1, [2 << 16 | OP_CAPABILITY, c])
    return m.data(), done


RESULT = {OP_LOAD, OP_BITCAST, OP_SELECT, OP_EXT_INST, OP_COMPOSITE_EXTRACT, OP_IADD, OP_BITWISE_AND, OP_BITWISE_OR, 198, OP_SHR_LOGICAL, OP_INOT_EQUAL, OP_IEQUAL, OP_GROUP_NON_UNIFORM_SHUFFLE, OP_GROUP_NON_UNIFORM_BALLOT}


def _drop_dead(ins):   # the walk itself: every definition is above its uses, so one pass from the end is enough
    uses = {}
    for x in ins:
        for w in x[1:]: uses[w] = uses.get(w, 0) + 1   # a literal that equals an id only keeps an instruction
    for k in range(len(ins) - 1, -1, -1):
        x = ins[k]
        if op(x) in RESULT and uses[x[2]] == 1:
            for w in x[1:]: uses[w] -= 1
            del ins[k]
