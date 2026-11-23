#!/usr/bin/env python3
"""Check literal native mesh-export values, input retention and sensitivity."""
import argparse
from pathlib import Path
import struct


def float32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def check_record(data, group, z, stride=19):
    words = struct.unpack('<'+'I'*(len(data)//4), data)
    base = 64+group*stride
    assert words[base:base+4] == (3, 1, 0xcdcdcdcd, 0xcdcdcdcd)
    expected = []
    shift = float32(float32(float32(group)*float32(.6))-float32(.3))
    for x, y in [(-.2, -.4), (.2, -.4), (0, .4)]:
        expected.extend([float32(float32(x)+shift), float32(y), z, 1.0])
    wanted = struct.pack('<12f', *expected)
    assert data[(base+4)*4:(base+16)*4] == wanted, (group, struct.unpack('<12f', data[(base+4)*4:(base+16)*4]), expected)
    assert words[base+16:base+19] == (0, 1, 2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    args = parser.parse_args()
    folder = args.out
    baseline = (folder/'baseline.s7.b31.after.bin').read_bytes()
    assert baseline == (folder/'complete.output.bin').read_bytes()
    observed = (folder/'observed.s7.b31.after.bin').read_bytes()
    assert observed[:256] == bytes(256)
    for group in range(2):
        check_record(observed, group, .25)
    short = (folder/'short.s7.b31.after.bin').read_bytes()
    assert struct.unpack_from('<I', short)[0] > 0
    check_record(short, 0, .25)
    negative = (folder/'negative.s7.b31.after.bin').read_bytes()
    assert negative[:256] == bytes(256)
    for group in range(2):
        check_record(negative, group, .5)
    varying = (folder/'varying.s7.b31.after.bin').read_bytes()
    assert varying[:256] == bytes(256)
    for group in range(2):
        check_record(varying, group, .25, 31)
        base = (64+group*31)*4
        expected = [x for v in range(3) for x in (v+.125, group-.25, 1.5)]
        assert varying[base+19*4:base+28*4] == struct.pack('<9f', *expected)
        assert varying[base+28*4:base+31*4] == struct.pack('<3I', *[0x12345600+v for v in range(3)])
    depth = (folder/'baseline.depth.bin').read_bytes()
    assert depth == (folder/'observed.depth.bin').read_bytes()
    assert depth == (folder/'short.depth.bin').read_bytes()
    assert depth == (folder/'varying.depth.bin').read_bytes()
    assert depth != (folder/'negative.depth.bin').read_bytes()
    print('PASS: literal position/index/varying stores and overwrites, both workgroups, unchanged baseline input and depth, bounded overflow, sensitive changed-output control')


if __name__ == '__main__':
    main()
