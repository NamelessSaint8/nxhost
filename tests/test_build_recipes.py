"""Pin the recipe to the tested dump and keep local bring-up files out of it."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from porter import pipeline, profiles, recipes


class BuildRecipes(unittest.TestCase):
    def setUp(self):
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.object(pipeline.config, 'load', return_value={}))
        self.enterContext(patch.object(pipeline.Port, 'check_space'))

    def port(self, title, updates=(), dlc=()):
        port = pipeline.Port(pipeline.Options(folder=self.folder, keys=self.folder / 'keys', recipe=title))
        port._preflight()
        port.app = int(port.o.title_id, 16) + port.o.program_index
        port.work = self.folder / f'{port.app:016X}_build'
        port.fam = {'base': self.folder / 'base.nsp', 'updates': list(updates), 'dlc': list(dlc)}
        return port

    def test_catalog_covers_regular_android_profiles_with_registered_builds(self):
        catalog = recipes.load()
        for entry in profiles.all_entries():
            if not entry.id.startswith('01') or entry.status == 'experimental':
                continue
            ap = profiles.load(entry.id)
            if ap.runtime == 'aarch32':
                continue
            with self.subTest(title=entry.id):
                recipe = catalog[entry.id]
                g, _ = profiles.by_title(int(entry.id, 16))
                variant, _ = profiles.by_version(g, recipe.version)
                self.assertIn(recipe.version, (variant or g).builds())

    def test_files_a_data_pack_takes_from_the_profile_lie_where_the_recipe_looks(self):
        for title, recipe in recipes.load().items():
            g, _ = profiles.by_title(int(title, 16))
            variant, _ = profiles.by_version(g, recipe.version)
            if not variant: continue
            for name in ('cheats', 'android-pipelines', 'android-fpslock'):   # the port reads the version's own profile folder, never the title's
                self.assertFalse((g.dir / name).exists(), f'{g.dir / name} belongs in {variant.dir}')

    def test_recipe_selects_tested_version_even_with_a_newer_update_available(self):
        old, new = self.folder / '1.0.1.nsp', self.folder / '1.0.2.nsp'
        port = self.port('010062B01525C000', [(65536, old), (131072, new)])
        port.inputs()
        self.assertEqual(port.pkg_ver, 'v65536')
        self.assertEqual(port.aw.name, 'android-recipe')
        self.assertFalse(port.derived)

    def test_recipe_uses_the_collection_application_and_program(self):
        port = self.port('0100a4301aa0c001', [(None, self.folder / 'update.nsp')])
        port.inputs()
        self.assertEqual((port.o.title_id, port.o.program_index, port.pkg_ver), ('0100A4301AA0C000', 1, 'v720896'))

    def test_recipe_can_select_the_direct_vulkan_bridge(self):
        for title in ('010099C022B96000', '0100FD8022DAA000'):   # Super Mario Galaxy 1 and 2: porter refuses their Vulkan without --experimental
            with self.subTest(title=title):
                port = self.port(title, [(327680, self.folder / 'update.nsp')])
                port.inputs()
                self.assertEqual((port.pkg_ver, port.o.experimental, port.o.debug, port.derived), ('v327680', True, True, ''))
        self.assertFalse(self.port('010062B01525C000').o.experimental)

    def test_recipe_does_not_substitute_another_update_or_omit_required_dlc(self):
        port = self.port('0100152000022000', [(1441792, self.folder / 'update.nsp')])
        with self.assertRaisesRegex(pipeline.BuildError, 'v1507328.*not in the folder'):
            port.inputs()
        port.fam['updates'].append((1507328, self.folder / 'selected.nsp'))
        with self.assertRaisesRegex(pipeline.BuildError, 'DLC.*0100152000023001'):
            port.inputs()
        port.fam['dlc'].append((0x0100152000023001, None, self.folder / 'dlc.nsp'))
        port.inputs()
        self.assertEqual(port.versions, ['v1507328'])
        self.assertTrue(port.o.debug)

    def test_resplit_still_rejects_a_mismatched_executable(self):
        port = self.port('01006A800016E000', [(1835008, self.folder / 'update.nsp')])
        for path in (port.fam['base'], port.fam['updates'][0][1]):
            path.touch()
        port.inputs()
        port.tools = {'dotnet': '/dotnet'}
        with patch.object(pipeline.nuget, 'restored'), patch.object(pipeline.nsp, 'build_nx_extract'), \
                patch.object(pipeline.nsp, 'extract', return_value=self.folder), \
                patch.object(pipeline.nsp, 'build_mismatch', return_value=['main has another build']) as compare:
            with self.assertRaisesRegex(pipeline.BuildError, 'v1835008.*main has another build'):
                port.extract()
        compare.assert_called_once_with(self.folder, 'v1835008', port.g)

    def test_mgs4_recipe_uses_the_static_startup_shader_and_requires_the_add_on(self):
        title = '0100D0B01C4F4002'
        port = self.port(title, [(262144, self.folder / 'update.nsp')])
        with self.assertRaisesRegex(pipeline.BuildError, 'DLC.*0100D0B01C4F5001'):
            port.inputs()
        port.fam['dlc'].append((0x0100D0B01C4F5001, None, self.folder / 'dlc.nsp'))
        port.inputs()
        self.assertEqual((port.o.program_index, port.pkg_ver), (2, 'v262144'))
        shader_map = port.g.table('shader_map.tsv').read_text(encoding='utf-8')
        self.assertIn('\tb7e16b30e311770a\tmain#RAW@', shader_map)

    def test_fps_recipe_requires_the_pinned_configuration(self):
        port = self.port('0100092021C80000', [(196608, self.folder / 'update.nsp')])
        port.inputs()
        port.game = self.folder
        with patch.object(pipeline.fpslocker, 'nso_image', return_value=(b'', 'a' * 32)), \
                patch.object(pipeline.fpslocker, 'fetch', return_value=('contents', 'b' * 40)):
            with self.assertRaisesRegex(pipeline.BuildError, 'pinned commit'):
                port.fps_unlock()
        self.assertFalse(list((port.aw / 'fpslock').iterdir()))
