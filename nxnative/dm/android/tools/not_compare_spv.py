# The negation of a shared compare as the opposite compare, for the Android Vulkan build.
#
# The Adreno 840's compiler got `!c` wrong where the compare c had other users. Stellar Blade's deferred light shaders compute r250 = id != 9 once, at the top,
# for two float selects and for one goto flag of the translator's:
#     r250 = id != 9;  x = r250 ? a : 0.0;  ...  if (id >= 9) { r316 = !r250; ... }  ...  if ((!r320 && !r318) || r316) { subsurface profile }
# On the tablet r316 read true at every pixel (it is id == 9), so the subsurface-profile branch lit every shading model with a white base colour: Eve's hair
# silver, gloves white, sand washed out. Every input of the test read right (id, r250, id >= 9, id != 5, the flags before it), and the SPIR-V is right. The
# test written with a compare of its own (id != 9 computed again, or id == 9) is evaluated right. Null initializers, zero stores, uint flags, spirv-opt -O and
# straight-line selects all kept the fault as long as the negation read the shared compare. With this pass over the game's seven light shaders, 0 of about
# 1,380 hair pixels are lit white in gameplay, against a third.
#
# lower(): an OpLogicalNot of a compare that something else uses too becomes the opposite compare on the same operands, where the compare is known to hold
# there: it is in the same block, or it reaches the negation through a bool local that has one store, made in the function's first block. The translator
# writes this shape often: 67,588 of that game's 98,334 shaders, 343,089 negations. With all of them rewritten the picture changes far beyond the lights
# (suits get their colours, ground marks and blood decals appear), so the driver gets more of them wrong than the one traced. Which ones is not known; the
# opposite compare has the same value for every input, so each one is rewritten.
import struct
from hmma_spv import Module, OP_FUNCTION, OP_FUNCTION_END, OP_LOAD, OP_STORE, OP_LABEL, OP_COPY_OBJECT, OP_TYPE_BOOL, SC_FUNCTION

OP_LOGICAL_NOT = 168
NOT_WORD = struct.pack('<I', 4 << 16 | OP_LOGICAL_NOT)
OPPOSITE = {164: 165, 170: 171, 172: 178, 173: 179, 174: 176, 175: 177, 180: 183, 181: 182, 184: 191, 185: 190, 186: 189, 187: 188}   # OpLogicalEqual, OpIEqual, integer
OPPOSITE.update({b: a for a, b in OPPOSITE.items()})                                                                                 # orders, float orders (ordered <-> unordered)
op = lambda x: x[0] & 65535


def lower(binary):
    """Returns (binary, number of negations rewritten); the binary itself when there is none"""
    if NOT_WORD not in binary: return binary, 0   # a third of the modules: no parse
    m = Module(binary); bool_t = next((i for i, x in m.types.items() if op(x) == OP_TYPE_BOOL), None)
    if bool_t is None: return binary, 0
    flags = {v for v, (t, sc) in m.vars.items() if sc == SC_FUNCTION and m.types[t][3] == bool_t}; done, a = 0, 0
    while a < len(m.ins):
        if op(m.ins[a]) != OP_FUNCTION: a += 1; continue
        z = next(k for k in range(a, len(m.ins)) if op(m.ins[k]) == OP_FUNCTION_END); done += _function(m.ins, a, z, flags, bool_t); a = z
    return (m.data(), done) if done else (binary, 0)


def _function(ins, a, z, flags, bool_t):
    block, b, uses, loads, stores, define = {}, -1, {}, {}, {}, {}   # instruction -> its block's number (0: the first); id -> how often the function names it, its own definition included
    for k in range(a, z):
        x = ins[k]; o = op(x); b += o == OP_LABEL; block[k] = b
        for w in x[1:]: uses[w] = uses.get(w, 0) + 1   # a literal that equals an id only makes a compare look shared
        if o == OP_STORE: stores.setdefault(x[1], []).append(k)
        elif o == OP_LOAD: loads[x[3]] = loads.get(x[3], 0) + 1; define[x[2]] = k
        elif o in OPPOSITE or o == OP_COPY_OBJECT: define[x[2]] = k
    n = 0
    for k in range(a, z):
        x = ins[k]
        if op(x) != OP_LOGICAL_NOT or x[1] != bool_t: continue
        v, shared = x[3], False
        for _ in range(4):   # through copies and one-store flags to the compare
            d = define.get(v)
            if d is None: break
            y = ins[d]; o = op(y)
            if o == OP_COPY_OBJECT: v = y[3]
            elif o == OP_LOAD and y[3] in flags and len(stores.get(y[3], ())) == 1 and uses[y[3]] == 2 + loads[y[3]]:   # named by its declaration, one store and loads only
                s = stores[y[3]][0]   # the flag's one store: in the first block, or above the load in its block
                if not (block[s] == 0 and (block[d] > 0 or s < d) or block[s] == block[d] and s < d): break
                shared |= loads[y[3]] > 1; v = ins[s][2]
            else: break
        d = define.get(v)
        if d is None or op(ins[d]) not in OPPOSITE or ins[d][1] != bool_t or not (block[d] == 0 and (block[k] > 0 or d < k) or block[d] == block[k] and d < k): continue
        if not (shared or uses[v] > 2): continue   # a compare of its own (defined, used once): the driver gets that right
        ins[k] = [5 << 16 | OPPOSITE[op(ins[d])], bool_t, x[2], ins[d][3], ins[d][4]]; n += 1
    return n
