"""One-stage BNSH files in the aPLib-packed pak inside main (Kingdoms of Amalur: Re-Reckoning). Built here, without game data."""
import struct, sys, unittest, zlib
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[3] / 'porttools/shaders')]
from test_nvn2_bnsh import S, fixture

BLOCK = 0x1000


class Bits:
    """An aPLib writer: control bits go into the tag byte opened before the bytes that follow it"""
    def __init__(self, first): self.out, self.left = bytearray([first]), 0
    def bits(self, s):
        for c in s:
            if not self.left: self.tag, self.left = len(self.out), 8; self.out.append(0)
            self.left -= 1; self.out[self.tag] |= int(c) << self.left
        return self
    def byte(self, b): self.out.append(b); return self
    def lit(self, *bs):
        for b in bs: self.bits('0').byte(b)
        return self
    def gamma(self, v):
        b = f'{v:b}'[1:]; return self.bits(''.join(c + ('1' if i < len(b) - 1 else '0') for i, c in enumerate(b)))
    def end(self): return bytes(self.bits('110').byte(0).out)


def pack(raw): return Bits(raw[0]).lit(*raw[1:]).end()

def pak(files, cut=0):
    body, index = bytearray(0x20), b''
    for name, raw in files.items():
        z = [pack(raw[i:i + BLOCK]) for i in range(0, len(raw), BLOCK)]
        if cut: z[-1] = z[-1][:-cut]
        index += struct.pack('<II', zlib.crc32(name), len(body) // 16)
        body += struct.pack(f'<II{len(z)}I', len(raw), len(z), *map(len, z)) + b''.join(z); body += bytes(-len(body) % 16)
    body[:0x18] = b'KPKl' + struct.pack('<3IQ', 0, 16, BLOCK, len(body))
    return b'code' * 5 + bytes(body) + struct.pack('<I', len(files)) + index


class Kpk(unittest.TestCase):
    def test_every_kind_of_match(self):
        s = Bits(ord('a')).lit(*b'bcdef')
        s.bits('10').gamma(3).byte(6).gamma(2)        # distance 6 (< 128: two longer), 4 bytes: abcd
        s.lit(*b'X').bits('10').gamma(2).gamma(3)     # the previous distance (6) again, 3 bytes
        s.bits('110').byte(2 << 1 | 1)                # a short match: distance 2, 3 bytes
        s.bits('10').gamma(2).byte(1).gamma(2)        # right after a match the distance's high part is one lower: distance 1, 4 bytes
        s.bits('111' '0000').bits('111' '0011')       # a zero, then the byte 3 back
        want = bytearray(b'abcdefabcdX')
        for dist, n in ((6, 3), (2, 3), (1, 4)):
            for _ in range(n): want.append(want[-dist])
        want.append(0); want.append(want[-3])
        self.assertEqual(S.aplib(s.end(), len(want)), bytes(want))
        self.assertIsNone(S.aplib(s.end(), len(want) + 1))

    def test_shaders_are_single_stage_programs(self):
        vs, ps = fixture(1, (0,), 8, 0x880, False, 0x1200), fixture(1, (4,), 8, 0x880, False, 0x220)   # the vertex shader's file needs two blocks
        out = []; S.scan_blob(pak({b'1.vso': vs, b'1.fso': ps, b'names': b'no shader'}), 'main', out)
        self.assertEqual([(w, st, len(code)) for w, st, _, code in out],
                         [(f'main#KPK@{zlib.crc32(b"1.vso"):08x}', 'vs', 0x1200), (f'main#KPK@{zlib.crc32(b"1.fso"):08x}', 'ps', 0x220)])
        self.assertIn('#KPK@', S.SINGLE_STAGE)   # paired when the game draws (separable_pairs)

    def test_damaged_block_and_index_are_refused(self):
        d = pak({b'1.vso': fixture(1, (0,), 8, 0x880, False, 0x200)}, cut=4)
        with self.assertRaisesRegex(SystemExit, 'damaged block 0'): S.kpk_shaders(d, 'main')
        with self.assertRaises(SystemExit): S.kpk_shaders(d[:-6], 'main')


if __name__ == '__main__':
    unittest.main()
