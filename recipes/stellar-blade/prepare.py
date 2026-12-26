"""Unpack the Stellar Blade Complete Edition 1.0.0 snapshot: the program, the icon and one RomFS image. Every file read is checked against its SHA-256.

Usage: prepare.py <snapshot.nup> <work directory>   (writes <work>/extract/v0)"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'fallout4/snapshot'))
import pack_nup
from read_snapshot import Snapshot

EXPECTED_TOC = '33d015bf3e8f09c32a26a009eccae385ceaf7c65c526dc992f3bbeb980dae9e6'

archive_path, work = Path(sys.argv[1]), Path(sys.argv[2])
with Snapshot(archive_path) as archive:
    if archive.toc_sha.hex() != EXPECTED_TOC:
        # Another packing of the same dump is fine: the build IDs are checked before anything slow runs.
        print('note: not the reference snapshot; the result can differ from the reference hashes')
    app, package, updates, dlc = pack_nup.scan(archive)
    if app != 0x0400341027E14000 or not package or updates or dlc:
        sys.exit('this recipe needs the complete 1.0.0 snapshot of Stellar Blade Complete Edition, without updates')
    pack_nup.pack_version(archive, package, package, app, work / 'extract/v0', say=lambda line: print(line, flush=True))
if not (work / 'extract/v0/icon.jpg').is_file():
    sys.exit('the snapshot carries no icon, which the app needs: pack it again with an icon')
