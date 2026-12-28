---
quick_id: 261220-4ei
date: 2026-12-20
status: complete
---

# Summary

Run inline. Nothing was committed. The barriers cost nothing measurable, so the switch was removed from the source again
(`gfx_vk_exec.c` is as it was before the task).

## Done

- `DM_VK_X_NOCSBAR` (live; bit 1 skips the barrier before a dispatch, bit 2 the one after) in test app v24
  (`npu-csbar-switch`, installed on the TB323FU, on the adopted microSD).
- One plain session, still view, 20 s of frames and a 6 s clip per setting, base windows between.
- Game note section "Where the camera looks decides the frame rate (2026-12-20)", with the turning, image budget and
  heading results of the same day.

## Measured

| Setting | GPU mean |
| --- | ---: |
| Base windows | 31.4 to 31.6 ms |
| No barrier before a dispatch | 31.8 ms |
| No barrier after | 31.4 ms |
| Neither | 31.2 ms |
| `DM_VK_X_NOBAR=1` (render passes) | 31.5 ms |

No one-frame spikes in any clip. The 0.1 to 0.8 ms that small dispatches take is the shaders' own work.

## Found on the way

- Turning costs about 6 ms of GPU (31.8 to 37.6 ms) and 26 frames a second on v23 (22.2 on v21); the CPU-side stalls of
  v21 are gone.
- A 1,536 MiB image budget changed nothing (turning 26.1 frames a second); a turn walks through more than 2 GiB of images.
- Standing still at twelve headings: GPU 31.9 to 38.6 ms, mean 35.0; four headings fit 30 frames a second. The view
  measured all along is the lightest. The growth is spread over the scene passes, the foliage mesh pass and compute.

## Open

- About 15% less GPU work in the heavier views for 30 frames a second everywhere: image quality trades or
  shader-by-shader work.
