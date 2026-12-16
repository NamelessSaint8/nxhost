"""Read the snapshot's raw and LZ4B files with per-file integrity checks."""
import argparse
import hashlib
import struct
from pathlib import Path

import lz4.block
import pack_nup

EXPECTED_TOC = bytes.fromhex('b950fe5cb0c1de1df2c9635773e0fe056ee3101f0489e0e643f58e629d875486')


class Snapshot(pack_nup.Nup):
    def copy(self, index, output):
        name, size, expected, start, extent, codec = self.files[index]
        if codec != 2:
            return super().copy(index, output)
        magic, shift, count, flags = struct.unpack_from('<4sIII', self.mm, start)
        if magic != b'LZ4B' or flags or not 12 <= shift <= 16:
            raise pack_nup.Error(f'{name!r}: invalid LZ4B header')
        block_size = 1 << shift
        table_end = 16 + (count + 1) * 8
        if count != (size + block_size - 1) // block_size or table_end > extent:
            raise pack_nup.Error(f'{name!r}: invalid LZ4B block count')
        offsets = struct.unpack_from(f'<{count + 1}Q', self.mm, start + 16)
        if offsets[0] != table_end or offsets[-1] != extent:
            raise pack_nup.Error(f'{name!r}: invalid LZ4B extent')
        digest = hashlib.sha256()
        for block, (first, last) in enumerate(zip(offsets, offsets[1:])):
            raw_size = min(block_size, size - block * block_size)
            if not table_end <= first < last <= extent or last - first > raw_size:
                raise pack_nup.Error(f'{name!r}: invalid LZ4B block {block}')
            chunk = self.mm[start + first:start + last]
            if len(chunk) < raw_size:
                chunk = lz4.block.decompress(chunk, uncompressed_size=raw_size)
            if len(chunk) != raw_size:
                raise pack_nup.Error(f'{name!r}: incorrect expanded LZ4B block size')
            digest.update(chunk)
            output.write(chunk)
        if digest.digest() != expected:
            raise pack_nup.Error(f'{name!r}: SHA-256 mismatch')
        return size


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('archive', type=Path)
    parser.add_argument('work', type=Path)
    parser.add_argument('--pack-image', action='store_true')
    args = parser.parse_args()
    with Snapshot(args.archive) as archive:
        if archive.toc_sha != EXPECTED_TOC:
            parser.error('this recipe requires the Fallout 4 Anniversary Edition 1.11.290.0 snapshot')
        app, package, updates, dlc = pack_nup.scan(archive)
        if not package or updates or dlc:
            parser.error('expected a single complete snapshot')
        extract = args.work / 'extract/v0'
        if args.pack_image:
            pack_nup.pack_version(archive, package, package, app, extract, say=lambda line: print(line, flush=True))
            return
        pack_nup.exefs(archive, package, extract / 'ExeFS')
        pack_nup.control(package, extract)
        data = next(i for name, is_dir, i in archive.children(package.romfs) if name == b'Data' and is_dir)
        shader_name = 'Fallout4 - Shaders.ba2'
        shader = archive.child(data, shader_name.encode())
        shader_path = args.work / 'shader-inputs' / 'Data' / shader_name
        shader_path.parent.mkdir(parents=True, exist_ok=True)
        with shader_path.open('wb') as destination:
            archive.copy(shader, destination)
        ini = archive.child(package.romfs, b'Fallout4.ini')
        with (args.work / 'Fallout4.ini').open('wb') as destination:
            archive.copy(ini, destination)
        manifest = args.work / 'romfs-files.tsv'
        with manifest.open('w') as output:
            def walk(directory, parent):
                for name, is_dir, index in archive.children(directory):
                    path = parent + '/' + name.decode()
                    if is_dir:
                        walk(index, path)
                    else:
                        print(index, archive.files[index][1], path, sep='\t', file=output)

            walk(package.romfs, '')
        print(f'{app:016X}, NUP package v{package.version}, display {package.meta()[4].decode()}, {archive.tree_bytes(package.romfs):,} RomFS bytes')


if __name__ == '__main__':
    main()
