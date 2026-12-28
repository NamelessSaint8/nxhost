"""REDengine 3 material and static shader caches, using generated GLSLC programs."""
import contextlib
import csv
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / 'engine/tools/fuzz'))
import fuzz_shader_split as fz

ss = fz.ss


def material_cache(programs, index=b''):
    records = bytearray()
    for shader_hash, program in enumerate(programs):
        stored = ss.zstd_mod().compress(program)
        records += struct.pack('<QBII', shader_hash, 1, len(program), len(stored))
        records += stored
    return bytes(records) + index + struct.pack('<Q4sI', len(records), b'RDHS', 3)


def static_cache(chunks):
    offset = 12 + 12 * len(chunks)
    table = bytearray(struct.pack('<4sII', b'FZLC', len(chunks), offset))
    data = bytearray()
    for i, (chunk, compressed) in enumerate(chunks):
        stored = ss.zstd_mod().compress(chunk) if compressed else chunk
        offset += len(stored)
        table += struct.pack('<III', len(stored), len(chunk), offset if i + 1 < len(chunks) else 0)
        data += stored
    return bytes(table + data)


class RedengineCaches(unittest.TestCase):
    def scan(self, name, data):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()) as log:
            path = Path(tmp) / name
            path.write_bytes(data)
            rel, keys, pairs, extra = ss.scan_file((str(path), name))
        self.assertEqual(rel, name)
        return {key: row[1:] for key, row in keys.items()}, pairs, extra, log.getvalue()

    def test_material_records_stop_at_index(self):
        vertex, pixel = fz.glslc([fz.VS]), fz.glslc([fz.PS])
        keys, pairs, extra, log = self.scan('renamed.bin', material_cache([vertex, pixel], index=fz.glslc([fz.VS, fz.PS])))
        self.assertEqual(keys, {ss.skey(*fz.VS): ('vs', *fz.VS), ss.skey(*fz.PS): ('ps', *fz.PS)})
        self.assertEqual((pairs, extra, log), (set(), {}, ''))

    def test_static_chunks_reassemble_a_paired_program(self):
        program = fz.glslc([fz.VS, fz.PS])
        data = static_cache([(program[:2], True), (program[2:199], False), (program[199:], True)])
        keys, pairs, extra, log = self.scan('staticshadernx.cache', data)
        vs, ps = ss.skey(*fz.VS), ss.skey(*fz.PS)
        self.assertEqual(keys, {vs: ('vs', *fz.VS), ps: ('ps', *fz.PS)})
        self.assertEqual((pairs, extra, log), ({(vs, ps)}, {}, ''))

    def test_static_dlc_stubs_have_no_shaders(self):
        for chunks in ([], [(bytes(28), False)], [(b'', False)]):
            with self.subTest(chunks=chunks):
                self.assertEqual(self.scan('staticshadernx.cache', static_cache(chunks)), ({}, set(), {}, ''))

    def test_loose_program_without_rdhs_footer_still_scans(self):
        data = bytes(8) + b'\x01' + fz.glslc([fz.VS])
        self.assertEqual(self.scan('shadernx.cache', data), ({ss.skey(*fz.VS): ('vs', *fz.VS)}, set(), {}, ''))

    def test_damaged_recognized_caches_report_the_file(self):
        program = fz.glslc([fz.VS])
        bad_flag = bytearray(material_cache([program]))
        bad_flag[8] = 0
        bad_next = bytearray(static_cache([(program[:199], True), (program[199:], True)]))
        struct.pack_into('<I', bad_next, 20, len(bad_next) + 1)
        bad_size = bytearray(material_cache([program]))
        struct.pack_into('<I', bad_size, 9, len(program) - 1)
        bad_frame = bytearray(static_cache([(program, True)]))
        bad_frame[24 + 4] |= 0x08  # Reserved bit in the zstd frame descriptor.
        cases = [
            ('shadernx.cache', bad_flag, 'record 0'),
            ('staticshadernx.cache', bad_next, 'chunk 0'),
            ('shadernx.cache', material_cache([program, b'no shader in record']), 'record 1'),
            ('shadernx.cache', bad_size, 'record 0'),
            ('staticshadernx.cache', bad_frame, 'chunk 0'),
        ]
        for name, data, location in cases:
            with self.subTest(name=name, location=location):
                keys, pairs, extra, log = self.scan(name, data)
                self.assertEqual((keys, pairs), ({}, set()))
                self.assertIsInstance(extra, tuple)
                self.assertEqual(extra[0], 'unreadable')
                self.assertIn(name, extra[1])
                self.assertIn(location, extra[1])
                self.assertIn('[RED]', log)

    def test_cli_writes_shader_packages_map_pairs_and_compute_facts(self):
        control = bytearray(fz.VS[0])
        struct.pack_into('<3I', control, 0x748, 8, 4, 1)
        compute = (bytes(control), ss.CS_MAGIC + fz.VS[1][4:])
        static = fz.glslc([compute])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            rom = root / 'RomFS'
            rom.mkdir()
            (rom / 'shadernx.cache').write_bytes(material_cache([fz.glslc([fz.VS, fz.PS])]))
            (rom / 'staticshadernx.cache').write_bytes(static_cache([(static[:80], True), (static[80:], True)]))
            main = root / 'main'
            main.write_bytes(b'NSO0' + bytes(0xfc))
            pkg, shader_map, facts, pairs = (root / name for name in ('pkg', 'map.tsv', 'facts.tsv', 'pairs.tsv'))
            result = subprocess.run(
                [sys.executable, REPO / 'engine/gfx/tools/shader_split.py', rom, main, pkg, shader_map, facts, pairs],
                capture_output=True, text=True, env=dict(os.environ, DM_GAME=ss.GAME.id, J='2'),
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertNotIn('[RED]', result.stdout + result.stderr)
            expected = {'vertex': fz.VS, 'pixel': fz.PS, 'compute': compute}
            lines = [line for line in shader_map.read_text().splitlines() if not line.startswith('#')]
            rows = list(csv.DictReader(lines, delimiter='\t'))
            self.assertCountEqual([row['stage'] for row in rows], expected)
            for row in rows:
                ctl, code = expected[row['stage']]
                self.assertEqual(row['dm_ctl_sha16'], ss.skey(ctl, code))
                self.assertEqual((pkg / row['package']).read_bytes()[0x38:], code + ctl)
            self.assertEqual(pairs.read_text().splitlines()[1:], [f'{ss.skey(*fz.VS)}\t{ss.skey(*fz.PS)}'])
            fact_rows = dict(line.split('\t', 1) for line in facts.read_text().splitlines()[1:])
            self.assertEqual(json.loads(fact_rows[ss.skey(*compute)]), {'local': [8, 4, 1], 'shared': 0})


if __name__ == '__main__':
    unittest.main()
