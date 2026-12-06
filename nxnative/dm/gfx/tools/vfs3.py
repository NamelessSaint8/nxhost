"""Read shader assets from Level-5's VFS3 archives with stripped zstd blocks."""

import struct

HEADER = b'VFS3\x10\0\0\0\x01\0\0\0'
FILE = struct.Struct('<QQQ4xIIhh')
SHADER_EXTENSIONS = (b'.vfxo', b'.pfxo', b'.gfxo', b'.cfxo')
MAX_SHADER = 16 << 20
MAX_BLOCK = 128 << 10


def shader_members(source, label, *, red, zstd_mod):
    """Yield (filename, shader asset) pairs, without decoding other resources."""
    where = f'{label} VFS3'
    archive_size = source.seek(0, 2)

    def read(at, length):
        if not 0 <= at <= archive_size or not 0 <= length <= archive_size - at:
            red(f'{where}: {length:#x} bytes at {at:#x} lie outside the archive')
        source.seek(at)
        data = source.read(length)
        if len(data) != length:
            red(f'{where}: incomplete read at {at:#x}')
        return data

    def field(fmt, at):
        return struct.unpack(fmt, read(at, struct.calcsize(fmt)))

    nfolders, = field('<I', 12)
    files_at = 16 + 28 * nfolders
    nfiles, = field('<I', files_at)
    files_at += 4
    files_end = files_at + FILE.size * nfiles
    chunks_at, dicts_at, names_at = field('<3Q', files_end)
    payload = (files_end + 24 + 15) & ~15
    if not payload <= chunks_at < dicts_at < names_at < archive_size:
        red(f'{where}: invalid table offsets')

    count, = field('<I', names_at)
    if count != nfiles or count > (archive_size - names_at - 4) // 4:
        red(f'{where}: invalid file name count {count}')
    names, pos = {}, names_at + 4
    for index in range(nfiles):
        length, = field('<I', pos)
        pos += 4
        if length > archive_size - pos:
            red(f'{where}: file name {index} exceeds the name table')
        if length >= 5 and read(pos + length - 5, 5) in SHADER_EXTENSIONS:
            names[index] = read(pos, length).decode('utf-8', errors='replace')
        pos += length
    if not names:
        return

    chunk_bytes, = field('<I', chunks_at)
    if chunks_at + 4 + chunk_bytes != dicts_at:
        red(f'{where}: chunk table does not end at the dictionary table')
    chunks, pos = {}, chunks_at + 4
    for index in range(nfiles):
        length, = field('<I', pos)
        pos += 4
        if length % 4 or length > dicts_at - pos:
            red(f'{where}: invalid chunk list for file {index}')
        if index in names:
            if length > MAX_SHADER:
                red(f'{where}: chunk list for {names[index]} is too large')
            chunks[index] = (pos, length)
        pos += length
    if pos != dicts_at:
        red(f'{where}: wrong number of chunk lists')

    zstd = zstd_mod()
    ndicts, dict_bytes = field('<2I', dicts_at)
    pos = dicts_at + 8
    if pos + dict_bytes != names_at or ndicts > dict_bytes // 4:
        red(f'{where}: invalid dictionary table size')
    dictionaries = []
    for index in range(ndicts):
        length, = field('<I', pos)
        pos += 4
        if length > min(names_at - pos, MAX_SHADER):
            red(f'{where}: invalid size of dictionary {index}')
        dictionaries.append((pos, length))
        pos += length
    if pos != names_at:
        red(f'{where}: wrong number of dictionaries')

    decoded_dicts = {}
    for record in range(files_at, files_end, FILE.size):
        off, stored, decoded, index, folder, method, dictionary = FILE.unpack(read(record, FILE.size))
        if index >= nfiles or folder >= nfolders:
            red(f'{where}: invalid file or directory index at {record:#x}')
        if index not in names:
            continue
        name = f'#{index}/{names.pop(index)}'
        at = payload + off
        if not 0 < stored <= decoded <= MAX_SHADER or stored > chunks_at - at:
            red(f'{where}{name}: invalid shader asset range')
        if stored == decoded:
            yield name, read(at, stored)
            continue
        if method != 3 or not -1 <= dictionary < ndicts:
            red(f'{where}{name}: unsupported compression method or dictionary')
        pos, length = chunks[index]
        sizes = field(f'<{length // 4}i', pos)
        if sum(map(abs, sizes)) != stored or any(not 0 < abs(size) <= MAX_BLOCK for size in sizes):
            red(f'{where}{name}: invalid zstd block lengths')

        # The game stores zstd block bodies with signed sizes (negative for
        # raw blocks). Recreate a single-segment frame with its decoded size.
        blocks = read(at, stored)
        start = 0
        frame = bytearray(b'\x28\xb5\x2f\xfd\xa0' + struct.pack('<I', decoded))
        for i, size in enumerate(sizes, 1):
            n = abs(size)
            header = (n << 3) | (4 if size > 0 else 0) | (i == len(sizes))
            frame.extend(header.to_bytes(3, 'little'))
            frame.extend(blocks[start:start + n])
            start += n
        try:
            if dictionary >= 0 and dictionary not in decoded_dicts:
                pos, length = dictionaries[dictionary]
                decoded_dicts[dictionary] = zstd.ZstdDict(read(pos, length))
            decoder = zstd.ZstdDecompressor(decoded_dicts.get(dictionary))
            body = decoder.decompress(frame, max_length=decoded + 1)
        except (ValueError, zstd.ZstdError) as error:
            red(f'{where}{name}: invalid zstd data: {error}')
        if not decoder.eof or decoder.unused_data or len(body) != decoded:
            red(f'{where}{name}: zstd output does not match the declared size {decoded}')
        yield name, body
    if names:
        red(f'{where}: missing records for {len(names)} shader assets')
