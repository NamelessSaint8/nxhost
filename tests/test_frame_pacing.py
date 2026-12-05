import unittest
from unittest.mock import Mock, patch

from devtools import frame_pacing as pacing


def buffer(*actual):
    return '8333333\n' + ''.join(f'50 {stamp} 40\n' for stamp in actual)


class ReplayPacingTests(unittest.TestCase):
    def test_profile_supplies_package_duration_cue_and_version(self):
        args = pacing.parse_args(['--profile', '010099A00BC1E000', '--benchmark', 'village'])
        self.assertEqual(args.package, 'org.nx2a.residentevil4')
        self.assertEqual(args.seconds, 1200)
        self.assertIn('first village fight', args.cue)
        self.assertEqual(args.version_code, 131073)
        self.assertEqual(args.reference['version'], 'v131072')

    def test_benchmark_from_exact_update_profile(self):
        args = pacing.parse_args(['--profile', '0100FD8022DAA000', '--benchmark', 'star-festival'])
        self.assertEqual(args.package, 'org.nx2a.supermariogalaxy2')
        self.assertEqual(args.seconds, 60)
        self.assertIn('Regular Mode', args.cue)
        self.assertEqual(args.version_code, 327681)

    def test_manual_capture_and_profile_overrides(self):
        args = pacing.parse_args(['--package', 'org.example.game'])
        self.assertEqual(args.seconds, 45)
        self.assertIsNone(args.reference)
        args = pacing.parse_args(['--profile', '01006A800016E000', '--benchmark', 'midgar',
                                  '--package', 'org.example.game', '--seconds', '10'])
        self.assertEqual((args.package, args.seconds), ('org.example.game', 10))

    def test_profile_capture_rejects_a_different_installed_version(self):
        adb = Mock()
        adb.shell.return_value = '    versionCode=131073 minSdk=26 targetSdk=29\n'
        pacing.verify_version(adb, 'org.example.game', 131073)
        with self.assertRaisesRegex(pacing.CaptureError, 'requires 1835009'):
            pacing.verify_version(adb, 'org.example.game', 1835009)

    def test_casino_victory_profile(self):
        args = pacing.parse_args(['--profile', '01005CA01580E000', '--benchmark', 'casino-victory'])
        self.assertEqual((args.package, args.version_code, args.seconds), ('org.nx2a.p5r', 65537, 15))
        self.assertIn('finishing melee hit', args.cue)

    def test_installed_version_required(self):
        adb = unittest.mock.Mock()
        adb.shell.return_value = '    versionCode=1 minSdk=31 targetSdk=34'
        with self.assertRaisesRegex(pacing.CaptureError, 'requires 65537'):
            pacing.verify_version(adb, 'org.nx2a.p5r', 65537)

    def test_native_activity_layer(self):
        listing = (
            'com.android.launcher/android.app.NativeActivity#42\n'
            'Banner {org.nx2a.ssbu/android.app.NativeActivity#52}\n'
            'org.nx2a.ssbu.test/android.app.NativeActivity#62\n'
        )
        self.assertEqual(pacing.activity_layer(listing, 'org.nx2a.ssbu'),
                         'org.nx2a.ssbu/android.app.NativeActivity#52')

    def test_guest_vulkan_layer_belongs_to_the_selected_activity(self):
        listing = (
            'RequestedLayerState{org.example.game/android.app.NativeActivity#52 parentId=41}\n'
            'RequestedLayerState{NX guest Vulkan video#66 parentId=520}\n'
            'RequestedLayerState{NX guest Vulkan video#67 parentId=52}\n'
        )
        self.assertEqual(pacing.activity_layer(listing, 'org.example.game'), 'NX guest Vulkan video#67')

    def test_actual_present_timestamps_ignore_pending_and_duplicates(self):
        self.assertEqual(pacing.latency_sample(buffer(0, 100, 100, 200, pacing.PENDING)),
                         (8333333, {100, 200}))

    @patch.object(pacing.time, 'sleep')
    def test_fixed_window_deduplicates_overlap(self, _):
        samples = iter((
            buffer(10, 15),
            buffer(10, 15, 16_666_682),
            buffer(15, 16_666_682, 50_000_015, 66_666_682),
        ))
        refresh, timestamps = pacing.capture(lambda: next(samples), 0.05)
        self.assertEqual(timestamps, [15, 16_666_682, 50_000_015])
        self.assertEqual(refresh, 8333333)
        self.assertEqual(pacing.timing(timestamps)['displayed_fps'], 40)
        self.assertEqual(pacing.timing(timestamps)['gaps_around_33_ms'], 1)

    @patch.object(pacing.time, 'sleep')
    def test_missing_ring_overlap_invalidates_capture(self, _):
        samples = iter((buffer(2, 5), buffer(10, 15)))
        with self.assertRaisesRegex(pacing.CaptureError, 'history rolled over'):
            pacing.capture(lambda: next(samples), 1)


if __name__ == '__main__':
    unittest.main()
