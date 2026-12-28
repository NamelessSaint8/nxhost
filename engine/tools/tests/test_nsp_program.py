"""An explicit program uses its parent's package and keeps its own survey and extraction."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest import mock

REPO = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location('build_ipa_from_nsp', REPO / 'porttools/build_ipa_from_nsp.py')
nsp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nsp)
import romfs_image

APP = 0x0100123456780000
FIRST, SECOND = APP + 1, APP + 2


class ProgramSelection(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.base = self.root / 'collection.nsp'
        self.base.touch()
        self.enterContext(mock.patch.object(nsp, 'PROG'))
        self.enterContext(mock.patch.object(nsp, 'say'))

    def test_survey_uses_selected_program_directory_and_parent_package(self):
        update = self.root / 'update.nsp'
        family = {'base': self.base, 'updates': [(1, update)], 'dlc': []}
        with mock.patch.object(nsp, 'build_nx_extract', return_value='nx'), \
             mock.patch.object(nsp, 'run', side_effect=nsp.BuildError('stop after selection')) as run:
            for program in (FIRST, SECOND):
                with self.assertRaisesRegex(nsp.BuildError, 'stop after selection'):
                    nsp.survey(self.root, program, family, 'keys', REPO, 'python', {}, parent_app=APP)
                work = self.root / f'{program:016X}_survey'
                run.assert_called_with(['nx', 'keys', self.base, update, work / 'extract.partial', '--manifest',
                                        '--app', f'{APP:016x}', '--program', f'{program:016x}'],
                                       work / 'logs/extract.log', env={})

    def extract(self, program, parent=None):
        return nsp.extract('nx', 'keys', self.root / 'extract', 'v0', self.base, None, None,
                           self.root / 'logs', {'romfs_marker': 'shared.asset'}, program, parent_app=parent)

    def write_extraction(self, command, log, **kwargs):
        dst = command[4]
        selector = command[6:]
        (dst / 'ExeFS').mkdir(parents=True)
        (dst / 'ExeFS/main').write_text(' '.join(selector))
        assets = self.root / 'assets'
        assets.mkdir(exist_ok=True)
        (assets / 'shared.asset').touch()
        romfs_image.pack(assets, dst / 'RomFS.img')

    def test_cache_reuses_only_the_same_parent_and_program(self):
        with mock.patch.object(nsp, 'run', side_effect=self.write_extraction) as run:
            # The unstamped default cache and every program have the same RomFS marker.
            for parent, program in ((None, APP), (APP, FIRST), (APP, SECOND), (APP + 0x1000, SECOND), (None, APP)):
                with self.subTest(parent=parent, program=program):
                    run.reset_mock()
                    dst = self.extract(program, parent)
                    self.extract(program, parent)
                    run.assert_called_once()
                    flags = ['--app', f'{APP:016x}'] if parent is None else ['--app', f'{parent:016x}', '--program', f'{program:016x}']
                    self.assertEqual((dst / 'ExeFS/main').read_text(), ' '.join(flags))

    def test_failed_selection_preserves_previous_extraction(self):
        with mock.patch.object(nsp, 'run', side_effect=self.write_extraction):
            dst = self.extract(FIRST, APP)
        previous = (dst / 'ExeFS/main').read_text()
        with mock.patch.object(nsp, 'run', side_effect=nsp.BuildError('no such program')) as run:
            with self.assertRaisesRegex(nsp.BuildError, 'no such program'):
                self.extract(SECOND, APP)
            self.assertEqual(self.extract(FIRST, APP), dst)
            run.assert_called_once()
        self.assertEqual((dst / 'ExeFS/main').read_text(), previous)


if __name__ == '__main__':
    unittest.main()
