---
quick_id: 261222-wry
status: complete
---

# The DLSS stand-in keeps detail finer than a sample

Made in a clean worktree at 83df60ec, committed when the user asked (2026-12-23), nothing pushed.

| File | Change |
|---|---|
| `nxnative/dm/android/shaders/dlss_temporal.comp` | depth test for uncovered places, drift judged as a mean over about 3 frames, limits only while that mean is up, thin history filled in on screen from its neighbours |
| `nxnative/dm/android/shaders/dlss_dots.comp` | removed: the user called its hair "just a blur" |
| `nxnative/dm/android/gfx_vk_exec.c` | five images a network (two histories, the picture, two of drift and depth); the dot pass and `DM_VK_DLSS_DOTS` are gone |
| `tests/test_vk_dlss_temporal.py`, `rendering.md`, the switch list | the new images and constants; the rule, its numbers and dead ends |

Measured on inputs recorded on the Legion Y700 (11 scenes, 8-bit levels from a picture of up to 30 frames' samples): all scenes 6.23 -> 5.02, Eve's standing
hair 4.96 -> 3.12, the shoulder ring 7.83 -> 5.50. On the tablet (`hair-detail.apk`, then `hair-motion.apk`, both with the user's word): running, dots down
by about 60% and zigzag by 26-29%; standing speed 24.2 -> 23.6 drawn scenes a second.

Not reached: the ponytail stays a grainy band while she runs, the ring is only partly whole. The user: the best picture so far, not yet "AAA title" hair.
