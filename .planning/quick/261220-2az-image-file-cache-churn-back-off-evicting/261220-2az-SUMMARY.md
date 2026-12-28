---
quick_id: 261220-2az
date: 2026-12-20
status: complete
---

# Summary

Run inline, without planner or executor agents. Nothing was committed. The cause of the one-second stalls was found; the
code change reduces the traffic but does not remove the stalls on its own.

## Done

- `nxnative/dm/android/gfx_vk.h`, `gfx_vk_image_file.inc`: an image counts its saves to the backing file (`file_saves`,
  capped at 3) and `image_file_idle` makes it wait four times as long before each next save (60, 240, 960, 3,840 presents;
  5, 20, 80, 320 s).
- `tests/test_vk_image_restore.py`: `test_saved_image_waits_longer_each_time` compiles `image_file_idle` from the source
  and checks the thresholds and the cap.
- Test app versions 22 and 23 (`npu-cache-backoff`) built and run on the TB323FU; version 23 is installed, on the adopted
  microSD as before.
- Game note section "The one-second stalls are microSD reads and writes of the GPU image file cache (2026-12-20)";
  `switches.md` rows for `DM_VK_IMAGE_BUDGET_MB`, `DM_VK_IMAGE_RESTORE_TRACE`, `DM_VK_IMAGE_FILE_KEEP_CACHE` and
  `DM_HITCH_DUMP`.

## Found

- The stalls are the presenting thread in uninterruptible kernel waits (state D for 0.36 to 0.86 s) inside the image file
  cache's reads and saves. The cache's backing file is in the app's private folder, which is on the adopted microSD.
- The card sleeps: 1 MiB at a random offset takes 28 to 34 ms after 0 to 2 s without I/O and 719 to 959 ms after 4 s or
  more. Internal storage takes 13 to 29 ms at every gap.
- The scene holds about 1,460 MiB of images against the profile's 768 MiB budget, so the cache saved 46.9 and read back
  26.6 images per 1,000 presents; 45 of 54 restores in a minute were one D32F target whose side steps from 514 to 526.
- `DM_RENDER_SCALE` does nothing for this title (no settings state page).
- `DM_HITCH_DUMP` on Android can leave a thread parked for good (`thread_suspend` / `thread_resume` share a park slot and
  wake one waiter). Session `ct4e` hung that way. Not fixed.

## Measured (four slots, performance level, still view)

| Session | Saves / restores per 1,000 presents | Frames over 300 ms | Mean rate | Frames over 42 ms |
| --- | --- | --- | ---: | ---: |
| v21, no back-off (`ct4d`) | 46.9 / 26.6 | 6 in 36,000 | 29.03 | 6.5% |
| v22, back-off (`ct4e`) | 30.5 / 14.8 | 5 in 4,200, then hung by the dump tool | | |
| v23, back-off and kept pages (`ct4f`) | 31.7 / 11.2 | 7 in 12,600 | 29.44 | 2.9% |
| v23, back-off, backing files on internal storage (`ct4k`) | 22.7 / 11.3 | 2 in 15,900 | 29.91 | 2.8% |

In `ct4k` no restore took over 28.7 ms (180 restores). Its two long frames (914 and 1,145 ms) are not cache reads; their
cause is not shown (the log and frame table still go to the card).

## Dropped

- Task 4 (`env DM_VK_IMAGE_FILE_KEEP_CACHE=1` in `android.tsv`): run B did not hold. Pages of saves that come back after
  minutes are gone by then, and 7 restores took 606 to 998 ms. `android.tsv` is unchanged.

## Open

- On a sleeping card the back-off makes the long stalls more frequent, because the old traffic kept the card awake. It
  pays only with the backing files on internal storage.
- A run with the whole test app on internal storage: its launcher refuses private files outside the adopted microSD.
- The two remaining long frames; a turning camera (21.3 frames a second on v21, not measured again); a soak test.

## Checks

- `python3 -m unittest tests.test_architecture tests.test_vk_image_restore`: 4 tests OK.
- Host builds for v22 and v23: 268 sources, 0 failed.
