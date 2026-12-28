# Valkyria Chronicles

A 32-bit game (AArch32) for update v65536, which the game calls 1.0.1. Its main build ID is `fe77ffb8cbfb3a5c60f19bb727f958fd`. Android runs its code through Dynarmic, a translator that works while the game runs, and replays its NVN graphics through Vulkan.

## Android

The game starts, saves, loads and plays its first battle on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16). No later mission and no long session has been played yet.

### Speed

The capture is 30 seconds of running, turning and aiming with Welkin in the first battle, with the tablet in its default Balance mode.

| Build | FPS | Frames over 50 ms | Longest frame |
|---|---|---|---|
| The first one that reached the battle | 11.3 | not counted | 142 ms |
| Graphics memory shared with the Switch's memory pools, replay thread pinned | 29.3 | 18 | 58 ms |
| 2026-12-27, installed on the microSD card | 30.00 | 0 (all 899 frame gaps at 33.3 ms) | 33.3 ms |

Frames still come late in two places:

- **The first time something happens after a start.** The first shot of a run had three long frames (108, 58 and 50 ms). The second shot and a kill had none in 14 seconds.
- **Scene changes.** The dialogue and loading before the battle had 27 frames over 45 ms in 85 seconds, all close to scene changes. The longest, 808 ms, loads the map.

### Why there is no 60 FPS option

The game moves one fixed step per frame, so 60 frames a second would play it at double speed. The public 60 FPS cheat changes the display rate inside the Switch's graphics driver, which does not exist on Android. The tablet is also too slow for it: with the limit off, the battle reached 34 FPS in Balance and 40 FPS in Savage.

### Settings

`android.tsv` holds them. What each one did in the battle:

- `DM_PIN_REPLAY=prime` keeps the thread that replays the graphics on one of the fastest cores.
- `DM_NVN_ASYNC=1` lets that thread work beside the game's own code.
- `DM_VK_COPYBACK_RANGES=1` and `DM_NVN_DIRTY_BATCH_FAULTS=1` cut the work of keeping the Switch's memory and the graphics memory equal.
- `DM_HINT_PCT=70` asks Android for clocks that finish a frame in 70% of its time, which leaves room for a heavy one.
- `DM_FRAME_RATE_MENU=game` removes the 60 FPS switch from the pause menu.

### Fixes this game needed

All of them are general rules in the shared code, not branches for this game.

- **Flickering squares in the interface on Adreno.** A pass that only cleared depth left the chip's depth cache wrong. See [rendering](../../../docs/reference/rendering.md#a-pass-that-only-clears-depth-leaves-adrenos-depth-cache-stale).
- **Slow translated code.** Dynarmic saved and collected the float state around every block and looked up each indirect jump in C++. Two patches in `nxnative/dm/android/tools/patches/` change that, and a third fixes a bus error on its 32-bit halt flag.
- **Missing Switch services.** `nxnative/dm/host/aarch32/` now answers the thread, memory, file and audio calls that stopped the game, saving included.

## Cheats

The app's Cheats menu has five cheats for this build, off until you switch them on. The codes are by Lionheartwolf and Hazerou, from the [Switch cheats database](https://github.com/HamletDuFromage/switch-cheats-db).

| Cheat | What it did on the tablet |
|---|---|
| Infinite command points | The points stay full in a battle |
| Infinite HP (may include enemies) | Welkin stayed at 250 under fire (200, then 185 without it). Enemies are healed too |
| Infinite money | **Not confirmed in play** |
| Maximum experience | **Not confirmed in play** |
| Infinite ammo (hold Y) | **Not confirmed in play** |

Cheats that change the game's code are refused in 32-bit games; these five only write data.

## Build on Android

`porter port` does not take 32-bit games, so this one has its own script: [Valkyria Chronicles recipe](../../../../recipes/valkyria-chronicles/README.md). It lists the tools, the commands and the hash of every file.
