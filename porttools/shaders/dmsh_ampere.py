#!/usr/bin/env python3
"""Switch 2 (NVN2) shaders: what the build reads of their control section. The code itself is Ampere machine code, which the translator decodes and emits
natively (dmsh_xlate job arch sm86: Ryujinx.Graphics.Shader's Decoders/DecoderAmpere.cs and Instructions/InstEmitAmpere*.cs).

An NVN2 control section has version 0xc9 (NVN's have version 1 and are 0x880 bytes); its length at +0x30 in BNSH files (0 elsewhere), the register count at +0x4c,
compute's thread group at +0x58. +0x38 is the length of the instructions (the 0x80-byte SPH version 4 of the graphics stages included), +0x40 that rounded up to
0x100, +0x44 the code area's: between the last two lies the shader's c1 constant segment (0x100 bytes in vertex shaders, none in pixel shaders), as NVN's
+0x700 / +0x704 delimit it."""
import struct

CTL_MAGIC, CTL_VERSION = 0x98761234, 0xc9


def is_nvn2(ctl):
    """An NVN2 control section: magic, version 0xc9"""
    return len(ctl) >= 0x48 and struct.unpack_from('<II', ctl) == (CTL_MAGIC, CTL_VERSION)


def code_len(ctl):   # the code area
    return struct.unpack_from('<I', ctl, 0x44)[0]


def inst_len(ctl):   # the instructions (SPH included)
    return struct.unpack_from('<I', ctl, 0x38)[0]


def compute_state(ctl):
    """Workgroup dimensions and shared bytes declared by an ordinary NVN2 CS.

    Runtime captures have no shader_facts row. Leaving these fields to that table
    translated captured programs as 1x1x1 with no shared storage.
    """
    if not is_nvn2(ctl) or len(ctl) < 0x68:
        raise ValueError('truncated or invalid NVN2 compute control')
    x, y, z, shared = struct.unpack_from('<4I', ctl, 0x58)
    if not x or not y or not z:
        raise ValueError('NVN2 compute control has a zero workgroup dimension')
    return {'local': [x, y, z], 'shared': shared}


def compute_c0_layout(ctl):
    """NVN2 compute's c[0]: push blocks, buffer rows, then handle tables."""
    if not is_nvn2(ctl) or len(ctl) < 0xbc:
        raise ValueError('truncated or invalid NVN2 compute c[0] layout')
    uniform, storage, textures, separate, samplers, images = ctl[0xb1:0xb7]
    total = struct.unpack_from('<H', ctl, 0xba)[0]
    return [uniform, storage, textures, total, ctl[0xa9] * 4,
            separate, samplers, images, ctl[0xaa] * 4]


def c1_segment(ctl, code):   # the c1 constant segment at the end of the code area
    a, e = struct.unpack_from('<II', ctl, 0x40)
    return code[a:e] if a <= e <= len(code) else b''
