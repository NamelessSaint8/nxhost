#!/usr/bin/env python3
"""Recover proven small array-layer indices transported in float Phi nodes.

The shader translator can store an integer register value in a scalar float
Phi. Some GPUs flush the resulting subnormal before it is bitcast back to an
integer. Only replace the array-coordinate conversion operand in a block
whose incoming branch proves that the same predicate selected the literal
integer bits. Leave the float Phi, bitcast and other consumers intact.
"""

import argparse
import hashlib
import json
import mmap
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'porttools/android'))
from hmma_spv import (
    Module, OP_BITCAST, OP_COMPOSITE_CONSTRUCT,
    OP_ENTRY_POINT, OP_LABEL, OP_LOAD, OP_TYPE_BOOL, OP_TYPE_FLOAT,
    OP_TYPE_IMAGE, OP_TYPE_SAMPLED_IMAGE, OP_TYPE_VECTOR,
)


OP_CONVERT_S_TO_F, OP_CONVERT_U_TO_F = 111, 112
OP_IS_NAN, OP_SELECT, OP_PHI = 156, 169, 245
OP_SELECTION_MERGE = 247
OP_BRANCH, OP_BRANCH_CONDITIONAL, OP_SWITCH = 249, 250, 251
OP_SAMPLE_IMPLICIT_LOD, OP_SAMPLE_EXPLICIT_LOD = 87, 88
ENTRY_FORMATS = {1: struct.Struct('<Q6I'), 2: struct.Struct('<QIQIQII')}


def opcode(ins):
    return ins[0] & 65535


def reaches(edges, start, target, blocked=None):
    pending = [start]
    visited = {blocked}
    while pending:
        node = pending.pop()
        if node in visited:
            continue
        if node == target:
            return True
        visited.add(node)
        pending.extend(edges[node])
    return False


def layer_sample(mod, block, pos, float_type):
    """Recognize the translator's sanitized 2D-array sample coordinate."""
    if pos + 6 > len(block):
        return None
    cast, convert, coord, isnan, sanitized, sample = block[pos:pos + 6]
    signed = mod.int_type(cast[1])
    if signed not in ((32, 0), (32, 1)):
        return None
    convert_op = OP_CONVERT_S_TO_F if signed[1] else OP_CONVERT_U_TO_F
    if (opcode(convert) != convert_op or len(convert) != 4 or
            convert[1] != float_type or convert[3] != cast[2]):
        return None
    if (opcode(coord) != OP_COMPOSITE_CONSTRUCT or len(coord) != 6 or
            coord[5] != convert[2] or
            mod.types.get(coord[1]) != [4 << 16 | OP_TYPE_VECTOR, coord[1], float_type, 3]):
        return None
    if opcode(isnan) != OP_IS_NAN or len(isnan) != 4 or isnan[3] != coord[2]:
        return None
    if (opcode(sanitized) != OP_SELECT or len(sanitized) != 6 or
            sanitized[1] != coord[1] or sanitized[3] != isnan[2] or sanitized[5] != coord[2]):
        return None
    if (opcode(sample) not in (OP_SAMPLE_IMPLICIT_LOD, OP_SAMPLE_EXPLICIT_LOD) or
            len(sample) < 5 or sample[4] != sanitized[2]):
        return None
    loads = [ins for ins in block[:pos] if opcode(ins) == OP_LOAD and ins[2] == sample[3]]
    if len(loads) != 1:
        return None
    sampled_type = mod.types.get(loads[0][1])
    if not sampled_type or opcode(sampled_type) != OP_TYPE_SAMPLED_IMAGE:
        return None
    image = mod.types.get(sampled_type[2])
    if (not image or opcode(image) != OP_TYPE_IMAGE or len(image) < 9 or
            image[3] != 1 or image[5] != 1 or image[6] != 0):
        return None
    return convert[2], sample[2]


def lower(binary):
    """Return the same-size module and details of proven coordinate conversions."""
    mod = Module(binary)
    entries = [ins for ins in mod.ins if opcode(ins) == OP_ENTRY_POINT]
    if len(entries) != 1 or entries[0][1] != 4:
        return binary, []
    float_type = mod.find_type(OP_TYPE_FLOAT, 32)
    bool_type = mod.find_type(OP_TYPE_BOOL)
    if float_type is None or bool_type is None:
        return binary, []
    lo, hi = mod.function_range(entries[0][2])
    blocks, predicates = {}, {}
    label = None
    for ins in mod.ins[lo + 1:hi]:
        op = opcode(ins)
        if op == OP_LABEL:
            label = ins[1]
            blocks[label] = []
        elif label is not None:
            # Reject switches conservatively. Their case target decoding depends
            # on the selector's integer width, and incomplete predecessor data
            # would invalidate the proof.
            if op == OP_SWITCH:
                return binary, []
            blocks[label].append(ins)
            if len(ins) >= 3 and ins[1] == bool_type:
                predicates[ins[2]] = label
    if not blocks:
        return binary, []

    edges, preds = defaultdict(set), defaultdict(set)
    for label, block in blocks.items():
        if not block:
            return binary, []
        end = block[-1]
        if opcode(end) == OP_BRANCH:
            edges[label].add(end[1])
        elif opcode(end) == OP_BRANCH_CONDITIONAL:
            edges[label].update(end[2:4])
        for target in edges[label]:
            if target not in blocks:
                return binary, []
            preds[target].add(label)

    # Each candidate is a two-input Phi at a diamond merge. One predecessor
    # supplies literal float bits 1 or 2 and is reached only through one arm
    # of the original predicate. Record the exact predicate and polarity.
    phi_proofs = {}
    for merge, block in blocks.items():
        for ins in block:
            if opcode(ins) != OP_PHI or len(ins) != 7 or ins[1] != float_type:
                continue
            for literal, arm, other in [(ins[3], ins[4], ins[6]), (ins[5], ins[6], ins[4])]:
                literal_type, bits = mod.consts.get(literal, (None, None))
                if literal_type != float_type or bits not in ([1], [2]):
                    continue
                if (preds[merge] != {arm, other} or preds[arm] != {other} or
                        blocks[arm][-1] != [2 << 16 | OP_BRANCH, merge]):
                    continue
                origin = blocks[other]
                branch = origin[-1]
                if (opcode(branch) != OP_BRANCH_CONDITIONAL or len(origin) < 2 or
                        opcode(origin[-2]) != OP_SELECTION_MERGE or origin[-2][1] != merge):
                    continue
                if branch[2:4] == [arm, merge]:
                    polarity = 2
                elif branch[2:4] == [merge, arm]:
                    polarity = 3
                else:
                    continue
                predicate = branch[1]
                definition = predicates.get(predicate)
                # Exclude paths that could re-evaluate the predicate after the
                # Phi's dynamic instance (for example, around a loop).
                if definition is None or reaches(edges, merge, definition):
                    continue
                phi_proofs[ins[2]] = merge, predicate, polarity, bits[0]

    sites = []
    entry_label = next(iter(blocks))
    for label, block in blocks.items():
        if len(preds[label]) != 1:
            continue
        predecessor = next(iter(preds[label]))
        incoming = blocks[predecessor]
        branch = incoming[-1]
        if (opcode(branch) != OP_BRANCH_CONDITIONAL or branch[2] == branch[3] or
                len(incoming) < 2 or opcode(incoming[-2]) != OP_SELECTION_MERGE):
            continue
        for pos, ins in enumerate(block):
            if opcode(ins) != OP_BITCAST or len(ins) != 4 or ins[3] not in phi_proofs:
                continue
            merge, predicate, polarity, value = phi_proofs[ins[3]]
            if (branch[1] != predicate or branch[polarity] != label or
                    reaches(edges, entry_label, predecessor, blocked=merge)):
                continue
            sample = layer_sample(mod, block, pos, float_type)
            if sample is None:
                continue
            # Reuse an existing integer constant. This preserves the module
            # size, ID bound, declarations, and every bundle entry offset.
            constant = next((ident for ident, (typ, bits) in mod.consts.items()
                             if typ == ins[1] and bits == [value]), None)
            if constant is None:
                continue
            sites.append({'phi': ins[3], 'predicate': predicate, 'bitcast': ins[2],
                          'conversion': sample[0], 'sample': sample[1], 'layer': value})
            block[pos + 1][3] = constant
    return (mod.data(), sites) if sites else (binary, [])


def digest(data):
    return hashlib.sha256(data).hexdigest()


def repair_bundle(source, destination):
    """Validate each changed SPIR-V and copy the complete DMSV with only those edits."""
    source, destination = Path(source), Path(destination)
    if source.resolve() == destination.resolve():
        raise ValueError('destination must differ from source')
    destination.parent.mkdir(parents=True, exist_ok=True)
    report = {'source': str(source), 'destination': str(destination), 'modules': []}
    with source.open('rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as original:
        magic, version, count = struct.unpack_from('<4sII', original)
        fmt = ENTRY_FORMATS.get(version)
        if magic != b'DMSV' or fmt is None or 12 + count * fmt.size > len(original):
            raise ValueError('invalid DMSV header')
        header_size = 12 + count * fmt.size
        entries = list(fmt.iter_unpack(original[12:header_size]))
        report.update(version=version, entries=count, source_sha256=digest(original))
        intervals = []
        for key, stage, offset, length, roff, rlen, flags in entries:
            for start, size in ((offset, length), (roff, rlen)):
                if start < header_size or start + size > len(original):
                    raise ValueError(f'truncated DMSV entry {key:016x}')
                if size:
                    intervals.append((start, start + size))
        intervals.sort()
        if any(a[1] > b[0] for a, b in zip(intervals, intervals[1:])):
            raise ValueError('overlapping DMSV payloads')

        with tempfile.TemporaryDirectory(prefix='phi-layer-', dir=destination.parent) as temporary:
            candidate = Path(temporary) / 'candidate.dmsv'
            shader_path = Path(temporary) / 'check.spv'
            shutil.copyfile(source, candidate)
            with candidate.open('r+b') as out, mmap.mmap(out.fileno(), 0) as patched:
                for key, stage, offset, length, roff, rlen, flags in entries:
                    if stage != 1:
                        continue
                    before = original[offset:offset + length]
                    after, sites = lower(before)
                    if not sites:
                        continue
                    if len(after) != length or after[:20] != before[:20]:
                        raise ValueError(f'repair changed SPIR-V header or size for {key:016x}')
                    shader_path.write_bytes(after)
                    check = subprocess.run(['spirv-val', '--target-env', 'vulkan1.2', str(shader_path)],
                                           capture_output=True, text=True)
                    if check.returncode:
                        raise ValueError(f'{key:016x}: SPIR-V validation failed: {check.stderr}')
                    patched[offset:offset + length] = after
                    report['modules'].append({'key': f'{key:016x}', 'stage': stage, 'flags': flags,
                                              'before_sha256': digest(before), 'after_sha256': digest(after),
                                              'reflection_sha256': digest(original[roff:roff + rlen]),
                                              'sites': sites})
                patched.flush()
                report['destination_sha256'] = digest(patched)
            os.replace(candidate, destination)
    report['changed_modules'] = len(report['modules'])
    report['changed_sites'] = sum(len(module['sites']) for module in report['modules'])
    report['unchanged_modules'] = count - report['changed_modules']
    report['unchanged_compute_modules'] = sum(entry[1] == 5 for entry in entries)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    parser.add_argument('--manifest', type=Path, required=True)
    args = parser.parse_args()
    if args.manifest.resolve() in (args.source.resolve(), args.destination.resolve()):
        parser.error('manifest must differ from source and destination')
    report = repair_bundle(args.source, args.destination)
    args.manifest.write_text(json.dumps(report, indent=2) + '\n')
    print(f"{report['changed_modules']} modules, {report['changed_sites']} proved layer indices; "
          f"bundle SHA-256 {report['destination_sha256']}")


if __name__ == '__main__':
    main()
