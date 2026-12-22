"""The negation of a shared compare as the opposite compare: same values for every input, NaN included, and a compare of its own untouched."""

import math
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


TOOLS = Path(__file__).resolve().parents[1] / 'nxnative/dm/android/tools'
sys.path.insert(0, str(TOOLS))
import not_compare_spv

# r250 as Stellar Blade's light shaders have it: computed once in the first block, read by a select and negated in a later block. f is the same with a float
# compare, negated in its own block. lone has no other reader, so its negation stays.
FRAGMENT = '''#version 450
layout(location = 0) flat in int id;
layout(set = 0, binding = 0) uniform U { float k; } u;
layout(location = 0) out vec4 o;
void main() {
    int m = id; float k = u.k;
    bool r250 = m != 9; float x = r250 ? 2.0 : 0.0;
    bool f = k > 0.0; float y = f ? 1.0 : 0.0; bool nf = !f;
    bool lone = m < 4; bool own = !lone;
    bool r316 = false;
    if (m >= 9) { r316 = !r250; }
    bool late = !f;
    o = vec4(x, y, 0, 0);
}
'''
NAMES = ('x', 'y', 'nf', 'own', 'r316', 'late')
FLOAT = [lambda a, b: a == b, lambda a, b: a != b, lambda a, b: a < b, lambda a, b: a > b, lambda a, b: a <= b, lambda a, b: a >= b]   # OpFOrdEqual .. in pairs
INTEGER = {170: FLOAT[0], 171: FLOAT[1], 173: FLOAT[3], 175: FLOAT[5], 177: FLOAT[2], 179: FLOAT[4]}


def instructions(binary):
    w = struct.unpack('<%dI' % (len(binary) // 4), binary); ins, i = [], 5
    while i < len(w): ins.append(w[i:i + (w[i] >> 16)]); i += w[i] >> 16
    return ins


def run(binary, ident, k):
    """The named locals when main returns, for an input id and a uniform k"""
    ins = instructions(binary); op = lambda x: x[0] & 65535; name, value, mem, inputs, local, floats = {}, {}, {}, set(), set(), set()
    for x in ins:
        o = op(x)
        if o == 5: name[x[1]] = b''.join(struct.pack('<I', v) for v in x[2:]).split(b'\0')[0].decode()
        elif o == 22: floats.add(x[1])
        elif o == 43: value[x[2]] = struct.unpack('<f', struct.pack('<I', x[3]))[0] if x[1] in floats else x[3] - (x[3] >> 31 << 32)
        elif o in (41, 42): value[x[2]] = o == 41
        elif o == 59: (inputs if x[3] == 1 else local if x[3] == 7 else set()).add(x[2])
    label = {x[1]: i for i, x in enumerate(ins) if op(x) == 248}; i = next(i for i, x in enumerate(ins) if op(x) == 54)
    while True:
        x = ins[i]; o = op(x); i += 1
        if o == 253: return {name[v]: mem[v] for v in mem if name.get(v) in NAMES}
        if o == 249: i = label[x[1]]
        elif o == 250: i = label[x[2] if value[x[1]] else x[3]]
        elif o == 62 and x[1] in local: mem[x[1]] = value[x[2]]
        elif o == 61: value[x[2]] = ident if x[3] in inputs else mem[x[3]] if x[3] in local else k
        elif o == 168: value[x[2]] = not value[x[3]]
        elif o == 169: value[x[2]] = value[x[4]] if value[x[3]] else value[x[5]]
        elif o in INTEGER: value[x[2]] = INTEGER[o](value[x[3]], value[x[4]])
        elif 180 <= o <= 191:
            a, b = value[x[3]], value[x[4]]; nan = math.isnan(a) or math.isnan(b); r = FLOAT[(o - 180) // 2](a, b)
            value[x[2]] = nan or r if (o - 180) % 2 else not nan and r   # unordered: true on a NaN; ordered: false


@unittest.skipUnless(shutil.which('glslangValidator') and shutil.which('spirv-val'), 'glslangValidator and spirv-val are required')
class NotCompare(unittest.TestCase):

    def test_negations_keep_their_values(self):
        with tempfile.TemporaryDirectory() as d:
            src, spv, out = Path(d) / 'f.frag', Path(d) / 'f.spv', Path(d) / 'f.not.spv'; src.write_text(FRAGMENT)
            subprocess.run(['glslangValidator', '-V', str(src), '-o', str(spv)], check=True, capture_output=True)
            before = spv.read_bytes(); after, count = not_compare_spv.lower(before); out.write_bytes(after)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', str(out)], check=True, capture_output=True)
        nots = lambda b: sum(x[0] & 65535 == 168 for x in instructions(b))
        self.assertEqual((count, nots(before), nots(after)), (3, 4, 1))   # !r250 and both !f; !lone stays: nothing else reads lone
        for ident in range(16):
            for k in (-1.0, 0.0, 1.0, math.nan):
                self.assertEqual(run(before, ident, k), run(after, ident, k), (ident, k))
        self.assertEqual(run(after, 9, math.nan), {'x': 0.0, 'y': 0.0, 'nf': True, 'own': True, 'r316': True, 'late': True})   # the evaluator itself: id 9, k NaN

    def test_opposites_pair_up(self):
        for a, b in not_compare_spv.OPPOSITE.items():
            self.assertEqual(not_compare_spv.OPPOSITE[b], a)
            if a >= 180: self.assertNotEqual((a - 180) % 2, (b - 180) % 2)   # an ordered float compare's opposite is unordered: both sides of a NaN


if __name__ == '__main__':
    unittest.main()
