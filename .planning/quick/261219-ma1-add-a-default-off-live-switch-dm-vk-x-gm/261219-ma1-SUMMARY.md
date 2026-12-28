---
quick_id: 261219-ma1
date: 2026-12-19
status: complete
---

# Summary

Run inline, without planner or executor agents. Nothing was committed.

## Done

- `gfx_vk_gmem.inc`: `DM_VK_X_GMEM_NOWAIT=1` (a raw writer whose map is coherent is not waited for) and `DM_VK_X_GMEM_PAGES=1`
  (zero-copy pools are write-logged too; the first 16 finishes list the pages stored). Both live, both off by default.
- `gfx_vk_exec.c`: both read in `x_read()`.
- `switches.md`: a row each; the `DM_VK_X_PRESENT_SERIAL` row now carries its device results (4 deadlocks: not a valid test).
- Host built for `0400486024DEC000` (268 sources, 0 failed); test app version 17 `npu-gmem-nowait-probe` packaged, installed and
  moved back to the adopted volume (`<game folder>/0400486024DEC000-work/cutany-20261219/packaging-v17/`).
- `python -m unittest tests.test_architecture` passes.

## Measured (Ocarina of Time, TB323FU, twelve slots, clone-save sessions)

- The raw writer stores 10 pages a frame, two sets that alternate by frame; the host waits 11.4 ms a frame for it.
- Without the wait the frame's work falls from 37 to 29 ms and the rate stays: 25.4 to 25.8 against 24.0 to 25.1 frames a second
  (2 of 515 and 0 of 508 frames flagged, single blocks). With `DM_VK_X_CUTANY=1` too: 26.0 to 26.6 against 26.3 to 27.1 with the
  cut alone. So the wait is not what holds the game under 30.
- The frame is GPU-bound: `gpubusy` 82 to 91%, presenting thread 51 to 65% of one core. Pass report: compute 10.5 ms a frame,
  many-draw 854x480 passes 8.7, single-draw mesh passes 5.8, cube faces 4.0. Dropping all loads and stores gains under 1 fps.
- The tablet caps its CPU clocks by policy at 54% of their maximum with no thermal throttling; the GPU clock cannot be read.
- Numbers and evidence paths are in the game note, section "Slot counts, the GPU limit and the tablet's clock caps (2026-12-19)".

## Open

- 30 fps is not reached: 26 to 27 in a still view, about 19 while turning the camera (twelve slots, the cut on).
- `DM_VK_INFLIGHT=12` is not in the profile: it leaves 0.43 to 0.72 GiB of system memory available against 1.27 GiB at four.
- No ground-brightness series was taken with version 17 (it changes no shader; the frames looked at show the sunlit ground).
- The switches are diagnostics; `DM_VK_X_GMEM_NOWAIT` has no dependency model and must not become a default as it is.
