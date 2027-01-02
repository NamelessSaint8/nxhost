"""Program selection and the Android guest Vulkan gate, without a game or a device."""
import hashlib
from pathlib import Path
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from porter import lock, pipeline


class GuestVulkan(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch.object(pipeline.config, 'load', return_value={}))
        self.enterContext(patch.object(pipeline, 'say'))
        self.progress = self.enterContext(patch.object(pipeline, 'PROG'))
        self.port = pipeline.Port(pipeline.Options(folder=Path('.'), experimental=True))
        self.port.game = Path('game')
        self.port.g = Mock()
        self.port.g.words.return_value = ['main', 'subsdk0']
        self.port.app_name = 'Test'
        self.enterContext(patch.object(pipeline.profile_guess, 'build_sources',
                                      return_value={'graphics': ('vulkan', 'guest Vulkan imports')}))
        self.load = self.enterContext(patch.object(pipeline.profile_guess, 'nso', side_effect=lambda path: (path.name,)))
        self.symbols = {'main': [('vkCreateInstance', False, 1)], 'subsdk0': []}
        self.enterContext(patch.object(pipeline.profile_guess.nso_syms, 'dynsyms', side_effect=self.symbols.__getitem__))

    def test_allows_bridged_commands_and_ignores_definitions_and_non_vulkan_imports(self):
        self.symbols['subsdk0'] = [(s, False, 1) for s in ('vkCmdDraw', 'vkCreateBuffer', 'vkDestroyBuffer', 'vkCmdPipelineBarrier', 'malloc')]
        self.symbols['subsdk0'].append(('vkDefinedInsideTheGuest', True, 1))
        self.port.check_graphics()
        self.assertTrue(self.port.guest_vulkan)
        self.progress.add.assert_called_once_with(-1)

    def test_rejects_unknown_command_in_secondary_module(self):
        self.symbols['subsdk0'] = [('vkUnsupportedExample', False, 1)]
        with self.assertRaisesRegex(pipeline.BuildError, r'subsdk0.*vkUnsupportedExample'):
            self.port.check_graphics()
        self.assertFalse(self.port.guest_vulkan)
        self.progress.add.assert_not_called()

    def test_vulkan_requires_experimental_opt_in(self):
        self.port.o.experimental = False
        with self.assertRaisesRegex(pipeline.BuildError, 'requires --experimental'):
            self.port.check_graphics()
        self.load.assert_not_called()
        self.assertFalse(self.port.guest_vulkan)

    def test_shader_directory_requires_android_experimental_debug_and_direct_vulkan(self):
        self.port.o.guest_vulkan_shaders = Path('overrides')
        for platform, experimental, debug in [('mac-app', True, True), ('both', True, True),
                                               ('android', False, True), ('android', True, False)]:
            with self.subTest(platform=platform, experimental=experimental, debug=debug):
                self.port.o.platform, self.port.o.experimental, self.port.o.debug = platform, experimental, debug
                with self.assertRaisesRegex(pipeline.BuildError, 'requires --platform android --experimental --debug'):
                    self.port._preflight()
        self.port.o.debug = True
        with patch.object(pipeline.profile_guess, 'build_sources', return_value={'graphics': ('nvn', 'NVN imports')}):
            with self.assertRaisesRegex(pipeline.BuildError, 'direct Vulkan game'): self.port.check_graphics()


class ComponentOutputs(unittest.TestCase):
    app = 0x0100123456780000

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        base = self.root / 'collection.nsp'
        base.touch()
        self.family = {'base': base, 'updates': [], 'dlc': [(self.app + 0x1001, 0, self.root / 'dlc.nsp')]}
        self.enterContext(patch.object(pipeline.config, 'load', return_value={}))
        self.enterContext(patch.object(pipeline, 'say'))
        self.enterContext(patch.object(pipeline, 'PROG'))
        self.enterContext(patch.object(pipeline.nsp, 'scan_nsps', return_value=(self.app, self.family)))
        self.enterContext(patch.object(pipeline.nsp, 'package_title_reader'))
        self.take = self.enterContext(patch.object(lock, 'take'))

    def port(self, index):
        port = pipeline.Port(pipeline.Options(folder=self.root, out=self.root, program_index=index))
        port.begin()
        port.g = Mock(id=f'{port.app:016X}', title_id=port.app, dir=self.root / 'profile')
        port.g.get.side_effect = {'ipa': 'Collection.ipa', 'name': 'Collection'}.get
        port.app_name = 'Collection'
        return port

    def test_work_locks_and_android_outputs_are_distinct_even_with_shared_labels(self):
        def make_apk(cmd, *args, **kwargs):
            cmd[3].touch()

        self.enterContext(patch.object(pipeline.nsp, 'run', side_effect=make_apk))
        self.enterContext(patch.object(pipeline.paths, 'signing_key', return_value='key'))
        self.enterContext(patch.object(pipeline.Port, 'icon', return_value=None))
        self.enterContext(patch.object(pipeline.standards, 'summary', return_value=''))
        pack = self.enterContext(patch.object(pipeline.datapack, 'build', return_value={'files': 0, 'bytes': 0}))
        for index in (0, 1, 2):
            with self.subTest(index=index):
                port = self.port(index)
                self.assertEqual(port.work, self.root / f'{self.app + index:016X}_build')
                self.take.assert_called_with(port.work, 'port')
                self.assertEqual(port.parent_app, self.app if index else None)
                port.package, port.pkg_ver, port.display, port.lang = 'org.test.collection', 'v0', '1.0', 'en-US'
                port.fps_env, port.fps_files, port.ap = [], {}, SimpleNamespace(landscape=True)
                port.game, port.so, port.patched = port.work, port.work / 'host.so', port.work / 'patched'
                port.logs, port.aoc, port.dmsv = port.work / 'logs', None, None
                port.apk()
                port.data()
                stem = 'Collection' + (f'-p{index}' if index else '')
                self.assertEqual(port.apk_path, self.root / f'{stem}.apk')
                self.assertEqual(pack.call_args.args[0], self.root / f'{stem}-data')
                if index:
                    port.o.app_name = 'Same Name'
                    self.assertEqual(port.android_stem(), f'SameName-p{index}')

    def test_derived_profile_pack_uses_matching_recipe_from_input_profile(self):
        port = self.port(0)
        port.input_profile_dir = self.root / 'registered'
        port.g.dir = self.root / 'derived'
        port.package, port.pkg_ver, port.display, port.lang = 'org.test.collection', 'v0', '1.0', 'en-US'
        port.fps_env, port.fps_files, port.ap = [], {}, SimpleNamespace(landscape=True)
        port.game, port.patched, port.aoc = self.root / 'game', self.root / 'patched', None
        port.dmsv = self.root / 'shaders.dmsv'
        port.dmsv.write_bytes(b'DMSV')
        main = port.game / 'ExeFS/main'
        main.parent.mkdir(parents=True)
        build_id = '0123456789abcdef' * 2
        main.write_bytes(bytes(0x40) + bytes.fromhex(build_id))
        digest = hashlib.sha256(port.dmsv.read_bytes()).hexdigest()
        recipe = port.input_profile_dir / 'android-pipelines' / build_id / f'{digest}.ppe'
        recipe.parent.mkdir(parents=True)
        recipe.touch()

        pack = self.enterContext(patch.object(pipeline.datapack, 'build', return_value={'files': 0, 'bytes': 0}))
        port.data()
        self.assertEqual(pack.call_args.kwargs['pipeline_seed'], (build_id, recipe))
        pipeline.say.assert_any_call('preloaded pipelines: the list recorded with this version of the game')
        main.write_bytes(bytes(0x60))   # another version of the game
        port.data()
        self.assertIsNone(pack.call_args.kwargs['pipeline_seed'])
        pipeline.say.assert_any_call('preloaded pipelines: none, the profile has a list for another version of the game only')

    def test_extract_reads_program_from_parent_and_mounts_parents_dlc(self):
        port = self.port(2)
        port.pkg_ver, port.versions, port.have = 'v0', ['v0'], {'v0': None}
        port.tools, port.logs = {'dotnet': 'dotnet'}, port.work / 'logs'
        port.derived, port.provisional, port.package = '', True, 'org.test.collection'
        with patch.object(pipeline.nsp, 'free_gb', return_value=10), patch.object(pipeline.nuget, 'restored'), \
             patch.object(pipeline.nsp, 'build_nx_extract', return_value='nx'), patch.object(pipeline.nsp, 'build_mismatch', return_value=[]), \
             patch.object(pipeline.nsp, 'extract', return_value=port.work / 'extract/v0') as extract, \
             patch.object(pipeline.nsp, 'extract_aoc') as dlc:
            port.extract()
        extract.assert_called_once_with('nx', None, port.work / 'extract', 'v0', self.family['base'], None, None,
                                        port.logs, port.g, self.app + 2, env=port.env, parent_app=self.app)
        dlc.assert_called_once_with('nx', None, pipeline.SRC, port.work, self.app, self.family, port.logs,
                                    env=port.env, game=port.work / 'extract/v0')


if __name__ == '__main__':
    unittest.main()
