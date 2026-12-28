#!/usr/bin/env python3
"""Pack a Switch AArch32 ExeFS for the translated Android boot runner.

The runner maps the DMA32 segments and enters the original rtld. BSS and
segment padding are zero-filled by the runner and occupy no file payload.
"""

import argparse
import os
from pathlib import Path
import stat
import struct
import sys
import tempfile
from typing import NamedTuple

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'porttools'))
import nso


MAGIC = b'DMA32\0\0\0'
VERSION = 3
HEADER = struct.Struct('<8sIIIIII16s')   # the last field: main's build ID, which names its cheat file
RECORD = struct.Struct('<IIIII')
CODE_BASE = 0x00200000
CODE_END = 0x40000000
NSO_HEADER_SIZE = 0x100
MAX_STACK_SIZE = 0x04000000
PERMISSIONS = (5, 1, 3)  # text R|X, read-only data R, data and BSS R|W
MODULE_NAMES = ('rtld', 'main', *(f'subsdk{i}' for i in range(10)), 'sdk')


class Segment(NamedTuple):
    address: int
    memory_size: int
    permissions: int
    file_size: int


class Module(NamedTuple):
    path: Path
    header: bytes
    address: int
    segments: tuple[Segment, ...]


def page_up(size):
    return (size + nso.PAGE - 1) & -nso.PAGE


def check_npdm(path):
    with path.open('rb') as source:
        header = source.read(0x20)
    if len(header) != 0x20 or header[:4] != b'META':
        raise ValueError(f'{path}: invalid NPDM header')
    if header[0xc] & 1:
        raise ValueError(f'{path}: expected a 32-bit ARM program')
    address_type = (header[0xc] >> 1) & 7
    priority = header[0xe]
    stack_size = page_up(struct.unpack_from('<I', header, 0x1c)[0])
    if address_type not in (0, 2) or priority > 63 or not 0 < stack_size <= MAX_STACK_SIZE:
        raise ValueError(f'{path}: unsupported AArch32 address space, priority or stack size')
    return address_type, priority, stack_size


def module_layout(path, address):
    if not path.is_file():
        raise ValueError(f'{path}: expected an NSO file')
    with path.open('rb') as source:
        header = source.read(NSO_HEADER_SIZE)
    if len(header) != NSO_HEADER_SIZE or header[:4] != b'NSO0':
        raise ValueError(f'{path}: expected an NSO0 header')
    spans = tuple(struct.unpack_from('<II', header, 0x14 + i * 0x10) for i in range(3))
    bss, = struct.unpack_from('<I', header, 0x3c)
    if spans[0][0] or spans[0][1] < 8:
        raise ValueError(f'{path}: expected text at offset 0 with an entry and MOD0 pointer')
    end = 0
    segments = []
    for index, ((offset, size), permissions) in enumerate(zip(spans, PERMISSIONS)):
        if offset % nso.PAGE or offset < end:
            raise ValueError(f'{path}: unaligned or overlapping {nso.NAMES[index]} segment')
        memory_size = page_up(size + (bss if index == 2 else 0))
        end = offset + memory_size
        if address + end > CODE_END:
            raise ValueError(f'{path}: code layout exceeds the AArch32 region at {CODE_END:#x}')
        if memory_size:
            segments.append(Segment(address + offset, memory_size, permissions, size))
    return Module(path, header, address, tuple(segments)), address + end


def read_module(plan):
    # Bound the whole-file read before handing it to the shared NSO decoder.
    # The virtual image was already bounded by module_layout.
    with plan.path.open('rb') as source:
        info = os.fstat(source.fileno())
        if not stat.S_ISREG(info.st_mode) or not NSO_HEADER_SIZE <= info.st_size <= CODE_END - CODE_BASE:
            raise ValueError(f'{plan.path}: NSO file size outside the AArch32 image limit')
        raw = source.read(info.st_size + 1)
    if len(raw) != info.st_size or raw[:NSO_HEADER_SIZE] != plan.header:
        raise ValueError(f'{plan.path}: NSO changed while packing')
    return nso.load(raw, str(plan.path)).image


def pack(exefs, output):
    exefs, output = Path(exefs), Path(output)
    npdm = exefs / 'main.npdm'
    process = check_npdm(npdm)
    modules = []
    address = CODE_BASE
    for name in MODULE_NAMES:
        path = exefs / name
        if name not in ('rtld', 'main') and not path.exists():
            continue
        module, address = module_layout(path, address)
        modules.append(module)
    inputs = (npdm, *(module.path for module in modules))
    if any(output.resolve() == path.resolve() for path in inputs):
        raise ValueError('the startup image needs a separate output path')
    count = sum(len(module.segments) for module in modules)
    file_offset = HEADER.size + count * RECORD.size
    # Stage alongside the result so a failed decoder or partial write cannot
    # publish an image that the runner would try to use.
    with tempfile.TemporaryDirectory(dir=output.parent) as staging:
        partial = Path(staging) / 'startup.a32'
        with partial.open('wb') as target:
            target.write(HEADER.pack(MAGIC, VERSION, count, CODE_BASE, *process, modules[1].header[0x40:0x50]))
            for module in modules:
                for segment in module.segments:
                    target.write(RECORD.pack(segment.address, segment.memory_size, segment.permissions,
                                             file_offset, segment.file_size))
                    file_offset += segment.file_size
            for module in modules:
                image = memoryview(read_module(module))
                for segment in module.segments:
                    offset = segment.address - module.address
                    target.write(image[offset:offset + segment.file_size])
                image.release()
        os.replace(partial, output)
    return count


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exefs', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args(argv)
    try:
        count = pack(args.exefs, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f'[RED] {error}\n')
    print(f'Packed {count} AArch32 segments into {args.output}')


if __name__ == '__main__':
    main()
