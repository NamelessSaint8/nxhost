---
quick_id: 261231-tab
status: in-progress
date: 2026-12-31
---

# What only the tablet's ports had comes into the project

Goal: a rebuild of these five games has the picture and the frame rate of the port installed on the Legion Y700. Follows 261231-kit.

1. Fallout 4: the two differing settings, each judged by its measurements.
2. Tears of the Kingdom: FSR 1.0 in both enlarging steps. The engine's present step gets `DM_PRESENT_UPSCALE=fsr`. The game's own step is a game shader, so the repository holds only the change (`patches.py` `SHADER_GLSL`), and the shader build applies it to the player's dump.
3. Stellar Blade: compare the recipe with the installed files; close what is left.
4. Mario Kart World: a recipe with the lean atlas lookup, the read-only marks, the FSR step, the 1440 setting and the overlap.
5. Ocarina of Time: paused by the owner on 2026-12-22. See what can be rebuilt without reopening that work.

Not in the repository: shader files, patched code, game settings files. They are game content.
