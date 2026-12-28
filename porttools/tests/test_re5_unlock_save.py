"""Resident Evil 5 Switch unlocks against synthetic saves with a valid checksum."""

from pathlib import Path
import runpy
import struct
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[2] / 'devtools/re5_unlock_save.py'
TOOL = runpy.run_path(str(SCRIPT))


def save_checksum(data):
    return sum(int.from_bytes(data[i:i + 4], 'little') for i in range(0x38, 0x56B4, 4)) % (1 << 32)


def synthetic_save():
    data = bytearray((i % 251 for i in range(26072)))
    data[:0x38] = bytes.fromhex(
        '00000000 00000000 08000000 00000000 18000000 00000000 98e77fc3 0c000000 '
        'b0650000 00000000 00100619 d8650000 00000000 00000000'
    )
    struct.pack_into('<5IQ', data, 0x1F8, 0x80000000, 0x80000000, 0x80000000,
                     0x80000000, 0x80000000, 0x8000000000000000)
    struct.pack_into('<I', data, 0x30, save_checksum(data))
    return bytes(data)


class ResidentEvil5Save(unittest.TestCase):
    def test_unlocks_keep_unknown_bits_and_progress(self):
        original = synthetic_save()
        edited = TOOL['unlock'](original)
        self.assertEqual(struct.unpack_from('<5IQ', edited, 0x1F8), (
            0x8000000F, 0x8000000F, 0x8000000F, 0x8007FFFF, 0x80000FFF, 0x80003FFFFFFFFFFF,
        ))
        self.assertEqual(struct.unpack_from('<I', edited, 0x30)[0], save_checksum(edited))
        self.assertEqual(edited[:0x30], original[:0x30])
        self.assertEqual(edited[0x34:0x1F8], original[0x34:0x1F8])
        self.assertEqual(edited[0x214:], original[0x214:])
        self.assertEqual(TOOL['unlock'](edited), edited)

    def test_optional_currency_uses_little_endian_fields(self):
        original = synthetic_save()
        unlocked = TOOL['unlock'](original)
        edited = TOOL['unlock'](original, money=99_999_999, points=9_999_999)
        self.assertEqual(struct.unpack_from('<2I', edited, 0x268), (99_999_999, 9_999_999))
        self.assertEqual(edited[0x34:0x268], unlocked[0x34:0x268])
        self.assertEqual(edited[0x270:], unlocked[0x270:])
        self.assertEqual(struct.unpack_from('<I', edited, 0x30)[0], save_checksum(edited))
        with self.assertRaisesRegex(ValueError, 'Money'):
            TOOL['unlock'](edited, money=-1)
        with self.assertRaisesRegex(ValueError, 'Exchange points'):
            TOOL['unlock'](edited, points=10_000_000)

    def test_rejects_bad_size_bad_header_and_bad_checksum(self):
        original = synthetic_save()
        with self.assertRaisesRegex(ValueError, 'format header'):
            TOOL['unlock'](original[:-1])
        with self.assertRaisesRegex(ValueError, 'format header'):
            TOOL['unlock'](b'X' + original[1:])
        with self.assertRaisesRegex(ValueError, 'checksum'):
            damaged = bytearray(original)
            damaged[0x56B3] ^= 1
            TOOL['unlock'](damaged)

    def test_output_must_be_new_and_original_stays_intact(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / 'savedata.bin'
            output = source.with_name('edited.bin')
            original = synthetic_save()
            source.write_bytes(original)
            TOOL['write_copy'](source, output, money=123, points=456)
            written = output.read_bytes()
            self.assertEqual(struct.unpack_from('<2I', written, 0x268), (123, 456))
            for destination in (source, output):
                with self.assertRaises(FileExistsError):
                    TOOL['write_copy'](source, destination)
            self.assertEqual(source.read_bytes(), original)
            self.assertEqual(output.read_bytes(), written)


if __name__ == '__main__':
    unittest.main()
