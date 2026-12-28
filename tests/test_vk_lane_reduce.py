"""A warp's lane walk as one clustered subgroup operation: the same bits in every active lane, and anything short of a whole walk untouched."""

import random
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


TOOLS = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'
sys.path.insert(0, str(TOOLS))
import lane_reduce_spv
from hmma_spv import Module

M = 0xffffffff
op = lambda x: x[0] & 65535


def shader(lanes=32, start='0xffffffffu', active='true'):
    """NVIDIA's walk as the translator writes it for a 64-lane subgroup: a minimum over x, then a sum over y, each into its own word of the lane"""
    s = '''#version 450
#extension GL_KHR_shader_subgroup_ballot : require
#extension GL_KHR_shader_subgroup_shuffle : require
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer B { uint v[]; } b;
void main() {
    uint lane = gl_SubgroupInvocationID, base = lane & 96u, w = lane >> 5, x = b.v[0], y = b.v[1];
    uvec4 m4 = subgroupBallot(%s); uint m = mix(mix(mix(m4.x, m4.y, w == 1u), m4.z, w == 2u), m4.w, w == 3u);
    uint r = %s, t = 0u;
''' % (active, start)
    for i in range(lanes): s += f'    r = mix(r, min(r, subgroupShuffle(x, base | {i}u)), (m >> {i} & 1u) != 0u);\n'
    for i in range(32): s += f'    t = mix(t, t + subgroupShuffle(y, base | {i}u), (m >> {i} & 1u) != 0u);\n'
    return s + '    b.v[2] = r; b.v[3] = t;\n}\n'


def compiled(source, d):
    src, spv, flat = Path(d) / 'w.comp', Path(d) / 'w.spv', Path(d) / 'w.flat.spv'; src.write_text(source)
    subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.1', str(src), '-o', str(spv)], check=True, capture_output=True)
    subprocess.run(['spirv-opt', '--convert-local-access-chains', '--eliminate-local-single-store', '--eliminate-local-multi-store', '--eliminate-dead-code-aggressive', str(spv), '-o', str(flat)], check=True, capture_output=True)
    return flat.read_bytes()


def run(binary, x, y, active):
    """The two words each active lane stores; a read of an inactive lane gives garbage"""
    m = Module(binary); d = {i[2]: i for i in m.ins if len(i) > 2 and op(i) not in range(14, 40) and op(i) not in (5, 6, 62, 71, 72)}; memo = {}
    lane = next(i for i, k in m.decos.items() if k.get(11) == [41]); const = lambda i: m.consts[i][1][0]
    word = lambda c, q: (x, y)[const(d[c][5])][q]   # b.v[0] and b.v[1], in the lane's own copy

    def ev(i, q):
        if (i, q) not in memo: memo[i, q] = value(i, q)
        return memo[i, q]

    def value(i, q):
        if i in m.consts: return const(i)
        k = d[i]; o = op(k); a = lambda n: ev(k[n], q)
        if o == 61: return q if k[3] == lane else word(k[3], q)
        if o == 339: return [sum(1 << n for n in range(32) if n + 32 * w < 64 and active[n + 32 * w]) for w in range(4)]
        if o == 81: return a(3)[k[4]]
        if o == 345: return ev(k[4], a(5)) if active[a(5)] else random.getrandbits(32)
        if o in (349, 354):   # IAdd, UMin over the active lanes of the 32
            assert k[4] == 3 and a(6) == 32
            v = [ev(k[5], n) for n in range(q & ~31, (q & ~31) + 32) if active[n]]; return sum(v) & M if o == 349 else min(v)
        if o == 12: return min(a(5), a(6))
        return {124: lambda: a(3), 128: lambda: a(3) + a(4) & M, 169: lambda: a(4) if a(3) else a(5), 170: lambda: a(3) == a(4), 171: lambda: a(3) != a(4),
                194: lambda: a(3) >> a(4), 197: lambda: a(3) | a(4), 199: lambda: a(3) & a(4)}[o]()
    stores = [i for i in m.ins if op(i) == 62]
    return [tuple(ev(s[2], q) for s in stores) for q in range(64) if active[q]]


@unittest.skipUnless(all(map(shutil.which, ('glslangValidator', 'spirv-opt', 'spirv-val'))), 'glslangValidator, spirv-opt and spirv-val are required')
class LaneReduce(unittest.TestCase):

    def reads(self, binary): return sum(op(x) == 345 for x in Module(binary).ins)

    def test_both_walks_keep_their_bits(self):
        with tempfile.TemporaryDirectory() as d:
            before = compiled(shader(), d); after, count = lane_reduce_spv.lower(before); out = Path(d) / 'w.new.spv'; out.write_bytes(after)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', str(out)], check=True, capture_output=True)
        self.assertEqual((count, self.reads(before), self.reads(after)), (2, 64, 0))
        random.seed(1)
        for share in (1, .9, .5, .05):   # one warp full, thinned out, nearly empty
            active = [random.random() < share for _ in range(64)]; active[7] = True
            x, y = ([random.choice((0, M, random.getrandbits(32), random.getrandbits(8))) for _ in range(64)] for _ in range(2))
            self.assertEqual(run(before, x, y, active), run(after, x, y, active), share)
            warp = [n for n in range(32) if active[n]]; self.assertEqual(run(after, x, y, active)[0], (min(x[n] for n in warp), sum(y[n] for n in warp) & M))   # the evaluator itself

    def test_anything_else_stays(self):
        with tempfile.TemporaryDirectory() as d:
            for name, source in (('31 lanes', shader(lanes=31)), ('another start value', shader(start='7u')), ('a ballot of a condition', shader(active='b.v[4] > 3u'))):
                before = compiled(source, d); after, count = lane_reduce_spv.lower(before)
                self.assertEqual(count, 0 if 'ballot' in name else 1, name)   # the sum beside it is whole except under the other ballot
                self.assertEqual(self.reads(after), self.reads(before) - 32 * count, name)


if __name__ == '__main__':
    unittest.main()
