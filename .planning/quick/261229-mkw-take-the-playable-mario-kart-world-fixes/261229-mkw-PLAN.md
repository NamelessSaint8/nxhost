---
quick_id: 261229-mkw
description: Take the engine fixes behind the playable Mario Kart World into the project
date: 2026-12-29
---

# The fixes that made Mario Kart World playable, in the project

The user, 2026-12-29: "at 16 FPS, the game is unplayable"; asked whether the fixes should go into the project: "yes". They exist in a copy of the engine (lag25.apk on the Y700).

1. Engine, without the test switches of the search: one GPU write list per submission, the replay lock in `nvnMemoryPoolFinalize`, texture feedback, the atlas (gradients with anisotropy,
   digest, growth), cheaper memory checks, the overlap (`DM_NVN_SYNC_LAG`) with its copies, 60 / 30 only (`DM_ADAPTIVE_FPS=2`), the overlay's SCENE line.
2. Profile: the real-speed patch and the settings that are safe with the shader set the tools make today.
3. Tests from the real source, switch docs, the game's README.
4. Verify: the whole suites against the unchanged project, the rewriter's output against the installed file, two full races on the tablet with every picture checked.

Not in this task: the leaner shader set with its read-only marks, the FSR step and the 1440 settings archive. They sit on the November set and need a recipe of their own.
