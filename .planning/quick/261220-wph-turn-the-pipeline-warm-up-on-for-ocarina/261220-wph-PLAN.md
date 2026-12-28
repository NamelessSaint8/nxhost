---
quick_id: 261220-wph
status: complete
---

# Turn the pipeline warm-up on for Ocarina of Time

**Why.** The first camera turn after a boot is the late one (tn9b-tn14a: 93-95% of frames on time against 98-100% in later
turns). It builds about 169 Vulkan pipelines on demand (pipeline cache feedback 711 -> 880 in the turn), because the
profile has set `DM_VK_NOPREWARM=1` since bring-up (a2626e24, when cold compute and mesh compiles hit Scudo mapping
failures) and the player's preset copies it. Test app v31, sessions in A-B-A order, warm-up on / off / on (tn15a/b/c):
first turn 96.6 / 95.2 / 96.7% on time, frames over 45 ms 18 / 27 / 10, worst 110 / 257 / 109 ms, pipelines built in
the turn 8 / 169 / 8. The warm-up builds the 914 recorded pipelines before boot frame 300 (warm cache), about +40 MB
native heap. tn16a (warm-up on + `DM_VK_IMAGE_SUPERSEDED_KEEP=8`): the first turn is like any later turn (7 frames over
45 ms, worst 71 ms), so the swap is the rest; the drop stays off (later turns 84-87% on time).

**Change.** The user asked (2026-12-20): "yes, remove it from the profile and my preset".
1. `nxnative/dm/games/0400486024DEC000/android.tsv`: drop `env DM_VK_NOPREWARM=1`.
2. The player's preset `streaming-pacing-20261219/player-v14-visual-65-env.txt` (work folder, not the repo): drop line 3,
   keep a copy of the old file; push it to the tablet.
3. Docs: game note section, `switches.md` row.

**Check.** `tests/test_architecture.py` (android.tsv keys). One boot of the player's own preset, bundle
(`shaders-post-saria-layer-index.dmsv`) and pipeline cache (c2d26535b0d2) on a clone save slot to gameplay: count the
warm-up's cold builds (`unconfirmed`), and look for a Scudo or compiler abort. My sessions booted the test bundle with
the warm cache, which says nothing about the player's.
