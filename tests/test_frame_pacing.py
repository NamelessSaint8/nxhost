import unittest
from unittest.mock import patch

from devtools import frame_pacing as pacing


def buffer(*actual):
    return '8333333\n' + ''.join(f'50 {stamp} 40\n' for stamp in actual)


class ReplayPacingTests(unittest.TestCase):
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
