---
quick_id: 261221-2dj
status: complete
---

# Summary: fit-to-picture screen-image size

- `gfx_vk_present_metrics.inc`: `present_divisor_parse` (`fit`, `1`..`4`) for `DM_VK_PRESENT_DIVISOR` and the live
  `DM_VK_PRESENT_CONTROL` file; `present_fit_extent` (window aspect, the game's crop copied 1:1, never larger than the window);
  `present_size_poll` remakes the swapchain when the crop a fit was made for changes. `gfx_vk_present.c` `swap_make` uses it.
- Test: `tests/test_vk_present_timing.py` `test_fit_size` (parse values; 3040x1904 + 1920x1080 -> 1920x1203; no crop and
  larger crops -> the window). `tests.test_architecture` OK.
- Device (TB323FU, test app v33 `npu-internal-fit`, installed over v32: private files unchanged, 248 entries):
  session tn19a, A-B-B-A full vs fit: swapchain 1920x1203, SurfaceFlinger `DEVICE`, stretch 0.54 -> 0.31 ms, turning on time
  98.8-98.9% -> 99.6-99.7%, still 100% both, scene the same as full size (crops). Session tn18a (v32) measured divisor 2.
- `android.tsv`: `env DM_VK_PRESENT_DIVISOR=fit`; the player preset (work folder) has the same line (sha 5f7c37c63aab,
  pushed as the tablet's env.txt; old copy `.before-fit-20261221.txt`).
- Docs: `switches.md` rows for `DM_VK_PRESENT_DIVISOR`, `DM_VK_PRESENT_CONTROL`, `DM_VK_PRESENT_TIMES`; game note section
  "Screen images sized to the picture (2026-12-21)".
- Game closed after each session (handback.py, `pidof` empty). Not committed in this task.
