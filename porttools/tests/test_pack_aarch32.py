"""The translated boot image preserves guest module layout and zero fill."""

from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path[:0] = [str(Path(__file__).resolve().parents[2] / d) for d in ('devtools', 'porttools')]
import pack_aarch32 as packer


def make_nso(payload, ro_offset=0x2000, data_offset=0x3000, bss=0x1800):
    header = bytearray(0x100)
    header[:4] = b'NSO0'
    body = bytearray()
    for index, (address, segment) in enumerate(((0, payload * 8), (ro_offset, b'RO'), (data_offset, b'DATA'))):
        struct.pack_into('<III', header, 0x10 + 0x10 * index, 0x100 + len(body), address, len(segment))
        body.extend(segment)
    struct.pack_into('<I', header, 0x3c, bss)
    header[0x40:0x50] = payload * 16   # the start of the build ID
    return header + body


def make_npdm(flags=0x24):
    header = bytearray(0x20)
    header[:4] = b'META'
    header[0x0c] = flags
    header[0x0e] = 44
    struct.pack_into('<I', header, 0x1c, 0x100000)
    return header


class PackAArch32(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.exefs = self.root / 'ExeFS'
        self.exefs.mkdir()
        self.output = self.root / 'startup.a32'
        self.npdm = self.exefs / 'main.npdm'
        self.npdm.write_bytes(make_npdm())
        for name, payload in (('main', b'M'), ('rtld', b'R')):
            (self.exefs / name).write_bytes(make_nso(payload))

    def test_layout_and_payloads(self):
        for name, payload in (('sdk', b'S'), ('subsdk8', b'8'), ('subsdk3', b'3')):
            (self.exefs / name).write_bytes(make_nso(payload))
        (self.exefs / 'subsdk-extra').write_bytes(b'ignored')

        self.assertEqual(packer.pack(self.exefs, self.output), 15)
        image = self.output.read_bytes()
        self.assertEqual(packer.HEADER.unpack_from(image), (packer.MAGIC, 3, 15, 0x200000, 2, 44, 0x100000, b'M' * 16))
        guest_base, payload_at = 0x200000, packer.HEADER.size + 15 * 20
        for module_index, text in enumerate(b'RM38S'):
            for segment_index, (delta, span, perm, contents) in enumerate(
                ((0, 0x1000, 5, bytes([text]) * 8), (0x2000, 0x1000, 1, b'RO'), (0x3000, 0x2000, 3, b'DATA'))
            ):
                i = module_index * 3 + segment_index
                actual = struct.unpack_from('<IIIII', image, packer.HEADER.size + i * 20)
                self.assertEqual(actual, (guest_base + delta, span, perm, payload_at, len(contents)))
                self.assertEqual(image[payload_at:payload_at + len(contents)], contents)
                payload_at += len(contents)
            guest_base += 0x5000
        self.assertEqual(len(image), payload_at)

    def test_wrong_architecture_or_invalid_npdm(self):
        for header, error in ((make_npdm(0x25), '32-bit ARM'),
                              (make_npdm(0x26), 'unsupported AArch32 address space'),
                              (b'META', 'invalid NPDM')):
            with self.subTest(header=header):
                self.npdm.write_bytes(header)
                with self.assertRaisesRegex(ValueError, error):
                    packer.pack(self.exefs, self.output)
                self.assertFalse(self.output.exists())

    def test_requires_runtime_linker(self):
        (self.exefs / 'rtld').unlink()
        with self.assertRaisesRegex(ValueError, 'rtld'):
            packer.pack(self.exefs, self.output)

    def test_refuses_impossible_layout_before_decoding(self):
        with patch.object(packer.nso, 'load', side_effect=AssertionError('decoder called')):
            for module, error in ((make_nso(b'M', bss=0xffffffff), 'exceeds the AArch32 region'),
                                  (make_nso(b'M', data_offset=0x2000), 'overlapping data')):
                with self.subTest(error=error):
                    (self.exefs / 'main').write_bytes(module)
                    with self.assertRaisesRegex(ValueError, error):
                        packer.pack(self.exefs, self.output)
                    self.assertFalse(self.output.exists())

    def test_failed_module_decode_keeps_prior_output(self):
        self.output.write_bytes(b'previous')
        module = make_nso(b'M')
        (self.exefs / 'main').write_bytes(module[:-1])
        with self.assertRaisesRegex(ValueError, 'past the end of the file'):
            packer.pack(self.exefs, self.output)
        self.assertEqual(self.output.read_bytes(), b'previous')


if __name__ == '__main__':
    unittest.main()
