---
quick_id: 261220-rcb
type: quick
status: planned
---

# Add DM_VK_X_CUTANY=1 to the Ocarina of Time profile

Ocarina of Time (0400486024DEC000) on the Legion Y700 TB323FU while turning the camera: 91-92% of frames reach the
120 Hz panel on time (33.3 ms) with the default cut rule, 97.6-98.5% with `DM_VK_X_CUTANY=1` (sessions tn8a and tn8c,
test app v26, four slots, performance level 2). Still views: 30.0 fps and 0 flagged frames with either setting.

## Tasks

1. `nxnative/dm/games/0400486024DEC000/android.tsv`: add `env DM_VK_X_CUTANY=1` with a comment giving the measurement.
2. Game note `nxnative/dm/games/0400486024DEC000/README.md`: a section with the A/B table, the trace finding (the GPU is
   fed except about 0.9 ms a frame) and the picture check.
3. `.claude/skills/switch-android-port/references/switches.md`: the CUTANY row says what it bought Ocarina of Time and
   that passes going on with an earlier depth buffer still get their LRZ touch.

No code change. Verify: `python -m unittest tests.test_architecture` (android.tsv keys). Do not commit.
