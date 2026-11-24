---
quick_id: 261123-oum
date: 2026-11-23
status: planned
---

# OoT Android: constant buffers read as they were at the submit, not a frame later

## Why

Ocarina of Time's forest shows black bands and wedges in 9-14 of 192 sampled roam frames at six submission slots, none at three
(commit 28d6548c; `gpu-bench-20261123/CHECKPOINT.json` in the game work folder). A pass dump put the false triangles in a pass of
48 foliage strip draws. `DM_NVN_SEQ` shows the game waits each frame for the previous frame's end-of-frame fence, so it rewrites its
constant-buffer memory about a frame after the submit that used it. The backend binds constant buffers as the game's own memory
(`cbuf_desc`, zero-copy pools), which the GPU reads when it gets there: with six slots, up to a frame later.

## Change

1. `nxnative/dm/android/gfx_vk_core.c` `vk_ubd_shadow`: with `DM_VK_UBO_SNAP=1`, a binding no deferred update touches also gets a
   shadow, a copy of the range made when the draw is replayed (inside the game's submit call), when `vk_pool_cpu_exact` says the CPU
   reads what the GPU would. The cache gains the commit count (scratch lives for one submission) and more entries.
2. `nxnative/dm/android/gfx_vk_exec.c` `x_read`: the live switch.
3. `.claude/skills/switch-android-port/references/switches.md`: the switch.
4. Device check (TB323FU, `gpu-bench-20261123/bench.sh` with the shot list, six slots): frames with random bands, fps, the
   uniform-shadow volume in the replay line, free memory.
5. If the bands are gone: `nxnative/dm/games/0400486024DEC000/android.tsv` takes `DM_VK_UBO_SNAP=1` in place of `DM_VK_INFLIGHT=3`;
   README follow-up. If not: the switch stays as a diagnostic, the profile keeps three slots, and the result goes in the README.

## Done when

- `build.py` compiles with 0 failed; `python -m unittest discover tests` passes.
- The device count and fps are recorded, and the profile matches what they show.
