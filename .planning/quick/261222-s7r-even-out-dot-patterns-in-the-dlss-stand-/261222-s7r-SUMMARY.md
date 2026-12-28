---
quick_id: 261222-s7r
status: complete
---

# Summary: a pass over the depth finds dot patterns and the DLSS stand-in evens the frame out there; Stellar Blade's hair has smooth edges on the Y700

Made in a clean worktree at 52ee51ae (the main tree carries another session's uncommitted changes). Committed on `feat/android-switch2-perf` when the
user asked (2026-12-22): the code, test and docs as df5692ea fix(vk), this folder and the state row in the commit after it.
Nothing pushed. The rule was found and measured in a numpy replay of the shader over inputs recorded on the Y700, then run there
in a test app (`hair-dots.apk`, package `org.nx2a.stellarblade.test`, installed on the adopted card with the user's word).

| File | Change |
|---|---|
| `nxnative/dm/android/shaders/dlss_dots.comp` | new: the spread of the depth's dots in the 5x5 around each input pixel, as 0..1 in an 8-bit image |
| `nxnative/dm/android/shaders/dlss_temporal.comp` | binding 5 (the dots), `depth_base` and `dots` in the constants; a 4x4 tent mean and the jitter's mean weight where a pattern is read |
| `nxnative/dm/android/gfx_vk_exec.c` | `dlss_history` holds a fourth image; `dlss_temporal` runs the pass first; 8 bindings; `DM_VK_DLSS_DOTS`; `[RED]` once without a usable depth |
| `tests/test_vk_dlss_temporal.py` | the pass's order, size and bindings, the switch, three cases that turn it off, both shaders' constants |
| `nxnative/docs/reference/rendering.md`, `.claude/skills/switch-android-port/references/switches.md` | the rule, its numbers and dead ends; the switch |

Checks:

- `glslc --target-env=vulkan1.1 -O` and `spirv-val` on both shaders: clean.
- `python -m unittest tests.test_vk_dlss_temporal`: 2 OK, and it fails for each of four deliberate breaks (no size check, the
  pass not run, the depth not bound, the pass at the output's size). `python -m unittest discover tests`: 603 OK (8 skipped).
- Replay over the recordings of 2026-12-22 (`edge-rec-a-20261222`), mean distance of the hair's luma from its 3x3 mean in 8-bit
  levels, HEAD / the test app on the tablet (the 3x3 depth rule of 261218-dth) / this rule: close-up of Eve 2.68 / 1.60 / 1.40
  (rest of the picture 0.49 each), close-up of Tachy 2.01 / 1.03 / 0.85, standing 5.81 / 4.16 / 3.80, walking right
  4.21 / 3.42 / 3.33, a fast pan 0.77 / 0.65 / 0.64; the corner with rails 3.69 / 2.89 / 3.28 (higher is sharper there).
- By eye in the replay's pictures: fringe and ponytail are soft bands instead of dotted lines; rails as sharp as HEAD; no
  blocks at the unflagged shot cut of recording `cs4`.

- A literal transcription of both GLSL pieces in plain Python (`glsl_check.py` in the game folder's edge tools) agrees with the
  numpy rule on a recorded frame: 2,304 input pixels to 8e-7, 205 tent means to 7e-9.
- Tablet (run `edge-ab-b-20261222`, a save copy, play settings, 270 s, the switch flipped live): `DLSS temporal: ... dots by a
  depth share of 0.001` in the log, so the depth is read. Standing, off / on / off / on, 6 frame shots each: the box around Eve
  4.41 -> 4.00 and 4.38 -> 3.96, the whole picture 2.49 -> 2.38 and 2.47 -> 2.36. Ponytail and head outline are smooth bands;
  in the cutscene's close-ups hair has a clean outline and no dark speckle (by eye, the shots differ between off and on).
- The cost seen there: every dithered material is softer; the straps under the suit's translucent back piece blur.
- GPU p50 over 300-frame windows, 16 s a setting: off 21.45 21.72 21.43 21.21, on 21.80 22.13 22.07 21.69 21.54 ms (+0.4 ms,
  2%); frame time p50 21.2 to 24.2 ms either way. 5 `[RED]` lines, all the save copy's `save commit: atomic swap failed`; the
  game ran to the end, was stopped, and the play settings were restored.

Open: the softness of other dithered materials is the user's call (`DM_VK_DLSS_DOTS=0` compares);
walking and the fight were looked at only in single shots; no validation-layer run.
