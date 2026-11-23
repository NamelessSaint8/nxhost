#!/usr/bin/env python3
"""Synthetic subgroup results consumed by one lane; run with vk_warp32.

The shuffle, ballot and reduction execute before the predicated store. Moving
them into that store's branch changes the participating lanes. No game inputs.
"""
import argparse
import json
from pathlib import Path
import re
import struct
import subprocess

from make_warp32_proof import inst, sreg

TOOLS = Path(__file__).resolve().parents[1] / 'nxnative/dm/gfx/tools'
SENTINEL = 0xcdcdcdcd


def build(out, xlate):
    out.mkdir(parents=True, exist_ok=True)
    # R2 = thread index, R5 = lane within the 32-lane NVIDIA warp.
    setup = sreg(2, 33) + sreg(5, 0)
    # ISETP.EQ.AND P0, PT, R5, 0, PT; only lane zero consumes the result.
    elect = inst(0x000fe20003f02070, 5 << 24 | 0x780c)
    export = inst(0x000fe80000000800, 255 << 24 | 0x0388)
    end = inst(0x000fea0003800000, 0x794d)
    cases = {
        # SHFL.IDX R0, PT, R2, 31, 31.
        'shuffle': (inst(0x000fe200000e0000, 31 << 53 | 31 << 40 | 2 << 24 | 0x7f89), [31, 63]),
        # VOTE R0, PT, PT: all invocations participate at the definition.
        'ballot': (inst(0x000fe200038e0000, 0x7806), [0xffffffff, 0xffffffff]),
        # REDUX.ADD UR0, R2, followed by MOV R0, UR0.
        'redux': (inst(0x000fe2000000c000, 2 << 24 | 0x73c4)
                  + inst(0x000fe20000000000, 63 << 24 | 0x7c02), [496, 1520]),
    }
    jobs, expected = [], {}
    for name, (code, values) in cases.items():
        binary = out / (name + '.bin')
        binary.write_bytes(setup + code + elect + export + end)
        for debug in (False, True):
            key = name + ('-debug' if debug else '-optimized')
            jobs.append(dict(key=key, stage='cs', arch='sm86', code=str(binary), debug=debug,
                             reduced=True, tex={}, img={}, attr={}, fout={}, local=[32, 2, 1],
                             shared=512, nvn2_cs=[0, 0, 0, 0x40, 0], subgroup_size=128))
            words = [SENTINEL] * 64
            words[0], words[32] = values
            expected[key] = words
    job_file = out / 'jobs.json'
    job_file.write_text(json.dumps(jobs))
    subprocess.run([str(xlate), str(job_file), str(out)], check=True)
    manifest = []
    for job in jobs:
        key = job['key']
        source = subprocess.check_output([str(TOOLS / 'spirv_cross_bin/spirv-cross'),
            str(out / (key + '.spv')), '--vulkan-semantics', '--version', '460'], text=True)
        source = source.replace('gl_LocalInvocationID.x', 'gl_LocalInvocationIndex')
        shared = re.search(r'shared uint (\w+)\[128\];', source).group(1)
        source, stores = re.subn(r'\b' + shared + r'\[0\] =',
                                'result.words[gl_LocalInvocationIndex] =', source)
        assert stores == 1, (key, stores)
        source = source.replace('void main()',
            'layout(std430,binding=31)buffer Results {uint words[];} result;\nvoid main()')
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
