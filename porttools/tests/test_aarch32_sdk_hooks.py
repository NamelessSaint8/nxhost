"""Find supported, original A32 instruction entries through Elf32 symbols."""

from contextlib import redirect_stdout
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path[:0] = [str(Path(__file__).resolve().parents[2] / d) for d in ('devtools', 'porttools')]
import aarch32_sdk_hooks as hooks


def module(symbols=(), *, broken_name=False):
    """Construct an NSO with a small MOD0, Elf32 tables and synthetic text."""
    header = bytearray(0x100)
    text = bytearray(0x80)
    ro = bytearray(0x300)
    header[:4] = b'NSO0'
    ro_base, data_base = 0x1000, 0x2000
    struct.pack_into('<I', text, 4, ro_base)
    struct.pack_into('<I', text, 0x20, 0xe12fff1e)
    struct.pack_into('<I', text, 0x30, 0xe1a00000)
    struct.pack_into('<4si', ro, 0, b'MOD0', 0x20)
    struct.pack_into('<II', ro, 0x80, 1, 1 + len(symbols))
    strings = bytearray(b'\0')
    for index, (name, offset, info, section) in enumerate(symbols, 1):
        start = len(strings)
        strings.extend(name + b'\0')
        struct.pack_into('<IIIBBH', ro, 0xc0 + index * 16, 0xffffffff if broken_name else start,
                         offset, 4, info, 0, section)
    ro[0x160:0x160 + len(strings)] = strings
    for index, (tag, value) in enumerate(((4, ro_base + 0x80), (5, ro_base + 0x160), (6, ro_base + 0xc0),
                                          (10, len(strings)), (11, 16))):
        struct.pack_into('<II', ro, 0x20 + index * 8, tag, value)
    info = ((0, len(text)), (ro_base, len(ro)), (data_base, 0))
    file_offset = len(header)
    for index, (address, size) in enumerate(info):
        struct.pack_into('<III', header, 0x10 + index * 0x10, file_offset, address, size)
        file_offset += size
    return header + text + ro


class SdkHooks(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.exefs = Path(directory.name) / 'ExeFS'
        self.exefs.mkdir()
        npdm = bytearray(0x20)
        npdm[:4] = b'META'
        npdm[0xc] = 0x24
        struct.pack_into('<I', npdm, 0x1c, 0x100000)
        (self.exefs / 'main.npdm').write_bytes(npdm)
        (self.exefs / 'rtld').write_bytes(module())
        (self.exefs / 'main').write_bytes(module())

    def test_only_supported_defined_a32_text_symbols_become_rows(self):
        (self.exefs / 'main').write_bytes(module(((b'nnMain', 0x20, 0x12, 1),)))
        (self.exefs / 'sdk').write_bytes(module((
            (b'nndiagStartup', 0x30, 0x12, 1),
            (b'_ZN2nn2oe10InitializeEv', 0x21, 0x12, 1),   # Thumb
            (b'_ZN2nn3aoc10InitializeEv', 0x20, 0x11, 1),  # Data symbol
            (b'_ZN2nn4pctl10InitializeEv', 0x20, 0x12, 0),  # Undefined
            (b'_ZN2nn2fs24InitializeForApplicationEv', 0x1000, 0x12, 1),  # Outside RX
            (b'_ZN2nn2fs25EnableGlobalFileDataCacheEPvj', 0x20, 0x12, 1),
            (b'other', 0x20, 0x12, 1),
        )))
        output = self.exefs.parent / 'aarch32-hooks.tsv'
        with redirect_stdout(io.StringIO()):
            hooks.main((str(self.exefs), str(output)))
        self.assertEqual(output.read_bytes(),
                         b'00202020\te12fff1e\tnnMain\n'
                         b'00204020\te12fff1e\t_ZN2nn2fs25EnableGlobalFileDataCacheEPvj\n'
                         b'00204030\te1a00000\tnndiagStartup\n')

    def test_empty_hook_set(self):
        self.assertEqual(hooks.build_hooks(self.exefs), [])

    def test_movie_decoder_hooks_are_installed_together(self):
        (self.exefs / 'subsdk0').write_bytes(module())
        addresses = {kind: 0x204020 + i * 4 for i, kind in enumerate(hooks.MOVIE_SYMBOLS.values())}
        addresses['CONSTRUCT_BASE'] = addresses['CONSTRUCT']
        addresses['DESTROY_BASE'] = addresses['DESTROY']
        rows = {kind: (addresses[kind], 0, name.decode()) for name, kind in hooks.MOVIE_SYMBOLS.items()}

        def movie_hooks(plan, image):
            if plan.path.name == 'subsdk0':
                yield from rows.values()

        with patch.object(hooks, 'module_hooks', movie_hooks):
            labels = {label for _, _, label in hooks.build_hooks(self.exefs)}
            self.assertEqual(labels, {row[2] for kind, row in rows.items() if kind not in hooks.MOVIE_ALIASES})
            # The loader binds operator delete to the first definition, here main's own.
            def with_own_delete(plan, image):
                if plan.path.name == 'main':
                    yield 0x202020, 0, '_ZdlPv'
                yield from movie_hooks(plan, image)

            with patch.object(hooks, 'module_hooks', with_own_delete):
                found = {label: guest for guest, _, label in hooks.build_hooks(self.exefs)}
            self.assertEqual((found.keys(), found['_ZdlPv']), (labels, 0x202020))
            del rows['FIND_BUFFER']
            self.assertEqual(hooks.build_hooks(self.exefs), [])

    def test_movie_buffer_layout(self):
        start = b'_ZN5movie7Decoder5StartEv'
        sync = b'_ZNK5movie6Buffer10GetNvnSyncEv'
        for change, expected in ((None, 1), ('absent', 1), ('other', 0)):
            symbols, code, offset = [(start, 0x20, 0x12, 1)], {}, 0x40
            for name, words in hooks.MOVIE_BUFFER_LAYOUT.items():
                if name == sync and change == 'absent':
                    continue
                symbols.append((name, offset, 0x12, 1))
                code[offset] = words if name != sync or not change else (0xe5900024, words[1])
                offset += 4 * len(words)
            image = module(symbols)
            for at, words in code.items():
                struct.pack_into(f'<{len(words)}I', image, 0x100 + at, *words)
            path = self.exefs / 'subsdk0'
            path.write_bytes(image)
            plan, _ = hooks.module_layout(path, hooks.CODE_BASE)
            labels = [row[2] for row in hooks.module_hooks(plan, hooks.read_module(plan))]
            self.assertEqual(labels.count(start.decode()), expected, change)

    def test_environment_and_time_result_hooks(self):
        (self.exefs / 'sdk').write_bytes(module((
            (b'_ZN2nn2oe16GetOperationModeEv', 0x20, 0x12, 1),
            (b'_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb', 0x38, 0x12, 1),
            (b'_ZN2nn2oe18GetPerformanceModeEv', 0x3c, 0x12, 1),
            (b'_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_', 0x44, 0x12, 1),
            (b'_ZN2nn4time10InitializeEv', 0x30, 0x12, 1),
            (b'_ZN2nn5audio32CreateAudioRendererManagerByHipcEv', 0x50, 0x12, 1),
            (b'_ZN2nn5audio31CreateAudioRendererManagerByDfcEv', 0x58, 0x12, 1),
            (b'_ZN2nn3apm27SetPerformanceConfigurationENS0_15PerformanceModeENS0_24PerformanceConfigurationE',
             0x40, 0x12, 1),
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204020, 0xe12fff1e, '_ZN2nn2oe16GetOperationModeEv'),
            (0x204030, 0xe1a00000, '_ZN2nn4time10InitializeEv'),
            (0x204038, 0, '_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb'),
            (0x20403c, 0, '_ZN2nn2oe18GetPerformanceModeEv'),
            (0x204040, 0, '_ZN2nn3apm27SetPerformanceConfigurationENS0_15PerformanceModeENS0_24PerformanceConfigurationE'),
            (0x204044, 0, '_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_'),
            (0x204050, 0, '_ZN2nn5audio32CreateAudioRendererManagerByHipcEv'),
            (0x204058, 0, '_ZN2nn5audio31CreateAudioRendererManagerByDfcEv'),
        ])

    def test_notification_and_rom_cache_hooks(self):
        (self.exefs / 'sdk').write_bytes(module((
            (b'_ZN2nn2oe22PopNotificationMessageEv', 0x20, 0x12, 1),
            (b'_ZN2nn2fs22QueryMountRomCacheSizeEPj', 0x30, 0x12, 1),
            (b'_ZN2nn2fs22QueryMountRomCacheSizeEPm', 0x40, 0x12, 1),
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204020, 0xe12fff1e, '_ZN2nn2oe22PopNotificationMessageEv'),
            (0x204030, 0xe1a00000, '_ZN2nn2fs22QueryMountRomCacheSizeEPj'),
        ])

    def test_mount_rom_overloads(self):
        (self.exefs / 'sdk').write_bytes(module((
            (b'_ZN2nn2fs8MountRomEPKcPvj', 0x20, 0x12, 1),
            (b'_ZN2nn2fs8MountRomEPKc', 0x30, 0x12, 1),
            (b'_ZN2nn2fs8MountRomEPKcPvm', 0x40, 0x12, 1),
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204020, 0xe12fff1e, '_ZN2nn2fs8MountRomEPKcPvj'),
            (0x204030, 0xe1a00000, '_ZN2nn2fs8MountRomEPKc'),
        ])

    def test_file_access_uses_a32_offset_and_size_types(self):
        supported = (
            b'_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci',
            b'_ZN2nn2fs11GetFileSizeEPxNS0_10FileHandleE',
            b'_ZN2nn2fs8ReadFileEPjNS0_10FileHandleExPvj',
            b'_ZN2nn2fs8ReadFileENS0_10FileHandleExPvj',
            b'_ZN2nn2fs9CloseFileENS0_10FileHandleE',
            b'_ZN2nn2fs6detail18IsEnabledAccessLogEj',
            b'_ZN2nn2fs6detail18IsEnabledAccessLogEv',
        )
        symbols = supported + (
            b'_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm',
            b'_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE',
        )
        (self.exefs / 'sdk').write_bytes(module(tuple(
            (name, 0x40 + index * 4, 0x12, 1) for index, name in enumerate(symbols)
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204040 + index * 4, 0, name.decode('ascii'))
            for index, name in enumerate(supported)
        ])

    def test_directory_uses_a32_long_and_handle_types(self):
        supported = (
            b'_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci',
            b'_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl',
            b'_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE',
            b'_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE',
        )
        (self.exefs / 'sdk').write_bytes(module(tuple(
            (name, 0x40 + index * 4, 0x12, 1) for index, name in enumerate(supported)
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204040 + index * 4, 0, name.decode('ascii'))
            for index, name in enumerate(supported)
        ])

    def test_graphics_hooks_use_only_the_verified_a32_entries(self):
        supported = (
            b'_ZN2nv18InitializeGraphicsEPvj',
            b'_ZN2nn2vi10InitializeEv',
            b'_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE',
            b'_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE',
            b'_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE',
            b'nvnBootstrapLoader',
        )
        symbols = supported + (
            b'_ZN2nv18InitializeGraphicsEPvm',
            b'_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayEii',
            b'nvnBootstrapLoaderInternal',
        )
        (self.exefs / 'sdk').write_bytes(module(tuple(
            (name, 0x40 + index * 4, 0x12, 1) for index, name in enumerate(symbols)
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204040 + index * 4, 0, name.decode('ascii'))
            for index, name in enumerate(supported)
        ])

    def test_internal_nv_init_check_signature_becomes_a_named_hook(self):
        image = bytearray(module())
        struct.pack_into(f'<{len(hooks.NV_INIT_CHECK_PREFIX)}s', image, 0x100 + 0x40,
                         hooks.NV_INIT_CHECK_PREFIX)
        (self.exefs / 'sdk').write_bytes(image)
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204040, 0xe92d4800, hooks.NV_INIT_CHECK),
        ])

    def test_invalid_elf32_string_offset_fails_explicitly(self):
        (self.exefs / 'main').write_bytes(module(((b'nnMain', 0x20, 0x12, 1),), broken_name=True))
        with self.assertRaisesRegex(ValueError, 'invalid ELF32 string offset'):
            hooks.build_hooks(self.exefs)

    def test_hid_hooks_use_a32_size_and_touch_capacity(self):
        supported = (
            b'_ZN2nn3hid22SetSupportedNpadIdTypeEPKjj',
            b'_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE',
            b'_ZN2nn3hid20GetTouchScreenStatesILj16EEEiPNS0_16TouchScreenStateIXT_EEEi',
            b'_ZN2nn3hid6detail15PermitVibrationEb',
            b'_ZN2nn3hid6detail22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE',
        )
        symbols = supported + (
            b'_ZN2nn3hid22SetSupportedNpadIdTypeEPKjm',
            b'_ZN2nn3hid20GetTouchScreenStatesILm16EEEiPNS0_16TouchScreenStateIXT_EEEi',
        )
        (self.exefs / 'sdk').write_bytes(module(tuple(
            (name, 0x40 + index * 4, 0x12, 1) for index, name in enumerate(symbols)
        )))
        self.assertEqual(hooks.build_hooks(self.exefs), [
            (0x204040 + index * 4, 0, name.decode('ascii'))
            for index, name in enumerate(supported)
        ])

    def test_opus_work_size_requires_an_executable_source_and_destination(self):
        hardware = b'_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii'
        software = b'_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii'
        for offset in (0x31, 0x30):
            (self.exefs / 'sdk').write_bytes(module((
                (hardware, 0x20, 0x12, 1),
                (software, offset, 0x12, 1),
            )))
            want = [] if offset & 1 else [
                (0x204020, 0xe12fff1e, hardware.decode('ascii')),
                (0x204030, 0xe1a00000, software.decode('ascii')),
            ]
            with self.subTest(software_offset=offset):
                self.assertEqual(hooks.build_hooks(self.exefs), want)

    def test_ambiguous_hook_entries_fail_explicitly(self):
        for name in ('subsdk0', 'sdk'):
            (self.exefs / name).write_bytes(module(((b'nndiagStartup', 0x20, 0x12, 1),)))
        with self.assertRaisesRegex(ValueError, 'ambiguous AArch32 hook nndiagStartup'):
            hooks.build_hooks(self.exefs)


if __name__ == '__main__':
    unittest.main()
