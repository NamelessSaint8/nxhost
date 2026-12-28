---
quick_id: 261228-koa
status: complete
---

# Kingdoms of Amalur: Re-Reckoning: 60 FPS on the tablet, with the DLC, the update and cheats

User (2026-12-28): "The goal is 60fps, with all dlc, updates, and cheats." Commit only when asked. Ask before installing.

Title 0100EF50132BE000, base v0 + update v458752, one DLC pack (0100EF50132BF001). Work folder: `/Volumes/Data/Switch/amalur-work` (`nsp/` holds hard links to the dump).

## Tasks

1. Experimental port of base + update + DLC; read the survey; fix what the readers and the rewriter lack.
2. Cheats of this exact build; the game's own frame-rate setting.
3. After the user agrees: install as `org.nx2a.amalur.test`, reach play, measure displayed FPS, GPU and CPU time.
4. Reach 60 from measurements.
5. Profile, docs and status when it plays.

## Result (2026-12-28)

All five tasks are done with the test app `org.nx2a.amalur.test` (build 11) on the Y700's microSD card: 60 FPS from the first cave to Gorhart, 13 of 14 cheats proven, the game reports the Fatesworn pack as mounted. Numbers and limits are in the profile's README.

Three faults were found and fixed: the shader pak the splitter could not read, the swapchain rebuilt 37 times a second, and the ground patches in Reckoning mode. The fourth change, the swapped waits at the end of a frame, took the first area from 52-56 to 60 FPS.

Not checked: areas after Gorhart, Fatesworn in play, the sound by ear ("SoundFile mismatch" repeats in the log), the Best drop rate cheat.

The user then asked for the final app `org.nx2a.amalur`, the commit and push, the recipe, and the removal of the test app and the work folders.
