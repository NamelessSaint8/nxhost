# Kingdoms of Amalur: Re-Reckoning

Update 1.0.7 (v458752), the newest. The main build ID is `fa48b344ed72f24d04d6e68aac012f76`. KAIKO's port of Big Huge Games' engine on SDK 10.8.0, 64-bit, drawing with NVN.

## Android

The game plays from the first cave to the village of Gorhart on the Lenovo Legion Y700 (TB323FU, Adreno 840, Android 16), with the app and its data on a microSD card. Fights, a boss, Reckoning mode, dialogue, saving and loading work. It also ran for 5 hours 49 minutes without stopping, most of that on a paused tutorial message: 2 late frames in 1,254,600, 1.06 GB of memory.

Nothing after Gorhart has been played, and nobody has listened to the sound yet. The game's log repeats "SoundFile mismatch"; the cause has not been looked into.

### Speed

The Switch runs the game at 30 FPS. The port runs it at 60, at the same game speed. All captures are from 2026-12-28 with the tablet in its default Balance mode, at 1080p unless the row says otherwise. A late frame came 33 ms or more after the one before it (at 30 FPS: 50 ms).

| Scene | Length | FPS | Late frames |
|---|---|---|---|
| First area | 12 s | 60.0 | 0 |
| Cave with water | 10 s | 60.0 | 0 |
| First fight (rats) | 14 s | 60.0 | 0 |
| Running through the caves | 45 s | 60.0 | 0 |
| Well of Souls hall, running | 30 s | 60.0 | 0 |
| Cutscene in the laboratory | 25 s | 60.0 | 1 of 42 ms |
| Fight with several Tuatha | 14 s | 60.0 | 0 |
| Rock Troll boss | 16 s | 59.9 | 0 |
| First steps into Allestar Glade | 12 s | 59.5 | 1 of 125 ms |
| Allestar Glade, moving | 45 s | 60.0 | 0 |
| Allestar Glade, over the bridge and along the road | 30 s | 59.9 | 2 |
| The road at double speed (cheat) | 45 s | 60.0 | 0 |
| Reckoning mode | 10 s | 60.0 | 0 |
| Skills and running | 20 s | 60.0 | 0 |
| Gorhart, standing | 15 s | 60.0 | 0 |
| **Performance** mode | 12 s | 60.0 | 0 |
| Pause menu set to 30 fps, running | 12 s | 30.0 | 0 |

### Settings

What the profile sets, and why:

- **`present_interval display`** (`game.tsv`) and **`rate60=1`** (`android.tsv`). The game asks for 30 FPS once, at start. Its main loop uses the time that really passed, so the speed is right at any rate. The pause menu's **Frame rate** switches between 60 and 30.
- **`DM_ADAPTIVE_FPS=0`** (`android.tsv`). The adaptive rate went down to 40 FPS in the first area, where every frame is on time without it.
- **`tex_flush_upload on`** and **`tex_dirty_upload on`** (`game.tsv`). The game writes the font's glyphs into a texture without telling the graphics layer. Without these keys no text is drawn.

The pause menu's **Resolution** mode draws at 1920x1080, as the docked Switch does. **Performance** is the handheld picture.

### Fixes this game needed

The first two are general rules in the shared code, the other two are patches of this game's own code (`patches.py`).

- **No shaders found.** All 1,441 are in an aPLib-packed pak inside `main`. See [shaders](../../../docs/engine/reference/shaders.md#bnsh-files-in-an-aplib-packed-pak-inside-main).
- **The Vulkan swapchain was rebuilt 37 times a second.** The game draws into its window through textures of another colour format over the same memory, so the window's three pictures got mixed formats and most frames built a new swapchain. The host now makes a window's pictures in their own format when the window is made.
- **52 to 56 FPS in the first area.** The game waited for the graphics chip to finish the frame before, and only then handed it the next one, so the chip stood idle in every frame. The patch swaps the two waits.
- **Red, yellow and black patches on the ground in Reckoning mode.** The glow under the player is drawn into two pictures, and the game set "colour only" for the first one alone. In the second, the alpha channel says which material a pixel is, so the glow turned the ground into other materials with other tints. The patch gives the setting to every picture. Whether a Switch shows the patches too is not known.

## Cheats

The app's Cheats menu has 14 cheats, off until you switch them on. They are community codes for this build. After the app was killed while cheats were on, they start off; **Restore saved cheats** brings them back.

| Cheat | What it did on the tablet |
|---|---|
| Infinite HP | Works |
| Invincible | Works |
| Invincible, second way | Works |
| One-hit kills | Works: 77,777 damage |
| +31 damage per hit | Works |
| Move at double speed | Works, on and off, from the next time you swing your weapon |
| Mana never drops | Works |
| No skill cooldown | Works |
| Full Fate meter | Works: full after the first enemy, and full again after a Fateshift |
| 2,000,000 XP per reward | Works |
| 99,999,999 gold | Works |
| Best drop rate | **Not confirmed in play** |
| Infinite items | Works |
| Gear never wears out | Works |

## DLC

The dump's one pack, Fatesworn, is in the build, and the game reports "Mounted Fatesworn DLC" at start. Fatesworn itself has not been played. The two older expansions are part of the game: their quests, The Legend of Dead Kel and The Teeth of Naros, begin on the road to Gorhart.

## Build

`python -m porter port <folder>` with the base game, the update and the DLC in one folder. The app's data takes about 16.5 GB. The [recipe](../../../recipes/kingdoms-of-amalur/README.md) has every step, the expected hashes and the microSD install.
