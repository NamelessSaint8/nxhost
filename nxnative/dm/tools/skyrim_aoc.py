#!/usr/bin/env python3
"""Supply the Creation list for Skyrim's Switch Anniversary Upgrade marker."""
import argparse
import os
from pathlib import Path
import re
import tempfile

import romfs
import romfs_image


TITLE = 0x01000A10041EA000
UPGRADE = 0x01000A10041EB009
BUILD = bytes.fromhex('771bdfb65f8d0af7203ad4dfeeb548fa')
IMAGE = '9.img'
STOCK = 'Skyrim.ccc'
MARKER = 'Skyrim_aoc.ccc'
MARKER_CONTENT = b'Skyrim.ccc'
PLUGIN_NAME = re.compile(r'cc[A-Za-z0-9_-]+\.(?:esm|esl)')


def manifest_for(app, extraction):
    """Return the Creation list for the verified game build and complete asset set."""
    if app != TITLE or extraction is None:
        return None
    with (extraction / 'ExeFS/main').open('rb') as f:
        header = f.read(0x50)
    if header[:4] != b'NSO0' or header[0x40:] != BUILD:
        return None
    data = romfs.source(extraction) / 'Data'
    try:
        stock = (data / STOCK).read_text(encoding='ascii').splitlines()
        files = {p.name for p in data.iterdir() if p.is_file()}
    except (FileNotFoundError, UnicodeError):
        return None
    paired = [name for name in files if PLUGIN_NAME.fullmatch(name) and name[:-4] + '.bsa' in files]
    plugins = {name.casefold(): name for name in paired}
    stock = [name.casefold() for name in stock]
    stock_keys = set(stock)
    if len(paired) != 75 or len(plugins) != 75 or len(stock) != 4 or len(stock_keys) != 4 or stock_keys - plugins.keys():
        return None
    # Keep Bethesda's order for the four bundled Creations. None of the remaining
    # plugins names another Creation as a master on this build.
    order = stock + sorted(plugins.keys() - stock_keys)
    return ('\r\n'.join(plugins[name] for name in order) + '\r\n').encode('ascii')


def rewrite_marker(source, destination, manifest):
    """Replace only the literal Skyrim marker. A different DLC image is left alone."""
    image = romfs.Image(source)
    children = dict(image.children(0))
    if image.count != 3 or children.keys() != {STOCK, MARKER}:
        return False
    for name, index in children.items():
        _, size, _, _, is_file, damaged = image.entry(index)
        if not is_file or damaged or size != len(MARKER_CONTENT):
            return False
        if (romfs.Path(source) / name).read_bytes() != MARKER_CONTENT:
            return False
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as work:
        tree = Path(work) / 'romfs'
        tree.mkdir()
        (tree / STOCK).write_bytes(MARKER_CONTENT)
        (tree / MARKER).write_bytes(manifest)
        output = Path(work) / IMAGE
        romfs_image.pack(tree, output)
        os.replace(output, destination)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('extraction', type=Path, help='selected extraction with ExeFS/main and RomFS.img')
    parser.add_argument('source', type=Path, help='original Anniversary Upgrade 9.img')
    parser.add_argument('output', type=Path, help='new 9.img to write')
    args = parser.parse_args()
    if args.source.resolve() == args.output.resolve():
        parser.error('give a separate output path for the derived image')
    try:
        manifest = manifest_for(TITLE, args.extraction)
        if manifest is None or not rewrite_marker(args.source, args.output, manifest):
            parser.exit(1, 'Skyrim build, Creation files or Anniversary Upgrade marker did not match\n')
    except (OSError, ValueError, RuntimeError) as error:
        parser.exit(1, f'{error}\n')
    print(f'{len(manifest.splitlines())} Creations in {args.output}')


if __name__ == '__main__':
    main()
