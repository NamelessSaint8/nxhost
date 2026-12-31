---
quick_id: 261229-mkw
status: complete
date: 2026-12-29
---

# The fixes that made Mario Kart World playable, in the project

- Engine: one GPU write list per submission (the shared list of 1,024 overflowed and every range counted as pending), texture feedback, the atlas (anisotropic gradients, digest, growth),
  cheaper memory checks, the overlap `DM_NVN_SYNC_LAG` with its copies, `DM_ADAPTIVE_FPS=2`, the overlay's SCENE line.
- Profile: the real-speed patch, the build row, the settings that are safe with the shader set the tools make today. The overlap stays off in `android.tsv`: it needs read-only marks `shader_vk.py` does not write.
- An independent review found five defects, all fixed: the replay lock did nothing without `DM_NVN_ASYNC`; a compressed sparse copy could be stale within a submission; clears were missing from the
  feedback tracking; large-table copies were keyed by address alone; held-back GPU timestamps could stay undelivered.
- Verified: 634 tests (9 skipped); the graphics tests on the Mac; the tool tests fail in the same six places as in the unchanged project; the rewriter's output equals the installed file.
- Verified on the Y700, with the November-based shader set: the road race and three Peach Beach races with the review fixes, no crash, no wrong picture in the recordings; Peach Beach 95-100 %, the road
  86-95 % with one stretch at 73 %. One race without the replay thread ran without a crash.
- Open: the GPU hangs for 0.3 s and recovers, 0-3 times in a Peach Beach race. Builds before the review: 3 0 1 3 3 0 0 0 and 0 1 0, after it 1 3 1. Too few races to rule out a small effect of the fixes.
  Corrected 2026-12-30: the overlap is not the trigger. The races without it had hardly been recorded; recorded, they hang too. The hangs come with recording the screen (22 in 62 minutes against
  1 in 31), when the compositor's GPU job interrupts the game's scene pass. No cure found; the profile's README lists what was tried.
- Not verified: other games with this engine; the profile as the project builds it (the port tool does not package Switch 2 titles; the races used the outside shader set and settings).
- Not in this task: the leaner shader set with its read-only marks, the FSR step, the 1440 settings archive.
