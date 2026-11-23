#!/usr/bin/env python3
"""Verified Ampere F2IP byte conversion forms; run with vk_warp32. No game data."""

import argparse
import json
import math
from pathlib import Path
import re
import struct
import subprocess

from make_ampere_scoreboard_proof import inst, mov, predicate
from make_warp32_proof import sreg

TOOLS = Path(__file__).resolve().parents[1] / 'nxnative/dm/gfx/tools'
PATTERNS = [
    0x00000000, 0x80000000, 0x00000001, 0x80000001,
    0x3effffff, 0x3f000000, 0x3f000001, 0x3fc00000,
    0x40200000, 0x40600000, 0x41280000, 0x41380000,
    0x42fdffff, 0x42fe0000, 0x42ff0000, 0x437e7fff,
    0x437e8000, 0x437effff, 0x437f0000, 0x437f8000,
    0x43800000, 0x7f7fffff, 0x7f800000, 0xff800000,
    0x7fc00000, 0x7f800001, 0xffc00000, 0xbf000000,
    0xbf800000, 0xc3000000, 0xff7fffff, 0x00800000,
] * 2


def reference(bits, mode):
    value = struct.unpack('<f', struct.pack('<I', bits))[0]
    if math.isnan(value) or value <= 0:
        return 0
    if value >= 255:
        return 255
    return round(value) if mode == 0 else math.trunc(value)


def opcode(mode=3, rd=1, rb=2, ra=255, rc=255, guard=7, flags=0x400):
    return inst(0x000fe20000000000 | mode << 14 | flags | rc,
                rb << 32 | ra << 24 | rd << 16 | guard << 12 | 0x243)


def build(out, xlate):
    out.mkdir(parents=True, exist_ok=True)
    jobs, expected = [], {}
    for mode in (0, 3):
        for variant in ('normal', 'alias', 'off', 'inverse', 'zero-source', 'zero-dest'):
            key = f'f2ip-{mode}-{variant}'
            rd = 2 if variant == 'alias' else 255 if variant == 'zero-dest' else 1
            rb = 255 if variant == 'zero-source' else 2
            guard = 0 if variant == 'off' else 8 if variant == 'inverse' else 7
            code = sreg(2, 33) + mov(1, 0x12345678) + predicate(False)
            code += opcode(mode, rd, rb, guard=guard)
            code += inst(0x000fe80000000800, rd << 32 | 255 << 24 | 0x7388)
            code += inst(0x000fea0003800000, 0x794d)
            binary = out / (key + '.bin')
            binary.write_bytes(code)
            jobs.append(dict(key=key, stage='cs', arch='sm86', code=str(binary),
                             tex={}, img={}, attr={}, fout={}, debug=False, reduced=True,
                             local=[32, 2, 1], shared=512, nvn2_cs=[0, 0, 0, 0x40, 0]))
            expected[key] = ([0x12345678] * 64 if variant == 'off' else [0] * 64
                             if variant in ('zero-source', 'zero-dest') else
                             [reference(bits, mode) for bits in PATTERNS])
    job_file = out / 'jobs.json'
    job_file.write_text(json.dumps(jobs))
    subprocess.run([str(xlate), str(job_file), str(out)], check=True)
    manifest = []
    for job in jobs:
        key = job['key']
        source = subprocess.check_output([str(TOOLS / 'spirv_cross_bin/spirv-cross'),
            str(out / (key + '.spv')), '--vulkan-semantics', '--version', '460'], text=True)
        # Feed independently specified FP32 bit patterns through the original
        # S2R input. The translated conversion and predicate remain unchanged.
        source = source.replace('gl_LocalInvocationID.x', 'f2ip_inputs[gl_LocalInvocationIndex]')
        shared = re.search(r'shared uint (\w+)\[128\];', source)[1]
        source, count = re.subn(r'\b' + shared + r'\[0\] =',
                               'result.words[gl_LocalInvocationIndex] =', source)
        assert count == 1, (key, count)
        inputs = ','.join(f'{bits}u' for bits in PATTERNS)
        source = source.replace('void main()',
            f'const uint f2ip_inputs[64] = uint[64]({inputs});\n'
            'layout(std430,binding=31) buffer Results {uint words[];} result;\nvoid main()')
        path = out / (key + '.comp')
        path.write_text(source)
        target = out / (key + '.vk.spv')
        subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.2', '-Os',
                        str(path), '-o', str(target)], check=True, capture_output=True)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(target)], check=True)
        (out / (key + '.expected')).write_bytes(struct.pack('<64I', *expected[key]))
        manifest.append(f'{key} 64 0')
    (out / 'manifest.tsv').write_text('\n'.join(manifest) + '\n')
    return len(manifest)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--xlate', type=Path, default=TOOLS / 'dmsh_xlate_bin/dmsh_xlate')
    args = parser.parse_args()
    print('validated fixtures:', build(args.out.resolve(), args.xlate.resolve()))
