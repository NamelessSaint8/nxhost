---
quick_id: 261222-wry
status: complete
---

# Let the Android stand-in for NVN2's DLSS keep detail finer than a sample (Stellar Blade's hair and shoulder ring)

User (2026-12-22): "we also need a true fix for the hair and shoulder", after calling the dot rule (df5692ea) "just a blur" and the
picture without it "a black curtain that's been sliced 1000000 times". Commit only when asked; ask before installing a test app.

Cause (constants dumped on the Legion Y700, recordings replayed offline):
- The ponytail's shader reads opacity and strand value with a detail bias of -5: each frame shows a random strand at each pixel, and
  the game leaves the averaging to DLSS. Our texture reads are what the game asks for.
- `dlss_temporal.comp` doubts its history from 15% of a single frame's drift and limits it to the frame's 3x3 colours every time.
  Detail that comes and goes with the jitter fails both, so its history starts again every few frames.

## Tasks

1. `dlss_temporal.comp`: a depth test for uncovered places, drift judged as a mean over frames, limits only while that mean is up.
2. `gfx_vk_exec.c`: an image pair for that mean and the depth in place of the dots' image; the dot pass and `DM_VK_DLSS_DOTS` go.
3. `tests/test_vk_dlss_temporal.py`, `rendering.md` ("NVN2's DLSS on Android"), the switch list.
4. (2026-12-23) `dlss_temporal.comp`: on screen, a pixel with little history behind it is filled in by its neighbours' history; the history
   itself stays as it is. Real Switch 2 pictures show Eve smooth while she runs, ours had stair steps and dots there.
5. Verify: `glslc`, `spirv-val`, the shader on a Mac's GPU against the model it was tuned with, made scenes with moving shadows and
   uncovered strips, the test suite; then, with the user's word, a test app on the Y700.

## Out of scope

Committing, pushing, a network of our own, the ground's olive tint, the save-commit failure on the portable card.
