---
quick_id: 261220-tjy
status: complete
---

# Summary: drop GPU images written over later (off by default)

**Changed** (uncommitted): `nxnative/dm/android/gfx_vk_tex.c` (`wseq` bumped by every GPU write in
`vk_tex_mark_gpu_write`; `image_superseded`; the texture census gives `written over later` and a line classing the idle
GPU-written images by what lies over them, with a full scan, and by pool flags; the stale-read line says "written over"),
`nxnative/dm/android/gfx_vk_image_file.inc` (`image_drop_superseded`, called first in `image_file_trim`;
`DM_VK_IMAGE_SUPERSEDED_KEEP`, live, off by default), `tests/test_vk_image_restore.py` (a check of `image_superseded`),
`switches.md` row, the game note section "Where the memory goes, and why the first turn swaps".

**Measured** (Legion Y700, Ocarina of Time, test apps v28-v30, sessions tn11a-tn14a against v27's tn10a):
- Same-start rule (v28): 16-19 MiB of idle images at a time; restores from the image file 96 -> 9 by frame 9,000.
- Any-overlap rule with 8 (v30): first turn swap-out 1,978 -> 14 MiB, Vulkan peak 7.58 -> 6.95 GB; frames on time in the
  first turn 94.8 -> 93.9% (no gain); 40 s turns alternating 0 / 8: 89.0/86.3, 92.2/85.6, 88.7/87.3% (the per-frame
  targets come back at their offsets and are made again: 43,902 drops in ten minutes). Hence off by default.

**Checks:** `python3 -m unittest tests.test_vk_image_restore` (4 tests OK), `tests.test_architecture` OK, NDK build of
the current source links. Not committed (project rule).
