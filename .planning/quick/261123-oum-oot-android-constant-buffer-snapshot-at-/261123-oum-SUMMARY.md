---
quick_id: 261123-oum
date: 2026-11-23
status: complete
---

# OoT Android: constant-buffer snapshot at submit time - outcome

**The planned cure did not work; three submission slots stay in the profile.** The plan's fallback applies: the switch stays as an
experiment, the profile is unchanged, and the result is in the profile README.

## What was built

- `DM_VK_UBO_SNAP=1` (`gfx_vk_core.c` `vk_ubd_shadow`, `vk_mem_snap`; `gfx_vk_exec.c`): constant buffers and read-only storage
  buffers of graphics stages read a copy made at replay.
- `vk_pool_cpu_exact` remembers per pool whether another pool overlaps it (the scan over about 4,600 pool chunks cost the first
  snapshot build about 10 ms a frame).
- `DM_VK_X_RACEWATCH=1` (`gfx_vk_racewatch.inc`, hooks at the commit and in the completion thread): counts ranges rewritten while
  the draws that read them are in flight.
- `switches.md` rows for both; the OoT README follow-up.

## What was measured (TB323FU, test app, six slots unless noted)

- Bands with the copies on: 15 of 192 sampled roam frames (9-14 without, 0 at three slots).
- Rewrites in flight: 1.8% of constant ranges, 1.7% of storage ranges, nine in ten before the commit; vertex and index data never.
- The game's frame order (one thread submits the scene, another waits for the previous frame's fence and then updates in place)
  explains why only the three-slot order is clean.
- Final build at three slots (`final-slots3`): 0 of 192 frames with random bands; roam 11.57 fps, late walk 11.58, flyover 11.93.

## Checks

- `build.py`: 267 sources compiled, 0 failed. `python -m unittest discover tests`: 502 tests OK.

## Not done

- No unit test for the copies or the detector: both sit behind Vulkan and guest memory; their check was the device count.
- A six-slot cure (replaying a whole frame from copies before the game's update thread is let go).
