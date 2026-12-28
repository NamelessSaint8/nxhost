"""Gzip-compressed one-stage BNSH files in a shader package (Valkyria Chronicles 4). Built here, without game data."""
import gzip, struct, sys, unittest
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[3] / 'porttools/shaders')]
from test_nvn2_bnsh import S, fixture


def stage(slot, size): return fixture(1, (slot,), 8, 0x880, False, size)   # the code size tells one shader from another
def pack(*blobs): return b'HSPK' + b''.join(b'NSGZ    ' + struct.pack('<Q', len(z)) + z + b'\0' * 3 for z in map(gzip.compress, blobs))


class Nsgz(unittest.TestCase):
    def test_nth_vertex_and_pixel_shader_of_a_group_pair(self):
        out = []
        S.scan_blob(pack(stage(0, 0x200), stage(0, 0x210), stage(4, 0x220), stage(4, 0x230), b'not a shader', stage(0, 0x240), stage(4, 0x250)), '/a.hsg', out)
        self.assertEqual([(w, st, len(code)) for w, st, _, code in out],
                         [('/a.hsg#NSGZ@0#var0', 'vs', 0x200), ('/a.hsg#NSGZ@0#var1', 'vs', 0x210), ('/a.hsg#NSGZ@0#var0', 'ps', 0x220),
                          ('/a.hsg#NSGZ@0#var1', 'ps', 0x230), ('/a.hsg#NSGZ@1#var0', 'vs', 0x240), ('/a.hsg#NSGZ@1#var0', 'ps', 0x250)])
        key = {len(code): S.skey(ctl, code) for _, _, ctl, code in out}
        self.assertEqual(S.var_pairs(out), {(key[0x200], key[0x220]), (key[0x210], key[0x230]), (key[0x240], key[0x250])})

    def test_uneven_group_and_cut_stream_are_refused(self):
        with self.assertRaisesRegex(SystemExit, '2 vertex and 1 pixel'): S.nsgz_shaders(pack(stage(0, 0x200), stage(0, 0x210), stage(4, 0x220)), '/a.hsg')
        with self.assertRaisesRegex(SystemExit, 'lie outside'): S.nsgz_shaders(pack(stage(0, 0x200))[:-0x20], '/a.hsg')


if __name__ == '__main__':
    unittest.main()
