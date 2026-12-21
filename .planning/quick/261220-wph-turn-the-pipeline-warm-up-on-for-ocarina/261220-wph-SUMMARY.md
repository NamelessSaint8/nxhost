---
quick_id: 261220-wph
status: complete
---

# Summary: the pipeline warm-up is on for Ocarina of Time

**Changed** (uncommitted): `nxnative/dm/games/0400486024DEC000/android.tsv` (no `env DM_VK_NOPREWARM=1`), the game note
section "The first turn builds its pipelines (2026-12-20)", the `DM_VK_NOPREWARM` row of
`.claude/skills/switch-android-port/references/switches.md`. Outside the repo: the player's preset
`streaming-pacing-20261219/player-v14-visual-65-env.txt` without its `DM_VK_NOPREWARM=1` line (sha 1ed02abeaf6e; the old
file is `player-v14-visual-65-env.before-prewarm-20261220.txt`, e07b8cea2636), pushed to the tablet as `env.txt`.

**Measured.** First turn, warm-up on / off / on: 96.6 / 95.2 / 96.7% on time, frames over 45 ms 18 / 27 / 10, worst
110 / 257 / 109 ms, pipelines built in the turn 8 / 169 / 8. The player's own preset, bundle and cache (`tn17a`): 17 cold
builds at boot, no abort.

**Found on the way.** The player's preset runs about 50 ms a frame after the gameplay load where the measured sessions
run 33: it lacks the bundle `bisect.dmsv` (mesh, vertex and pixel lookup caches) with its warm cache, `DM_VK_X_CUTANY=1`,
the every-3rd trade and four slots. Not changed: that is the user's call.

**Checks.** `python -m unittest tests.test_architecture`: OK.

**Not tested.** A boot with an invalid pipeline cache and the warm-up on.
