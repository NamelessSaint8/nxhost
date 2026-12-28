# Valkyria Chronicles 4

Version 1.0.0 (v0), the only one: no update exists. The main build ID is `3758602aa47add37a4a44b2ec770adce`. SEGA's own engine on SDK 4.5.0, 64-bit, drawing with NVN.

## Android

The game starts, plays its movies and runs the first battle on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16), with the app and its data on a microSD card. A save made in battle still loads after a restart. No later mission and no long session has been tested yet.

### Speed

The Switch runs the game at 30 FPS. The port runs it at 60, at the same game speed. All captures are from the first battle on 2026-12-27, with the tablet in its default Balance mode.

| Scene | Length | FPS | Late frames |
|---|---|---|---|
| Standing, the wide view at the start | 12 s | 60.0 | 0 |
| Running and turning | 24 s | 60.0 | 0 |
| Attack with Raz | 26 s | 60.0 | 0 |
| Sniper scope and shot with Kai | 22 s | 60.0 | 0 |
| Pause menu set to 30 fps | 10 s | 30.0 | 0 |
| Movies, dialogue and loading before the battle | 95 s | 56.7 | 13 over 50 ms, the longest 1.0 s |

Running uses 58 to 59 action points a second at 60 FPS and 57.9 at 30 FPS, so a soldier gets as far as on the Switch.

### Settings

What the profile sets, and why:

- **`DM_VK_INFLIGHT=24`** (`android.tsv`). The game hands its work to the graphics chip in about 30 pieces a frame. With the usual 6 submission slots its thread waited for a free one, and the first battle ran at 43.9 FPS. With 12 or 24 slots it runs at 60.0.
- **`fps_target 60`** (`game.tsv`) and the **frame step** (`patches.py`). The game moves one fixed step a frame. The patches hand it the time each frame really takes, so the speed is right at any frame rate.
- **`fps_hold off`** (`game.tsv`). Otherwise a few frames that finish slightly late make the host hold 30 FPS for a while: 47.6 FPS while running, with 298 uneven frames in 24 seconds.
- **`DM_ADAPTIVE_FPS=0`** (`android.tsv`). The frame step alone picks the rate.

The game draws 1280x720 both docked and handheld. The pause menu's **Resolution** mode therefore changes nothing.

### Fixes this game needed

The first two are general rules in the shared code, the third is a patch of this game's own code (`patches.py`).

- **Grass, leaves and flowers drawn as squares.** The game uses NVN's alpha test, which Vulkan does not have. The Vulkan backend now adds the test to the pixel shader (`gfx_vk_spv_alpha.inc`).
- **No shaders found.** They are gzip-compressed inside an HSG package. See [shaders](../../../docs/engine/reference/shaders.md#gzip-compressed-bnsh-files-in-an-hsg-shader-package).
- **Starts that hung on the first "Now Loading" picture**, 2 in about 70. Six threads of the game mount the DLC packs at start. The game marks a thread as closed before it waits for it, and a thread that has not run by then skips its work. A Switch runs a new thread at once; Android sometimes takes a millisecond. Packs 1 and 7 were then missing and the game waited for them forever. One instruction less, and a thread always does its work. With every thread delayed by 5 ms, 4 of 4 starts hung without the patch and 6 of 6 worked with it.

## Cheats

The app's Cheats menu has 16 cheats, off until you switch them on. They are community codes for this build.

| Cheat | What it did on the tablet |
|---|---|
| Infinite HP, whole squad | Works |
| Infinite ammo, whole squad | Works: a sniper still has 8 rounds after a shot, 3 without it |
| Units can act again | Works: a second attack in the same action |
| Unlimited AP, hold R to end | Works: 2 seconds of running cost no action points, 118 without it |
| 20 CP | Works: the command bar is full |
| 99,999 Renown | **Not confirmed in play** |
| Full HP and ammo for one character (Claude, Raz, Kai, Riley, Hafen, Curtis, Laurent, Eileen, Minerva, Cactus) | **Not confirmed in play** |

The published "60 FPS" code is left out on purpose. It halves the game's step for good, so every drop below 60 plays in slow motion: at 38 to 40 FPS a soldier ran at two thirds of the right speed.

## DLC

All 12 packs of the dump are in the build, and the game mounts them at start. The title screen's options offer the Japanese voices of pack 7. The added missions open later in the story and have not been played.

## Build

`python -m porter port <folder>` with the base game and the DLC packs in one folder. The build needs about 13 GB for the app's data. The [recipe](../../../recipes/valkyria-chronicles-4/README.md) has every step, the expected hashes and the microSD install.
