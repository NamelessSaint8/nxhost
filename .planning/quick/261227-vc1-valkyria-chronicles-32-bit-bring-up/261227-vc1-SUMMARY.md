---
quick_id: 261227-vc1
status: complete
---

# Valkyria Chronicles, 32-bit: a battle at a steady 30 fps

The game (0100CAF00B744000, main build fe77ffb8cbfb3a5c) boots, saves, loads and plays its first battle on the Legion Y700 as the test app
`org.nx2a.valkyriachronicles.a32boot`. User (2026-12-27): "30FPS is ok as long as its consistent and hitch free". It is installed on the microSD card with the release build of the [recipe](../../../recipes/valkyria-chronicles/README.md).

## First battle, Lenovo's Balance mode, 30 s of running, turning and aiming

| build | fps | frames over 50 ms | longest |
|---|---|---|---|
| first one that reached the battle | 11.3 | | 142 ms |
| graphics memory shared, thread pinned | 29.3 | 18 | 58 ms |
| final | 30.0 | 0 (899 of 900 frame gaps at 33.3 ms) | 33.3 ms |

- First shot of a run: three long frames (108, 58, 50 ms). Second shot and a kill: 0 in 14 s.
- Dialogue and loading before the battle, 85 s: 27 frames over 45 ms, bunched at scene changes; one of 808 ms loads the map. None had shader, texture or GPU work.

## What changed (general rules, no game branches)

- 32-bit host (`host/aarch32/`, `hle_hid.c`, `hle_fs.c`, `hle_audio.c`, `main.c`): the gaps that stopped the game, saving included.
- Translator: 128 MB code cache; three Dynarmic patches (halt flag, float state, dispatch table) in `android/tools/patches/`.
- Cheats work in 32-bit games (data writes only; code writes are refused). `aarch32.dma` is format 3: app and data must be built together.
- `DM_HINT_PCT` (`perf_android.c`): the share of the frame time given to Android's performance hint.
- `gfx_vk_exec.c`: a texel written back after a pass that only cleared depth. The HUD lost 32x32 squares in 89 of 462 frames without it, 0 of 692 with it.

## Cheats

- Proven in play: Infinite command points, Infinite HP (250 under fire, 200 then 185 without; it heals enemies too).
- In the menu, not proven: Infinite money, Maximum experience, Infinite ammo.
- Left out: the public 60 FPS code. It sets the display rate inside the Switch's graphics driver, which the host does not have, and the game advances a fixed
  step per frame, so any other rate plays at the wrong speed. The tablet reached 34 fps in Balance and 40 in Savage with the limit off.

## Checked

619 project tests (9 skipped), hook tool 15, packer 5, cheat checks 144, all `t_aarch32_*`, the CPU test on the tablet.

## Rechecked with the same code (2026-12-27, Balance)

| game | result |
|---|---|
| Valkyria Chronicles, release build on the card | 30.00 fps, 0 long frames in 30 s of battle |
| Luigi's Mansion 2 HD (32-bit) | 30.00 fps, 0 long frames in 45 s |
| Ni no Kuni (32-bit) | 29.5 fps, 17 gaps over 50 ms in 45 s; 5.5 to 5.9 before |
| Persona 5 Royal (64-bit), casino hall | 60.00 fps, longest gap 16.67 ms |

Ni no Kuni stopped on the way to its title, also without this work: a check from 2026-12-10 (8e6f7a25) refused to free a memory pool that an old texture slot
still named. Fixed in `aarch32_nvn.c`.

## Left

- Only the first battle was played; no later mission, no long session, no movie check with the final build.
- Ni no Kuni past Motorville and Persona 5 Royal past the hall were not played again.
- The user's own Ni no Kuni and Luigi's Mansion 2 apps on the tablet are the older builds.
