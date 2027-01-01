---
quick_id: 261231-tab
status: complete
date: 2026-12-31
---

# What only the tablet's ports had is in the project

- **Fallout 4:** 12 submission slots, as on the tablet. The render-ahead stays at 42 ms: that was the later, measured choice, and the tablet's 50 a trial leftover.
- **Tears of the Kingdom:** FSR 1.0 in both enlarging steps. The engine's present step has `DM_PRESENT_UPSCALE=fsr`. The game's own step is changed by the profile (`SHADER_GLSL` in `patches.py`) when the shaders are built.
- **Stellar Blade:** nothing to do. The settings pak and all program files of the recipe have the checksums of the installed port; the two extra settings on the tablet are read by neither the app nor the engine. The recipe's shader file is newer than the installed one.
- **Mario Kart World:** a recipe of its own, `recipes/mario-kart-world/`. The leaner lookup of streamed textures is the only one now (`atlas_glsl.py`), `shader_vk.py --mark-read-only` marks the buffers a program only reads, and `settings_1440.py` makes the changed settings file, byte for byte the installed one.
- **Ocarina of Time:** left as it is. The installed port is a set of trial settings with known faults (slow motion, wrong colours) and the work is paused. Its private package holds every file its settings name.
- The atlas step of `shader_vk.py` runs in parallel now: 9,880 programs one after another took about 40 minutes.
- **AMD's licence:** the full MIT text for FSR 1.0 is in `engine/third_party/fsr/LICENSE`, and the third-party overview names both files that use the code.

## Checked

- **Mario Kart World, built from the dump with the recipe:** the four rewritten program files and the changed settings file equal the installed ones. The shader file is a newer translation (677 MB against 882 MB): same programs, same buffers and textures. It keeps atomic writes the November translator dropped.
- **Six races with the new file, three with the installed one, on the Y700:** 27 ms of chip time a picture in both, no stalls, no broken picture in 599 recorded ones. Real game speed is 98 % with the installed file and 58, 85, 92, 83 % in the first races with the new one, because the driver has to build each effect again. The installed app keeps its own file for that reason.
- **Ahead-of-time building is not a way out:** with 7,817 recorded pipelines the driver reported a lost device after about five minutes. `DM_VK_NOPREWARM=1` stays.
- **Tears of the Kingdom, built from the recipe:** the FSR program has the same instructions as the hand-made one and the engine source equals the installed app's. Five outdoor runs, new and installed file in turn: 53-54 pictures a second standing, 52 turning, 55-57 running with either. The installed game now uses the recipe's file and settings; it keeps its own 72-entry cheat list, which the profile page tells how to get.
- **A name clash in the lean lookup:** its local variable `b` hid a texture of that name. Found by `test_android_atlas_spec`; the built shaders are the same bytes after the rename. That test now covers pixel shaders with the lookup folded in and, as before, kept in functions of its own (older ports).
- **Tests:** 643 run, 0 failed, 10 skipped. Of the engine's 83 test files 11 fail the same way without these changes (Metal and Mac ones).

## Not done

- The rebuilt Mario Kart World APK and the Fallout 4 pack with 12 slots were not installed as new apps. Fallout 4 runs with those settings already.
