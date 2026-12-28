# Big Buck Hunter: Ultimate Trophy

Update 0.1.2 (v131072) over the base game. The main build ID is `421f7cb18310390e1f7f31157b19f481`. Unity 2022.3.51f1 (IL2CPP, URP) on SDK 18.3.2, drawing with NVN.

## Android

The game plays from the title screen through hunts and bonus games on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16), with the app and its data on a microSD card. A script played every hunt listed below. Nobody has played the game through yet.

### Speed

The Switch runs the game at 30 FPS. The port runs it at 60, at the same game speed: the game moves by the real time of each frame. It draws 1920x1080. All captures are from one session of 64 minutes on 2026-12-28: 12 seconds of each hunt, with the gun firing and sweeping over the herd, seven cheats on, and the tablet in its default Balance mode.

| Adventure | Hunts | FPS | Late frames | Typical GPU time a frame |
|---|---|---|---|---|
| Whitetail | 4 | 60.0 | 0 | 14.6 ms |
| Bighorn | 8 | 60.0 | 0 | 15.7 ms |
| Wildebeest | 4 | 60.0 | 0 | 13.3 ms |
| Caribou | 4 | 60.0 | 0 | 12.7 ms |
| Elk | 4 | 60.0 | 0 | 13.5 ms |
| Moose | 4 | 60.0 | 0 | 13.6 ms |
| Kudu | 8 | 60.0 | 0 | 11.1 ms |
| Gemsbok | 8 | 60.0 | 0 | 12.8 ms |
| Irish Elk | 4 | 60.0 | 0 | 12.9 ms |

A frame has 16.7 ms, so Bighorn has the least room. The sound never ran dry, and the tablet's battery stayed below 38 °C. Every adventure has five sites; the script played the first four.

Outside the hunts, single frames of 60 to 350 ms come when a scene loads or changes. In an earlier session one hunt of 24 had a late frame (42 ms), near its end. With the pause menu's **30 fps** setting a hunt holds 30.0 FPS.

**Known problem: one crash.** On 2026-12-27 the game closed after 33 minutes: the graphics chip stopped just after a Whitetail hunt, and the driver gave up. The cause is not known. It did not happen again in the 64-minute session, in an hour with extra crash logging (24 hunts), or in 8 Whitetail hunts with a screenshot every second.

### Settings

What the profile sets, and why:

- **`present_interval display`** (`game.tsv`). The game asks for every second display refresh, which is 30 FPS. This lets each refresh carry a frame.
- **`DM_FPS_PIN=60`** (`android.tsv`). Without it, one slow moment while a site loads made the app hold 40 FPS for about 100 seconds.
- **`DM_ANDROID_DEFER_REPORTS=1`** (`android.tsv`). Log reports are written off the render thread, because a write to a microSD card can take milliseconds.

### Fixes this game needed

All three are general rules in the shared code.

- **Too many render passes.** This Unity version drops the shader caches before almost every material: 1,220 times a frame in a hunt. The Vulkan backend ended the render pass each time, and the graphics chip stored and reloaded the whole picture 1,224 times. It now ends the pass only if a draw could have written memory (`gfx_vk_exec.c`). The heaviest view, Bighorn Site 4, went from 27.7 to 16.6 ms of GPU time.
- **Freezes of 0.4 to 0.75 seconds in a hunt.** A microSD card goes to sleep after about 1.5 seconds without a read, and the game reads small pieces of its asset files while you hunt. The app already read a small block every 1.5 seconds to keep the card awake, but Android answered many of those reads from memory. It now reads every 0.5 seconds, directly from the card (`front_android.c`).
- **A debug switch that hung the game.** `DM_HITCH_DUMP` could leave threads stopped for good (`darwin_compat.c`). It is off in normal play.

## Cheats

The app's Cheats menu has 11 cheats, off until you switch them on. They were written for this build from the game's own code, and each was seen working on the tablet.

| Cheat | What it did on the tablet |
|---|---|
| Auto reload | The gun was always loaded, without a reload press |
| Rapid fire | 0.125 seconds between shots instead of 0.2: over 100 shots in 20 seconds of holding ZR. Use it with Auto reload |
| One-hit kills | One hit took an animal from 100 health to 0 |
| Shooting a doe is allowed | 8 does shot, the site went on, and the ram still scored |
| Perfect accuracy score | 100 % with misses, 2 % without the cheat |
| Distance score x3 | A ram at 47 yards scored 1,021 points |
| Trophy animal at every site | A trophy animal at every site played |
| Big critter at every site | A big critter at every Irish Elk site. Only Irish Elk and Gemsbok have them. With the trophy cheat on too, a site holds both |
| Bonus timer stopped | The clock of a bonus game stood still. Switch it off to let the game end |
| All bonus games open | Every bonus game can be picked in the list. Nothing is saved, so they lock again without the cheat |
| Slow motion | The hunt runs at half speed, and aiming stays fast. Pause and resume once to apply |

- Set **Trophy animal** and **Big critter** before you choose an adventure. The game picks the animals at that moment.
- The gun cheats also work with the crossbow.
- If Android closes the app instead of you, the next start has all cheats off. Switch them on again in the menu.

Left out on purpose: looking at locked trophies crashes the game, and the paid hunting pack stays locked without its DLC.

## DLC

One pack exists, the Mythic Hunting Pack. It was not in the dump, so it has not been tested.

## Build

`python -m porter port <folder>` with the base game and the update in one folder. The build needs about 7 GB for the app's data. The [recipe](../../../../recipes/big-buck-hunter/README.md) has every step, the expected hashes and the microSD install.
