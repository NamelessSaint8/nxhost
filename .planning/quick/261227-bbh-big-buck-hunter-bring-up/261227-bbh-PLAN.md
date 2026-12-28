---
quick_id: 261227-bbh
status: complete
---

# Big Buck Hunter: Ultimate Trophy: a smooth 60 FPS on the tablet

User (2026-12-27): "The goal is a buttery smooth 60FPS with all cheats, updates, etc." Commit only when asked. Ask before installing.

The game (0100DC802164A000, update 0.1.2 = v131072, main build 421f7cb18310390e) is Unity 2022.3.51f1 IL2CPP on SDK 18.3.2 and takes the normal `porter port` route.
Work folder: `/Volumes/Data/Switch/Big Buck Hunter Ultimate Trophy/0100DC802164A000-work`.

## Tasks

1. Build the port with the update, and after the user agrees install it as `org.nx2a.bigbuckhunter.test` on the microSD card.
2. Measure hunts, find what stops a steady 60, and fix it as a general rule.
3. Write a full cheat set from the game's code and prove each cheat on the tablet.
4. Profile, recipe, docs and status.

## Out of scope

The Mythic Hunting Pack (not in the dump), committing.

## Result (2026-12-28)

- 60.0 FPS at 1920x1080 in all nine adventures: 48 hunts in one 64-minute session, 12 s measured in each, no late frame. The pause menu's 30 fps setting holds 30.0.
- What it took, all general rules: a barrier that only drops shader caches keeps the render pass (`gfx_vk_exec.c`), the read that keeps a microSD card awake goes to the card itself (`front_android.c`), and a stopped thread frees its own slot (`darwin_compat.c`, debug switch only).
- 11 cheats, each seen working on the tablet.
- One graphics hang closed the game after 33 minutes on 2026-12-27, cause not known. Not seen again in the 64 minutes above, in an hour with `DM_VK_CRUMBS=1`, or with a screenshot every second.
- Not checked: site 5 of most adventures at 60 FPS with real aiming, two players, the Mythic Hunting Pack, the barrier rule on another game.
- The user then asked for the final app `org.nx2a.bigbuckhunter`, the commit and push, the recipe, and the removal of the work folders.
