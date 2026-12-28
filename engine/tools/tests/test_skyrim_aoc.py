"""The Switch Anniversary package is adapted only with the matching game and marker."""
import importlib.util
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO / 'engine/tools'))
import romfs
import romfs_image
import skyrim_aoc

spec = importlib.util.spec_from_file_location('build_ipa_from_nsp', REPO / 'porttools/build_ipa_from_nsp.py')
if spec is None or spec.loader is None:
    raise ImportError('porttools/build_ipa_from_nsp.py')
nsp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nsp)


class SkyrimAnniversary(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.game = self.root / 'chosen-update'
        self.main = self.game / 'ExeFS/main'
        self.main.parent.mkdir(parents=True)
        self.main.write_bytes(b'NSO0' + bytes(0x3c) + skyrim_aoc.BUILD)
        self.data = self.game / 'RomFS/Data'
        self.data.mkdir(parents=True)
        self.plugins = [f'ccFixture{index:02}.{"esm" if index % 2 else "esl"}' for index in range(75)]
        for name in self.plugins:
            (self.data / name).touch()
            (self.data / (Path(name).stem + '.bsa')).touch()
        self.stock = [self.plugins[index] for index in (71, 2, 1, 3)]
        (self.data / skyrim_aoc.STOCK).write_bytes(('\r\n'.join(self.stock)).encode())
        romfs_image.pack(self.data.parent, self.game / 'RomFS.img')
        shutil.rmtree(self.data.parent)
        self.marker = self.root / 'marker'
        self.marker.mkdir()
        for name in (skyrim_aoc.STOCK, skyrim_aoc.MARKER):
            (self.marker / name).write_bytes(skyrim_aoc.MARKER_CONTENT)
        self.raw = self.root / 'stock.img'
        romfs_image.pack(self.marker, self.raw)

    def test_complete_list_preserves_stock_order_and_only_replaces_marker(self):
        manifest = skyrim_aoc.manifest_for(skyrim_aoc.TITLE, self.game)
        want = self.stock + [name for name in self.plugins if name not in self.stock]
        self.assertEqual(manifest.decode().splitlines(), want)
        dst = self.root / 'derived' / '9.img'
        self.assertTrue(skyrim_aoc.rewrite_marker(self.raw, dst, manifest))
        self.assertEqual((romfs.Path(dst) / skyrim_aoc.MARKER).read_bytes(), manifest)
        self.assertEqual((romfs.Path(dst) / skyrim_aoc.STOCK).read_bytes(), skyrim_aoc.MARKER_CONTENT)
        self.assertEqual((romfs.Path(self.raw) / skyrim_aoc.MARKER).read_bytes(), skyrim_aoc.MARKER_CONTENT)

    def test_another_title_build_or_marker_does_not_apply(self):
        self.assertIsNone(skyrim_aoc.manifest_for(0, self.game))
        self.main.write_bytes(b'NSO0' + bytes(0x4c))
        self.assertIsNone(skyrim_aoc.manifest_for(skyrim_aoc.TITLE, self.game))
        (self.marker / skyrim_aoc.MARKER).write_bytes(b'already has a list')
        romfs_image.pack(self.marker, self.raw)
        dst = self.root / 'untouched.img'
        self.assertFalse(skyrim_aoc.rewrite_marker(self.raw, dst, b'replacement'))
        self.assertFalse(dst.exists())

    def test_packer_reuses_matching_inputs_and_reverts_for_another_build(self):
        nsp_file = self.root / 'upgrade.nsp'
        nsp_file.write_bytes(b'package')
        pack_args = ('nx', 'keys', REPO, self.root, skyrim_aoc.TITLE,
                     {'dlc': [(skyrim_aoc.UPGRADE, 0, nsp_file)]}, self.root / 'logs')

        def extract(cmd, *_args, **_kwargs):
            image = cmd[4]
            image.parent.mkdir(exist_ok=True)
            shutil.copyfile(self.raw, image)

        with mock.patch.object(nsp, 'run', side_effect=extract) as run:
            dst = nsp.extract_aoc(*pack_args, game=self.game)
            image = romfs.Path(dst / '9.img')
            self.assertEqual(len((image / skyrim_aoc.MARKER).read_bytes().splitlines()), 75)
            self.assertEqual(run.call_args.args[0][-1], f'{skyrim_aoc.UPGRADE:016x}')
            self.assertEqual(nsp.extract_aoc(*pack_args, game=self.game), dst)
            self.assertEqual(run.call_count, 1)
            self.main.write_bytes(b'NSO0' + bytes(0x4c))
            self.assertEqual(nsp.extract_aoc(*pack_args, game=self.game), dst)
            self.assertEqual(run.call_count, 2)
            self.assertEqual((image / skyrim_aoc.MARKER).read_bytes(), skyrim_aoc.MARKER_CONTENT)


if __name__ == '__main__':
    unittest.main()
