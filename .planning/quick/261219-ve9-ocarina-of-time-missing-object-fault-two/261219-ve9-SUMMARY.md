---
quick_id: 261219-ve9
date: 2026-12-20
status: complete
---

# Summary

Run inline, without planner or executor agents. Nothing was committed. The task was planned as a measurement ("who
writes what the draws read"); it ended with the cause and the fix, which is one profile change.

## Done

- `gfx_vk_racewatch.inc`, `gfx_vk_texture_expr.inc`, `gfx_vk_core.c`, `gfx_vk_exec.c`: `DM_VK_X_RACEWATCH=2` (the hashed
  ranges are write-protected, so a change names its writer; the words the replay reads for texture-handle expressions
  are watched too) and `DM_VK_X_RING=m` (only the first m submission slots are used). Both live, both off by default.
- `nxnative/dm/games/0400486024DEC000/game.tsv`: `tex_flush_upload on`, `tex_dirty_upload on`. **This is the fix.**
- Removed again, because the measurements made them useless: `DM_VK_X_POISON` (all variants) and, with quick task
  261220-07m, the pool swap counter and guard.
- `switches.md`: rows for `DM_VK_X_RING` and `DM_VK_TEXLOG`, the `=2` results on the `DM_VK_X_RACEWATCH` row. The
  switch-android-port skill has a playbook row for textures nothing fills.
- Test app versions 18 to 21 built and installed on the TB323FU (the adopted volume, `pm path` checked); version 21
  `npu-cpu-tiles` is the one with the fix (`<game folder>/0400486024DEC000-work/cutany-20261219/packaging-v21/`).
- Host builds for `0400486024DEC000` after the removals (268 sources, 0 failed); `python -m unittest
  tests.test_architecture` passes.

## Found

- The race watch found no race that matters: at four slots 3,186 of 2,030,445 constant ranges and 1,700 of 281,334
  storage ranges changed, and 0 of 2,360,913 words the replay itself reads.
- `DM_VK_X_RING=8` at twelve slots reproduces the eight-slot fault in 9 of 10 boots, and changing the ring after the
  scene has started changes nothing: the damage is a state entered at scene start.
- `DM_VK_TEXLOG=all` named it: the terrain's 260x260 height tiles (R32F, 20 of them) and material tiles (28) are filled
  by the game on the CPU in pool memory with no flush, and the host resolved them as `no-layout` and never wrote their
  images. They held whatever memory the driver gave them; the slot count only changed which memory that was.
- The picture at twelve slots, taken for correct until now, had flat ground (the tiles happened to be zero).

## Measured with the fix (test app version 21, still view, clone-save sessions)

- Twelve slots with ring 8: clean in 3 of 3 boots (0 of 909 frames).
- Performance level: four slots 0 of 5,204 frames at 28.4 to 29.4 frames a second; three slots 0 of 3,484 at 29.0 to
  29.1; six slots 0 of 3,446 at 28.6 to 28.9. The flagged frames looked at are falling leaves.
- Turning the camera at four slots: the scene is complete in the 9 frames looked at; 21.3 frames a second.
- Numbers, evidence paths and the dead leads are in the game note, section "The missing objects were terrain tiles that
  were never uploaded (2026-12-20)".

## Open

- 30 frames a second is not reached: about 29 in the still view at any slot count (GPU-bound, frame p50 32 ms and p95
  about 42), about 21 while turning.
- Stalls of about 1 s with the whole process idle: 4 in about 7,500 frames of the four-slot session, none in the
  shorter three- and six-slot sessions. They are older than the fix (5 in the session of 2026-12-18).
- `android.tsv` still sets `DM_VK_INFLIGHT=3`; its comment's black bands at four to six slots are not measured again on
  the roam route, so the line stays.
- The regular app (`org.nx2a.ocarinaoftime`) does not have the fix until it is ported again.
- No real-console picture was compared; the new terrain is what the game's own tiles give.
