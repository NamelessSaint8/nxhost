#!/usr/bin/env python3
"""Unlock bonus entries in a copy of a Resident Evil 5 Switch save."""

import argparse
from pathlib import Path
import struct


SAVE_SIZE = 0x65D8
CHECKSUM_OFFSET = 0x30
PAYLOAD_OFFSET = 0x38
CHECKSUM_END = 0x56B4
HEADER = struct.pack('<12I', 0, 0, 8, 0, 24, 0, 0xC37FE798, 12, 0x65B0, 0, 0x19061000, SAVE_SIZE)

# The Switch's plaintext save stores these unlock fields 0xD4 bytes after
# their offsets in the decoded Steam format. Use masks to preserve other bits.
UNLOCK_FIELDS = (
    (0x1F8, '<I', 0xF),           # Chris costumes
    (0x1FC, '<I', 0xF),           # Sheva costumes
    (0x200, '<I', 0xF),           # Scene filters
    (0x204, '<I', 0x7FFFF),       # Infinite-ammo bonus entries
    (0x208, '<I', 0xFFF),         # Bonus files
    (0x20C, '<Q', 0x3FFFFFFFFFFF),  # Figures
)
MONEY_OFFSET, MAX_MONEY = 0x268, 99_999_999
POINTS_OFFSET, MAX_POINTS = 0x26C, 9_999_999


def checksum(data):
    # The Switch save appends a separate record after this checksummed region.
    return sum(word for word, in struct.iter_unpack('<I', data[PAYLOAD_OFFSET:CHECKSUM_END])) & 0xFFFFFFFF


def unlock(data, *, money=None, points=None):
    if len(data) != SAVE_SIZE or data[:CHECKSUM_OFFSET] != HEADER or data[0x34:PAYLOAD_OFFSET] != b'\0' * 4:
        raise ValueError('Expected a 26,072-byte Resident Evil 5 Switch save with the matching format header.')
    if struct.unpack_from('<I', data, CHECKSUM_OFFSET)[0] != checksum(data):
        raise ValueError('Save checksum mismatch.')
    if money is not None and not 0 <= money <= MAX_MONEY:
        raise ValueError(f'Money must be between 0 and {MAX_MONEY:,}.')
    if points is not None and not 0 <= points <= MAX_POINTS:
        raise ValueError(f'Exchange points must be between 0 and {MAX_POINTS:,}.')

    edited = bytearray(data)
    for offset, fmt, mask in UNLOCK_FIELDS:
        value, = struct.unpack_from(fmt, edited, offset)
        struct.pack_into(fmt, edited, offset, value | mask)
    if money is not None:
        struct.pack_into('<I', edited, MONEY_OFFSET, money)
    if points is not None:
        struct.pack_into('<I', edited, POINTS_OFFSET, points)
    struct.pack_into('<I', edited, CHECKSUM_OFFSET, checksum(edited))
    return bytes(edited)


def write_copy(source, destination, *, money=None, points=None):
    with source.open('rb') as save:
        data = save.read(SAVE_SIZE + 1)
    edited = unlock(data, money=money, points=points)

    # Exclusive creation protects the source and any existing backup.
    out = destination.open('xb')
    try:
        with out:
            out.write(edited)
    except OSError:
        destination.unlink(missing_ok=True)
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='copy of the Switch savedata.bin')
    parser.add_argument('destination', type=Path, help='new file for the edited save')
    parser.add_argument('--money', type=int, help='set money in the copy')
    parser.add_argument('--points', type=int, help='set exchange points in the copy')
    args = parser.parse_args(argv)
    try:
        write_copy(args.source, args.destination, money=args.money, points=args.points)
    except (OSError, ValueError) as exc:
        parser.exit(1, f'{exc}\n')
    print(f'Wrote {args.destination}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
